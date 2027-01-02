/* The whole app on a computer: its own main function, scenes and storage code, and
 * every plugin as a library that is really unloaded. A script stands for the user,
 * the reader and the CLI.
 *
 *   fault_sim PLUGINS SANDBOX SCRIPT [ARGUMENT]
 *
 * SIM_FAIL_AT=N makes the Nth thing that can fail do so. SIM_EXIT_AFTER=N closes the
 * app, as the loader does, after N steps. Exit 0 means the app cleaned up after itself,
 * 3 that it did not; a fault or a failed check kills the program. */
#include <dlfcn.h>
#include <stdarg.h>
#include <unistd.h>

#include <dialogs/dialogs.h>
#include <dolphin/dolphin.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <gui/icon_i.h>
#include <gui/modules/file_browser.h>
#include <gui/modules/validators.h>
#include <lib/nfc/protocols/iso14443_4a/iso14443_4a_poller.h>
#include <lib/toolbox/name_generator.h>
#include <loader/firmware_api/firmware_api.h>
#include <nfc/nfc_poller.h>
#include <storage/storage.h>
#include <toolbox/crc32_calc.h>
#include <toolbox/path.h>
#include <toolbox/cli/cli_registry.h>

#include "../../dfc_i.h"

int32_t dfc_app(void* argument);

static const char* plugin_directory;
static const char* sandbox;
static long fail_at, calls, exit_after = -1;
// A user who does anything at all, and things that fail at random, when set.
static unsigned seed, chance, fail_rate;
static bool persist;
static const char* failed; // What the injected failure hit
static bool reported; // The user or the CLI heard of a problem
static unsigned cards_loaded;
// What the app promises about memory: see the checks where a plugin is loaded.
static unsigned texts_loaded;
static unsigned radios_held;
static unsigned browsers_held;
static unsigned lazy_views_held;
typedef struct NfcPoller NfcPoller;
static NfcPoller* polling;
static bool link_registered;

// ------------------------------------------------------------------ verdicts ---

static unsigned problems;

__attribute__((format(printf, 1, 2))) static void problem(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    fputs("PROBLEM ", stdout);
    vprintf(format, arguments);
    putchar('\n');
    va_end(arguments);
    problems++;
}

static unsigned chance_below(unsigned limit) {
    chance = chance * 1103515245u + 12345u;
    return (chance >> 16) % limit;
}

// Where in the image that holds it, so that runs can be compared.
static void where(const void* address, char* out, size_t size) {
    Dl_info info;
    if(!dladdr(address, &info)) {
        snprintf(out, size, "?");
        return;
    }
    const char* slash = strrchr(info.dli_fname, '/');
    snprintf(
        out,
        size,
        "%s+%lx",
        slash ? slash + 1 : info.dli_fname,
        (unsigned long)((const char*)address - (const char*)info.dli_fbase));
}

// Every thing that can fail names the place that asked, two calls deep.
#define fails(what) fails_at(what, __builtin_return_address(0), __builtin_return_address(1))

static bool fails_at(const char* what, const void* caller, const void* above) {
    ++calls;
    if(!fail_at) {
        char first[64], second[64];
        where(caller, first, sizeof(first));
        where(above, second, sizeof(second));
        printf("SITE %ld %s %s %s\n", calls, first, second, what);
    }
    if(chance) {
        if(chance_below(1000) >= fail_rate) return false;
    } else if(persist ? !fail_at || calls < fail_at : calls != fail_at) {
        return false;
    }
    failed = what;
    printf("INJECT %s\n", what);
    fflush(stdout);
    return true;
}

// -------------------------------------------------------------------- memory ---

typedef struct Block {
    struct Block* next;
    void* data;
    const char* what;
    int line;
} Block;

static Block* blocks;

static void* hold(size_t size, const char* what, int line, bool zero) {
    void* data = malloc(size ? size : 1);
    Block* block = malloc(sizeof(*block));
    furi_check(data && block);
    // The firmware happens to zero what it hands out. Code must not count on it.
    memset(data, zero ? 0 : 0xA5, size);
    *block = (Block){blocks, data, what, line};
    blocks = block;
    return data;
}

static void drop(void* data, const char* what, int line) {
    if(!data) return;
    for(Block** at = &blocks; *at; at = &(*at)->next) {
        if((*at)->data != data) continue;
        Block* block = *at;
        *at = block->next;
        free(block);
        free(data);
        return;
    }
    fprintf(stderr, "free of memory not held, %s:%d\n", what, line);
    abort();
}

void sim_note(const char* what, const char* file, int line) {
    // Listed once each: what the firmware can only refuse by stopping.
    static char seen[256][96];
    static size_t count;
    if(!cards_loaded) return;
    const char* slash = strrchr(file, '/');
    char entry[96];
    snprintf(entry, sizeof(entry), "%s %s:%d", what, slash ? slash + 1 : file, line);
    for(size_t i = 0; i < count; i++)
        if(strcmp(seen[i], entry) == 0) return;
    if(count < 256) strcpy(seen[count++], entry);
    printf("ALLOC %s\n", entry);
}

void* sim_malloc(size_t size, const char* file, int line) {
    // dfc_try_alloc and dfc_platform_alloc ask first, so they are not of that kind.
    if(!strstr(file, "dfc_memory.h") && !strstr(file, "furi_string.c") &&
       !strstr(file, "dfc_port_flipper.c"))
        sim_note("malloc", file, line);
    return hold(size, file, line, false);
}
void* sim_calloc(size_t count, size_t size, const char* file, int line) {
    if(!strstr(file, "furi_string.c")) sim_note("calloc", file, line);
    return hold(count * size, file, line, true);
}
void sim_free(void* pointer, const char* file, int line) {
    drop(pointer, file, line);
}

#define NEW(type, name) ((type*)hold(sizeof(type), name, 0, true))
#define END(object)     drop(object, #object, __LINE__)

size_t memmgr_heap_get_max_free_block(void) {
    return fails("largest free block") ? 0 : 1u << 20;
}
size_t memmgr_get_free_heap(void) {
    return 100000;
}
size_t memmgr_get_minimum_free_heap(void) {
    return 100000;
}

// ------------------------------------------------------------------- records ---

static struct {
    const char* name;
    int open;
} records[8];

static int* record(const char* name) {
    for(size_t i = 0; i < COUNT_OF(records); i++) {
        if(!records[i].name) records[i].name = name;
        if(strcmp(records[i].name, name) == 0) return &records[i].open;
    }
    abort();
}
void* furi_record_open(const char* name) {
    static int object;
    (*record(name))++;
    return &object;
}
void furi_record_close(const char* name) {
    if(--*record(name) < 0) {
        fprintf(stderr, "record %s closed more often than opened\n", name);
        abort();
    }
}

