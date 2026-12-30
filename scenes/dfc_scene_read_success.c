#include "../dfc_i.h"
#include <dolphin/dolphin.h>

#define TAG "DfcSceneReadCardSuccess"

void dfc_scene_read_success_widget_callback(GuiButtonType result, InputType type, void* context) {
    furi_assert(context);
    Dfc* dfc = context;

    if(type == InputTypeShort) {
        view_dispatcher_send_custom_event(dfc->view_dispatcher, result);
    }
}

void dfc_scene_read_success_on_enter(void* context) {
    Dfc* dfc = context;
    Widget* widget = dfc->widget;

    dolphin_deed(DolphinDeedNfcReadSuccess);

    widget_add_button_element(
        widget, GuiButtonTypeLeft, "Save", dfc_scene_read_success_widget_callback, dfc);

    widget_add_button_element(
        widget, GuiButtonTypeRight, "Emulate", dfc_scene_read_success_widget_callback, dfc);

    const DfcCardDescription* card = &dfc->card.description;
    widget_add_string_element(widget, 64, 5, AlignCenter, AlignCenter, FontPrimary, "Card Read");
    widget_add_string_element(widget, 64, 20, AlignCenter, AlignCenter, FontSecondary, card->uid);
    widget_add_string_element(
        widget, 64, 30, AlignCenter, AlignCenter, FontSecondary, card->summary[0]);
    widget_add_string_element(
        widget, 64, 40, AlignCenter, AlignCenter, FontSecondary, card->summary[1]);

    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewWidget);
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

void dfc_scene_read_success_on_exit(void* context) {
    Dfc* dfc = context;

    // Clear view
    widget_reset(dfc->widget);
}
