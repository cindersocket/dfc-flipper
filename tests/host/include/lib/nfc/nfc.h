#pragma once

#include <toolbox/bit_buffer.h>

typedef struct Nfc Nfc;
typedef enum {
    NfcErrorNone
} NfcError;
typedef enum {
    NfcCommandContinue,
    NfcCommandReset,
    NfcCommandStop,
    NfcCommandSleep
} NfcCommand;
typedef enum {
    NfcEventTypeRxEnd,
    NfcEventTypeFieldOff
} NfcEventType;
typedef enum {
    NfcModeListener
} NfcMode;
typedef enum {
    NfcTechIso14443a
} NfcTech;

typedef struct {
    NfcEventType type;
    union {
        BitBuffer* buffer;
    } data;
} NfcEvent;

typedef NfcCommand (*NfcEventCallback)(NfcEvent event, void* context);

Nfc* nfc_alloc(void);
void nfc_free(Nfc* nfc);
void nfc_config(Nfc* nfc, NfcMode mode, NfcTech tech);
void nfc_set_fdt_listen_fc(Nfc* nfc, uint32_t fdt);
void nfc_start(Nfc* nfc, NfcEventCallback callback, void* context);
void nfc_stop(Nfc* nfc);
NfcError nfc_listener_tx(Nfc* nfc, const BitBuffer* buffer);
NfcError nfc_iso14443a_listener_tx_custom_parity(Nfc* nfc, const BitBuffer* buffer);
NfcError nfc_iso14443a_listener_set_col_res_data(
    Nfc* nfc,
    uint8_t* uid,
    uint8_t uid_length,
    uint8_t* atqa,
    uint8_t sak);
