/* Loads one bundled plugin and finds its entry point. */
#pragma once

#include <flipper_application/plugins/plugin_manager.h>

#include "dfc_card_catalog.h"

typedef struct {
    PluginManager* manager;
    const void* api;
} DfcPlugin;

// `name` is the file name without its extension.
DFC_SHORT_CALL DfcLoadStatus
    dfc_plugin_open(DfcPlugin* plugin, const char* name, const char* id, uint32_t version);
DFC_SHORT_CALL void dfc_plugin_close(DfcPlugin* plugin);
