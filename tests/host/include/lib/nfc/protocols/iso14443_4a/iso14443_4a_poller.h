#pragma once

#include <lib/nfc/nfc.h>

typedef struct Iso14443_4aPoller Iso14443_4aPoller;
typedef struct Iso14443_4aData Iso14443_4aData;
typedef enum {
    Iso14443_4aErrorNone,
    Iso14443_4aErrorProtocol
} Iso14443_4aError;
typedef enum {
    Iso14443_4aPollerEventTypeError,
    Iso14443_4aPollerEventTypeReady
} Iso14443_4aPollerEventType;
typedef struct {
    Iso14443_4aError error;
} Iso14443_4aPollerEventData;
typedef struct {
    Iso14443_4aPollerEventType type;
    Iso14443_4aPollerEventData* data;
} Iso14443_4aPollerEvent;

Iso14443_4aError
    iso14443_4a_poller_send_block(Iso14443_4aPoller* poller, const BitBuffer* tx, BitBuffer* rx);
const uint8_t* iso14443_4a_get_uid(const Iso14443_4aData* data, size_t* length);
