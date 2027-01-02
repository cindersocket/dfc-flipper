/* Which files the app takes, and what to tell the user about the others.
 * Plain C without the firmware, so the host tests run it. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "dfc_card_status.h"
#include "dfc_file.h"

#ifndef DFC_SHORT_CALL
#if defined(__arm__) && defined(__GNUC__) && !defined(__clang__)
#define DFC_SHORT_CALL __attribute__((short_call))
#else
#define DFC_SHORT_CALL
#endif
#endif

typedef enum {
    DfcLoadOk,
    DfcLoadOpenFailed,
    DfcLoadMalformed,
    DfcLoadNewerVersion,
    DfcLoadUnknownCard,
    DfcLoadNotDesfire,
    DfcLoadUnsupportedFeature,
    DfcLoadUnsupportedAts,
    DfcLoadUnsupportedUid,
    DfcLoadTooLarge,
    DfcLoadOutOfMemory,
    DfcLoadPluginMissing,
} DfcLoadStatus;

typedef struct {
    const char* name; // As the menu shows it
    const char* file; // Below the app's assets
} DfcBlankCard;

// One build of the card code. A card passes between its plugins only.
typedef struct {
    const char* codec; // Reads and writes the card's file
    const char* engine; // Emulates the card
    const char* reader; // Reads a real card
} DfcCardBuild;

// The builds that may hold a card of `type`, the smallest first, `*count` of them.
// A file that one build calls unsupported is for the next one.
DFC_SHORT_CALL const DfcCardBuild* dfc_card_builds(uint8_t card_type, size_t* count);

// What the probe of a whole file, or of enough of it, means for the user.
DFC_SHORT_CALL DfcLoadStatus
    dfc_load_status_of_probe(DfcModelStatus status, const DfcFileInfo* info);
DFC_SHORT_CALL DfcLoadStatus dfc_load_status_of_card(DfcCardStatus status);

// Text for a dialog, a few short lines.
DFC_SHORT_CALL void dfc_load_error_message(
    DfcLoadStatus status,
    const DfcFileInfo* info,
    char* out,
    size_t capacity);

extern const DfcBlankCard dfc_blank_cards[];
extern const size_t dfc_blank_card_count;
