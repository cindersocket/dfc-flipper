/* Credential persistence for the Flipper application.
 *
 * The engine holds no filesystem. This file owns the storage handles, the
 * load and save paths, and the dialogs a failure shows.
 */
#include "dfc_credential_storage.h"

#include <furi.h>
#include <furi/core/memmgr.h>
#include <storage/storage.h>
#include <dialogs/dialogs.h>
#include <flipper_application/flipper_application.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <loader/firmware_api/firmware_api.h>
#include <lib/toolbox/path.h>

#include "dfc_credential_i.h"
#include "dfc_der.h"
#include "dfc_text_codec_plugin.h"
#include "dfc_i.h"

#define TAG "DfcCredentialStorage"

// One application, one filesystem. Keeping the handles here means the engine's
// credential carries no platform state and every call site keeps its shape.
static struct {
    FuriString* load_path;
    Storage* storage;
    DialogsApp* dialogs;
} store;

typedef struct {
    PluginManager* manager;
    const DfcTextCodecPlugin* api;
} DfcTextCodec;

static const DfcTextHostApi text_host_api = {
    .dfc_credential_app_auth_commands = dfc_credential_app_auth_commands,
    .dfc_credential_clear = dfc_credential_clear,
    .dfc_credential_key = dfc_credential_key,
    .dfc_credential_key_const = dfc_credential_key_const,
    .dfc_credential_key_in_set = dfc_credential_key_in_set,
    .dfc_credential_key_in_set_const = dfc_credential_key_in_set_const,
    .dfc_credential_key_length = dfc_credential_key_length,
    .dfc_credential_stored_key_length = dfc_credential_stored_key_length,
    .dfc_credential_key_sets_resize = dfc_credential_key_sets_resize,
    .dfc_credential_key_version_in_set = dfc_credential_key_version_in_set,
    .dfc_credential_key_version_in_set_const = dfc_credential_key_version_in_set_const,
    .dfc_credential_key_set_version = dfc_credential_key_set_version,
    .dfc_credential_key_set_version_const = dfc_credential_key_set_version_const,
    .dfc_credential_key_set_type = dfc_credential_key_set_type,
    .dfc_credential_key_set_type_const = dfc_credential_key_set_type_const,
    .dfc_credential_key_set_is_initialized = dfc_credential_key_set_is_initialized,
    .dfc_credential_key_set_set_initialized = dfc_credential_key_set_set_initialized,
    .dfc_credential_keys_resize = dfc_credential_keys_resize,
    .dfc_credential_picc_auth_commands = dfc_credential_picc_auth_commands,
    .dfc_credential_reset_application = dfc_credential_reset_application,
    .dfc_credential_validate_model = dfc_credential_validate_model,
    .dfc_uid_length_is_valid = dfc_uid_length_is_valid,
    .dfc_iso_file_id_is_reserved = dfc_iso_file_id_is_reserved,
    .dfc_key_set_type_length = dfc_key_set_type_length,
    .dfc_der_decode = dfc_der_decode,
    .dfc_der_status_name = dfc_der_status_name,
    .dfc_der_validate_model = dfc_der_validate_model,
    .dfc_file_data = dfc_file_data,
    .dfc_file_data_const = dfc_file_data_const,
    .dfc_file_resize = dfc_file_resize,
};

static bool dfc_text_codec_open(DfcTextCodec* codec, bool for_write) {
    const char* id = for_write ? DFC_TEXT_EXPORT_PLUGIN_ID : DFC_TEXT_IMPORT_PLUGIN_ID;
    const char* path = for_write ? DFC_TEXT_EXPORT_PLUGIN_PATH : DFC_TEXT_IMPORT_PLUGIN_PATH;
    codec->manager =
        plugin_manager_alloc(id, DFC_TEXT_CODEC_PLUGIN_API_VERSION, firmware_api_interface);
    if(!codec->manager) {
        FURI_LOG_E(TAG, "%s manager allocation failed", id);
        return false;
    }
    PluginManagerError plugin_error = plugin_manager_load_single(codec->manager, path);
    if(plugin_error != PluginManagerErrorNone) {
        FURI_LOG_E(
            TAG,
            "%s plugin load failed: %u free=%u largest=%u",
            id,
            (unsigned)plugin_error,
            (unsigned)memmgr_get_free_heap(),
            (unsigned)memmgr_heap_get_max_free_block());
        plugin_manager_free(codec->manager);
        codec->manager = NULL;
        return false;
    }
    if(plugin_manager_get_count(codec->manager) != 1) {
        plugin_manager_free(codec->manager);
        codec->manager = NULL;
        return false;
    }
    codec->api = plugin_manager_get_ep(codec->manager, 0);
    if(!codec->api || !codec->api->bind || !codec->api->status_name ||
       (for_write ? !codec->api->write_stream : !codec->api->parse)) {
        plugin_manager_free(codec->manager);
        codec->manager = NULL;
        codec->api = NULL;
        return false;
    }
    codec->api->bind(&text_host_api);
    return true;
}

