#include "dfc_card_host.h"
#include "dfc_memory.h"

#include <furi.h>

static const DfcCardEngine* engine_of(const DfcCardHost* host) {
    return host->engine.api;
}

static DfcLoadStatus codec_open(const DfcCardBuild* build, DfcPlugin* plugin) {
    return dfc_plugin_open(plugin, build->codec, DFC_CARD_CODEC_ID, DFC_CARD_CODEC_API_VERSION);
}

static void discard_card(DfcCardHost* host) {
    dfc_discard(host->card, host->size);
    host->card = NULL;
}

// Fills the card with one build's codec, which is unloaded again.
static DfcLoadStatus
    decode(DfcCardHost* host, const DfcCardBuild* build, const uint8_t* data, size_t length) {
    DfcPlugin plugin;
    const DfcLoadStatus loaded = codec_open(build, &plugin);
    if(loaded != DfcLoadOk) return loaded;
    const DfcCardCodec* codec = plugin.api;
    host->build = build;
    host->size = codec->size;
    host->layout = codec->layout;
    host->card = dfc_try_alloc(host->size);
    DfcCardStatus status = DfcCardOutOfMemory;
    if(host->card) status = codec->decode(host->card, data, length);
    if(status == DfcCardOk)
        codec->describe(host->card, &host->description);
    else
        discard_card(host);
    dfc_plugin_close(&plugin);
    return dfc_load_status_of_card(status);
}

DfcLoadStatus
    dfc_card_host_open(DfcCardHost* host, uint8_t* data, size_t length, const DfcFileInfo* info) {
    dfc_card_host_close(host);
    size_t count;
    const DfcCardBuild* builds = dfc_card_builds(info->card_type, &count);
    DfcLoadStatus status = DfcLoadUnsupportedFeature;
    for(size_t i = 0; i < count && status == DfcLoadUnsupportedFeature; i++) {
        const DfcLoadStatus tried = decode(host, &builds[i], data, length);
        // A larger build that was left out is no reason to call the file anything
        // but unsupported.
        if(i == 0 || tried != DfcLoadPluginMissing) status = tried;
    }
    dfc_discard(data, length);
    if(status != DfcLoadOk) {
        memset(host, 0, sizeof(*host));
        return status;
    }
    host->info = *info;
    // Made behind the codec, which is gone now.
    host->card = dfc_settle(host->card, host->size);
    return DfcLoadOk;
}

void dfc_card_host_close(DfcCardHost* host) {
#if DFC_ENABLE_LOOPBACK
    dfc_card_host_detach(host);
#endif
    dfc_card_host_stop(host, false);
    discard_card(host);
    free(host->timings);
    memset(host, 0, sizeof(*host));
}

static DfcLoadStatus
    run(DfcCardHost* host, const char* plugin, DfcCardNotify notify, void* context) {
#if DFC_ENABLE_LOOPBACK
    furi_assert(!host->running && !host->attached);
#else
    furi_assert(!host->running);
#endif
    furi_assert(!host->nfc);
    if(!host->card) return DfcLoadOpenFailed;
    if(!plugin) return DfcLoadUnsupportedFeature;
    // Open the plugin BEFORE allocating the ~9 KB Nfc worker so the ELF loader's
    // transient tables see the full contiguous heap (strict LIFO on stop).
    DfcLoadStatus status =
        dfc_plugin_open(&host->engine, plugin, DFC_CARD_PLUGIN_ID, DFC_CARD_PLUGIN_API_VERSION);
    if(status != DfcLoadOk) return status;
    if(memmgr_heap_get_max_free_block() >= 10u * 1024u) host->nfc = nfc_alloc();
    if(!host->nfc) {
        dfc_plugin_close(&host->engine);
        return DfcLoadOutOfMemory;
    }
    DfcCardStatus card_status = DfcCardMalformed;
    host->running =
        engine_of(host)->start(host->card, host->layout, host->nfc, notify, context, &card_status);
    if(host->running) return DfcLoadOk;
    nfc_free(host->nfc);
    host->nfc = NULL;
    dfc_plugin_close(&host->engine);
    return dfc_load_status_of_card(card_status);
}

