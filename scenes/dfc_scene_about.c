#include "../dfc_i.h"
#include <dolphin/dolphin.h>

// Full repository URL and trademark notice, kept verbatim from the original
// About screen. It is long, so it is shown in a scrolling element (Up/Down)
// rather than a fixed text box; the element wraps it to its column width.
#define DFC_ABOUT_SCROLL_TEXT                                                     \
    "github.com/cindersocket/dfc-flipper\n"                                       \
    "\n"                                                                          \
    "DFC is an independent, third-party implementation of the MIFARE DESFire "    \
    "native command protocol.\n"                                                  \
    "\n"                                                                          \
    "It is not developed, authorized, licensed, or endorsed by NXP "              \
    "Semiconductors.\n"                                                           \
    "\n"                                                                          \
    "\"DESFire\" is used here solely to describe protocol compatibility, not to " \
    "claim affiliation.\n"                                                        \
    "\n"                                                                          \
    "No guarantee of compatibility or functionality is made. Users assume all "   \
    "risks associated with its use.\n"                                            \
    "\n"                                                                          \
    "MIFARE and DESFire are trademarks of NXP B.V. This software is not "         \
    "associated with, sponsored by, or endorsed by NXP."

void dfc_scene_about_on_enter(void* context) {
    Dfc* dfc = context;

    widget_reset(dfc->widget);

    // Title across the top.
    widget_add_string_element(
        dfc->widget, 64, 1, AlignCenter, AlignTop, FontPrimary, "DFC " DFC_VERSION);

    // QR code to the repository on the left, so the link can be opened by
    // scanning instead of reading the URL.
    widget_add_icon_element(dfc->widget, 0, 16, &I_RepoQr);

    // URL and the full trademark notice to the right of the QR, scrollable so
    // the whole original text is kept rather than truncated to fit.
    widget_add_text_scroll_element(dfc->widget, 36, 14, 92, 50, DFC_ABOUT_SCROLL_TEXT);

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
    Dfc* dfc = context;
    widget_reset(dfc->widget);
}