static void dfc_text_codec_close(DfcTextCodec* codec) {
    codec->api = NULL;
    if(codec->manager) plugin_manager_free(codec->manager);
    codec->manager = NULL;
}

void dfc_credential_storage_show_error(const char* message) {
    dialog_message_show_storage_error(store.dialogs, message);
}

FuriString* dfc_credential_storage_load_path(void) {
    return store.load_path;
}

void dfc_credential_storage_init(void) {
    store.load_path = furi_string_alloc();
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

// Text is an authoring format only: every load compiles it to the binary
// encoding and reads the model back from those octets, so a credential the text
// grammar accepts but the binary codec would refuse never reaches the emulator.
// A .dfcb file is already those octets and skips the text stage.
#define DFC_BINARY_FIRST_OCTET          0x60u
#define DFC_FLIPPER_CREDENTIAL_MAX_SIZE (16u * 1024u)
#define DFC_BINARY_LOAD_HEAP_RESERVE    0u
#define DFC_TEXT_LOAD_HEAP_RESERVE      (2u * 1024u)

static bool dfc_credential_has_heap_for(size_t allocation, size_t reserve) {
    size_t free_heap = memmgr_get_free_heap();
    return allocation <= memmgr_heap_get_max_free_block() && allocation <= free_heap &&
           reserve <= free_heap - allocation;
}

static bool dfc_credential_ats_is_radio_supported(const DfcCredential* credential) {
    if(credential->picc_ats_len == 0) return true;
    const uint8_t* ats = credential->picc_ats;
    size_t length = credential->picc_ats_len;
    if(length < 2 || ats[0] != length) return false;
    uint8_t t0 = ats[1];
    if((t0 & 0x0F) != 5) return false; // 64-byte frame size used by this listener.
    size_t offset = 2;
    if(t0 & 0x10) {
        // TA(1) advertises the card's bit-rate capabilities. The radio only
        // transmits at 106 kbit/s, but a genuine card advertises more and a
        // DESFire reader stays at 106 (or negotiates down), so the captured TA(1)
        // is kept and sent as stated rather than forced to zero: a reader that
        // checks for a genuine, non-zero TA(1) then sees it. Only its presence
        // (one octet) is required here.
        if(offset >= length) return false;
        offset++;
    }
    if(t0 & 0x20) {
        if(offset >= length || (ats[offset++] >> 4) < 8) return false;
    } else {
        return false; // The default frame wait time is too short for this app.
    }
    if(t0 & 0x40) {
        if(offset >= length || (ats[offset++] & 0x01)) return false; // No NAD handling.
    }
    return true;
}

static DfcCredentialLoadStatus dfc_credential_status_for(DfcTextStatus status) {
    switch(status) {
    case DfcTextOk:
        return DfcCredentialLoadStatusOk;
    case DfcTextUnsupported:
        return DfcCredentialLoadStatusUnsupportedFormat;
    case DfcTextCapacity:
        return DfcCredentialLoadStatusCapacity;
    case DfcTextMalformed:
    default:
        return DfcCredentialLoadStatusMalformedFile;
    }
}

// Write `len` bytes at `path`, creating or truncating it. Shared by the text and
// binary encoders so there is one place that touches storage.
static bool dfc_credential_write_bytes(const char* path, const void* buf, size_t len) {
    File* file = storage_file_alloc(store.storage);
    bool ok = false;
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        ok = storage_file_write(file, buf, len) == len;
    }
    storage_file_close(file);
    storage_file_free(file);
    return ok;
}

// Sink for the streaming text writer: appends each chunk straight to the open file.
typedef struct {
    File* file;
    bool failed;
} DfcTextFileSink;

static bool dfc_text_file_sink(void* context, const char* data, size_t len) {
    DfcTextFileSink* sink = context;
    if(sink->failed) return false;
    if(storage_file_write(sink->file, data, len) != len) {
        sink->failed = true;
        return false;
    }
    return true;
}

