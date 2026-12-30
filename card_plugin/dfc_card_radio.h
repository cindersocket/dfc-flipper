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

// The longest frame in either direction, CRC included.
#define DFC_RADIO_FRAME_MAX 256

typedef struct {
    uint8_t uid[10];
    uint8_t uid_length;
    uint8_t atqa[2]; // In transmission order
    uint8_t sak;
} DfcRadioIdentity;

typedef struct DfcRadio DfcRadio;

typedef struct {
    void (*field_off)(void* card);
    // Brings the card to the selected state, and says how to answer until then.
    bool (*select)(void* card, DfcRadioIdentity* identity);
    // Handles one frame and may send one reply. False once the card waits to be
    // woken again.
    bool (*receive)(void* card, DfcRadio* radio, const uint8_t* data, size_t bits);
} DfcRadioCard;

DfcRadio* dfc_radio_start(Nfc* nfc, const DfcRadioCard* handlers, void* card);
void dfc_radio_stop(DfcRadio* radio);

void dfc_radio_send(DfcRadio* radio, const uint8_t* data, size_t bits);
