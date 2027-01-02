#include "../dfc_i.h"

void dfc_scene_info_on_enter(void* context) {
    Dfc* dfc = context;
    dfc_scene_card_description_show(dfc, dfc_widget_take(dfc), "Info");
}

bool dfc_scene_info_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == GuiButtonTypeLeft) {
            consumed = scene_manager_previous_scene(dfc->scene_manager);
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        consumed = scene_manager_previous_scene(dfc->scene_manager);
    }
    return consumed;
}
