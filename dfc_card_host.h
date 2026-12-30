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
    DfcRunningCard* running;
    void* attached;
    DfcFileInfo info;
    DfcCardDescription description;
    DfcHardwareTiming timings[DfcTimingCount]; // Of the last run
    bool timed;
    bool unsaved; // A reader changed the card, or a save of it failed
} DfcCardHost;

// Takes over `data`, a .dfcb file, whatever the outcome, and frees it. Closes the
// card that was open before.
DfcLoadStatus
    dfc_card_host_open(DfcCardHost* host, uint8_t* data, size_t length, const DfcFileInfo* info);
void dfc_card_host_close(DfcCardHost* host);

// Emulates the card. The radio must outlive the run.
DfcLoadStatus
    dfc_card_host_start(DfcCardHost* host, Nfc* nfc, DfcCardNotify notify, void* context);
// Reads a real card into the open one, which names the application and has its keys.
DfcLoadStatus dfc_card_host_read(DfcCardHost* host, Nfc* nfc, DfcCardNotify notify, void* context);
void dfc_card_host_stop(DfcCardHost* host);
// Sets the description anew, after a read.
DfcLoadStatus dfc_card_host_describe(DfcCardHost* host);

// Whether the card differs from its file. The card must be stopped.
bool dfc_card_host_changed(const DfcCardHost* host);
// The card as it stands, in a buffer the caller frees with dfc_discard. The card
// must be stopped.
DfcLoadStatus dfc_card_host_encode(const DfcCardHost* host, uint8_t** data, size_t* length);

// DfcTimingCount entries of the last run, or NULL.
const DfcHardwareTiming* dfc_card_host_timings(const DfcCardHost* host);

#if DFC_ENABLE_LOOPBACK
// Lets the development link drive the card. The handle is for `*ops`. NULL on
// failure, with the reason in `*status`.
void* dfc_card_host_attach(
    DfcCardHost* host,
    const DfcLoopbackCardOps** ops,
    DfcLoadStatus* status);
void dfc_card_host_detach(DfcCardHost* host);
// Call after the attached card was saved.
void dfc_card_host_saved(DfcCardHost* host);
#endif
