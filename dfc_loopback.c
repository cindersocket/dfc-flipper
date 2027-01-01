// SPDX-License-Identifier: AGPL-3.0-only
#include "dfc_loopback.h"

#if DFC_ENABLE_LOOPBACK

#include "dfc_loopback_line.h"
#include "dfc_memory.h"

#include <cli/cli.h>
#include <stdio.h>
#include <storage/storage.h>
#include <toolbox/cli/cli_registry.h>
#include <toolbox/pipe.h>

#define COMMAND       "dfc"
// A dfcb of 2 KB of file data in one line, and no more than the heap stands.
#define LINE_LIMIT    4608u
// The longest answer a card here gives: a whole file of 1 KB with its framing.
#define RESPONSE_SIZE 1056u
#define OUTPUT_SIZE   256u
#define POLL_MS       20u
// The app thread drops the rest of an answer that nobody takes for this long.
#define STALL_MS      2000u
#define NAME_SIZE     48u

struct DfcLink {
    Dfc* dfc;
    CliRegistry* cli;
    FuriMutex* one_command;
    FuriSemaphore* done;
    FuriStreamBuffer* output;
    // Shared with the CLI's thread.
    volatile bool closing;
    volatile bool abort;
    volatile uint32_t users;
    char* line;
    // Only the app's thread.
    DfcLoopback loopback;
    void* handle; // The open card's loopback side
    DfcLoopbackCardOps ops; // The engine's, with the codec's part put in
    uint8_t* encoded; // Between asking for the length of the card and for the card
    size_t encoded_length;
    uint32_t cycles;
    uint32_t cycle_rest;
    uint32_t microseconds;
    char name[NAME_SIZE];
    char type_name[NAME_SIZE];
    uint8_t* buffer;
    size_t buffer_size;
};

// ---------------------------------------------------------------- the card ---

static DfcLoopbackStatus status_of(DfcLoadStatus status);

// The ops of a card know nothing of the link. There is one link at a time.
static DfcLink* the_link;

static void drop_encoded(DfcLink* link) {
    dfc_discard(link->encoded, link->encoded_length);
    link->encoded = NULL;
}

static void detach(DfcLink* link) {
    drop_encoded(link);
    dfc_card_host_detach(&link->dfc->card);
    link->handle = NULL;
}

// The engine has no codec, so the app loads it beside the engine for the moment.
// The line side asks for the length first and for the octets then.
static DfcLoopbackStatus card_encode(void* card, uint8_t* out, size_t capacity, size_t* length) {
    UNUSED(card);
    DfcLink* link = the_link;
    if(!link->encoded) {
        const DfcLoadStatus status =
            dfc_card_host_encode(&link->dfc->card, &link->encoded, &link->encoded_length);
        if(status != DfcLoadOk) return status_of(status);
    }
    *length = link->encoded_length;
    if(!out) return DfcLoopbackOk;
    const bool fits = capacity >= link->encoded_length;
    if(fits) memcpy(out, link->encoded, link->encoded_length);
    drop_encoded(link);
    return fits ? DfcLoopbackOk : DfcLoopbackLength;
}

static void close_card(DfcLink* link) {
    detach(link);
    dfc_card_host_close(&link->dfc->card);
    link->name[0] = '\0';
}

static DfcLoopbackStatus status_of(DfcLoadStatus status) {
    switch(status) {
    case DfcLoadOk:
        return DfcLoopbackOk;
    case DfcLoadOpenFailed:
        return DfcLoopbackNoFile;
    case DfcLoadMalformed:
        return DfcLoopbackFormat;
    case DfcLoadNewerVersion:
        return DfcLoopbackVersion;
    case DfcLoadTooLarge:
        return DfcLoopbackLength;
    case DfcLoadOutOfMemory:
        return DfcLoopbackMemory;
    case DfcLoadPluginMissing:
        return DfcLoopbackNoPlugin;
    default:
        return DfcLoopbackUnsupported;
    }
}

