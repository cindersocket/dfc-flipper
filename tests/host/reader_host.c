/* Runs the reader plugin against a card of the core's emulator:
 * reader_host CARD.dfcb CREDENTIAL.dfcb READ.dfcb
 *
 * CREDENTIAL has the keys, and READ is what the plugin made of it.
 */
#include <flipper_application/flipper_application.h>
#include <lib/nfc/protocols/iso14443_4a/iso14443_4a_poller.h>
#include <nfc/nfc_poller.h>

#include "dfc_der.h"
#include "dfc_port.h"
#include "dfc_virtual_picc.h"
#include "host_common.h"

const FlipperAppPluginDescriptor* dfc_card_codec_ep(void);
const FlipperAppPluginDescriptor* dfc_card_plugin_ep(void);

struct NfcPoller {
    DfcVirtualPiccSession* card;
};
static NfcPoller the_poller;

NfcPoller* nfc_poller_alloc(Nfc* nfc, NfcProtocol protocol) {
    UNUSED(nfc);
    UNUSED(protocol);
    return &the_poller;
}
void nfc_poller_free(NfcPoller* poller) {
    UNUSED(poller);
}
void nfc_poller_start(NfcPoller* poller, NfcGenericCallback callback, void* context) {
    Iso14443_4aPollerEvent ready = {.type = Iso14443_4aPollerEventTypeReady};
    const NfcGenericEvent event = {NfcProtocolIso14443_4a, poller, &ready};
    assert(callback(event, context) == NfcCommandStop);
}
void nfc_poller_stop(NfcPoller* poller) {
    UNUSED(poller);
}
const void* nfc_poller_get_data(const NfcPoller* poller) {
    return poller;
}
const uint8_t* iso14443_4a_get_uid(const Iso14443_4aData* data, size_t* length) {
    const DfcCredential* card = ((const NfcPoller*)data)->card->emulator->credential;
    *length = card->uid_len;
    return card->uid;
}
Iso14443_4aError
    iso14443_4a_poller_send_block(Iso14443_4aPoller* poller, const BitBuffer* tx, BitBuffer* rx) {
    size_t length = 0;
    if(dfc_virtual_picc_iso_dep_exchange(
           ((NfcPoller*)poller)->card,
           tx->data,
           bit_buffer_get_size_bytes(tx),
           rx->data,
           rx->capacity,
           &length) != DfcVirtualPiccStatusOk)
        return Iso14443_4aErrorProtocol;
    rx->bits = length * 8;
    return Iso14443_4aErrorNone;
}

static DfcCardEvent result = DfcCardEventIdle;
static void notify(void* context, DfcCardEvent event) {
    UNUSED(context);
    result = event;
}

int main(int argc, char** argv) {
    static DfcCredential card;
    size_t length;
    uint8_t* card_data = argc == 4 ? read_file(argv[1], &length) : NULL;
    if(!card_data || dfc_der_decode(&card, card_data, length) != DfcModelOk) return 2;
    the_poller.card = dfc_virtual_picc_session_alloc(&card);
    DfcVirtualPiccActivation activation;
    assert(the_poller.card);
    assert(
        dfc_virtual_picc_scan_iso14443a(the_poller.card, &activation) == DfcVirtualPiccStatusOk);

    const DfcCardCodec* codec = dfc_card_codec_ep()->entry_point;
    const DfcCardEngine* engine = dfc_card_plugin_ep()->entry_point;
    DfcCardStatus status;
    void* credential = read_card(codec, argv[2], &status);
    if(!credential) return 2;
    Nfc* nfc = NULL;
    void* before = malloc(codec->size);
    memcpy(before, credential, codec->size);
    DfcRunningCard* reader = engine->start(credential, codec->layout, nfc, notify, NULL, &status);
    if(!reader) return 2;
    const bool changed = engine->stop(reader);
    // A read that failed, half way or at once, leaves the credential as it was.
    assert(changed == (result == DfcCardEventReadDone));
    assert(changed || memcmp(before, credential, codec->size) == 0);
    free(before);
    const bool ok = result == DfcCardEventReadDone && changed &&
                    write_card(codec, credential, argv[3]);
    dfc_virtual_picc_session_free(the_poller.card);
    free(credential);
    free(card_data);
    return ok ? 0 : 1;
}
