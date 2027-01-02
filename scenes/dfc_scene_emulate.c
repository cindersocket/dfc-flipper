#include "../dfc_i.h"
#include <dolphin/dolphin.h>

void dfc_scene_emulate_on_enter(void* context) {
    Dfc* dfc = context;
    dolphin_deed(DolphinDeedNfcEmulate);

    dfc_log_memory("before emulation");
    const bool started = dfc_card_host_start(&dfc->card, dfc_card_notify, dfc) == DfcLoadOk;
    dfc_scene_radio_enter(
        dfc,
        "Emulating",
        "icons/RFIDDolphinSend_97x61.ficon",
        "Could not start\nemulation",
        started);
    if(started) dfc_log_memory("after emulation start");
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
        dfc_card_host_stop(&dfc->card, dfc->hardware_test_mode);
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
    dfc_scene_read_on_exit(context);
    dfc_log_memory("after emulator stop");
}