// ------------------------------------------------------------------- plugins ---

struct PluginManager {
    const char* id;
    uint32_t version;
    void* library;
    char path[1024];
    const FlipperAppPluginDescriptor* descriptor;
    bool counted;
};

const ElfApiInterface* const firmware_api_interface = NULL;

static struct {
    NfcEventCallback callback;
    void* context;
} radio;

PluginManager* plugin_manager_alloc(const char* id, uint32_t version, const ElfApiInterface* api) {
    UNUSED(api);
    sim_note("plugin_manager", "dfc_plugin_loader.c", 0);
    PluginManager* manager = NEW(PluginManager, "plugin_manager");
    manager->id = id;
    manager->version = version;
    return manager;
}

PluginManagerError plugin_manager_load_single(PluginManager* manager, const char* path) {
    if(fails("plugin load")) return PluginManagerErrorLoaderError;
    const char* name = strrchr(path, '/') + 1;
    snprintf(
        manager->path,
        sizeof(manager->path),
        "%s/%.*s.so",
        plugin_directory,
        (int)strcspn(name, "."),
        name);
    furi_check(!dlopen(manager->path, RTLD_NOW | RTLD_NOLOAD)); // One at a time
    manager->library = dlopen(manager->path, RTLD_NOW | RTLD_LOCAL);
    if(!manager->library) {
        fprintf(stderr, "%s\n", dlerror());
        abort();
    }
    const char* entry = strstr(name, "text")  ? "dfc_text_codec_ep" :
                        strstr(name, "codec") ? "dfc_card_codec_ep" :
                                                "dfc_card_plugin_ep";
    const FlipperAppPluginDescriptor* (*get)(void) =
        (const FlipperAppPluginDescriptor* (*)(void))dlsym(manager->library, entry);
    furi_check(get);
    manager->descriptor = get();
    if(strcmp(manager->descriptor->appid, manager->id) != 0)
        return PluginManagerErrorApplicationIdMismatch;
    if(manager->descriptor->ep_api_version != manager->version)
        return PluginManagerErrorAPIVersionMismatch;
    printf("PLUGIN %.*s\n", (int)strcspn(name, "."), name);
    const bool text = strstr(name, "text") != NULL;
    const bool engine = !text && !strstr(name, "codec");
    // Only the development link has the codec beside the engine, to dump a card
    // that is in use.
    if(text ? cards_loaded : texts_loaded || (cards_loaded && !link_registered))
        problem("%s is loaded beside another plugin", name);
    // The radio's worker costs memory that reading and writing a file need.
    if(!engine && radios_held) problem("%s is loaded while the radio is held", name);
    // So do the file picker and lazy scene views (Submenu, Widget, TextInput).
    if(browsers_held) problem("%s is loaded while the file picker is held", name);
    if(lazy_views_held) problem("%s is loaded while a lazy view is held", name);
    if(radios_held) problem("%s is loaded while the radio is held", name);
    if(text)
        texts_loaded++;
    else
        cards_loaded++;
    manager->counted = true;
    return PluginManagerErrorNone;
}

const void* plugin_manager_get_ep(PluginManager* manager, uint32_t index) {
    furi_check(!index && manager->descriptor);
    return manager->descriptor->entry_point;
}

void plugin_manager_free(PluginManager* manager) {
    if(manager->library) {
        if(manager->counted) {
            if(strstr(manager->path, "text"))
                texts_loaded--;
            else
                cards_loaded--;
        }
        furi_check(!radio.callback || !"a plugin is unloaded while the radio runs");
        furi_check(!polling || !"a plugin is unloaded while the reader runs");
        if(radios_held) problem("a plugin is unloaded while the radio is still held");
        dlclose(manager->library);
        // Otherwise a stale pointer into it would go unnoticed.
        furi_check(!dlopen(manager->path, RTLD_NOW | RTLD_NOLOAD));
    }
    END(manager);
}

// ------------------------------------------------------------------- storage ---

struct File {
    FILE* stream;
    bool open;
    bool error;
};

static int files_held;

static void host_path(char* out, size_t size, const char* path) {
    const char* const data = "/ext/apps_data/dfc/";
    if(strncmp(path, data, strlen(data)) == 0)
        snprintf(out, size, "%s/data/%s", sandbox, path + strlen(data));
    else
        snprintf(out, size, "%s/%s", sandbox, path);
}

File* storage_file_alloc(Storage* storage) {
    UNUSED(storage);
    sim_note("storage_file", "storage", 0);
    files_held++;
    return NEW(File, "file");
}
void storage_file_free(File* file) {
    if(file->stream) fclose(file->stream);
    files_held--;
    END(file);
}
bool storage_file_open(File* file, const char* path, FS_AccessMode access, FS_OpenMode mode) {
    char real[1024];
    host_path(real, sizeof(real), path);
    file->open = true; // The firmware wants a close even after a failed open
    if(fails("file open")) return false;
    file->stream = fopen(
        real,
        access == FSAM_READ        ? "rb" :
        mode == FSOM_CREATE_ALWAYS ? "wb" :
                                     "ab");
    return file->stream != NULL;
}
bool storage_file_close(File* file) {
    bool ok = true;
    if(file->stream) ok = fclose(file->stream) == 0;
    file->stream = NULL;
    file->open = false;
    return !fails("file close") && ok;
}
size_t storage_file_read(File* file, void* data, size_t length) {
    furi_check(file->stream);
    file->error = fails("file read");
    return file->error ? 0 : fread(data, 1, length, file->stream);
}
size_t storage_file_write(File* file, const void* data, size_t length) {
    furi_check(file->stream);
    file->error = fails("file write");
    return fwrite(data, 1, file->error ? length / 2 : length, file->stream);
}
bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    return !fails("file seek") &&
           fseek(file->stream, (long)offset, from_start ? SEEK_SET : SEEK_CUR) == 0;
}
bool storage_file_truncate(File* file) {
    const long at = ftell(file->stream);
    return !fails("file truncate") && at >= 0 && fflush(file->stream) == 0 &&
           ftruncate(fileno(file->stream), at) == 0;
}
bool storage_file_sync(File* file) {
    return !fails("file sync") && fflush(file->stream) == 0;
}
uint64_t storage_file_size(File* file) {
    const long at = ftell(file->stream);
    fseek(file->stream, 0, SEEK_END);
    const long size = ftell(file->stream);
    fseek(file->stream, at, SEEK_SET);
    return (uint64_t)size;
}
FS_Error storage_file_get_error(File* file) {
    return file->error ? FSE_INTERNAL : FSE_OK;
}
bool storage_file_exists(Storage* storage, const char* path) {
    UNUSED(storage);
    char real[1024];
    host_path(real, sizeof(real), path);
    return access(real, F_OK) == 0;
}
bool storage_simply_remove(Storage* storage, const char* path) {
    UNUSED(storage);
    char real[1024];
    host_path(real, sizeof(real), path);
    if(fails("file remove")) return false;
    remove(real);
    return true;
}
FS_Error storage_common_rename(Storage* storage, const char* from, const char* to) {
    UNUSED(storage);
    char old[1024], new[1024];
    host_path(old, sizeof(old), from);
    host_path(new, sizeof(new), to);
    return !fails("file rename") && rename(old, new) == 0 ? FSE_OK : FSE_INTERNAL;
}

