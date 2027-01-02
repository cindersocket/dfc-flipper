#include "../dfc_i.h"

void dfc_scene_delete_success_popup_callback(void* context) {
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, DfcCustomEventViewExit);
}

void dfc_scene_delete_success_on_enter(void* context) {
    Dfc* dfc = context;

    // Setup view
    Popup* popup = dfc->popup;
    popup_set_icon(popup, 0, 2, &I_DolphinMafia_115x62);
    popup_set_header(popup, "Deleted", 83, 19, AlignLeft, AlignBottom);
    popup_set_timeout(popup, 1500);
    popup_set_context(popup, dfc);
    popup_set_callback(popup, dfc_scene_delete_success_popup_callback);
    popup_enable_timeout(popup);
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
}

bool dfc_scene_delete_success_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;

    if((event.type == SceneManagerEventTypeCustom && event.event == DfcCustomEventViewExit) ||
       event.type == SceneManagerEventTypeBack) {
        if(!scene_manager_search_and_switch_to_previous_scene(
               dfc->scene_manager, DfcSceneMainMenu)) {
            view_dispatcher_stop(dfc->view_dispatcher);
        }
        return true;
    }
    return false;
}

void dfc_scene_delete_success_on_exit(void* context) {
    Dfc* dfc = context;

    // Clear view
    popup_reset(dfc->popup);
}
