#include "../dfc_i.h"

enum SubmenuIndex {
    SubmenuIndexUpdate,
    SubmenuIndexSaveCopy,
    SubmenuIndexSave,
    SubmenuIndexDiscard,
};

static void dfc_scene_mutation_save_submenu_callback(void* context, uint32_t index) {
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, index);
}

// Back to where the card came from, as it was before.
static void dfc_scene_mutation_save_discard(Dfc* dfc) {
    SceneManager* manager = dfc->scene_manager;
    const FuriString* path = dfc_credential_storage_load_path();
    char message[64];
    bool found;
    if(furi_string_empty(path)) {
        found = scene_manager_search_and_switch_to_previous_scene(manager, DfcSceneBlankCard);
    } else {
        // Free Submenu before dfc_load_card() loads a codec or text-import plugin.
        popup_reset(dfc->popup);
        popup_set_header(dfc->popup, "Loading...", 64, 32, AlignCenter, AlignCenter);
        view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
        dfc_submenu_leave(dfc);
        if(dfc_load_card(dfc, furi_string_get_cstr(path), message, sizeof(message))) {
            found = scene_manager_search_and_switch_to_previous_scene(manager, DfcSceneSavedMenu);
        } else {
            dfc_credential_storage_show_error(message);
            found = scene_manager_search_and_switch_to_previous_scene(manager, DfcSceneMainMenu);
        }
    }
    // Started on a card from the command line, there is no menu to go back to.
    if(!found) view_dispatcher_stop(dfc->view_dispatcher);
}

static void dfc_scene_mutation_save_populate(Dfc* dfc) {
    Submenu* submenu = dfc_submenu_take(dfc);

    if(!furi_string_empty(dfc_credential_storage_load_path())) {
        submenu_add_item(
            submenu,
            "Update File",
            SubmenuIndexUpdate,
            dfc_scene_mutation_save_submenu_callback,
            dfc);
        submenu_add_item(
            submenu,
            "Save Copy",
            SubmenuIndexSaveCopy,
            dfc_scene_mutation_save_submenu_callback,
            dfc);
    } else {
        submenu_add_item(
            submenu, "Save", SubmenuIndexSave, dfc_scene_mutation_save_submenu_callback, dfc);
    }

    submenu_add_item(
        submenu, "Discard", SubmenuIndexDiscard, dfc_scene_mutation_save_submenu_callback, dfc);

    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(dfc->scene_manager, DfcSceneMutationSave));
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewMenu);
}

void dfc_scene_mutation_save_on_enter(void* context) {
    dfc_scene_mutation_save_populate(context);
}

bool dfc_scene_mutation_save_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        scene_manager_set_scene_state(dfc->scene_manager, DfcSceneMutationSave, event.event);
        if(event.event == SubmenuIndexUpdate) {
            // Free Submenu before dfc_save_card() loads the codec and text-export plugins.
            popup_reset(dfc->popup);
            popup_set_header(dfc->popup, "Saving...", 64, 32, AlignCenter, AlignCenter);
            view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
            dfc_submenu_leave(dfc);
            // After an error, which was shown, the choice is open again.
            if(dfc_save_card(dfc, NULL)) {
                scene_manager_next_scene(dfc->scene_manager, DfcSceneSaveSuccess);
            } else {
                popup_reset(dfc->popup);
                dfc_scene_mutation_save_populate(dfc);
            }
            consumed = true;
        } else if(event.event == SubmenuIndexSaveCopy || event.event == SubmenuIndexSave) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneSaveName);
            consumed = true;
        } else if(event.event == SubmenuIndexDiscard) {
            dfc_scene_mutation_save_discard(dfc);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        consumed = scene_manager_previous_scene(dfc->scene_manager);
    }

    return consumed;
}

void dfc_scene_mutation_save_on_exit(void* context) {
    Dfc* dfc = context;
    dfc_submenu_leave(dfc);
    popup_reset(dfc->popup);
}