void path_extract_dirname(const char* path, FuriString* directory) {
    char out[1024];
    const char* slash = strrchr(path, '/');
    snprintf(out, sizeof(out), "%.*s", slash ? (int)(slash - path) : 0, path);
    furi_string_set_str(directory, out);
}
void path_extract_filename_no_ext(const char* path, FuriString* name) {
    const char* slash = strrchr(path, '/');
    const char* start = slash ? slash + 1 : path;
    char out[256];
    snprintf(out, sizeof(out), "%.*s", (int)strcspn(start, "."), start);
    furi_string_set_str(name, out);
}
void path_extract_filename(FuriString* path, FuriString* name, bool trim_extension) {
    const char* text = furi_string_get_cstr(path);
    const char* slash = strrchr(text, '/');
    const char* start = slash ? slash + 1 : text;
    const char* dot = strrchr(start, '.');
    char out[256];
    snprintf(
        out,
        sizeof(out),
        "%.*s",
        (int)(trim_extension && dot ? (size_t)(dot - start) : strlen(start)),
        start);
    furi_string_set_str(name, out);
}

uint32_t crc32_calc_buffer(uint32_t crc, const void* buffer, size_t size) {
    const uint8_t* data = buffer;
    crc = ~crc;
    for(size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for(int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// ----------------------------------------------------------------------- GUI ---

struct View {
    int kind;
};
enum {
    KindSubmenu = 1,
    KindPopup,
    KindLoading,
    KindTextInput,
    KindWidget,
    KindBrowser,
};

#define MODULE(Type, lower, kind_of)                                                    \
    Type* lower##_alloc(void) {                                                         \
        Type* object = NEW(Type, #lower);                                               \
        object->view.kind = kind_of;                                                    \
        if(kind_of == KindSubmenu || kind_of == KindTextInput || kind_of == KindWidget) \
            lazy_views_held++;                                                          \
        return object;                                                                  \
    }                                                                                   \
    View* lower##_get_view(Type* object) {                                              \
        return &object->view;                                                           \
    }

struct Submenu {
    View view;
    struct {
        char label[64];
        uint32_t index;
        SubmenuItemCallback callback;
        void* context;
    } items[24];
    size_t count;
};
struct Popup {
    View view;
    // The firmware keeps these pointers and draws them later.
    const char* header;
    const char* text;
    const Icon* icon;
    PopupCallback callback;
    void* context;
};
struct Loading {
    View view;
};
struct TextInput {
    View view;
    const char* header;
    TextInputCallback callback;
    void* context;
    char* buffer;
    size_t size;
    TextInputValidatorCallback validator;
    void* validator_context;
};
struct Widget {
    View view;
    const Icon* icon;
    struct {
        ButtonCallback callback;
        void* context;
    } buttons[3];
};

MODULE(Submenu, submenu, KindSubmenu)
MODULE(Popup, popup, KindPopup)
MODULE(Loading, loading, KindLoading)
MODULE(TextInput, text_input, KindTextInput)
MODULE(Widget, widget, KindWidget)

void submenu_free(Submenu* submenu) {
    lazy_views_held--;
    END(submenu);
}
void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* context) {
    furi_check(submenu->count < COUNT_OF(submenu->items));
    snprintf(submenu->items[submenu->count].label, 64, "%s", label);
    submenu->items[submenu->count].index = index;
    submenu->items[submenu->count].callback = callback;
    submenu->items[submenu->count].context = context;
    submenu->count++;
}
void submenu_reset(Submenu* submenu) {
    submenu->count = 0;
}
void submenu_set_header(Submenu* submenu, const char* header) {
    UNUSED(submenu);
    UNUSED(header);
}
void submenu_set_selected_item(Submenu* submenu, uint32_t index) {
    UNUSED(submenu);
    UNUSED(index);
}

void popup_free(Popup* popup) {
    END(popup);
}
void popup_reset(Popup* popup) {
    popup->header = popup->text = NULL;
    popup->icon = NULL;
    popup->callback = NULL;
}
static void popup_says(const char* text) {
    if(text &&
       (strstr(text, "Out of memory") || strstr(text, "Could not") || strstr(text, "(.dfcb)")))
        reported = true;
}
void popup_set_header(Popup* popup, const char* text, uint8_t x, uint8_t y, Align h, Align v) {
    UNUSED(x);
    UNUSED(y);
    UNUSED(h);
    UNUSED(v);
    popup->header = text;
    popup_says(text);
}
void popup_set_text(Popup* popup, const char* text, uint8_t x, uint8_t y, Align h, Align v) {
    UNUSED(x);
    UNUSED(y);
    UNUSED(h);
    UNUSED(v);
    popup->text = text;
    popup_says(text);
}
void popup_set_icon(Popup* popup, uint8_t x, uint8_t y, const Icon* icon) {
    UNUSED(x);
    UNUSED(y);
    popup->icon = icon;
}
void popup_set_timeout(Popup* popup, uint32_t milliseconds) {
    UNUSED(popup);
    UNUSED(milliseconds);
}
void popup_set_context(Popup* popup, void* context) {
    popup->context = context;
}
void popup_set_callback(Popup* popup, PopupCallback callback) {
    popup->callback = callback;
}
void popup_enable_timeout(Popup* popup) {
    UNUSED(popup);
}
void loading_free(Loading* loading) {
    END(loading);
}

void text_input_free(TextInput* input) {
    lazy_views_held--;
    END(input);
}
void text_input_reset(TextInput* input) {
    input->header = NULL;
    input->callback = NULL;
    input->validator = NULL;
    input->validator_context = NULL;
}
void text_input_set_header_text(TextInput* input, const char* text) {
    input->header = text;
}
void text_input_set_result_callback(
    TextInput* input,
    TextInputCallback callback,
    void* context,
    char* buffer,
    size_t size,
    bool clear) {
    input->callback = callback;
    input->context = context;
    input->buffer = buffer;
    input->size = size;
    if(clear) buffer[0] = '\0';
}
void text_input_set_validator(TextInput* input, TextInputValidatorCallback callback, void* context) {
    input->validator = callback;
    input->validator_context = context;
}
void* text_input_get_validator_callback_context(TextInput* input) {
    return input->validator_context;
}

struct ValidatorIsFile {
    char folder[512];
};
ValidatorIsFile*
    validator_is_file_alloc_init(const char* folder, const char* extension, const char* current) {
    UNUSED(extension);
    UNUSED(current);
    sim_note("validator_is_file", "dfc_scene_save_name.c", 0);
    ValidatorIsFile* validator = NEW(ValidatorIsFile, "validator_is_file");
    snprintf(validator->folder, sizeof(validator->folder), "%s", folder);
    return validator;
}
void validator_is_file_free(ValidatorIsFile* validator) {
    furi_check(validator);
    END(validator);
}
bool validator_is_file_callback(const char* text, FuriString* error, void* context) {
    UNUSED(text);
    UNUSED(error);
    UNUSED(context);
    return true;
}
void name_generator_make_auto(char* name, size_t size, const char* prefix) {
    snprintf(name, size, "%s_auto", prefix);
}

void widget_free(Widget* widget) {
    lazy_views_held--;
    END(widget);
}
void widget_reset(Widget* widget) {
    widget->icon = NULL;
    memset(widget->buttons, 0, sizeof(widget->buttons));
}
static volatile size_t drawn;
static void draw(const char* text) {
    if(text) drawn += strlen(text);
}
void widget_add_string_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    Align h,
    Align v,
    Font font,
    const char* text) {
    UNUSED(widget);
    UNUSED(x);
    UNUSED(y);
    UNUSED(h);
    UNUSED(v);
    UNUSED(font);
    draw(text); // Copied by the firmware
}
void widget_add_button_element(
    Widget* widget,
    GuiButtonType button,
    const char* text,
    ButtonCallback callback,
    void* context) {
    draw(text);
    widget->buttons[button].callback = callback;
    widget->buttons[button].context = context;
}
void widget_add_text_box_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    uint8_t height,
    Align h,
    Align v,
    const char* text,
    bool strip) {
    UNUSED(widget);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(height);
    UNUSED(h);
    UNUSED(v);
    UNUSED(strip);
    draw(text);
}
void widget_add_text_scroll_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    uint8_t height,
    const char* text) {
    UNUSED(widget);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(height);
    draw(text);
}
void widget_add_icon_element(Widget* widget, uint8_t x, uint8_t y, const Icon* icon) {
    UNUSED(x);
    UNUSED(y);
    furi_check(icon);
    widget->icon = icon;
}

