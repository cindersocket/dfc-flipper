#include "../dfc_i.h"

#define TAG "SceneMainMenu"

enum SubmenuIndex {
    SubmenuIndexCredentialType,
    SubmenuIndexLoad,
    SubmenuIndexAbout,
};

void dfc_scene_main_menu_submenu_callback(void* context, uint32_t index) {
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, index);
}

void dfc_scene_main_menu_on_enter(void* context) {
    Dfc* dfc = context;
    // Defensively release any card still held when returning to the main menu
    // (e.g. after a failed Delete or SaveSuccess) before allocating Submenu or
    // entering FileBrowser/About.
    dfc_card_host_close(&dfc->card);
    Submenu* submenu = dfc_submenu_take(dfc);

    submenu_add_item(
        submenu,
        "Credential Type",
        SubmenuIndexCredentialType,
        dfc_scene_main_menu_submenu_callback,
        dfc);
    submenu_add_item(submenu, "Load", SubmenuIndexLoad, dfc_scene_main_menu_submenu_callback, dfc);
    submenu_add_item(
        submenu, "About", SubmenuIndexAbout, dfc_scene_main_menu_submenu_callback, dfc);

    submenu_set_selected_item(
        dfc->submenu, scene_manager_get_scene_state(dfc->scene_manager, DfcSceneMainMenu));

    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewMenu);
}

bool dfc_scene_main_menu_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubmenuIndexLoad) {
            scene_manager_set_scene_state(dfc->scene_manager, DfcSceneMainMenu, SubmenuIndexLoad);
            scene_manager_next_scene(dfc->scene_manager, DfcSceneFileSelect);
            consumed = true;
        } else if(event.event == SubmenuIndexCredentialType) {
            scene_manager_set_scene_state(
                dfc->scene_manager, DfcSceneMainMenu, SubmenuIndexCredentialType);
            scene_manager_next_scene(dfc->scene_manager, DfcSceneBlankCard);
            consumed = true;
        } else if(event.event == SubmenuIndexAbout) {
            scene_manager_set_scene_state(dfc->scene_manager, DfcSceneMainMenu, SubmenuIndexAbout);
            scene_manager_next_scene(dfc->scene_manager, DfcSceneAbout);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        while(scene_manager_previous_scene(dfc->scene_manager))
            ;
    }

    return consumed;
}

void dfc_scene_main_menu_on_exit(void* context) {
    dfc_submenu_leave(context);
}
