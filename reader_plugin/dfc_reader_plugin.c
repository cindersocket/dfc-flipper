/* Engine plugin that reads a real DESFire card into the card it is started with,
 * which names the application and holds its keys. The core runs the protocol. This
 * file carries its frames over the radio. */
#include <flipper_application/flipper_application.h>
#include <furi.h>
#include <furi_hal.h>
#include <lib/nfc/protocols/iso14443_4a/iso14443_4a_poller.h>
#include <nfc/nfc_poller.h>

#include "../dfc_card_status.h"
#include "../dfc_memory.h"
#include "dfc_credential.h"
#include "dfc_model.h"
#include "dfc_port.h"
#include "dfc_reader.h"

#define TAG "DfcReader"

// Longest frame either way, and how much of a file one command asks for.
#define FRAME_MAX            256
#define READ_CHUNK           256
// Where the access rights of a file hold these two
#define READ_RIGHT           12
#define READ_AND_WRITE_RIGHT 4
_Static_assert(READ_CHUNK <= DFC_READER_MAX_RESPONSE, "the reader must hold a whole chunk");

// The core's emulator reports here. The reader runs none of it.
void dfc_port_notify(void* context, DfcEvent event) {
    UNUSED(context);
    UNUSED(event);
}

struct DfcRunningCard {
    DfcCredential* credential; // The app's, untouched until a read is complete
    DfcCredential* work; // A copy that the read fills
    NfcPoller* poller;
    bool done;
    DfcCardNotify notify;
    void* notify_context;
};

typedef struct {
    Iso14443_4aPoller* poller;
    BitBuffer* tx;
    BitBuffer* rx;
    DfcReaderSession session;
    DfcReaderExchange exchange;
    uint8_t frame[FRAME_MAX];
} Reader;

// Runs the operation that `begun` says has started.
static bool run(Reader* reader, DfcReaderStatus begun) {
    DfcReaderStatus status = begun;
    const uint8_t* answer = NULL;
    size_t answer_length = 0;
    while(status == DfcReaderOk || status == DfcReaderPending) {
        size_t length = 0;
        status = dfc_reader_step(
            &reader->exchange, answer, answer_length, reader->frame, FRAME_MAX, &length);
        if(status != DfcReaderPending) break;
        bit_buffer_copy_bytes(reader->tx, reader->frame, length);
        bit_buffer_reset(reader->rx);
        const Iso14443_4aError error =
            iso14443_4a_poller_send_block(reader->poller, reader->tx, reader->rx);
        if(error != Iso14443_4aErrorNone) {
            FURI_LOG_W(TAG, "no answer, error %d", error);
            return false;
        }
        answer = bit_buffer_get_data(reader->rx);
        answer_length = bit_buffer_get_size_bytes(reader->rx);
    }
    if(status != DfcReaderOk)
        FURI_LOG_W(
            TAG,
            "%s, card status %02X",
            dfc_reader_status_name(status),
            dfc_reader_result_status(&reader->exchange));
    return status == DfcReaderOk;
}

static bool command(Reader* reader, const DfcCommand* built, uint8_t comm_mode) {
    const DfcReaderOptions options = {.comm_mode = comm_mode};
    return run(
        reader,
        dfc_reader_exchange_begin(
            &reader->exchange, &reader->session, DfcReaderFramingNative, built, &options));
}

// The strongest login the application allows that any generation has, or EV2's when
// that is the only one.
static uint8_t login_command(const DfcCredential* credential, const DfcApplication* app) {
    static const struct {
        uint8_t allowed;
        uint8_t command;
    } logins[] = {
        {DFC_AUTH_COMMAND_AES, DFC_CMD_AUTHENTICATE_AES},
        {DFC_AUTH_COMMAND_EV2_FIRST, DFC_CMD_AUTHENTICATE_EV2_FIRST},
        {DFC_AUTH_COMMAND_ISO_NATIVE, DFC_CMD_AUTHENTICATE_ISO},
        {DFC_AUTH_COMMAND_D40, DFC_CMD_AUTHENTICATE_LEGACY},
    };
    const uint8_t allowed = dfc_credential_app_auth_commands(credential, app);
    for(size_t i = 0; i < COUNT_OF(logins); i++)
        if(allowed & logins[i].allowed) return logins[i].command;
    return 0;
}

