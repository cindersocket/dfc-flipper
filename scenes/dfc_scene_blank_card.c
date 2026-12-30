#include "../dfc_i.h"
#include <storage/storage.h>

static void dfc_scene_blank_card_submenu_callback(void* context, uint32_t index) {
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, index);
}

void dfc_scene_blank_card_on_enter(void* context) {
    Dfc* dfc = context;
    Submenu* submenu = dfc->submenu;
    // Coming back from a card ends it.
    dfc_card_host_close(&dfc->card);
    submenu_set_header(submenu, "Credential Type");
    for(size_t i = 0; i < dfc_blank_card_count; i++)
        submenu_add_item(
            submenu, dfc_blank_cards[i].name, i, dfc_scene_blank_card_submenu_callback, dfc);
    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(dfc->scene_manager, DfcSceneBlankCard));
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewMenu);
}

bool dfc_scene_blank_card_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    if(event.type != SceneManagerEventTypeCustom || event.event >= dfc_blank_card_count)
        return false;
    scene_manager_set_scene_state(dfc->scene_manager, DfcSceneBlankCard, event.event);

    // A blank card has no file and no name until it is saved.
    furi_string_reset(dfc_credential_storage_load_path());
    dfc->credential_name[0] = '\0';
    FuriString* path = furi_string_alloc_printf(
        "%s/%s", STORAGE_APP_ASSETS_PATH_PREFIX, dfc_blank_cards[event.event].file);
    char message[64];
    if(dfc_load_card(dfc, furi_string_get_cstr(path), message, sizeof(message))) {
        scene_manager_set_scene_state(dfc->scene_manager, DfcSceneSavedMenu, 0);
        scene_manager_next_scene(dfc->scene_manager, DfcSceneSavedMenu);
    } else {
        dfc_credential_storage_show_error(message);
    }
    furi_string_free(path);
    return true;
}

void dfc_scene_blank_card_on_exit(void* context) {
    Dfc* dfc = context;
    submenu_reset(dfc->submenu);
}
