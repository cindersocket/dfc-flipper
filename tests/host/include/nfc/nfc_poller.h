#pragma once

#include <lib/nfc/nfc.h>

typedef struct NfcPoller NfcPoller;
typedef enum {
    NfcProtocolIso14443_4a
} NfcProtocol;
typedef struct {
    NfcProtocol protocol;
    void* instance;
    void* event_data;
} NfcGenericEvent;
typedef NfcCommand (*NfcGenericCallback)(NfcGenericEvent event, void* context);

NfcPoller* nfc_poller_alloc(Nfc* nfc, NfcProtocol protocol);
void nfc_poller_free(NfcPoller* poller);
void nfc_poller_start(NfcPoller* poller, NfcGenericCallback callback, void* context);
void nfc_poller_stop(NfcPoller* poller);
const void* nfc_poller_get_data(const NfcPoller* poller);