struct FileBrowser {
    View view;
    FuriString* result;
    bool running;
    FileBrowserCallback callback;
    void* context;
    FileBrowserLoadItemCallback item;
    void* item_context;
};
static const uint8_t dummy_icon_pixels[32] = {0};
static const uint8_t* const dummy_icon_frames[] = {dummy_icon_pixels};
const Icon I_Binary_10px = {10, 10, 1, 0, dummy_icon_frames};
const Icon I_Nfc_10px = {10, 10, 1, 0, dummy_icon_frames};
const uint8_t* icon_get_frame_data(const Icon* icon, uint32_t frame) {
    return icon->frames[frame];
}
FileBrowser* file_browser_alloc(FuriString* result_path) {
    FileBrowser* browser = NEW(FileBrowser, "file_browser");
    browser->view.kind = KindBrowser;
    browser->result = result_path;
    browsers_held++;
    return browser;
}
View* file_browser_get_view(FileBrowser* browser) {
    return &browser->view;
}
void file_browser_free(FileBrowser* browser) {
    // The firmware does not stop it here: its thread would outlive the app's code.
    if(browser->running) problem("the file browser is freed while its worker runs");
    browsers_held--;
    END(browser);
}
void file_browser_configure(
    FileBrowser* browser,
    const char* extension,
    const char* base,
    bool skip_assets,
    bool hide_dot_files,
    const Icon* icon,
    bool hide_extension) {
    UNUSED(browser);
    UNUSED(extension);
    UNUSED(base);
    UNUSED(skip_assets);
    UNUSED(hide_dot_files);
    UNUSED(icon);
    UNUSED(hide_extension);
}
void file_browser_start(FileBrowser* browser, FuriString* path) {
    UNUSED(path);
    furi_check(!browser->running);
    browser->running = true;
}
void file_browser_stop(FileBrowser* browser) {
    browser->running = false;
}
void file_browser_set_callback(FileBrowser* browser, FileBrowserCallback callback, void* context) {
    browser->callback = callback;
    browser->context = context;
}
void file_browser_set_item_callback(
    FileBrowser* browser,
    FileBrowserLoadItemCallback callback,
    void* context) {
    browser->item = callback;
    browser->item_context = context;
}

// ------------------------------------------------- scenes, as in the firmware ---

struct SceneManager {
    const SceneManagerHandlers* handlers;
    void* context;
    uint32_t state[32];
    uint32_t stack[64];
    size_t depth;
};

