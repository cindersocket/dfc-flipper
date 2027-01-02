/* The radio below the card.
 *
 * The hardware answers wake-up and anticollision. From there on a card sees the
 * frames as they are on air, CRC included, and frames its own replies. The radio
 * does not report the parity of received frames.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <lib/nfc/nfc.h>
#if !defined(__arm__)
#include <toolbox/bit_buffer.h>
#endif

// The longest frame in either direction, CRC included.
#define DFC_RADIO_FRAME_MAX 256

typedef struct {
    uint8_t uid[10];
    uint8_t uid_length;
    uint8_t atqa[2]; // In transmission order
    uint8_t sak;
} DfcRadioIdentity;

typedef struct DfcRadio {
    Nfc* nfc;
    void* card;
#if !defined(__arm__)
    BitBuffer* tx;
#endif
    bool sent;
    bool running;
} DfcRadio;

// Implemented by the card engine using this radio transport.
void dfc_radio_card_field_off(void* card);
// Brings the card to the selected state, and says how to answer until then.
bool dfc_radio_card_select(void* card, DfcRadioIdentity* identity);
// Handles one frame and may send one reply. False once the card waits to be
// woken again.
bool dfc_radio_card_receive(void* card, DfcRadio* radio, const uint8_t* data, size_t bits);

bool dfc_radio_start(DfcRadio* radio, Nfc* nfc, void* card);
void dfc_radio_stop(DfcRadio* radio);

void dfc_radio_send(DfcRadio* radio, const uint8_t* data, size_t bits);