// Render the credential as text (.dfc), streaming it straight to the file. This
// still needs the ~14 KB text-codec plugin, but no longer a whole-document buffer,
// so only the plugin (not a second 16 KB allocation) can run the lean heap out; the
// caller falls back to the binary encoding when even the plugin will not load.
static bool dfc_credential_write_text_file(DfcCredential* credential, const char* path) {
    DfcTextCodec codec = {0};
    if(!dfc_text_codec_open(&codec, true)) return false;

    bool saved = false;
    File* file = storage_file_alloc(store.storage);
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        DfcTextFileSink sink = {file, false};
        DfcTextStatus st = codec.api->write_stream(credential, dfc_text_file_sink, &sink);
        if(st != DfcTextOk && !sink.failed) {
            FURI_LOG_E(TAG, "cannot render credential: %s", codec.api->status_name(st));
        }
        saved = st == DfcTextOk && !sink.failed;
    }

    storage_file_close(file);
    storage_file_free(file);
    dfc_text_codec_close(&codec);

    // A streamed write that stopped partway leaves a truncated .dfc; remove it so the
    // binary fallback's file is the only one left and no half file can be loaded.
    if(!saved) storage_simply_remove(store.storage, path);
    return saved;
}

// Render the credential as the compact binary (.dfcb). The DER encoder needs no
// plugin and ~3 KB, so a large multi-application credential that the text path
// cannot render still saves here.
static bool dfc_credential_write_binary_file(DfcCredential* credential, const char* path) {
    size_t needed = 0;
    if(dfc_der_encoded_size(credential, &needed) != DfcDerOk) return false;
    if(needed == 0 || needed > DFC_FLIPPER_CREDENTIAL_MAX_SIZE) return false;
    uint8_t* buf = malloc(needed);
    if(!buf) return false;
    size_t len = 0;
    bool saved = dfc_der_encode(credential, buf, needed, &len) == DfcDerOk &&
                 dfc_credential_write_bytes(path, buf, len);
    free(buf);
    return saved;
}

// Save the credential, preferring the human-readable text (.dfc). When the text
// encoding cannot be produced (a big credential leaves no heap for the codec plugin
// or the whole-file buffer, or it exceeds the 16 KiB limit) fall back to the binary
// (.dfcb), which the loader accepts too, so a save never fails on a valid credential.
// `path` is updated to the file actually written.
// Format the most recent successful save used, so the success screen can tell the
// user a big credential was written as binary (readable on a PC, not on the device).
static bool s_last_save_binary = false;

static bool dfc_credential_write_file(DfcCredential* credential, FuriString* path) {
    if(dfc_credential_write_text_file(credential, furi_string_get_cstr(path))) {
        s_last_save_binary = false;
        return true;
    }

    FuriString* binary_path = furi_string_alloc_set(path);
    if(furi_string_end_with(binary_path, DFC_APP_EXTENSION)) {
        furi_string_left(
            binary_path, furi_string_size(binary_path) - strlen(DFC_APP_EXTENSION));
    }
    furi_string_cat_str(binary_path, DFC_BINARY_EXTENSION);

    bool saved = dfc_credential_write_binary_file(credential, furi_string_get_cstr(binary_path));
    if(saved) {
        furi_string_set(path, binary_path);
        s_last_save_binary = true;
    } else {
        // Binary needs no plugin and ~3 KB, so if it also failed the credential is
        // either too large for this build or the storage write itself failed.
        size_t needed = 0;
        bool too_large = dfc_der_encoded_size(credential, &needed) != DfcDerOk ||
                         needed > DFC_FLIPPER_CREDENTIAL_MAX_SIZE;
        dialog_message_show_storage_error(
            store.dialogs,
            too_large ? "Too large to save\non this device" : "Storage error,\ncannot save");
    }
    furi_string_free(binary_path);
    return saved;
}

bool dfc_credential_storage_last_save_was_binary(void) {
    return s_last_save_binary;
}

bool dfc_credential_save(DfcCredential* credential, const char* dev_name) {
    FuriString* path = furi_string_alloc();
    if(!furi_string_empty(store.load_path)) {
        path_extract_dirname(furi_string_get_cstr(store.load_path), path);
        furi_string_cat_printf(path, "/%s%s", dev_name, DFC_APP_EXTENSION);
    } else {
        furi_string_printf(
            path, "%s/%s%s", STORAGE_APP_DATA_PATH_PREFIX, dev_name, DFC_APP_EXTENSION);
    }

    bool saved = dfc_credential_write_file(credential, path);
    if(saved) {
        furi_string_set(store.load_path, path);
        dfc_credential_clear_dirty(credential);
    }
    furi_string_free(path);
    return saved;
}

