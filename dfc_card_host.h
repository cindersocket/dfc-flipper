/* The open card: its memory, and the plugins that fill, run and write it. */
#pragma once

#include "dfc_card_plugin.h"
#include "dfc_plugin_loader.h"

typedef struct {
    void* card; // As the codec of `build` laid it out
    size_t size;
    uint32_t layout;
    const DfcCardBuild* build;
    DfcPlugin engine; // Loaded only while it runs or drives the card
    Nfc* nfc; // Taken after the plugin loads and freed before it unloads (LIFO)
    DfcRunningCard* running;
#if DFC_ENABLE_LOOPBACK
    void* attached;
#endif
    DfcHardwareTiming* timings; // Populated only in hardware test mode
    DfcFileInfo info;
    DfcCardDescription description;
    bool unsaved; // A reader changed the card, or a save of it failed
} DfcCardHost;

// Takes over `data`, a .dfcb file, whatever the outcome, and frees it. Closes the
// card that was open before.
DFC_SHORT_CALL DfcLoadStatus
    dfc_card_host_open(DfcCardHost* host, uint8_t* data, size_t length, const DfcFileInfo* info);
DFC_SHORT_CALL void dfc_card_host_close(DfcCardHost* host);

// Emulates the card.
DFC_SHORT_CALL DfcLoadStatus
    dfc_card_host_start(DfcCardHost* host, DfcCardNotify notify, void* context);
// Reads a real card into the open one, which names the application and has its keys.
DFC_SHORT_CALL DfcLoadStatus
    dfc_card_host_read(DfcCardHost* host, DfcCardNotify notify, void* context);
DFC_SHORT_CALL void dfc_card_host_stop(DfcCardHost* host, bool keep_timings);
// Sets the description anew, after a read.
DFC_SHORT_CALL DfcLoadStatus dfc_card_host_describe(DfcCardHost* host);

// Whether the card differs from its file. The card must be stopped.
DFC_SHORT_CALL bool dfc_card_host_changed(const DfcCardHost* host);
// The card as it stands, in a buffer the caller frees with dfc_discard. The card
// must be stopped.
DFC_SHORT_CALL DfcLoadStatus
    dfc_card_host_encode(const DfcCardHost* host, uint8_t** data, size_t* length);

// DfcTimingCount entries of the last run, or NULL.
DFC_SHORT_CALL const DfcHardwareTiming* dfc_card_host_timings(const DfcCardHost* host);

#if DFC_ENABLE_LOOPBACK
// Lets the development link drive the card. The handle is for `*ops`. NULL on
// failure, with the reason in `*status`.
DFC_SHORT_CALL void*
    dfc_card_host_attach(DfcCardHost* host, const DfcLoopbackCardOps** ops, DfcLoadStatus* status);
DFC_SHORT_CALL void dfc_card_host_detach(DfcCardHost* host);
// Call after the attached card was saved.
DFC_SHORT_CALL void dfc_card_host_saved(DfcCardHost* host);
#endif
