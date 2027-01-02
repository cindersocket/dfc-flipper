#include "../dfc_i.h"
#include <dolphin/dolphin.h>

void dfc_scene_read_on_enter(void* context) {
    Dfc* dfc = context;
    dolphin_deed(DolphinDeedNfcRead);

    // The open card says which application to read and holds its keys.
    const bool started = dfc_card_host_read(&dfc->card, dfc_card_notify, dfc) == DfcLoadOk;
    dfc_scene_radio_enter(
        dfc, "Reading", "icons/RFIDDolphinReceive_97x61.ficon", "Could not start\nreader", started);
}

// Ends the reader. The card is then what it read.
static bool dfc_scene_read_finish(Dfc* dfc) {
    // Release the scene icon before unloading the reader and loading the codec.
    popup_reset(dfc->popup);
    dfc_icon_unload(dfc);
    dfc_card_host_stop(&dfc->card, dfc->hardware_test_mode);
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
    }
    // Back goes to the menu of the card, which is as it was.

    return consumed;
}

void dfc_scene_read_on_exit(void* context) {
    Dfc* dfc = context;

    // Clear popup and release the icon (LIFO) before stopping radio & unloading plugin.
    popup_reset(dfc->popup);
    dfc_icon_unload(dfc);
    dfc_card_host_stop(&dfc->card, dfc->hardware_test_mode);
    dfc_blink_stop(dfc);
}