bool dfc_credential_save_loaded(DfcCredential* credential) {
    if(furi_string_empty(store.load_path)) return false;

    // Prefer rewriting as text beside a compiled octet file rather than overwriting
    // it; dfc_credential_write_file falls back to binary if the text cannot be built.
    FuriString* path = furi_string_alloc_set(store.load_path);
    if(furi_string_end_with(path, DFC_BINARY_EXTENSION)) {
        furi_string_left(path, furi_string_size(path) - strlen(DFC_BINARY_EXTENSION));
        furi_string_cat_str(path, DFC_APP_EXTENSION);
    }

    bool saved = dfc_credential_write_file(credential, path);
    if(saved) {
        furi_string_set(store.load_path, path);
        dfc_credential_clear_dirty(credential);
    }
    furi_string_free(path);
    return saved;
}

// Read the whole file into a fresh buffer. The caller frees it.
static uint8_t* dfc_credential_read_whole_file(
    const char* path,
    size_t* out_len,
    DfcCredentialLoadStatus* status) {
    uint8_t* buffer = NULL;
    File* file = storage_file_alloc(store.storage);

    do {
        if(!storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
            if(status) *status = DfcCredentialLoadStatusOpenFailed;
            break;
        }
        uint64_t size = storage_file_size(file);
        if(size == 0) {
            if(status) *status = DfcCredentialLoadStatusMalformedFile;
            break;
        }
        if(size > DFC_FLIPPER_CREDENTIAL_MAX_SIZE) {
            if(status) *status = DfcCredentialLoadStatusCapacity;
            break;
        }
        size_t path_len = strlen(path);
        bool is_text = path_len >= strlen(DFC_APP_EXTENSION) &&
                       strcmp(path + path_len - strlen(DFC_APP_EXTENSION), DFC_APP_EXTENSION) == 0;
        if(!dfc_credential_has_heap_for(
               (size_t)size,
               is_text ? DFC_TEXT_LOAD_HEAP_RESERVE : DFC_BINARY_LOAD_HEAP_RESERVE)) {
            if(status) *status = DfcCredentialLoadStatusCapacity;
            break;
        }
        buffer = malloc((size_t)size);
        if(!buffer) {
            if(status) *status = DfcCredentialLoadStatusCapacity;
            break;
        }
        if(storage_file_read(file, buffer, (size_t)size) != size) {
            free(buffer);
            buffer = NULL;
            if(status) *status = DfcCredentialLoadStatusOpenFailed;
            break;
        }
        *out_len = (size_t)size;
    } while(false);

    storage_file_close(file);
    storage_file_free(file);
    return buffer;
}

// Read only the first octet so the file can be classified (binary DER vs text)
// before any heap is committed to a whole-file buffer. For a text credential
// this lets the caller load the ~14 KB import codec plugin while the heap is at
// its freshest (the file is not resident yet), which is what lets the plugin's
// .text section find a large enough contiguous block on the tighter 2.0.0 FAP
// heap. The file is reopened for the full read; the extra open is cheap.
static bool dfc_credential_peek_first_octet(
    const char* path,
    uint8_t* out_first,
    DfcCredentialLoadStatus* status) {
    bool ok = false;
    File* file = storage_file_alloc(store.storage);

    do {
        if(!storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
            if(status) *status = DfcCredentialLoadStatusOpenFailed;
            break;
        }
        if(storage_file_size(file) == 0) {
            if(status) *status = DfcCredentialLoadStatusMalformedFile;
            break;
        }
        if(storage_file_read(file, out_first, 1) != 1) {
            if(status) *status = DfcCredentialLoadStatusOpenFailed;
            break;
        }
        ok = true;
    } while(false);

    storage_file_close(file);
    storage_file_free(file);
    return ok;
}

