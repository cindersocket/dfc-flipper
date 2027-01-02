#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SceneManagerEventTypeCustom,
    SceneManagerEventTypeBack,
    SceneManagerEventTypeTick,
} SceneManagerEventType;
typedef struct {
    SceneManagerEventType type;
    uint32_t event;
} SceneManagerEvent;
typedef struct SceneManager SceneManager;
typedef struct SceneManagerHandlers SceneManagerHandlers;
void scene_manager_next_scene(SceneManager* manager, uint32_t scene);
bool scene_manager_previous_scene(SceneManager* manager);
void scene_manager_set_scene_state(SceneManager* manager, uint32_t scene, uint32_t state);
uint32_t scene_manager_get_scene_state(const SceneManager* manager, uint32_t scene);