SceneManager* scene_manager_alloc(const SceneManagerHandlers* handlers, void* context) {
    SceneManager* manager = NEW(SceneManager, "scene_manager");
    manager->handlers = handlers;
    manager->context = context;
    return manager;
}
void scene_manager_free(SceneManager* manager) {
    END(manager);
}
void scene_manager_set_scene_state(SceneManager* manager, uint32_t scene, uint32_t state) {
    furi_check(scene < manager->handlers->scene_num);
    manager->state[scene] = state;
}
uint32_t scene_manager_get_scene_state(const SceneManager* manager, uint32_t scene) {
    furi_check(scene < manager->handlers->scene_num);
    return manager->state[scene];
}
static bool scene_event(SceneManager* manager, SceneManagerEvent event) {
    if(!manager->depth) return false;
    const uint32_t scene = manager->stack[manager->depth - 1];
    return manager->handlers->on_event_handlers[scene](manager->context, event);
}
bool scene_manager_handle_custom_event(SceneManager* manager, uint32_t event) {
    return scene_event(manager, (SceneManagerEvent){SceneManagerEventTypeCustom, event});
}
void scene_manager_handle_tick_event(SceneManager* manager) {
    scene_event(manager, (SceneManagerEvent){SceneManagerEventTypeTick, 0});
}
void scene_manager_next_scene(SceneManager* manager, uint32_t next) {
    furi_check(next < manager->handlers->scene_num && manager->depth < 64);
    if(manager->depth)
        manager->handlers->on_exit_handlers[manager->stack[manager->depth - 1]](manager->context);
    manager->stack[manager->depth++] = next;
    manager->handlers->on_enter_handlers[next](manager->context);
}
bool scene_manager_previous_scene(SceneManager* manager) {
    if(!manager->depth) return false;
    const uint32_t current = manager->stack[--manager->depth];
    manager->handlers->on_exit_handlers[current](manager->context);
    if(!manager->depth) return false;
    manager->handlers->on_enter_handlers[manager->stack[manager->depth - 1]](manager->context);
    return true;
}
bool scene_manager_handle_back_event(SceneManager* manager) {
    return scene_event(manager, (SceneManagerEvent){.type = SceneManagerEventTypeBack}) ||
           scene_manager_previous_scene(manager);
}
void scene_manager_stop(SceneManager* manager) {
    if(manager->depth)
        manager->handlers->on_exit_handlers[manager->stack[manager->depth - 1]](manager->context);
}
bool scene_manager_search_and_switch_to_previous_scene(SceneManager* manager, uint32_t scene) {
    if(!manager->depth) return false;
    const uint32_t current = manager->stack[manager->depth - 1];
    for(size_t at = manager->depth - 1; at-- > 0;) {
        if(manager->stack[at] != scene) continue;
        manager->depth = at + 1;
        manager->handlers->on_exit_handlers[current](manager->context);
        manager->handlers->on_enter_handlers[scene](manager->context);
        return true;
    }
    return false;
}

// ----------------------------------------------------------- view dispatcher ---

struct ViewDispatcher {
    View* views[8];
    View* current;
    void* context;
    ViewDispatcherCustomEventCallback custom;
    ViewDispatcherNavigationEventCallback navigation;
    ViewDispatcherTickEventCallback tick;
    uint32_t queue[64];
    size_t queued;
    bool stopped;
};

static ViewDispatcher* dispatcher;
static bool in_cli;

ViewDispatcher* view_dispatcher_alloc(void) {
    dispatcher = NEW(ViewDispatcher, "view_dispatcher");
    return dispatcher;
}
void view_dispatcher_free(ViewDispatcher* instance) {
    for(size_t i = 0; i < 8; i++)
        furi_check(!instance->views[i] || !"view dispatcher freed with a view left");
    dispatcher = NULL;
    END(instance);
}
void view_dispatcher_set_event_callback_context(ViewDispatcher* instance, void* context) {
    instance->context = context;
}
void view_dispatcher_set_custom_event_callback(
    ViewDispatcher* instance,
    ViewDispatcherCustomEventCallback callback) {
    instance->custom = callback;
}
void view_dispatcher_set_navigation_event_callback(
    ViewDispatcher* instance,
    ViewDispatcherNavigationEventCallback callback) {
    instance->navigation = callback;
}
void view_dispatcher_set_tick_event_callback(
    ViewDispatcher* instance,
    ViewDispatcherTickEventCallback callback,
    uint32_t period) {
    UNUSED(period);
    instance->tick = callback;
}
void view_dispatcher_attach_to_gui(ViewDispatcher* instance, Gui* gui, ViewDispatcherType type) {
    UNUSED(instance);
    UNUSED(gui);
    UNUSED(type);
}
void view_dispatcher_add_view(ViewDispatcher* instance, uint32_t id, View* view) {
    furi_check(id < 8 && !instance->views[id]);
    instance->views[id] = view;
}
void view_dispatcher_remove_view(ViewDispatcher* instance, uint32_t id) {
    furi_check(id < 8 && instance->views[id]);
    if(instance->current == instance->views[id]) {
        instance->current = NULL;
        // Real firmware calls view_dispatcher_set_current_view(vd, NULL),
        // which calls view_dispatcher_stop() and sets FuriEventLoopFlagStop.
        instance->stopped = true;
    }
    instance->views[id] = NULL;
}
void view_dispatcher_switch_to_view(ViewDispatcher* instance, uint32_t id) {
    furi_check(id < 8 && instance->views[id]);
    instance->current = instance->views[id];
}
void view_dispatcher_send_custom_event(ViewDispatcher* instance, uint32_t event) {
    furi_check(instance && instance == dispatcher);
    if(in_cli && event == DfcCustomEventLoopback) {
        instance->custom(instance->context, event);
        return;
    }
    furi_check(instance->queued < COUNT_OF(instance->queue));
    instance->queue[instance->queued++] = event;
}
void view_dispatcher_stop(ViewDispatcher* instance) {
    instance->stopped = true;
}

// --------------------------------------------------------------------- radio ---

struct Nfc {
    int unused;
};
Nfc* nfc_alloc(void) {
    if(radios_held++) problem("the radio is taken twice");
    if(!cards_loaded) problem("the radio is taken before its plugin is loaded");
    return NEW(Nfc, "nfc");
}
void nfc_free(Nfc* nfc) {
    furi_check(!radio.callback);
    radios_held--;
    if(!cards_loaded) problem("the radio is given up after its plugin was unloaded");
    END(nfc);
}
void nfc_config(Nfc* nfc, NfcMode mode, NfcTech tech) {
    UNUSED(nfc);
    UNUSED(mode);
    UNUSED(tech);
}
void nfc_set_fdt_listen_fc(Nfc* nfc, uint32_t fdt) {
    UNUSED(nfc);
    UNUSED(fdt);
}
void nfc_start(Nfc* nfc, NfcEventCallback callback, void* context) {
    UNUSED(nfc);
    furi_check(!radio.callback);
    radio.callback = callback;
    radio.context = context;
}
void nfc_stop(Nfc* nfc) {
    UNUSED(nfc);
    furi_check(radio.callback);
    radio.callback = NULL;
}
NfcError nfc_listener_tx(Nfc* nfc, const BitBuffer* buffer) {
    UNUSED(nfc);
    UNUSED(buffer);
    return NfcErrorNone;
}
NfcError nfc_iso14443a_listener_set_col_res_data(
    Nfc* nfc,
    uint8_t* uid,
    uint8_t uid_length,
    uint8_t* atqa,
    uint8_t sak) {
    UNUSED(nfc);
    UNUSED(uid);
    UNUSED(uid_length);
    UNUSED(atqa);
    UNUSED(sak);
    return NfcErrorNone;
}
// The reader of a real card. The script's `present` holds a card to it that answers
// nothing the reader can use, which is the failed read. reader_host.c reads a card.
struct NfcPoller {
    NfcGenericCallback callback;
    void* context;
};