static bool authenticate(Reader* reader, const DfcCredential* credential, uint8_t key_number) {
    const DfcApplication* app = dfc_credential_get_primary_application_const(credential);
    const uint8_t* key = dfc_credential_key_const(credential, app, key_number);
    if(!key) return false;
    const uint8_t cipher = login_command(credential, app);
    uint8_t challenge[DFC_EV2_RANDOM_LENGTH];
    furi_hal_random_fill_buf(challenge, sizeof(challenge));
    if(cipher == DFC_CMD_AUTHENTICATE_EV2_FIRST)
        return run(
            reader,
            dfc_reader_authenticate_ev2_begin(
                &reader->exchange,
                &reader->session,
                DfcReaderFramingNative,
                true,
                key_number,
                key,
                challenge,
                NULL,
                0));
    return run(
        reader,
        dfc_reader_authenticate_begin(
            &reader->exchange,
            &reader->session,
            DfcReaderFramingNative,
            cipher,
            key_number,
            key,
            app->key_len,
            challenge,
            dfc_reader_challenge_length(cipher, app->key_len)));
}

// A right that only everyone has leaves the data clear, whatever the file says.
static uint8_t read_mode(const DfcFile* file, uint8_t key_number) {
    const uint8_t read = dfc_access_nibble(file->access_rights, READ_RIGHT);
    const uint8_t both = dfc_access_nibble(file->access_rights, READ_AND_WRITE_RIGHT);
    const bool by_key = read == key_number || both == key_number;
    const bool by_all = read == DFC_ACCESS_FREE || both == DFC_ACCESS_FREE;
    return by_all && !by_key ? DFC_COMM_PLAIN : file->comm_settings & DFC_COMM_MODE_MASK;
}

static bool
    read_file(Reader* reader, DfcCredential* credential, DfcFile* file, uint8_t key_number) {
    uint32_t size = 0;
    if(!dfc_file_get_declared_size(file, &size)) return false;
    if(!dfc_file_resize(credential, file, size)) {
        FURI_LOG_W(TAG, "no room for file %u", file->number);
        return false;
    }
    const uint8_t mode = read_mode(file, key_number);
    for(uint32_t offset = 0; offset < size;) {
        const uint32_t wanted = MIN(size - offset, (uint32_t)READ_CHUNK);
        DfcCommand read;
        size_t length = 0;
        if(dfc_command_read_data(&read, file->number, offset, wanted) != DfcCommandOk ||
           !command(reader, &read, mode))
            return false;
        const uint8_t* data = dfc_reader_result_data(&reader->exchange, &length);
        if(!data || length != wanted) return false;
        memcpy(dfc_file_data(credential, file) + offset, data, length);
        offset += length;
    }
    file->contents_complete = true;
    return true;
}

// Reads the data files of the first application, using its first key. Values and
// records stay as the credential has them.
static bool read_application(Reader* reader, DfcCredential* credential) {
    const DfcApplication* app = dfc_credential_get_primary_application_const(credential);
    DfcCommand select;
    if(!app || dfc_command_select_application(&select, app->aid, NULL) != DfcCommandOk ||
       !command(reader, &select, DFC_COMM_PLAIN) || !authenticate(reader, credential, 0))
        return false;
    for(size_t i = 0; i < credential->num_files; i++) {
        DfcFile* file = &credential->files[i];
        if(file->app_index != 0 || !dfc_file_type_is_data(file->type)) continue;
        if(!read_file(reader, credential, file, 0)) return false;
    }
    return true;
}

