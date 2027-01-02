/* Runs the app's development link with the card plugins of one build on a computer:
 * loopback_host FILES CARD_DIRECTORY
 *
 * Each input line is what follows `dfc` on the CLI, and what the command prints
 * comes out. `/ext/` paths are below CARD_DIRECTORY, bundled blanks below FILES.
 * `!broken` breaks the pipe, as unplugging does, `!missing` takes the card plugins
 * away for the next line, and `!quit` closes the app.
 */
#include <furi.h>
#include <furi/core/memmgr.h>
#include <flipper_application/flipper_application.h>
#include <storage/storage.h>
#include <toolbox/cli/cli_registry.h>
#include <toolbox/crc32_calc.h>

#include "../../dfc_loopback.h"
#include "host_common.h"

const FlipperAppPluginDescriptor* dfc_card_codec_ep(void);
const FlipperAppPluginDescriptor* dfc_card_plugin_ep(void);

static const char* files;
static const char* card_directory;
static Dfc dfc;

// ---------------------------------------------------------------- firmware ---

struct PipeSide {
    bool broken;
};

static struct {
    CliCommandExecuteCallback run;
    void* context;
} command;

static struct {
    char data[1u << 16];
    size_t length;
    size_t taken;
} stream;

static unsigned semaphore;

size_t memmgr_get_free_heap(void) {
    return 100000;
}
Nfc* nfc_alloc(void) {
    return NULL;
}
void nfc_free(Nfc* nfc) {
    UNUSED(nfc);
}
uint32_t furi_hal_cortex_instructions_per_microsecond(void) {
    return 64;
}
void* furi_record_open(const char* name) {
    UNUSED(name);
    return NULL;
}
void furi_record_close(const char* name) {
    UNUSED(name);
}
void furi_delay_ms(uint32_t milliseconds) {
    UNUSED(milliseconds);
}
FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    UNUSED(type);
    return NULL;
}
void furi_mutex_free(FuriMutex* mutex) {
    UNUSED(mutex);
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
FuriSemaphore* furi_semaphore_alloc(uint32_t max_count, uint32_t initial_count) {
    UNUSED(max_count);
    semaphore = initial_count;
    return NULL;
}
void furi_semaphore_free(FuriSemaphore* unused) {
    UNUSED(unused);
}
FuriStatus furi_semaphore_acquire(FuriSemaphore* unused, uint32_t timeout) {
    UNUSED(unused);
    UNUSED(timeout);
    if(!semaphore) return FuriStatusError;
    semaphore--;
    return FuriStatusOk;
}
FuriStatus furi_semaphore_release(FuriSemaphore* unused) {
    UNUSED(unused);
    semaphore++;
    return FuriStatusOk;
}
FuriStreamBuffer* furi_stream_buffer_alloc(size_t size, size_t trigger_level) {
    UNUSED(size);
    UNUSED(trigger_level);
    return NULL;
}
void furi_stream_buffer_free(FuriStreamBuffer* unused) {
    UNUSED(unused);
}
size_t furi_stream_buffer_send(
    FuriStreamBuffer* unused,
    const void* data,
    size_t length,
    uint32_t timeout) {
    UNUSED(unused);
    UNUSED(timeout);
    assert(stream.length + length <= sizeof(stream.data));
    memcpy(stream.data + stream.length, data, length);
    stream.length += length;
    return length;
}
size_t furi_stream_buffer_receive(
    FuriStreamBuffer* unused,
    void* data,
    size_t length,
    uint32_t timeout) {
    UNUSED(unused);
    UNUSED(timeout);
    const size_t got = MIN(length, stream.length - stream.taken);
    memcpy(data, stream.data + stream.taken, got);
    stream.taken += got;
    return got;
}
void furi_stream_buffer_reset(FuriStreamBuffer* unused) {
    UNUSED(unused);
    stream.length = stream.taken = 0;
}
PipeState pipe_state(PipeSide* pipe) {
    return pipe->broken ? PipeStateBroken : PipeStateOpen;
}
// Small, so that answers leave in pieces.
size_t pipe_spaces_available(PipeSide* pipe) {
    UNUSED(pipe);
    return 7;
}
size_t pipe_send(PipeSide* pipe, const void* data, size_t length) {
    assert(!pipe->broken);
    return fwrite(data, 1, length, stdout);
}
void cli_registry_add_command(
    CliRegistry* registry,
    const char* name,
    CliCommandFlag flags,
    CliCommandExecuteCallback callback,
    void* context) {
    UNUSED(registry);
    assert(strcmp(name, "dfc") == 0 && (flags & CliCommandFlagParallelSafe));
    command.run = callback;
    command.context = context;
}
void cli_registry_delete_command(CliRegistry* registry, const char* name) {
    UNUSED(registry);
    UNUSED(name);
    command.run = NULL;
}
void view_dispatcher_send_custom_event(ViewDispatcher* dispatcher, uint32_t event) {
    UNUSED(dispatcher);
    assert(event == DfcCustomEventLoopback);
    dfc_loopback_event(dfc.link);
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

// The radio stays off in loopback mode.
void nfc_config(Nfc* nfc, NfcMode mode, NfcTech tech) {
    abort();
}
void nfc_set_fdt_listen_fc(Nfc* nfc, uint32_t fdt) {
    abort();
}
void nfc_start(Nfc* nfc, NfcEventCallback callback, void* context) {
    abort();
}
void nfc_stop(Nfc* nfc) {
    abort();
}
NfcError nfc_listener_tx(Nfc* nfc, const BitBuffer* buffer) {
    abort();
}
NfcError nfc_iso14443a_listener_set_col_res_data(
    Nfc* nfc,
    uint8_t* uid,
    uint8_t uid_length,
    uint8_t* atqa,
    uint8_t sak) {
    abort();
}

// --------------------------------------------------------------------- app ---

// The codec is loaded beside the engine at most, never two of a kind.
static const void* loaded[2];
static unsigned plugins_loaded;
static bool plugin_missing;

DfcLoadStatus
    dfc_plugin_open(DfcPlugin* plugin, const char* name, const char* id, uint32_t version) {
    *plugin = (DfcPlugin){0};
    const bool codec = strcmp(id, DFC_CARD_CODEC_ID) == 0;
    const FlipperAppPluginDescriptor* descriptor = codec ? dfc_card_codec_ep() :
                                                           dfc_card_plugin_ep();
    assert(strcmp(id, descriptor->appid) == 0 && version == descriptor->ep_api_version);
    assert(strncmp(name, codec ? "dfc_codec_desfire" : "dfc_card_desfire", 16) == 0);
    if(plugin_missing) return DfcLoadPluginMissing;
    assert(!loaded[codec]);
    loaded[codec] = descriptor->entry_point;
    plugins_loaded++;
    plugin->api = descriptor->entry_point;
    return DfcLoadOk;
}
void dfc_plugin_close(DfcPlugin* plugin) {
    for(size_t i = 0; i < 2; i++)
        if(plugin->api && loaded[i] == plugin->api) {
            loaded[i] = NULL;
            plugins_loaded--;
        }
    *plugin = (DfcPlugin){0};
}

static void host_path(char* out, size_t size, const char* path) {
    if(strncmp(path, "/ext/", 5) == 0)
        snprintf(out, size, "%s/%s", card_directory, path + 5);
    else if(strncmp(path, "assets/", 7) == 0)
        snprintf(out, size, "%s/%s", files, path + 7);
    else
        snprintf(out, size, "%s/nothing", card_directory);
}

bool storage_file_exists(Storage* storage, const char* path) {
    char real[1024];
    host_path(real, sizeof(real), path);
    FILE* file = fopen(real, "rb");
    if(file) fclose(file);
    return file != NULL;
}

Storage* dfc_credential_storage_handle(void) {
    return NULL;
}

// Text files are the text plugins' business, which plugin_test.py runs.
DfcLoadStatus dfc_credential_storage_read(
    const char* path,
    uint8_t** data,
    size_t* length,
    DfcFileInfo* info) {
    char real[1024];
    host_path(real, sizeof(real), path);
    *info = (DfcFileInfo){0};
    *data = read_file(real, length);
    if(!*data) return DfcLoadOpenFailed;
    return dfc_load_status_of_probe(dfc_file_probe(*data, *length, info), info);
}

bool dfc_credential_storage_export(const char* path, uint8_t* data, size_t length) {
    char real[1024];
    host_path(real, sizeof(real), path);
    FILE* file = fopen(real, "wb");
    bool saved = file && fwrite(data, 1, length, file) == length;
    return file && fclose(file) == 0 && saved;
}

int main(int argc, char** argv) {
    assert(argc == 3);
    files = argv[1];
    card_directory = argv[2];
    dfc.link = dfc_loopback_start(&dfc);
    assert(dfc.link && command.run);
    PipeSide pipe = {0};
    static char line[8192];
    while(fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\n")] = '\0';
        if(strcmp(line, "!quit") == 0) break;
        if(strcmp(line, "!broken") == 0) {
            pipe.broken = true;
            continue;
        }
        if(strcmp(line, "!missing") == 0) {
            plugin_missing = true;
            continue;
        }
        FuriString* args = furi_string_alloc_set_str(line);
        command.run(&pipe, args, command.context);
        furi_string_free(args);
        puts("=");
        fflush(stdout);
        pipe.broken = false;
        plugin_missing = false;
    }
    dfc_loopback_stop(dfc.link);
    assert(!command.run && !plugins_loaded);
    return 0;
}