NfcPoller* nfc_poller_alloc(Nfc* nfc, NfcProtocol protocol) {
    UNUSED(protocol);
    furi_check(nfc);
    return NEW(NfcPoller, "nfc_poller");
}
void nfc_poller_free(NfcPoller* poller) {
    furi_check(polling != poller);
    END(poller);
}
void nfc_poller_start(NfcPoller* poller, NfcGenericCallback callback, void* context) {
    furi_check(!polling);
    poller->callback = callback;
    poller->context = context;
    polling = poller;
}
void nfc_poller_stop(NfcPoller* poller) {
    furi_check(polling == poller);
    polling = NULL;
}
const void* nfc_poller_get_data(const NfcPoller* poller) {
    UNUSED(poller);
    return NULL;
}
Iso14443_4aError
    iso14443_4a_poller_send_block(Iso14443_4aPoller* poller, const BitBuffer* tx, BitBuffer* rx) {
    UNUSED(poller);
    UNUSED(tx);
    UNUSED(rx);
    return Iso14443_4aErrorProtocol;
}
const uint8_t* iso14443_4a_get_uid(const Iso14443_4aData* data, size_t* length) {
    UNUSED(data);
    *length = 0;
    return NULL;
}

struct BitBuffer {
    uint8_t data[512];
    size_t bits;
    size_t capacity;
};
BitBuffer* bit_buffer_alloc(size_t capacity) {
    sim_note("bit_buffer", "dfc_card_radio.c", 0);
    BitBuffer* buffer = NEW(BitBuffer, "bit_buffer");
    furi_check(capacity <= sizeof(buffer->data));
    buffer->capacity = capacity;
    return buffer;
}
void bit_buffer_free(BitBuffer* buffer) {
    END(buffer);
}
void bit_buffer_copy_bits(BitBuffer* buffer, const uint8_t* data, size_t bits) {
    furi_check((bits + 7) / 8 <= buffer->capacity);
    memcpy(buffer->data, data, (bits + 7) / 8);
    buffer->bits = bits;
}
void bit_buffer_copy_bytes(BitBuffer* buffer, const uint8_t* data, size_t length) {
    bit_buffer_copy_bits(buffer, data, length * 8);
}
void bit_buffer_reset(BitBuffer* buffer) {
    buffer->bits = 0;
}
void bit_buffer_set_size(BitBuffer* buffer, size_t bits) {
    furi_check((bits + 7) / 8 <= buffer->capacity);
    buffer->bits = bits;
}
size_t bit_buffer_get_size(const BitBuffer* buffer) {
    return buffer->bits;
}
size_t bit_buffer_get_size_bytes(const BitBuffer* buffer) {
    return (buffer->bits + 7) / 8;
}
const uint8_t* bit_buffer_get_data(const BitBuffer* buffer) {
    return buffer->data;
}

// ----------------------------------------------------- the rest of the system ---

HostCycleCounter host_cycle_counter;
static bool raised_priority, blinking;

uint32_t furi_hal_cortex_instructions_per_microsecond(void) {
    return 64;
}
void furi_hal_random_fill_buf(uint8_t* data, size_t length) {
    static uint8_t next = 1;
    for(size_t i = 0; i < length; i++)
        data[i] = next++;
}
uint32_t furi_get_tick(void) {
    return 0;
}
uint32_t furi_kernel_get_tick_frequency(void) {
    return 1000u;
}
FuriThreadId furi_thread_get_current_id(void) {
    return NULL;
}
uint32_t furi_thread_get_stack_space(FuriThreadId thread_id) {
    UNUSED(thread_id);
    return 2048u;
}
void furi_delay_ms(uint32_t milliseconds) {
    UNUSED(milliseconds);
}
void furi_timer_set_thread_priority(FuriTimerThreadPriority priority) {
    raised_priority = priority == FuriTimerThreadPriorityElevated;
}
void dolphin_deed(DolphinDeed deed) {
    UNUSED(deed);
}
const NotificationMessage message_blink_start_10 = {1}, message_blink_set_color_blue = {2},
                          message_do_not_reset = {3}, message_blink_stop = {4};