DfcLoadStatus dfc_card_host_start(DfcCardHost* host, DfcCardNotify notify, void* context) {
    return run(host, host->build ? host->build->engine : NULL, notify, context);
}

DfcLoadStatus dfc_card_host_read(DfcCardHost* host, DfcCardNotify notify, void* context) {
    return run(host, host->build ? host->build->reader : NULL, notify, context);
}

void dfc_card_host_stop(DfcCardHost* host, bool keep_timings) {
    if(!host->running) return;
    if(keep_timings) {
        const DfcHardwareTiming* timings = engine_of(host)->timings(host->running);
        if(timings) {
            if(!host->timings)
                host->timings = dfc_try_alloc(sizeof(*host->timings) * DfcTimingCount);
            if(host->timings)
                memcpy(host->timings, timings, sizeof(*host->timings) * DfcTimingCount);
        } else {
            free(host->timings);
            host->timings = NULL;
        }
    }
    if(engine_of(host)->stop(host->running)) host->unsaved = true;
    host->running = NULL;
    if(host->nfc) {
        nfc_free(host->nfc);
        host->nfc = NULL;
    }
    dfc_plugin_close(&host->engine);
}

DfcLoadStatus dfc_card_host_describe(DfcCardHost* host) {
    furi_assert(!host->running);
    if(!host->card) return DfcLoadOpenFailed;
    DfcPlugin plugin;
    const DfcLoadStatus status = codec_open(host->build, &plugin);
    if(status != DfcLoadOk) return status;
    ((const DfcCardCodec*)plugin.api)->describe(host->card, &host->description);
    dfc_plugin_close(&plugin);
    return DfcLoadOk;
}

bool dfc_card_host_changed(const DfcCardHost* host) {
    return host->card && host->unsaved;
}

DfcLoadStatus dfc_card_host_encode(const DfcCardHost* host, uint8_t** data, size_t* length) {
    *data = NULL;
    furi_assert(!host->running);
    if(!host->card) return DfcLoadOpenFailed;
    DfcPlugin plugin;
    const DfcLoadStatus loaded = codec_open(host->build, &plugin);
    if(loaded != DfcLoadOk) return loaded;
    const DfcCardCodec* codec = plugin.api;
    size_t capacity = 0;
    DfcCardStatus status = codec->layout == host->layout ?
                               codec->encode(host->card, NULL, 0, &capacity) :
                               DfcCardUnsupported;
    if(status == DfcCardOk) {
        *data = dfc_try_alloc(capacity);
        status = *data ? codec->encode(host->card, *data, capacity, length) : DfcCardOutOfMemory;
    }
    dfc_plugin_close(&plugin);
    if(status == DfcCardOk) return DfcLoadOk;
    dfc_discard(*data, capacity);
    *data = NULL;
    return dfc_load_status_of_card(status);
}

const DfcHardwareTiming* dfc_card_host_timings(const DfcCardHost* host) {
    return host->timings;
}

#if DFC_ENABLE_LOOPBACK
void* dfc_card_host_attach(
    DfcCardHost* host,
    const DfcLoopbackCardOps** ops,
    DfcLoadStatus* status) {
    furi_assert(!host->running && !host->attached);
    *status = host->card ? dfc_plugin_open(
                               &host->engine,
                               host->build->engine,
                               DFC_CARD_PLUGIN_ID,
                               DFC_CARD_PLUGIN_API_VERSION) :
                           DfcLoadOpenFailed;
    if(*status != DfcLoadOk) return NULL;
    DfcCardStatus card_status = DfcCardMalformed;
    host->attached = engine_of(host)->loopback_attach(host->card, host->layout, &card_status);
    *status = dfc_load_status_of_card(card_status);
    if(host->attached)
        *ops = engine_of(host)->loopback_ops;
    else
        dfc_plugin_close(&host->engine);
    return host->attached;
}

void dfc_card_host_detach(DfcCardHost* host) {
    if(!host->attached) return;
    engine_of(host)->loopback_detach(host->attached);
    host->attached = NULL;
    dfc_plugin_close(&host->engine);
}

void dfc_card_host_saved(DfcCardHost* host) {
    if(host->attached) engine_of(host)->loopback_saved(host->attached);
    host->unsaved = false;
}
#endif
