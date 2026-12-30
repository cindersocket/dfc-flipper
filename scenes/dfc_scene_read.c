#include "../dfc_i.h"
#include <dolphin/dolphin.h>

#define TAG "DfcSceneRead"

void dfc_scene_read_on_enter(void* context) {
    Dfc* dfc = context;
    dolphin_deed(DolphinDeedNfcRead);

    // Setup view
    Popup* popup = dfc->popup;
    popup_set_header(popup, "Reading", 68, 30, AlignLeft, AlignTop);
    popup_set_icon(popup, 0, 3, &I_RFIDDolphinReceive_97x61);

    // The open card says which application to read and holds its keys.
    dfc_radio_take(dfc);
    if(dfc_card_host_read(&dfc->card, dfc->nfc, dfc_card_notify, dfc) != DfcLoadOk) {
        dfc_radio_leave(dfc);
        popup_set_header(popup, "Out of memory", 64, 24, AlignCenter, AlignTop);
        popup_set_text(popup, "Could not start\nreader", 64, 42, AlignCenter, AlignTop);
        view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
        return;
    }

    dfc_blink_start(dfc);

    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
}

// Ends the reader. The card is then what it read.
static bool dfc_scene_read_finish(Dfc* dfc) {
    dfc_radio_leave(dfc);
    return dfc_card_host_describe(&dfc->card) == DfcLoadOk;
}

bool dfc_scene_read_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == DfcCustomEventPollerSuccess) {
            scene_manager_next_scene(
                dfc->scene_manager,
                dfc_scene_read_finish(dfc) ? DfcSceneReadSuccess : DfcSceneReadError);
            consumed = true;
        } else if(event.event == DfcCustomEventPollerError) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneReadError);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        scene_manager_search_and_switch_to_previous_scene(dfc->scene_manager, DfcSceneMainMenu);
        consumed = true;
    }

    return consumed;
}

void dfc_scene_read_on_exit(void* context) {
    Dfc* dfc = context;

    dfc_radio_leave(dfc);

    // Clear view
    popup_reset(dfc->popup);

    dfc_blink_stop(dfc);
}