const NotificationSequence sequence_blink_start_blue = {&message_blink_start_10, NULL};
const NotificationSequence sequence_blink_stop = {&message_blink_stop, NULL};
const NotificationSequence sequence_success = {NULL};
const NotificationSequence sequence_error = {NULL};
void notification_message(NotificationApp* app, const NotificationSequence* sequence) {
    UNUSED(app);
    const NotificationMessage* first = (*sequence)[0];
    if(first) blinking = first == &message_blink_start_10;
}
void dialog_message_show_storage_error(DialogsApp* dialogs, const char* text) {
    UNUSED(dialogs);
    printf("DIALOG %.*s\n", (int)strcspn(text, "\n"), text);
    reported = true;
}

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    UNUSED(type);
    sim_note("furi_mutex", "dfc_loopback.c", 0);
    return hold(1, "mutex", 0, true);
}
void furi_mutex_free(FuriMutex* mutex) {
    drop(mutex, "mutex", 0);
}
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout) {
    UNUSED(mutex);
    UNUSED(timeout);
    return FuriStatusOk;
}
FuriStatus furi_mutex_release(FuriMutex* mutex) {
    UNUSED(mutex);
    return FuriStatusOk;
}
static unsigned given;
FuriSemaphore* furi_semaphore_alloc(uint32_t max_count, uint32_t initial_count) {
    UNUSED(max_count);
    UNUSED(initial_count);
    return hold(1, "semaphore", 0, true);
}
void furi_semaphore_free(FuriSemaphore* semaphore) {
    drop(semaphore, "semaphore", 0);
}
FuriStatus furi_semaphore_acquire(FuriSemaphore* semaphore, uint32_t timeout) {
    UNUSED(semaphore);
    UNUSED(timeout);
    if(!given) return FuriStatusError;
    given--;
    return FuriStatusOk;
}
FuriStatus furi_semaphore_release(FuriSemaphore* semaphore) {
    UNUSED(semaphore);
    given++;
    return FuriStatusOk;
}
static struct {
    char data[1u << 16];
    size_t length, taken;
} stream;
FuriStreamBuffer* furi_stream_buffer_alloc(size_t size, size_t trigger) {
    UNUSED(trigger);
    return hold(size, "stream", 0, false);
}
void furi_stream_buffer_free(FuriStreamBuffer* buffer) {
    drop(buffer, "stream", 0);
}
size_t furi_stream_buffer_send(
    FuriStreamBuffer* buffer,
    const void* data,
    size_t length,
    uint32_t timeout) {
    UNUSED(buffer);
    UNUSED(timeout);
    furi_check(stream.length + length <= sizeof(stream.data));
    memcpy(stream.data + stream.length, data, length);
    stream.length += length;
    return length;
}
size_t furi_stream_buffer_receive(
    FuriStreamBuffer* buffer,
    void* data,
    size_t length,
    uint32_t timeout) {
    UNUSED(buffer);
    UNUSED(timeout);
    const size_t got = MIN(length, stream.length - stream.taken);
    memcpy(data, stream.data + stream.taken, got);
    stream.taken += got;
    return got;
}
void furi_stream_buffer_reset(FuriStreamBuffer* buffer) {
    UNUSED(buffer);
    stream.length = stream.taken = 0;
}
PipeState pipe_state(PipeSide* pipe) {
    UNUSED(pipe);
    return PipeStateOpen;
}
size_t pipe_spaces_available(PipeSide* pipe) {
    UNUSED(pipe);
    return 4096;
}
size_t pipe_send(PipeSide* pipe, const void* data, size_t length) {
    UNUSED(pipe);
    if(length >= 3 && memmem(data, length, "ERR", 3)) reported = true;
    fputs("CLI ", stdout);
    fwrite(data, 1, length, stdout);
    putchar('\n');
    return length;
}
static struct {
    CliCommandExecuteCallback run;
    void* context;
} command;
void cli_registry_add_command(
    CliRegistry* registry,
    const char* name,
    CliCommandFlag flags,
    CliCommandExecuteCallback callback,
    void* context) {
    UNUSED(registry);
    UNUSED(name);
    UNUSED(flags);
    command.run = callback;
    command.context = context;
    link_registered = true;
}
void cli_registry_delete_command(CliRegistry* registry, const char* name) {
    UNUSED(registry);
    UNUSED(name);
    command.run = NULL;
    link_registered = false;
}

// -------------------------------------------------------- the user and reader ---

static FILE* script;
static long steps, skipped;

static size_t unhex(const char* text, uint8_t* out, size_t capacity) {
    size_t length = 0;
    unsigned value;
    int used;
    while(length < capacity && sscanf(text, " %2x%n", &value, &used) == 1) {
        out[length++] = (uint8_t)value;
        text += used;
    }
    return length;
}

static void reader_frame(const char* hex, bool is_short) {
    static struct BitBuffer frame = {.capacity = 512};
    size_t length = unhex(hex, frame.data, 256);
    frame.bits = length * 8;
    if(is_short) {
        frame.bits = 7;
    } else {
        uint16_t crc = 0x6363;
        for(size_t i = 0; i < length; i++) {
            uint8_t byte = frame.data[i] ^ (uint8_t)crc;
            byte ^= byte << 4;
            crc = (crc >> 8) ^ ((uint16_t)byte << 8) ^ ((uint16_t)byte << 3) ^ (byte >> 4);
        }
        frame.data[length] = (uint8_t)crc;
        frame.data[length + 1] = (uint8_t)(crc >> 8);
        frame.bits += 16;
    }
    radio.callback((NfcEvent){NfcEventTypeRxEnd, {&frame}}, radio.context);
}

static void draw_icon(const Icon* icon) {
    if(!icon) return;
    furi_check(icon->width > 0 && icon->height > 0 && icon->frame_count > 0 && icon->frames);
    drawn += icon->width + icon->height + icon->frames[0][0];
}

// What the current view would draw, as the GUI thread does at any time.
static void redraw(void) {
    if(!dispatcher || !dispatcher->current) return;
    if(dispatcher->current->kind == KindPopup) {
        const Popup* popup = (const Popup*)dispatcher->current;
        draw(popup->header);
        draw(popup->text);
        draw_icon(popup->icon);
    } else if(dispatcher->current->kind == KindWidget) {
        const Widget* widget = (const Widget*)dispatcher->current;
        draw_icon(widget->icon);
    } else if(dispatcher->current->kind == KindTextInput) {
        draw(((const TextInput*)dispatcher->current)->header);
    }
}

static void settle(void) {
    size_t at = 0;
    while(!dispatcher->stopped && at < dispatcher->queued)
        dispatcher->custom(dispatcher->context, dispatcher->queue[at++]);
    dispatcher->queued = 0;
    if(!dispatcher->stopped && dispatcher->tick) dispatcher->tick(dispatcher->context);
    redraw();
}

static void back(void) {
    if(!dispatcher->navigation || !dispatcher->navigation(dispatcher->context))
        view_dispatcher_stop(dispatcher);
}

