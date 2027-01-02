/* Credential files: reading, writing, and the dialogs a failure shows. */
#include "dfc_credential_storage.h"

#include <dialogs/dialogs.h>
#include <storage/storage.h>
#include <toolbox/path.h>

#include "dfc_memory.h"
#include "dfc_plugin_loader.h"
#include "dfc_text_codec_plugin.h"

#define TAG "DfcCredentialStorage"

#define DFC_TEMPORARY_EXTENSION ".tmp"

// A binary file is held in memory as a whole; text is streamed line-by-line.
#define DFC_CREDENTIAL_MAX_SIZE      (16u * 1024u)
#define DFC_TEXT_CREDENTIAL_MAX_SIZE (64u * 1024u)
#define DFC_ASSET_MAX_SIZE           1024u
// First probe uses a small stack buffer (covers .dfcb and normal .dfc files);
// files with long leading comments escalate to heap buffers.
#define DFC_PROBE_STACK_SIZE         128u
#define DFC_PROBE_SIZE               512u
#define DFC_PROBE_MAX_SIZE           (8u * 1024u)

// One application, one filesystem.
static struct {
    FuriString* load_path;
    Storage* storage;
    DialogsApp* dialogs;
    bool last_save_binary;
} store;

void dfc_credential_storage_show_error(const char* message) {
    dialog_message_show_storage_error(store.dialogs, message);
}

FuriString* dfc_credential_storage_load_path(void) {
    return store.load_path;
}

Storage* dfc_credential_storage_handle(void) {
    return store.storage;
}

uint8_t* dfc_asset_read(const char* rel_path, size_t head_pad, size_t tail_pad, size_t* out_size) {
    char path[64];
    const int written =
        snprintf(path, sizeof(path), "%s/%s", STORAGE_APP_ASSETS_PATH_PREFIX, rel_path);
    if(written <= 0 || (size_t)written >= sizeof(path)) return NULL;
    File* file = storage_file_alloc(store.storage);
    uint8_t* data = NULL;
    if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        const uint64_t file_size = storage_file_size(file);
        if(file_size > 0 && file_size <= DFC_ASSET_MAX_SIZE) {
            const size_t size = (size_t)file_size;
            data = dfc_try_alloc(head_pad + size + tail_pad);
            if(data) {
                if(storage_file_read(file, data + head_pad, size) == size) {
                    if(tail_pad) memset(data + head_pad + size, 0, tail_pad);
                    if(out_size) *out_size = size;
                } else {
                    free(data);
                    data = NULL;
                }
            }
        }
    }
    storage_file_close(file);
    storage_file_free(file);
    return data;
}

bool dfc_credential_storage_last_save_was_binary(void) {
    return store.last_save_binary;
}

void dfc_credential_storage_init(bool loopback) {
    store.load_path = furi_string_alloc();
    if(!loopback) furi_string_reserve(store.load_path, 128);
    store.storage = furi_record_open(RECORD_STORAGE);
    store.dialogs = furi_record_open(RECORD_DIALOGS);
}

void dfc_credential_storage_deinit(void) {
    furi_string_free(store.load_path);
    store.load_path = NULL;
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_DIALOGS);
    store.storage = NULL;
    store.dialogs = NULL;
}

// ------------------------------------------------------------------ reading ---

// Keep probe()'s 128 B stack buffer out of dfc_credential_storage_read()'s
// frame so it is popped before import_text() loads and executes text plugins.
static __attribute__((noinline)) DfcLoadStatus probe(File* file, DfcFileInfo* info) {
    uint8_t initial[DFC_PROBE_STACK_SIZE];
    DfcModelStatus status = DfcModelCapacity;
    for(size_t size = sizeof(initial); status == DfcModelCapacity && size <= DFC_PROBE_MAX_SIZE;
        size = (size == sizeof(initial)) ? DFC_PROBE_SIZE : size * 2) {
        const bool on_stack = (size == sizeof(initial));
        uint8_t* head = on_stack ? initial : dfc_try_alloc(size);
        if(!head) return DfcLoadOutOfMemory;
        size_t length = 0;
        if(storage_file_seek(file, 0, true)) length = storage_file_read(file, head, size);
        status = dfc_file_probe(head, length, info);
        if(on_stack)
            dfc_wipe(head, size);
        else
            dfc_discard(head, size);
        if(length < size) break;
    }
    return dfc_load_status_of_probe(status, info);
}

static DfcLoadStatus read_binary(File* file, uint64_t file_size, uint8_t** data, size_t* length) {
    if(file_size > DFC_CREDENTIAL_MAX_SIZE) return DfcLoadTooLarge;
    const size_t size = (size_t)file_size;
    *data = dfc_try_alloc(size);
    if(!*data) return DfcLoadOutOfMemory;
    *length = size;
    if(storage_file_read(file, *data, size) == size) return DfcLoadOk;
    dfc_discard(*data, size);
    *data = NULL;
    return DfcLoadOpenFailed;
}

