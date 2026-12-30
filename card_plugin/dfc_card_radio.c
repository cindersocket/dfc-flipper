#include "dfc_card_radio.h"

#include <furi.h>
#include <lib/nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <toolbox/bit_buffer.h>

#define TAG "DfcRadio"

struct DfcRadio {
    Nfc* nfc;
    const DfcRadioCard* handlers;
    void* card;
    BitBuffer* tx;
    bool sent;
};

void dfc_radio_send(DfcRadio* radio, const uint8_t* data, size_t bits) {
    if(bits == 0 || bits > DFC_RADIO_FRAME_MAX * 8) return;
    bit_buffer_copy_bits(radio->tx, data, bits);
    const NfcError error = nfc_listener_tx(radio->nfc, radio->tx);
    radio->sent = true;
    if(error != NfcErrorNone) FURI_LOG_W(TAG, "Tx error: %d", error);
}

// Readies the card for the next wake-up. A random UID may be a new one by then.
static bool arm(DfcRadio* radio) {
    DfcRadioIdentity identity;
    if(!radio->handlers->select(radio->card, &identity)) return false;
    return nfc_iso14443a_listener_set_col_res_data(
               radio->nfc, identity.uid, identity.uid_length, identity.atqa, identity.sak) ==
           NfcErrorNone;
}

static NfcCommand radio_callback(NfcEvent event, void* context) {
    DfcRadio* radio = context;
    if(event.type == NfcEventTypeFieldOff) {
        radio->handlers->field_off(radio->card);
        arm(radio);
        return NfcCommandSleep;
    }
    if(event.type != NfcEventTypeRxEnd) return NfcCommandContinue;

    radio->sent = false;
    const BitBuffer* rx = event.data.buffer;
    if(!radio->handlers->receive(
           radio->card, radio, bit_buffer_get_data(rx), bit_buffer_get_size(rx))) {
        arm(radio);
        return NfcCommandSleep;
    }
    // Without a reply the receiver has to be told to listen again.
    return radio->sent ? NfcCommandContinue : NfcCommandReset;
}

DfcRadio* dfc_radio_start(Nfc* nfc, const DfcRadioCard* handlers, void* card) {
    DfcRadio* radio = malloc(sizeof(DfcRadio));
    *radio = (DfcRadio){.nfc = nfc, .handlers = handlers, .card = card};
    radio->tx = bit_buffer_alloc(DFC_RADIO_FRAME_MAX);
    nfc_set_fdt_listen_fc(nfc, ISO14443_3A_FDT_LISTEN_FC);
    nfc_config(nfc, NfcModeListener, NfcTechIso14443a);
    const bool armed = arm(radio);
    // Started even so, because only a running worker can be stopped again.
    nfc_start(nfc, radio_callback, radio);
    if(armed) return radio;
    dfc_radio_stop(radio);
    return NULL;
}

void dfc_radio_stop(DfcRadio* radio) {
    nfc_stop(radio->nfc);
    bit_buffer_free(radio->tx);
    free(radio);
}