// Does one step of the script. False when the screen does not offer it, which only
// happens after something failed.
static bool act(const char* verb, const char* rest) {
    View* view = dispatcher->current;
    const int kind = view ? view->kind : 0;
    if(strcmp(verb, "menu") == 0) {
        if(kind != KindSubmenu) return false;
        Submenu* menu = (Submenu*)view;
        for(size_t i = 0; i < menu->count; i++) {
            if(strcmp(menu->items[i].label, rest) != 0) continue;
            menu->items[i].callback(menu->items[i].context, menu->items[i].index);
            return true;
        }
        return false;
    }
    if(strcmp(verb, "back") == 0) {
        back();
    } else if(strcmp(verb, "button") == 0) {
        if(kind != KindWidget) return false;
        Widget* widget = (Widget*)view;
        const GuiButtonType which = strcmp(rest, "left") == 0 ? GuiButtonTypeLeft :
                                                                GuiButtonTypeRight;
        if(!widget->buttons[which].callback) return false;
        widget->buttons[which].callback(which, InputTypeShort, widget->buttons[which].context);
    } else if(strcmp(verb, "text") == 0) {
        if(kind != KindTextInput) return false;
        TextInput* input = (TextInput*)view;
        snprintf(input->buffer, input->size, "%s", rest);
        FuriString* error = furi_string_alloc();
        if(input->validator) input->validator(input->buffer, error, input->validator_context);
        furi_string_free(error);
        input->callback(input->context);
    } else if(strcmp(verb, "timeout") == 0) {
        if(kind != KindPopup || !((Popup*)view)->callback) return false;
        ((Popup*)view)->callback(((Popup*)view)->context);
    } else if(strcmp(verb, "select") == 0) {
        if(kind != KindBrowser) return false;
        FileBrowser* browser = (FileBrowser*)view;
        furi_check(browser->running);
        furi_string_set_str(browser->result, rest);
        uint8_t pixels[32];
        uint8_t* icon = pixels;
        if(browser->item) browser->item(browser->result, browser->item_context, &icon, NULL);
        browser->callback(browser->context);
    } else if(strcmp(verb, "rf") == 0 || strcmp(verb, "wake") == 0) {
        if(!radio.callback) return false;
        reader_frame(rest, verb[0] == 'w');
    } else if(strcmp(verb, "present") == 0) {
        if(!polling) return false;
        Iso14443_4aPollerEvent ready = {.type = Iso14443_4aPollerEventTypeReady};
        const NfcGenericEvent event = {NfcProtocolIso14443_4a, polling, &ready};
        polling->callback(event, polling->context);
    } else if(strcmp(verb, "fieldoff") == 0) {
        if(!radio.callback) return false;
        radio.callback((NfcEvent){.type = NfcEventTypeFieldOff}, radio.context);
    } else if(strcmp(verb, "cli") == 0) {
        if(!command.run) return false;
        FuriString* arguments = furi_string_alloc_set_str(rest);
        in_cli = true;
        command.run(NULL, arguments, command.context);
        in_cli = false;
        furi_string_free(arguments);
    } else {
        fprintf(stderr, "no such step: %s\n", verb);
        abort();
    }
    return true;
}

// One step of whatever the screen offers, from the files of the script: each line is
// a step, and those that fit the screen are drawn from.
static void roam(void) {
    static char lines[64][256];
    static size_t count;
    if(!count)
        while(count < 64 && fgets(lines[count], sizeof(lines[0]), script)) {
            lines[count][strcspn(lines[count], "\n")] = '\0';
            count++;
        }
    View* view = dispatcher->current;
    Submenu* menu = view && view->kind == KindSubmenu ? (Submenu*)view : NULL;
    for(int attempt = 0; attempt < 32; attempt++) {
        char verb[16] = "back";
        char rest[256] = "";
        const unsigned pick = chance_below(10);
        if(menu && pick > 1 && menu->count) {
            strcpy(verb, "menu");
            strcpy(rest, menu->items[chance_below((unsigned)menu->count)].label);
        } else if(pick > 1) {
            const char* line = lines[chance_below((unsigned)count)];
            const size_t length = strcspn(line, " ");
            snprintf(verb, sizeof(verb), "%.*s", (int)length, line);
            snprintf(rest, sizeof(rest), "%s", line[length] ? line + length + 1 : "");
        }
        printf("STEP %s %s\n", verb, rest);
        if(act(verb, rest)) return;
    }
}

void view_dispatcher_run(ViewDispatcher* instance) {
    static char line[8192];
    settle();
    if(chance) {
        while(!instance->stopped && steps < exit_after) {
            steps++;
            roam();
            settle();
        }
        view_dispatcher_stop(instance);
        return;
    }
    while(!instance->stopped && steps != exit_after && fgets(line, sizeof(line), script)) {
        line[strcspn(line, "\n")] = '\0';
        char* rest = strchr(line, ' ');
        if(rest) *rest++ = '\0';
        steps++;
        if(!act(line, rest ? rest : "")) {
            skipped++;
            printf("SKIP %s %s\n", line, rest ? rest : "");
        }
        settle();
    }
    // Whatever a failure left on the screen, the user can get out of it.
    if(exit_after < 0)
        for(int i = 0; i < 16 && !instance->stopped; i++) {
            back();
            settle();
        }
    view_dispatcher_stop(instance);
}

// ---------------------------------------------------------------------- main ---

// Calls into a plugin after it was unloaded, which has to fault.
static int stale(const char* path) {
    void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if(!library) return 2;
    const FlipperAppPluginDescriptor* (*get)(void) =
        (const FlipperAppPluginDescriptor* (*)(void))dlsym(library, "dfc_card_plugin_ep");
    const volatile uint8_t* constant = (const volatile uint8_t*)get()->appid;
    dlclose(library);
    return constant[0] ? 0 : 3;
}

int main(int argc, char** argv) {
    const char* self_test = getenv("SIM_SELF_TEST");
    if(self_test) return stale(self_test);
    if(argc < 4) return 2;
    plugin_directory = argv[1];
    sandbox = argv[2];
    script = fopen(argv[3], "r");
    furi_check(script);
    const char* fail = getenv("SIM_FAIL_AT");
    const char* after = getenv("SIM_EXIT_AFTER");
    fail_at = fail ? atol(fail) : 0;
    persist = getenv("SIM_FAIL_ON") != NULL;
    const char* roaming = getenv("SIM_SEED");
    seed = roaming ? (unsigned)atol(roaming) : 0;
    chance = seed;
    const char* rate = getenv("SIM_FAIL_RATE");
    fail_rate = rate ? (unsigned)atol(rate) : 0;
    exit_after = after ? atol(after) : -1;
    setvbuf(stdout, NULL, _IOLBF, 0);

    const int32_t result = dfc_app(argc > 4 ? argv[4] : NULL);

    fclose(script);
    for(const Block* block = blocks; block; block = block->next)
        problem("leaked: %s:%d", block->what, block->line);
    for(size_t i = 0; i < COUNT_OF(records); i++)
        if(records[i].name && records[i].open)
            problem("record %s left open %d time(s)", records[i].name, records[i].open);
    if(files_held) problem("%d file(s) not freed", files_held);
    if(radio.callback) problem("the radio still runs");
    if(polling) problem("the reader still runs");
    if(command.run) problem("the CLI command is still registered");
    if(raised_priority) problem("the timer thread keeps its raised priority");
    if(blinking) problem("the LED keeps blinking");
    printf(
        "DONE calls=%ld steps=%ld skipped=%ld reported=%d\n",
        calls,
        steps,
        skipped,
        reported || result != 0);
    return problems ? 3 : 0;
}

#ifndef __APPLE__
__attribute__((weak)) size_t strlcpy(char* to, const char* from, size_t size) {
    snprintf(to, size, "%s", from);
    return strlen(from);
}
#endif

// The text plugins name these in code that is left out of the device's build.
__attribute__((weak)) void dfc_crypto_aes_cbc(void) {
    abort();
}
__attribute__((weak)) void dfc_crypto_des_cbc(void) {
    abort();
}