static bool read_text(void* context, char* out, size_t capacity, size_t* length) {
    File* file = context;
    *length = storage_file_read(file, out, capacity);
    return storage_file_get_error(file) == FSE_OK;
}

static DfcLoadStatus import_text_with(
    File* file,
    size_t size,
    const char* plugin_name,
    uint8_t** data,
    size_t* length) {
    DfcPlugin plugin;
    DfcLoadStatus status = dfc_plugin_open(
        &plugin, plugin_name, DFC_TEXT_IMPORT_PLUGIN_ID, DFC_TEXT_CODEC_PLUGIN_API_VERSION);
    if(status != DfcLoadOk) return status;
    const DfcTextCodecPlugin* codec = plugin.api;
    DfcTextProblem problem = {0};
    status = dfc_load_status_of_card(codec->parse(read_text, file, size, data, length, &problem));
    if(status != DfcLoadOk) FURI_LOG_E(TAG, "line %u: %s", problem.line, problem.message);
    dfc_plugin_close(&plugin);
    // Settled after the import plugin is gone so it does not strand behind it
    // and split the heap before the card codec loads.
    if(status == DfcLoadOk) *data = dfc_settle(*data, *length);
    return status;
}

static DfcLoadStatus import_text(File* file, uint64_t file_size, uint8_t** data, size_t* length) {
    if(file_size > DFC_TEXT_CREDENTIAL_MAX_SIZE) return DfcLoadTooLarge;
    const size_t size = (size_t)file_size;
    DfcLoadStatus status = import_text_with(file, size, DFC_TEXT_IMPORT_PLUGIN_ID, data, length);
    if(status == DfcLoadUnsupportedFeature) {
        if(!storage_file_seek(file, 0, true)) return DfcLoadOpenFailed;
        const DfcLoadStatus full_status =
            import_text_with(file, size, DFC_TEXT_IMPORT_FULL_PLUGIN_NAME, data, length);
        if(full_status != DfcLoadPluginMissing) status = full_status;
    }
    return status;
}

DfcLoadStatus dfc_credential_storage_read(
    const char* path,
    uint8_t** data,
    size_t* length,
    DfcFileInfo* info) {
    *data = NULL;
    *length = 0;
    *info = (DfcFileInfo){0};
    DfcLoadStatus status = DfcLoadOpenFailed;
    File* file = storage_file_alloc(store.storage);
    if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        const uint64_t file_size = storage_file_size(file);
        status = probe(file, info);
        if(status == DfcLoadOk && !storage_file_seek(file, 0, true)) status = DfcLoadOpenFailed;
        if(status == DfcLoadOk)
            status = info->text ? import_text(file, file_size, data, length) :
                                  read_binary(file, file_size, data, length);
    }
    storage_file_close(file);
    storage_file_free(file);
    return status;
}

// ------------------------------------------------------------------ writing ---

typedef bool (*WriteCard)(File* file, uint8_t* data, size_t length);

static bool put_text(void* context, const char* data, size_t length) {
    return storage_file_write(context, data, length) == length;
}

static DfcLoadStatus
    write_text_with(File* file, uint8_t* data, size_t length, const char* plugin_name) {
    DfcPlugin plugin;
    DfcLoadStatus loaded = dfc_plugin_open(
        &plugin, plugin_name, DFC_TEXT_EXPORT_PLUGIN_ID, DFC_TEXT_CODEC_PLUGIN_API_VERSION);
    if(loaded != DfcLoadOk) return loaded;
    const DfcTextCodecPlugin* codec = plugin.api;
    const DfcCardStatus status = codec->write(data, length, put_text, file);
    if(status != DfcCardOk) FURI_LOG_E(TAG, "can not write text: %u", (unsigned)status);
    dfc_plugin_close(&plugin);
    return dfc_load_status_of_card(status);
}

static bool write_text(File* file, uint8_t* data, size_t length) {
    DfcLoadStatus status = write_text_with(file, data, length, DFC_TEXT_EXPORT_PLUGIN_ID);
    if(status == DfcLoadUnsupportedFeature) {
        if(!storage_file_seek(file, 0, true) || !storage_file_truncate(file)) return false;
        const DfcLoadStatus full_status =
            write_text_with(file, data, length, DFC_TEXT_EXPORT_FULL_PLUGIN_NAME);
        if(full_status != DfcLoadPluginMissing) status = full_status;
    }
    return status == DfcLoadOk;
}

