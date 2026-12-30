#include "dfc_plugin_loader.h"

#include <furi.h>
#include <furi/core/memmgr.h>
#include <loader/firmware_api/firmware_api.h>
#include <storage/storage.h>

#define TAG "DfcPlugin"

void dfc_plugin_close(DfcPlugin* plugin) {
    if(plugin->manager) plugin_manager_free(plugin->manager);
    *plugin = (DfcPlugin){0};
}

static bool plugin_exists(const char* path) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    const bool exists = storage_file_exists(storage, path);
    furi_record_close(RECORD_STORAGE);
    return exists;
}

DfcLoadStatus
    dfc_plugin_open(DfcPlugin* plugin, const char* name, const char* id, uint32_t version) {
    *plugin = (DfcPlugin){0};
    FuriString* path = furi_string_alloc_printf("%s/%s.fal", APP_ASSETS_PATH("plugins"), name);
    DfcLoadStatus status = DfcLoadPluginMissing;
    if(plugin_exists(furi_string_get_cstr(path))) {
        plugin->manager = plugin_manager_alloc(id, version, firmware_api_interface);
        const PluginManagerError error =
            plugin_manager_load_single(plugin->manager, furi_string_get_cstr(path));
        if(error == PluginManagerErrorNone) {
            plugin->api = plugin_manager_get_ep(plugin->manager, 0);
            status = DfcLoadOk;
        } else {
            // A plugin of another app version counts as missing.
            if(error == PluginManagerErrorLoaderError) status = DfcLoadOutOfMemory;
            FURI_LOG_E(
                TAG,
                "%s: error %u, free %u, largest %u",
                name,
                (unsigned)error,
                (unsigned)memmgr_get_free_heap(),
                (unsigned)memmgr_heap_get_max_free_block());
            dfc_plugin_close(plugin);
        }
    }
    furi_string_free(path);
    return status;
}