static bool dfc_credential_file_load(
    DfcCredential* credential,
    FuriString* path,
    DfcCredentialLoadStatus* status) {
    bool parsed = false;
    size_t raw_len = 0;
    uint8_t* raw = NULL;
    DfcTextCodec codec = {0};
    const char* path_cstr = furi_string_get_cstr(path);

    if(status) *status = DfcCredentialLoadStatusMalformedFile;

    dfc_log_memory("before credential read");

    // Classify the file from its first octet before allocating the whole-file
    // buffer, so the text path can load its codec plugin while the heap is
    // freshest. The binary (DER) path needs no plugin at all.
    uint8_t first_octet = 0;
    if(!dfc_credential_peek_first_octet(path_cstr, &first_octet, status)) return false;
    const bool is_binary = (first_octet == DFC_BINARY_FIRST_OCTET);

    do {
        if(!is_binary) {
            // Open the import codec plugin here, BEFORE the whole-file buffer is
            // read, so its ~14 KB load sees the largest contiguous block the
            // heap can offer. Holding the file during this load is what pushed
            // the plugin's .text allocation over the edge on 2.0.0.
            if(!dfc_text_codec_open(&codec, false)) {
                if(status) *status = DfcCredentialLoadStatusCodecUnavailable;
                break;
            }
            dfc_log_memory("after codec open");
        }

        raw = dfc_credential_read_whole_file(path_cstr, &raw_len, status);
        if(!raw) break;
        dfc_log_memory("after credential read");

        if(is_binary) {
            DfcDerStatus decoded = dfc_der_decode(credential, raw, raw_len);
            if(decoded != DfcDerOk) {
                FURI_LOG_E(TAG, "binary rejected: %s", dfc_der_status_name(decoded));
                if(status) *status = dfc_credential_status_for(decoded);
                break;
            }
        } else {
            DfcTextError detail = {0};
            DfcTextStatus text_status =
                codec.api->parse(credential, (const char*)raw, raw_len, &detail);
            if(text_status != DfcTextOk) {
                FURI_LOG_E(
                    TAG,
                    "line %u: %s (%s)",
                    (unsigned)detail.line,
                    detail.message,
                    codec.api->status_name(text_status));
                if(status) *status = dfc_credential_status_for(text_status);
                break;
            }
            dfc_text_codec_close(&codec);
        }
        if(!dfc_desfire_uid_is_detectable(credential->uid, credential->uid_len)) break;
        if(!dfc_credential_picc_ats_is_consistent(credential)) {
            // Well formed, but naming an answer to RATS this engine will not
            // transmit, which is the unsupported-ATS class rather than a broken file.
            FURI_LOG_E(TAG, "user ATS length octet does not describe the ATS");
            if(status) *status = DfcCredentialLoadStatusUnsupportedAts;
            break;
        }
        if(!dfc_credential_ats_is_radio_supported(credential)) {
            FURI_LOG_E(TAG, "user ATS names a frame wait time or NAD this engine cannot honor");
            if(status) *status = DfcCredentialLoadStatusUnsupportedAts;
            break;
        }

        parsed = true;
        dfc_log_memory("credential load peak");
        if(status) *status = DfcCredentialLoadStatusOk;
    } while(false);

    free(raw);
    dfc_text_codec_close(&codec);
    if(!parsed) dfc_credential_clear(credential);

    dfc_log_memory("after credential load");

    return parsed;
}

bool dfc_credential_load_selected_file(DfcCredential* credential, DfcCredentialLoadStatus* status) {
    furi_assert(credential);
    if(furi_string_empty(store.load_path)) {
        if(status) *status = DfcCredentialLoadStatusOpenFailed;
        return false;
    }

    bool loaded = dfc_credential_file_load(credential, store.load_path, status);
    if(!loaded) {
        dfc_credential_clear(credential);
    }
    return loaded;
}

bool dfc_credential_load_path(
    DfcCredential* credential,
    const char* path,
    DfcCredentialLoadStatus* status) {
    furi_assert(credential);
    furi_assert(path);
    furi_string_set_str(store.load_path, path);
    return dfc_credential_load_selected_file(credential, status);
}

bool dfc_credential_delete(const char* name, bool use_load_path) {
    furi_assert(name);
    bool deleted = false;
    FuriString* file_path = furi_string_alloc();

    do {
        if(use_load_path && !furi_string_empty(store.load_path)) {
            furi_string_set(file_path, store.load_path);
        } else {
            furi_string_printf(file_path, APP_DATA_PATH("%s%s"), name, DFC_APP_EXTENSION);
        }
        if(!storage_simply_remove(store.storage, furi_string_get_cstr(file_path))) break;
        deleted = true;
    } while(0);

    if(!deleted) {
        dialog_message_show_storage_error(store.dialogs, "Can not remove file");
    }

    furi_string_free(file_path);
    return deleted;
}