static bool write_binary(File* file, uint8_t* data, size_t length) {
    return storage_file_write(file, data, length) == length;
}

// Any other file by that name holds a card the user has not seen replaced.
static bool may_write(const char* path) {
    return strcmp(furi_string_get_cstr(store.load_path), path) == 0 ||
           !storage_file_exists(store.storage, path);
}

// The new file is complete before the old one goes, so an interrupted save leaves
// one of them. Mutates `path` in place while `write` runs so only one FuriString
// sits on the heap while a text export plugin is loaded, then restores `path`.
static bool write_file(FuriString* path, WriteCard write, uint8_t* data, size_t length) {
    const size_t base_len = furi_string_size(path);
    furi_string_cat_str(path, DFC_TEMPORARY_EXTENSION);
    File* file = storage_file_alloc(store.storage);
    bool saved =
        storage_file_open(file, furi_string_get_cstr(path), FSAM_WRITE, FSOM_CREATE_ALWAYS) &&
        write(file, data, length) && storage_file_sync(file);
    saved = storage_file_close(file) && saved;
    storage_file_free(file);
    if(!saved) {
        storage_simply_remove(store.storage, furi_string_get_cstr(path));
        furi_string_left(path, base_len);
    } else {
        // The export plugin is already unloaded here; allocate the rename source
        // only for the atomic swap.
        FuriString* temporary = furi_string_alloc_set(path);
        furi_string_left(path, base_len);
        // Should this fail, the card is still in the temporary file.
        saved = storage_common_rename(
                    store.storage, furi_string_get_cstr(temporary), furi_string_get_cstr(path)) ==
                FSE_OK;
        furi_string_free(temporary);
    }
    return saved;
}

static bool replace_file(FuriString* path, WriteCard write, uint8_t* data, size_t length) {
    return may_write(furi_string_get_cstr(path)) && write_file(path, write, data, length);
}

#if DFC_ENABLE_LOOPBACK
bool dfc_credential_storage_export(const char* path, uint8_t* data, size_t length) {
    const WriteCard write = dfc_path_has_extension(path, DFC_APP_EXTENSION) ? write_text :
                                                                              write_binary;
    FuriString* target = furi_string_alloc_set(path);
    const bool saved = write_file(target, write, data, length);
    furi_string_free(target);
    return saved;
}
#endif

// `path` has no extension and is mutated in place to avoid extra heap strings.
static bool save(FuriString* path, uint8_t* data, size_t length) {
    const size_t stem_len = furi_string_size(path);
    furi_string_cat_str(path, DFC_APP_EXTENSION);
    store.last_save_binary = false;
    bool saved = replace_file(path, write_text, data, length);
    if(!saved) {
        furi_string_left(path, stem_len);
        furi_string_cat_str(path, DFC_BINARY_EXTENSION);
        saved = replace_file(path, write_binary, data, length);
        store.last_save_binary = saved;
    }
    if(saved)
        furi_string_set(store.load_path, path);
    else
        dfc_credential_storage_show_error("Storage error,\ncannot save");
    return saved;
}

bool dfc_credential_storage_save_as(const char* name, uint8_t* data, size_t length) {
    FuriString* path = furi_string_alloc_set(STORAGE_APP_DATA_PATH_PREFIX);
    if(!furi_string_empty(store.load_path))
        path_extract_dirname(furi_string_get_cstr(store.load_path), path);
    furi_string_cat_printf(path, "/%s", name);
    const bool saved = save(path, data, length);
    furi_string_free(path);
    return saved;
}

bool dfc_credential_storage_save_loaded(uint8_t* data, size_t length) {
    if(furi_string_empty(store.load_path)) return false;
    FuriString* path = furi_string_alloc_set(store.load_path);
    const bool binary = dfc_path_has_extension(furi_string_get_cstr(path), DFC_BINARY_EXTENSION);
    const char* const extension = binary ? DFC_BINARY_EXTENSION : DFC_APP_EXTENSION;
    furi_string_left(path, furi_string_size(path) - strlen(extension));
    const bool saved = save(path, data, length);
    furi_string_free(path);
    return saved;
}

bool dfc_credential_delete(const char* name, bool use_load_path) {
    furi_assert(name);
    FuriString* file_path = furi_string_alloc();
    if(use_load_path && !furi_string_empty(store.load_path)) {
        furi_string_set(file_path, store.load_path);
    } else {
        furi_string_printf(file_path, APP_DATA_PATH("%s%s"), name, DFC_APP_EXTENSION);
    }
    const bool deleted = storage_simply_remove(store.storage, furi_string_get_cstr(file_path));
    if(!deleted) dfc_credential_storage_show_error("Can not remove file");
    furi_string_free(file_path);
    return deleted;
}
