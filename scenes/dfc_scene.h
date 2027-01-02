#pragma once

#include <gui/scene_manager.h>

// Generate scene id and total number
#define ADD_SCENE(prefix, name, id, event_fn, exit_fn) DfcScene##id,
typedef enum {
#include "dfc_scene_config.h"
    DfcSceneNum,
} DfcScene;
#undef ADD_SCENE

extern const SceneManagerHandlers dfc_scene_handlers;

// Generate scene on_enter handlers declaration (one per scene)
#define ADD_SCENE(prefix, name, id, event_fn, exit_fn) \
    void prefix##_scene_##name##_on_enter(void*);
#include "dfc_scene_config.h"
#undef ADD_SCENE

// Unique scene on_event handlers (save_success and delete_success share timed_popup)
bool dfc_scene_main_menu_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_blank_card_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_emulate_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_read_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_file_select_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_saved_menu_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_read_success_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_save_name_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_mutation_save_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_about_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_delete_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_read_error_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_info_on_event(void* context, SceneManagerEvent event);
bool dfc_scene_timed_popup_on_event(void* context, SceneManagerEvent event);

// Unique scene on_exit handlers (submenu/widget scenes share dfc_submenu_leave/dfc_widget_leave)
void dfc_scene_emulate_on_exit(void* context);
void dfc_scene_read_on_exit(void* context);
void dfc_scene_file_select_on_exit(void* context);
void dfc_scene_save_name_on_exit(void* context);
void dfc_scene_about_on_exit(void* context);
void dfc_scene_popup_on_exit(void* context);
void dfc_scene_submenu_popup_on_exit(void* context);
