#pragma once
#include <flipper_application/flipper_application.h>
typedef struct PluginManager PluginManager;
typedef struct ElfApiInterface ElfApiInterface;
typedef enum {
    PluginManagerErrorNone,
    PluginManagerErrorLoaderError,
    PluginManagerErrorApplicationIdMismatch,
    PluginManagerErrorAPIVersionMismatch,
} PluginManagerError;
PluginManager* plugin_manager_alloc(const char* id, uint32_t version, const ElfApiInterface* api);
void plugin_manager_free(PluginManager* manager);
PluginManagerError plugin_manager_load_single(PluginManager* manager, const char* path);
const void* plugin_manager_get_ep(PluginManager* manager, uint32_t index);
