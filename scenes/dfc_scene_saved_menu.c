#include "../dfc_i.h"

// The menu of the open card, whether it came from a file or is a new one.
enum SubmenuIndex {
    SubmenuIndexEmulate,
    SubmenuIndexRead,
    SubmenuIndexSave,
    SubmenuIndexInfo,
    SubmenuIndexDelete,
};

void dfc_scene_saved_menu_submenu_callback(void* context, uint32_t index) {
    Dfc* dfc = context;

    view_dispatcher_send_custom_event(dfc->view_dispatcher, index);
}

void dfc_scene_saved_menu_on_enter(void* context) {
    Dfc* dfc = context;
    Submenu* submenu = dfc->submenu;
    const bool has_file = !furi_string_empty(dfc_credential_storage_load_path());

    submenu_add_item(
        submenu, "NFC Emulate", SubmenuIndexEmulate, dfc_scene_saved_menu_submenu_callback, dfc);
    // Fills this card from a real one that its keys open.
    submenu_add_item(
        submenu, "Read Card", SubmenuIndexRead, dfc_scene_saved_menu_submenu_callback, dfc);
    submenu_add_item(
        submenu,
        has_file ? "Save Copy" : "Save",
        SubmenuIndexSave,
        dfc_scene_saved_menu_submenu_callback,
        dfc);
    submenu_add_item(
        submenu, "Info", SubmenuIndexInfo, dfc_scene_saved_menu_submenu_callback, dfc);
    if(has_file)
        submenu_add_item(
            submenu, "Delete", SubmenuIndexDelete, dfc_scene_saved_menu_submenu_callback, dfc);

    submenu_set_selected_item(
        dfc->submenu, scene_manager_get_scene_state(dfc->scene_manager, DfcSceneSavedMenu));

    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewMenu);
}

bool dfc_scene_saved_menu_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        scene_manager_set_scene_state(dfc->scene_manager, DfcSceneSavedMenu, event.event);

        if(event.event == SubmenuIndexEmulate) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneEmulate);
            consumed = true;
        } else if(event.event == SubmenuIndexRead) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneRead);
            consumed = true;
        } else if(event.event == SubmenuIndexSave) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneSaveName);
            consumed = true;
        } else if(event.event == SubmenuIndexInfo) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneInfo);
            consumed = true;
        } else if(event.event == SubmenuIndexDelete) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneDelete);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        // Back goes one step, to the list this card was chosen from. Falling
        // through to the default handling does that; jumping to the main menu here
        // skipped the list, so it could only be reached by starting again.
        dfc_card_host_close(&dfc->card);
    }

    return consumed;
}

void dfc_scene_saved_menu_on_exit(void* context) {
    Dfc* dfc = context;

    submenu_reset(dfc->submenu);
}
