#include "dfc_scene.h"

#include <furi.h>

// Navigation trace. Each scene entry logs a unique marker ("scene <Id>") so a
// serial log reconstructs the exact path through the UI, which an automated run
// can watch to follow where the app is. The markers are generated from the same
// scene table as the handlers, so every scene is covered with no per-scene edit
// and a new scene is traced the moment it is added. None of this runs in a radio
// callback, so it never touches the ISO-DEP timing budget.
//
// Off by default: it is debug instrumentation, and the markers' strings do not
// fit the tight FAP heap alongside everything else. Build with DFC_LOG_NAV=1
// (e.g. the end-to-end test build) to turn it on.
#ifndef DFC_LOG_NAV
#define DFC_LOG_NAV 0
#endif

#if DFC_LOG_NAV
#define DFC_NAV_TAG "DfcNav"

// Wrap each generated on_enter handler so entering the scene logs its marker
// first, then runs the real handler unchanged.
#define ADD_SCENE(prefix, name, id)                             \
    static void dfc_scene_enter_trace_##name(void* context) {   \
        FURI_LOG_I(DFC_NAV_TAG, "scene " #id);                  \
        prefix##_scene_##name##_on_enter(context);              \
    }
#include "dfc_scene_config.h"
#undef ADD_SCENE

#define ADD_SCENE(prefix, name, id) dfc_scene_enter_trace_##name,
void (*const dfc_on_enter_handlers[])(void*) = {
#include "dfc_scene_config.h"
};
#undef ADD_SCENE
#else
// Generate scene on_enter handlers array
#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_enter,
void (*const dfc_on_enter_handlers[])(void*) = {
#include "dfc_scene_config.h"
};
#undef ADD_SCENE
#endif

// Generate scene on_event handlers array
#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_event,
bool (*const dfc_on_event_handlers[])(void* context, SceneManagerEvent event) = {
#include "dfc_scene_config.h"
};
#undef ADD_SCENE

// Generate scene on_exit handlers array
#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_exit,
void (*const dfc_on_exit_handlers[])(void* context) = {
#include "dfc_scene_config.h"
};
#undef ADD_SCENE

// Initialize scene handlers configuration structure
const SceneManagerHandlers dfc_scene_handlers = {
    .on_enter_handlers = dfc_on_enter_handlers,
    .on_event_handlers = dfc_on_event_handlers,
    .on_exit_handlers = dfc_on_exit_handlers,
    .scene_num = DfcSceneNum,
};
