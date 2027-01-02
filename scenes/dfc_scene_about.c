#include "../dfc_i.h"

#define DFC_ABOUT_FALLBACK_TEXT "github.com/cindersocket/dfc-flipper"

void dfc_scene_about_on_enter(void* context) {
    Dfc* dfc = context;
    Widget* widget = dfc_widget_take(dfc);

    // Title across the top.
    widget_add_string_element(
        widget, 64, 1, AlignCenter, AlignTop, FontPrimary, "DFC " DFC_VERSION);

    // QR code to the repository on the left, loaded on demand from files/icons/
    // so the bitmap does not sit in permanent dfc.fap .rodata.
    const Icon* qr = dfc_icon_load(dfc, "icons/RepoQr.ficon");
    if(qr) widget_add_icon_element(widget, 0, 16, qr);

    // URL and the full trademark notice to the right of the QR, scrollable so
    // the whole original text is kept rather than truncated to fit.
    char* about_text = (char*)dfc_asset_read("about.txt", 0, 1, NULL);
    widget_add_text_scroll_element(
        widget, 36, 14, 92, 50, about_text ? about_text : DFC_ABOUT_FALLBACK_TEXT);
    free(about_text);

    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewWidget);
}

bool dfc_scene_about_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeBack) {
        consumed = scene_manager_previous_scene(dfc->scene_manager);
    }
    return consumed;
}

void dfc_scene_about_on_exit(void* context) {
    dfc_widget_leave(context);
    dfc_icon_unload(context);
}
