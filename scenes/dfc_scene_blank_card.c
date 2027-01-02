#include "../dfc_i.h"
#include <storage/storage.h>

static void dfc_scene_blank_card_submenu_callback(void* context, uint32_t index) {
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, index);
}

static void dfc_scene_blank_card_populate(Dfc* dfc) {
    Submenu* submenu = dfc_submenu_take(dfc);
    submenu_set_header(submenu, "Credential Type");
    for(size_t i = 0; i < dfc_blank_card_count; i++)
        submenu_add_item(
            submenu, dfc_blank_cards[i].name, i, dfc_scene_blank_card_submenu_callback, dfc);
    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(dfc->scene_manager, DfcSceneBlankCard));
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewMenu);
}

void dfc_scene_blank_card_on_enter(void* context) {
    Dfc* dfc = context;
    // Coming back from a card ends it before taking the Submenu (LIFO heap).
    dfc_card_host_close(&dfc->card);
    dfc_scene_blank_card_populate(dfc);
}

bool dfc_scene_blank_card_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    if(event.type != SceneManagerEventTypeCustom || event.event >= dfc_blank_card_count)
        return false;
    scene_manager_set_scene_state(dfc->scene_manager, DfcSceneBlankCard, event.event);

    // A blank card has no file and no name until it is saved.
    furi_string_reset(dfc_credential_storage_load_path());
    dfc->credential_name[0] = '\0';
    char path[96];
    const int written = snprintf(
        path,
        sizeof(path),
        "%s/%s",
        STORAGE_APP_ASSETS_PATH_PREFIX,
        dfc_blank_cards[event.event].file);
    if(written <= 0 || (size_t)written >= sizeof(path)) {
        dfc_credential_storage_show_error("Card path too long");
        return true;
    }

    // Free Submenu before dfc_load_card() loads a codec or text-import plugin.
    popup_reset(dfc->popup);
    popup_set_header(dfc->popup, "Loading...", 64, 32, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
    dfc_submenu_leave(dfc);

    char message[64];
    if(dfc_load_card(dfc, path, message, sizeof(message))) {
        scene_manager_set_scene_state(dfc->scene_manager, DfcSceneSavedMenu, 0);
        scene_manager_next_scene(dfc->scene_manager, DfcSceneSavedMenu);
    } else {
        dfc_credential_storage_show_error(message);
        popup_reset(dfc->popup);
        dfc_scene_blank_card_populate(dfc);
    }
    return true;
}

void dfc_scene_blank_card_on_exit(void* context) {
    Dfc* dfc = context;
    dfc_submenu_leave(dfc);
    popup_reset(dfc->popup);
}
