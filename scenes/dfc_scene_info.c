#include "../dfc_i.h"
#include <dolphin/dolphin.h>

#define TAG "DfcSceneInfo"

void dfc_scene_info_widget_callback(GuiButtonType result, InputType type, void* context) {
    furi_assert(context);
    Dfc* dfc = context;

    if(type == InputTypeShort) {
        view_dispatcher_send_custom_event(dfc->view_dispatcher, result);
    }
}

void dfc_scene_info_on_enter(void* context) {
    Dfc* dfc = context;
    Widget* widget = dfc->widget;
    const DfcCardDescription* card = &dfc->card.description;
    widget_add_string_element(widget, 64, 5, AlignCenter, AlignCenter, FontPrimary, "Info");
    widget_add_string_element(widget, 64, 20, AlignCenter, AlignCenter, FontSecondary, card->uid);
    widget_add_string_element(
        widget, 64, 30, AlignCenter, AlignCenter, FontSecondary, card->summary[0]);
    widget_add_string_element(
        widget, 64, 40, AlignCenter, AlignCenter, FontSecondary, card->summary[1]);

    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewWidget);
}

bool dfc_scene_info_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == GuiButtonTypeLeft) {
            consumed = scene_manager_previous_scene(dfc->scene_manager);
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        consumed = scene_manager_previous_scene(dfc->scene_manager);
    }
    return consumed;
}

void dfc_scene_info_on_exit(void* context) {
    Dfc* dfc = context;

    // Clear view
    widget_reset(dfc->widget);
}
