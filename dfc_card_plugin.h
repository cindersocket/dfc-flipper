/* What the app and its card plugins say to each other.
 *
 * A card lies in memory that the app owns. The core lays it out, and there is no
 * pointer in it. A codec plugin fills it from the octets of a .dfcb file and writes
 * it back to them. An engine plugin runs it. Neither needs the other loaded, so a
 * card costs the code of one of them at a time. `layout` says whether two plugins
 * mean the same by that memory.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <lib/nfc/nfc.h>

#include "dfc_build_config.h"
#if DFC_ENABLE_LOOPBACK
#include "dfc_loopback_line.h"
#endif

#define DFC_CARD_CODEC_ID          "dfc_card_codec"
#define DFC_CARD_CODEC_API_VERSION 2
#define DFC_CARD_PLUGIN_ID         "dfc_card"
// An engine with the development link has more in its table, and the app takes no
// other. The codec is the same in both.
#if DFC_ENABLE_LOOPBACK
#define DFC_CARD_PLUGIN_API_VERSION 0x202
#else
#define DFC_CARD_PLUGIN_API_VERSION 2
#endif

typedef enum {
    DfcCardOk,
    DfcCardMalformed,
    // The format version, card type or a feature is not one this build knows.
    DfcCardUnsupported,
    DfcCardCapacity,
    DfcCardOutOfMemory,
    // The answer to RATS names something this radio cannot do.
    DfcCardUnsupportedAts,
    DfcCardUnsupportedUid,
} DfcCardStatus;

typedef enum {
    DfcCardEventIdle, // The reader went away or let go of the card
    DfcCardEventAppSelected,
    DfcCardEventAuthenticated,
    DfcCardEventFileRequested,
    // From the plugin that reads a real card
    DfcCardEventReadDone,
    DfcCardEventReadFailed,
} DfcCardEvent;

// Called from the radio's thread.
typedef void (*DfcCardNotify)(void* context, DfcCardEvent event);

#define DFC_CARD_LINE_LENGTH 32
typedef struct {
    char uid[DFC_CARD_LINE_LENGTH];
    char summary[2][DFC_CARD_LINE_LENGTH];
} DfcCardDescription;

typedef struct {
    uint32_t count;
    uint32_t total_cycles;
    uint32_t max_cycles;
} DfcHardwareTiming;

typedef enum {
    DfcTimingReadPrepare,
    DfcTimingReadSend,
    DfcTimingContinuationPrepare,
    DfcTimingContinuationSend,
    DfcTimingCount,
} DfcTimingKind;

// Reads and writes .dfcb files.
typedef struct {
    // What this build means by the memory of a card. See DFC_MODEL_LAYOUT in the core.
    uint32_t layout;
    // Octets of memory that a card takes.
    size_t size;
    // Fills `card` from a .dfcb file. Nothing of `data` is kept.
    DfcCardStatus (*decode)(void* card, const uint8_t* data, size_t length);
    void (*describe)(const void* card, DfcCardDescription* description);
    // The card as it stands. With `out` NULL it only sets `*length`.
    DfcCardStatus (*encode)(const void* card, uint8_t* out, size_t capacity, size_t* length);
} DfcCardCodec;

typedef struct DfcRunningCard DfcRunningCard;

// Runs a card on the radio: as the card itself, or as the reader of a real one.
typedef struct {
    // `card` was filled by a codec of `layout` and stays the app's. It must not be
    // touched until `stop`. NULL on failure, with the reason in `*status`.
    DfcRunningCard* (*start)(
        void* card,
        uint32_t layout,
        Nfc* nfc,
        DfcCardNotify notify,
        void* context,
        DfcCardStatus* status);
    // Whether the card differs from what was decoded or last saved.
    bool (*stop)(DfcRunningCard* running);
    // DfcTimingCount entries, or NULL when the plugin keeps none.
    const DfcHardwareTiming* (*timings)(const DfcRunningCard* running);
#if DFC_ENABLE_LOOPBACK
    // The card as the development link drives it, while no radio runs it. NULL on
    // failure. `loopback_ops` take the handle that attach returns. Its `encode`
    // answers Unsupported, because that is the codec's work.
    const DfcLoopbackCardOps* loopback_ops;
    void* (*loopback_attach)(void* card, uint32_t layout, DfcCardStatus* status);
    void (*loopback_detach)(void* handle);
    void (*loopback_saved)(void* handle);
#endif
} DfcCardEngine;
