#include "dfc_card_radio.h"
#include "../dfc_memory.h"

#include <furi.h>
#if defined(__arm__)
#include <furi_hal_nfc.h>
#endif
#include <lib/nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <toolbox/bit_buffer.h>

struct DfcRadio {
    Nfc* nfc;
    const DfcRadioCard* handlers;
    void* card;
#if !defined(__arm__)
    BitBuffer* tx;
#endif
    bool sent;
};

void dfc_radio_send(DfcRadio* radio, const uint8_t* data, size_t bits) {
    if(bits == 0 || bits > DFC_RADIO_FRAME_MAX * 8) return;
#if defined(__arm__)
    // Equivalent to nfc_listener_tx() without a 256 B BitBuffer copy on the
    // RF hot path or its ~320 B heap allocation during emulation.
    while(furi_hal_nfc_timer_block_tx_is_running()) {
    }
    radio->sent = furi_hal_nfc_listener_tx(data, bits) == FuriHalNfcErrorNone;
#else
    bit_buffer_copy_bits(radio->tx, data, bits);
    radio->sent = nfc_listener_tx(radio->nfc, radio->tx) == NfcErrorNone;
#endif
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
    DfcRadio* radio = dfc_try_alloc(sizeof(DfcRadio));
    if(!radio) return NULL;
    *radio = (DfcRadio){.nfc = nfc, .handlers = handlers, .card = card};
#if !defined(__arm__)
    if(memmgr_heap_get_max_free_block() < 1024u) {
        free(radio);
        return NULL;
    }
    radio->tx = bit_buffer_alloc(DFC_RADIO_FRAME_MAX);
#endif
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
#if !defined(__arm__)
    bit_buffer_free(radio->tx);
#endif
    free(radio);
}