// Takes the card the host holds, or closes it when that fails.
static DfcLoopbackStatus attach(DfcLink* link, const char* name) {
    const DfcLoopbackCardOps* ops;
    DfcLoadStatus status;
    link->handle = dfc_card_host_attach(&link->dfc->card, &ops, &status);
    if(!link->handle) {
        close_card(link);
        return status_of(status);
    }
    link->ops = *ops;
    link->ops.encode = card_encode;
    strlcpy(link->name, name, sizeof(link->name));
    return DfcLoopbackOk;
}

static const char* file_name(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static DfcLoopbackStatus open_path(DfcLink* link, const char* path) {
    uint8_t* data;
    size_t length;
    DfcFileInfo info;
    // Frees the memory of the card before, which the text plugin may need.
    close_card(link);
    DfcLoadStatus status = dfc_credential_storage_read(path, &data, &length, &info);
    if(status == DfcLoadOk) status = dfc_card_host_open(&link->dfc->card, data, length, &info);
    if(status != DfcLoadOk) return status_of(status);
    return attach(link, file_name(path));
}

static DfcLoopbackStatus host_open(void* context, const char* path) {
    return open_path(context, path);
}

// A type is named after its blank card: "blank/blank-ev1-2k.dfcb" is "ev1-2k".
static const char* host_type_name(void* context, size_t index) {
    DfcLink* link = context;
    if(index >= dfc_blank_card_count) return NULL;
    const char* name = file_name(dfc_blank_cards[index].file);
    if(strncmp(name, "blank-", 6) == 0) name += 6;
    strlcpy(link->type_name, name, sizeof(link->type_name));
    char* extension = strrchr(link->type_name, '.');
    if(extension) *extension = '\0';
    return link->type_name;
}

static DfcLoopbackStatus host_blank(void* context, const char* type) {
    DfcLink* link = context;
    for(size_t i = 0; i < dfc_blank_card_count; i++) {
        if(strcasecmp(host_type_name(link, i), type) != 0) continue;
        char path[96];
        snprintf(
            path, sizeof(path), "%s/%s", STORAGE_APP_ASSETS_PATH_PREFIX, dfc_blank_cards[i].file);
        return open_path(link, path);
    }
    return DfcLoopbackUnsupported;
}

static DfcLoopbackStatus host_install(void* context, const uint8_t* dfcb, size_t length) {
    DfcLink* link = context;
    close_card(link);
    uint8_t* data = dfc_try_alloc(length);
    if(!data) return DfcLoopbackMemory;
    memcpy(data, dfcb, length);
    DfcFileInfo info = {0};
    DfcLoadStatus status = dfc_load_status_of_probe(dfc_file_probe(data, length, &info), &info);
    if(status == DfcLoadOk && info.text) status = DfcLoadMalformed;
    if(status != DfcLoadOk) {
        dfc_discard(data, length);
        return status_of(status);
    }
    status = dfc_card_host_open(&link->dfc->card, data, length, &info);
    if(status != DfcLoadOk) return status_of(status);
    return attach(link, "upload");
}

static DfcLoopbackStatus host_save(void* context, const char* path, bool force) {
    DfcLink* link = context;
    DfcCardHost* host = &link->dfc->card;
    if(!link->handle) return DfcLoopbackNoCard;
    const bool text = dfc_path_has_extension(path, DFC_APP_EXTENSION);
    if(!text && !dfc_path_has_extension(path, DFC_BINARY_EXTENSION)) return DfcLoopbackUsage;
    if(strncmp(path, "/ext/", 5) != 0 || strstr(path, "/../")) return DfcLoopbackUsage;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    const bool exists = storage_file_exists(storage, path);
    furi_record_close(RECORD_STORAGE);
    if(exists && !force) return DfcLoopbackExists;

    uint8_t* data;
    size_t length;
    const DfcFileInfo info = host->info;
    char name[NAME_SIZE];
    strlcpy(name, link->name, sizeof(name));
    // For text saves, detach the engine before loading the codec so the two
    // plugins never sit in RAM together, then close the card and settle `data`
    // before loading the text export plugin.
    if(text) detach(link);
    const DfcLoadStatus status = dfc_card_host_encode(host, &data, &length);
    if(status != DfcLoadOk) {
        if(text) (void)attach(link, name);
        return status_of(status);
    }
    if(text) {
        close_card(link);
        data = dfc_settle(data, length);
    }
    const bool saved = dfc_credential_storage_export(path, data, length);
    DfcLoopbackStatus result = DfcLoopbackOk;
    if(text) {
        result = status_of(dfc_card_host_open(host, data, length, &info));
        if(result == DfcLoopbackOk) result = attach(link, saved ? file_name(path) : name);
    } else {
        dfc_discard(data, length);
        if(saved) {
            dfc_card_host_saved(host);
            strlcpy(link->name, file_name(path), sizeof(link->name));
        }
    }
    return saved ? result : DfcLoopbackState;
}

static DfcLoopbackStatus host_close(void* context) {
    DfcLink* link = context;
    if(!link->handle) return DfcLoopbackNoCard;
    close_card(link);
    return DfcLoopbackOk;
}

// ------------------------------------------------------------ the line host ---

static void* host_card(void* context, const DfcLoopbackCardOps** ops) {
    DfcLink* link = context;
    *ops = link->handle ? &link->ops : NULL;
    return link->handle;
}

static void host_status(void* context, const char** name, size_t* free_heap) {
    DfcLink* link = context;
    if(link->handle) *name = link->name;
    *free_heap = memmgr_get_free_heap();
}

// The cycle counter wraps in about a minute, so it is carried into microseconds,
// which the line side lets wrap at 32 bits.
static uint32_t host_microseconds(void* context) {
    DfcLink* link = context;
    const uint32_t now = DWT->CYCCNT;
    const uint32_t per_us = furi_hal_cortex_instructions_per_microsecond();
    const uint32_t passed = now - link->cycles;
    link->cycles = now;
    const uint32_t rest = link->cycle_rest + passed % per_us;
    link->microseconds += passed / per_us + rest / per_us;
    link->cycle_rest = rest % per_us;
    return link->microseconds;
}

static void host_write(void* context, const char* text, size_t length) {
    DfcLink* link = context;
    uint32_t stalled = 0;
    while(length && !link->abort) {
        const size_t sent = furi_stream_buffer_send(link->output, text, length, POLL_MS);
        text += sent;
        length -= sent;
        stalled = sent ? 0 : stalled + POLL_MS;
        if(stalled >= STALL_MS) link->abort = true;
    }
}

static uint8_t* host_buffer_get(void* context, size_t size) {
    DfcLink* link = context;
    if(link->buffer) return NULL;
    link->buffer = dfc_try_alloc(size);
    link->buffer_size = link->buffer ? size : 0;
    return link->buffer;
}

static void host_buffer_release(void* context) {
    DfcLink* link = context;
    dfc_discard(link->buffer, link->buffer_size);
    link->buffer = NULL;
}

static const DfcLoopbackHost line_host = {
    .write = host_write,
    .microseconds = host_microseconds,
    .card = host_card,
    .status = host_status,
    .type_name = host_type_name,
    .blank = host_blank,
    .open = host_open,
    .install = host_install,
    .save = host_save,
    .close = host_close,
    .buffer_get = host_buffer_get,
    .buffer_release = host_buffer_release,
};

void dfc_loopback_event(DfcLink* link) {
    dfc_loopback_line(&link->loopback, link->line);
    furi_semaphore_release(link->done);
}

// --------------------------------------------------------- the CLI's thread ---

// Never blocks, so that the app can close while the other end reads nothing.
static void emit(DfcLink* link, PipeSide* pipe, const char* data, size_t length) {
    while(length && !link->abort && !link->closing) {
        if(pipe_state(pipe) != PipeStateOpen) {
            link->abort = true;
            return;
        }
        const size_t space = pipe_spaces_available(pipe);
        if(!space) {
            furi_delay_ms(1);
            continue;
        }
        const size_t sent = pipe_send(pipe, data, space < length ? space : length);
        data += sent;
        length -= sent;
    }
}

static void emit_lines(DfcLink* link, PipeSide* pipe, const char* data, size_t length) {
    for(size_t start = 0; start < length;) {
        const char* end = memchr(data + start, '\n', length - start);
        const size_t part = end ? (size_t)(end - data) - start : length - start;
        emit(link, pipe, data + start, part);
        if(end) emit(link, pipe, "\r\n", 2);
        start += part + (end ? 1 : 0);
    }
}

static void say(DfcLink* link, PipeSide* pipe, const char* text) {
    emit_lines(link, pipe, text, strlen(text));
}

// Hands one line to the app's thread and carries its answer back.
static void run(DfcLink* link, PipeSide* pipe, const FuriString* args) {
    const size_t length = furi_string_size(args);
    if(length > LINE_LIMIT) {
        say(link, pipe, "ERR length line too long\n");
        return;
    }
    // Used in place: the shell's string is this command's to scratch, the line side
    // wipes what was typed, and a second copy would be memory a card plugin lacks.
    link->line = (char*)furi_string_get_cstr(args);
    link->abort = false;
    furi_stream_buffer_reset(link->output);
    view_dispatcher_send_custom_event(link->dfc->view_dispatcher, DfcCustomEventLoopback);

    char part[64];
    // Once closing is set the app's thread no longer runs lines.
    while(!link->closing) {
        const bool done = furi_semaphore_acquire(link->done, 0) == FuriStatusOk;
        size_t got;
        do {
            got = furi_stream_buffer_receive(link->output, part, sizeof(part), done ? 0 : POLL_MS);
            emit_lines(link, pipe, part, got);
        } while(got);
        if(done) break;
        if(pipe_state(pipe) != PipeStateOpen) link->abort = true;
    }
    memset(part, 0, sizeof(part));
    link->line = NULL;
}

static void command(PipeSide* pipe, FuriString* args, void* context) {
    DfcLink* link = context;
    __atomic_add_fetch(&link->users, 1, __ATOMIC_SEQ_CST);
    while(!link->closing && pipe_state(pipe) == PipeStateOpen) {
        if(furi_mutex_acquire(link->one_command, POLL_MS) != FuriStatusOk) continue;
        if(!link->closing) run(link, pipe, args);
        furi_mutex_release(link->one_command);
        break;
    }
    __atomic_sub_fetch(&link->users, 1, __ATOMIC_SEQ_CST);
}

// ------------------------------------------------------------ start and stop ---

DfcLink* dfc_loopback_start(Dfc* dfc) {
    DfcLink* link = dfc_try_alloc(sizeof(DfcLink));
    if(!link) return NULL;
    memset(link, 0, sizeof(*link));
    link->dfc = dfc;
    the_link = link;
    link->one_command = furi_mutex_alloc(FuriMutexTypeNormal);
    link->done = furi_semaphore_alloc(1, 0);
    link->output = furi_stream_buffer_alloc(OUTPUT_SIZE, 1);
    link->cycles = DWT->CYCCNT;
    dfc_loopback_init(&link->loopback, &line_host, link, NULL, RESPONSE_SIZE);
    link->cli = furi_record_open(RECORD_CLI);
    // Parallel safe, because the app holds the loader while it runs. The shell's own
    // thread does, which leaves a card plugin the stack of another one.
    cli_registry_add_command(
        link->cli,
        COMMAND,
        CliCommandFlagParallelSafe | CliCommandFlagUseShellThread,
        command,
        link);
    return link;
}

void dfc_loopback_stop(DfcLink* link) {
    link->closing = true;
    link->abort = true;
    cli_registry_delete_command(link->cli, COMMAND);
    furi_record_close(RECORD_CLI);
    // A command looked up just before the removal has not counted itself yet, and
    // one that did still has to return from this code before it is unloaded.
    do {
        furi_delay_ms(50);
    } while(__atomic_load_n(&link->users, __ATOMIC_SEQ_CST));
    furi_delay_ms(10);

    dfc_loopback_end(&link->loopback);
    close_card(link);
    furi_stream_buffer_free(link->output);
    furi_semaphore_free(link->done);
    furi_mutex_free(link->one_command);
    the_link = NULL;
    dfc_discard(link, sizeof(*link));
}

#endif // DFC_ENABLE_LOOPBACK
