/* The app's credential files over the computer's own. Works in the current folder. */
#include <dialogs/dialogs.h>
#include <furi.h>
#include <furi/core/memmgr.h>
#include <storage/storage.h>
#include <toolbox/path.h>
#include <unistd.h>

#include "../../dfc_credential_storage.h"
#include "../../dfc_plugin_loader.h"
#include "../../dfc_text_codec_plugin.h"

// ---------------------------------------------------------------- firmware ---

void* furi_record_open(const char* name) {
    return (void*)(uintptr_t)name;
}
void furi_record_close(const char* name) {
    UNUSED(name);
}
void path_extract_dirname(const char* path, FuriString* directory) {
    furi_string_set_str(directory, path);
    const char* slash = strrchr(path, '/');
    if(slash) furi_string_left(directory, (size_t)(slash - path));
}

static unsigned errors_shown;
void dialog_message_show_storage_error(DialogsApp* dialogs, const char* text) {
    UNUSED(dialogs);
    UNUSED(text);
    errors_shown++;
}

struct File {
    FILE* handle;
};
static size_t disk_space = SIZE_MAX;

File* storage_file_alloc(Storage* storage) {
    UNUSED(storage);
    return calloc(1, sizeof(File));
}
void storage_file_free(File* file) {
    assert(!file->handle);
    free(file);
}
bool storage_file_open(File* file, const char* path, FS_AccessMode access, FS_OpenMode mode) {
    UNUSED(mode);
    file->handle = fopen(path, access == FSAM_READ ? "rb" : "wb");
    return file->handle != NULL;
}
bool storage_file_close(File* file) {
    const bool ok = file->handle && fclose(file->handle) == 0;
    file->handle = NULL;
    return ok;
}
size_t storage_file_read(File* file, void* data, size_t length) {
    return fread(data, 1, length, file->handle);
}
size_t storage_file_write(File* file, const void* data, size_t length) {
    if(length > disk_space) length = disk_space;
    disk_space -= length;
    return fwrite(data, 1, length, file->handle);
}
bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    return fseek(file->handle, (long)offset, from_start ? SEEK_SET : SEEK_CUR) == 0;
}
bool storage_file_truncate(File* file) {
    const long at = ftell(file->handle);
    return at >= 0 && fflush(file->handle) == 0 && ftruncate(fileno(file->handle), at) == 0;
}
bool storage_file_sync(File* file) {
    return fflush(file->handle) == 0;
}
uint64_t storage_file_size(File* file) {
    const long at = ftell(file->handle);
    fseek(file->handle, 0, SEEK_END);
    const long size = ftell(file->handle);
    fseek(file->handle, at, SEEK_SET);
    return (uint64_t)size;
}
FS_Error storage_file_get_error(File* file) {
    return ferror(file->handle) ? FSE_INTERNAL : FSE_OK;
}
bool storage_file_exists(Storage* storage, const char* path) {
    UNUSED(storage);
    return access(path, F_OK) == 0;
}
bool storage_simply_remove(Storage* storage, const char* path) {
    UNUSED(storage);
    return access(path, F_OK) != 0 || remove(path) == 0;
}
FS_Error storage_common_rename(Storage* storage, const char* from, const char* to) {
    UNUSED(storage);
    return rename(from, to) == 0 ? FSE_OK : FSE_INTERNAL;
}

// ------------------------------------------------- a text plugin of a kind ---

static DfcLoadStatus plugin_status;
static DfcCardStatus codec_status;
static unsigned plugins_open;

// The "binary" of a text is the text with an X in front of it.
static DfcCardStatus parse(
    DfcTextRead read,
    void* context,
    size_t size,
    uint8_t** data,
    size_t* length,
    DfcTextProblem* problem) {
    UNUSED(problem);
    if(codec_status != DfcCardOk) return codec_status;
    *data = malloc(size + 1);
    (*data)[0] = 'X';
    *length = 1;
    for(size_t piece; read(context, (char*)*data + *length, 7, &piece) && piece;)
        *length += piece;
    assert(*length == size + 1);
    return DfcCardOk;
}
static DfcCardStatus write_text(uint8_t* data, size_t length, DfcTextPut put, void* context) {
    if(!put(context, "T", 1) || !put(context, (const char*)data, length)) return DfcCardMalformed;
    return codec_status;
}
static const DfcTextCodecPlugin codec = {.parse = parse, .write = write_text};

DfcLoadStatus
    dfc_plugin_open(DfcPlugin* plugin, const char* name, const char* id, uint32_t version) {
    UNUSED(name);
    UNUSED(id);
    assert(version == DFC_TEXT_CODEC_PLUGIN_API_VERSION);
    *plugin = (DfcPlugin){.api = plugin_status == DfcLoadOk ? &codec : NULL};
    if(plugin->api) plugins_open++;
    return plugin_status;
}
void dfc_plugin_close(DfcPlugin* plugin) {
    if(plugin->api) plugins_open--;
    plugin->api = NULL;
}

// ------------------------------------------------------------------- tests ---

static void put_file(const char* path, const void* data, size_t length) {
    FILE* file = fopen(path, "wb");
    assert(file && fwrite(data, 1, length, file) == length && fclose(file) == 0);
}
static bool file_is(const char* path, const char* text) {
    char content[64] = {0};
    FILE* file = fopen(path, "rb");
    if(!file) return false;
    const size_t length = fread(content, 1, sizeof(content) - 1, file);
    fclose(file);
    return length == strlen(text) && memcmp(content, text, length) == 0;
}
static bool exists(const char* path) {
    return access(path, F_OK) == 0;
}