static bool read_card(DfcCredential* credential, Iso14443_4aPoller* poller) {
    Reader* reader = dfc_try_alloc(sizeof(Reader));
    if(!reader) return false;
    memset(reader, 0, sizeof(*reader));
    reader->poller = poller;
    reader->tx = bit_buffer_alloc(FRAME_MAX);
    reader->rx = bit_buffer_alloc(FRAME_MAX);
    dfc_reader_session_init(&reader->session);
    const bool ok = read_application(reader, credential);
    bit_buffer_free(reader->tx);
    bit_buffer_free(reader->rx);
    dfc_discard(reader, sizeof(*reader));
    return ok;
}

static NfcCommand poller_callback(NfcGenericEvent event, void* context) {
    furi_assert(event.protocol == NfcProtocolIso14443_4a);
    DfcRunningCard* card = context;
    const Iso14443_4aPollerEvent* poller_event = event.event_data;
    if(poller_event->type == Iso14443_4aPollerEventTypeError) {
        const Iso14443_4aError error = poller_event->data->error;
        FURI_LOG_W(TAG, "Iso14443_4aError %i", error);
        if(error != Iso14443_4aErrorProtocol) return NfcCommandContinue;
        // Not a card of this kind. Say so, or the user waits for nothing.
        card->notify(card->notify_context, DfcCardEventReadFailed);
        return NfcCommandStop;
    }
    if(poller_event->type != Iso14443_4aPollerEventTypeReady) return NfcCommandContinue;

    size_t uid_len = 0;
    const uint8_t* uid = iso14443_4a_get_uid(nfc_poller_get_data(card->poller), &uid_len);
    // Each try starts from the card as the app has it.
    memcpy(card->work, card->credential, sizeof(*card->work));
    if(uid && uid_len <= sizeof(card->work->uid)) {
        memcpy(card->work->uid, uid, uid_len);
        card->work->uid_len = uid_len;
    }
    card->done = read_card(card->work, event.instance);
    card->notify(card->notify_context, card->done ? DfcCardEventReadDone : DfcCardEventReadFailed);
    return NfcCommandStop;
}

static bool card_stop(DfcRunningCard* card) {
    nfc_poller_stop(card->poller);
    nfc_poller_free(card->poller);
    // A read that failed half way leaves the app's card as it was.
    const bool changed = card->done;
    if(changed) {
        memcpy(card->credential, card->work, sizeof(*card->credential));
        dfc_credential_mark_dirty(card->credential);
    }
    dfc_discard(card->work, sizeof(*card->work));
    dfc_discard(card, sizeof(*card));
    return changed;
}

static DfcRunningCard* card_start(
    void* model,
    uint32_t layout,
    Nfc* nfc,
    DfcCardNotify notify,
    void* context,
    DfcCardStatus* status) {
    *status = dfc_card_status_of(dfc_model_accept(model, layout));
    if(*status != DfcCardOk) return NULL;
    *status = DfcCardOutOfMemory;
    DfcRunningCard* card = dfc_try_alloc(sizeof(DfcRunningCard));
    if(!card) return NULL;
    memset(card, 0, sizeof(*card));
    card->credential = model;
    card->notify = notify;
    card->notify_context = context;
    card->work = dfc_try_alloc(sizeof(*card->work));
    if(card->work) card->poller = nfc_poller_alloc(nfc, NfcProtocolIso14443_4a);
    if(!card->poller) {
        dfc_discard(card->work, sizeof(*card->work));
        dfc_discard(card, sizeof(*card));
        return NULL;
    }
    *status = DfcCardOk;
    nfc_poller_start(card->poller, poller_callback, card);
    return card;
}

static const DfcHardwareTiming* card_timings(const DfcRunningCard* card) {
    UNUSED(card);
    return NULL;
}

static const DfcCardEngine engine = {
    .start = card_start,
    .stop = card_stop,
    .timings = card_timings,
};

static const FlipperAppPluginDescriptor descriptor = {
    .appid = DFC_CARD_PLUGIN_ID,
    .ep_api_version = DFC_CARD_PLUGIN_API_VERSION,
    .entry_point = &engine,
};

const FlipperAppPluginDescriptor* dfc_card_plugin_ep(void) {
    return &descriptor;
}
