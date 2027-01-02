#include "../dfc_i.h"
#include <dolphin/dolphin.h>

void dfc_scene_emulate_on_enter(void* context) {
    Dfc* dfc = context;
    dolphin_deed(DolphinDeedNfcEmulate);

    // Setup view
    Popup* popup = dfc->popup;
    popup_set_header(popup, "Emulating", 68, 30, AlignLeft, AlignTop);
    popup_set_icon(popup, 0, 3, &I_RFIDDolphinSend_97x61);

    dfc_log_memory("before emulation");
    if(!dfc_radio_take(dfc) ||
       dfc_card_host_start(&dfc->card, dfc->nfc, dfc_card_notify, dfc) != DfcLoadOk) {
        dfc_radio_leave(dfc);
        popup_set_header(popup, "Out of memory", 64, 24, AlignCenter, AlignTop);
        popup_set_text(popup, "Could not start\nemulation", 64, 42, AlignCenter, AlignTop);
        popup_set_icon(popup, 0, 0, NULL);
        view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
        return;
    }
    dfc_log_memory("after emulation start");

    dfc_blink_start(dfc);

    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
}

bool dfc_scene_emulate_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    Popup* popup = dfc->popup;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == DfcCustomEventEmulate) {
            popup_set_header(popup, "Emulating", 68, 30, AlignLeft, AlignTop);
            consumed = true;
        } else if(event.event == DfcCustomEventAppSelected) {
            popup_set_header(popup, "App\nSelected", 68, 30, AlignLeft, AlignTop);
            consumed = true;
        } else if(event.event == DfcCustomEventAuthenticated) {
            popup_set_header(popup, "Auth'd", 68, 30, AlignLeft, AlignTop);
            consumed = true;
        } else if(event.event == DfcCustomEventFileRequested) {
            popup_set_header(popup, "File\nRequested", 68, 30, AlignLeft, AlignTop);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        dfc_radio_leave(dfc);
        // The host uploads a fresh fixture for every test. Never offer to save
        // commands issued by the reader into that fixture.
        if(!dfc->hardware_test_mode && dfc_card_host_changed(&dfc->card)) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneMutationSave);
            consumed = true;
        }
        // Otherwise the default handling goes back to the menu.
    }

    return consumed;
}

void dfc_scene_emulate_on_exit(void* context) {
    Dfc* dfc = context;

    dfc_radio_leave(dfc);
    dfc_log_memory("after emulator stop");

    // Clear view
    popup_reset(dfc->popup);

    dfc_blink_stop(dfc);
}