static const uint8_t desfire[] = {0x60, 0x08, 0x80, 0x01, 0x08, 0xA1, 0x03, 0x80, 0x01, 0x03};

static DfcLoadStatus read_length(const char* path, size_t expected) {
    uint8_t* data;
    size_t length;
    DfcFileInfo info;
    const DfcLoadStatus status = dfc_credential_storage_read(path, &data, &length, &info);
    assert((status == DfcLoadOk) == (data != NULL));
    if(data) assert(length == expected);
    free(data);
    assert(plugins_open == 0);
    return status;
}

static void test_read(void) {
    put_file("data/a.dfcb", desfire, sizeof(desfire));
    assert(read_length("data/a.dfcb", sizeof(desfire)) == DfcLoadOk);
    put_file("data/cut.dfcb", desfire, 7);
    assert(read_length("data/cut.dfcb", 0) == DfcLoadMalformed);
    put_file("data/empty.dfc", "", 0);
    assert(read_length("data/empty.dfc", 0) == DfcLoadMalformed);
    assert(read_length("data/none.dfc", 0) == DfcLoadOpenFailed);
    uint8_t newer[sizeof(desfire)];
    memcpy(newer, desfire, sizeof(newer));
    newer[4] = 9;
    put_file("data/newer.dfcb", newer, sizeof(newer));
    assert(read_length("data/newer.dfcb", 0) == DfcLoadNewerVersion);

    // A file for another MIFARE card is sound, but not for this app.
    uint8_t classic[sizeof(desfire)];
    memcpy(classic, desfire, sizeof(classic));
    classic[9] = DfcCardClassic1K;
    put_file("data/classic.dfcb", classic, sizeof(classic));
    assert(read_length("data/classic.dfcb", 0) == DfcLoadNotDesfire);

    // Comments may push the first lines past the first read.
    char text[3000];
    memset(text, '#', 2000);
    text[1999] = '\n';
    strcpy(text + 2000, "Filetype: DFC Credential\nVersion: 8\nCard Generation: EV3\n");
    put_file("data/a.dfc", text, strlen(text));
    assert(read_length("data/a.dfc", strlen(text) + 1) == DfcLoadOk);

    plugin_status = DfcLoadPluginMissing;
    assert(read_length("data/a.dfc", 0) == DfcLoadPluginMissing);
    plugin_status = DfcLoadOk;
    codec_status = DfcCardUnsupported;
    assert(read_length("data/a.dfc", 0) == DfcLoadUnsupportedFeature);
    codec_status = DfcCardOk;
    host_free_block = 600;
    static uint8_t large[1000];
    memcpy(large, desfire, sizeof(desfire));
    put_file("data/large.dfcb", large, sizeof(large));
    assert(read_length("data/large.dfcb", 0) != DfcLoadOk);
    host_free_block = 1u << 20;
    assert(errors_shown == 0);
}

static void test_save(void) {
    uint8_t card[] = {'c', 'a', 'r', 'd'};
    FuriString* path = dfc_credential_storage_load_path();
    // Without a loaded file a card goes to the app's own folder.
    assert(dfc_credential_storage_save_as("new", card, 4));
    assert(file_is("data/new.dfc", "Tcard") && !dfc_credential_storage_last_save_was_binary());
    assert(strcmp(furi_string_get_cstr(path), "data/new.dfc") == 0);

    // A failed text leaves the old file alone and is saved as octets beside it.
    codec_status = DfcCardUnsupported;
    card[0] = 'C';
    assert(dfc_credential_storage_save_loaded(card, 4));
    assert(file_is("data/new.dfc", "Tcard") && file_is("data/new.dfcb", "Card"));
    assert(dfc_credential_storage_last_save_was_binary());
    assert(strcmp(furi_string_get_cstr(path), "data/new.dfcb") == 0);
    codec_status = DfcCardOk;

    // The .dfcb is the loaded card now. The text beside it may be another one.
    assert(dfc_credential_storage_save_loaded(card, 4));
    assert(file_is("data/new.dfc", "Tcard") && file_is("data/new.dfcb", "Card"));
    // Without that text the card goes back to text.
    assert(remove("data/new.dfc") == 0);
    assert(dfc_credential_storage_save_loaded(card, 4));
    assert(file_is("data/new.dfc", "TCard"));

    // Nor may a failed text replace a .dfcb of the same name.
    codec_status = DfcCardUnsupported;
    card[0] = 'x';
    assert(!dfc_credential_storage_save_loaded(card, 4));
    assert(file_is("data/new.dfc", "TCard") && file_is("data/new.dfcb", "Card"));
    assert(errors_shown == 1);
    errors_shown = 0;
    codec_status = DfcCardOk;

    // A full card loses neither the file nor the name of what was loaded.
    disk_space = 2;
    card[0] = 'b';
    assert(errors_shown == 0);
    assert(!dfc_credential_storage_save_loaded(card, 4));
    assert(errors_shown == 1);
    assert(file_is("data/new.dfc", "TCard") && file_is("data/new.dfcb", "Card"));
    assert(strcmp(furi_string_get_cstr(path), "data/new.dfc") == 0);
    disk_space = SIZE_MAX;

    // A copy goes beside the loaded file.
    furi_string_set_str(path, "data/folder/old.dfc");
    assert(dfc_credential_storage_save_as("copy", card, 4));
    assert(file_is("data/folder/copy.dfc", "Tbard"));
    assert(!exists("data/new.dfc.tmp") && !exists("data/new.dfcb.tmp"));

    assert(dfc_credential_delete("copy", true) && !exists("data/folder/copy.dfc"));
}

int main(void) {
    dfc_credential_storage_init(false);
    test_read();
    test_save();
    dfc_credential_storage_deinit();
    return 0;
}
