#include "../dfc_i.h"
#include <dolphin/dolphin.h>

void dfc_scene_read_success_on_enter(void* context) {
    Dfc* dfc = context;
    Widget* widget = dfc_widget_take(dfc);

    dolphin_deed(DolphinDeedNfcReadSuccess);

    widget_add_button_element(widget, GuiButtonTypeLeft, "Save", dfc_widget_callback, dfc);
    widget_add_button_element(widget, GuiButtonTypeRight, "Emulate", dfc_widget_callback, dfc);

    dfc_scene_card_description_show(dfc, widget, "Card Read");
}

bool dfc_scene_read_success_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == GuiButtonTypeLeft) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneSaveName);
            consumed = true;
        } else if(event.event == GuiButtonTypeRight) {
            scene_manager_next_scene(dfc->scene_manager, DfcSceneEmulate);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        // To the menu of the card, which now holds what was read.
        consumed = scene_manager_search_and_switch_to_previous_scene(
            dfc->scene_manager, DfcSceneSavedMenu);
    }
    return consumed;
}
