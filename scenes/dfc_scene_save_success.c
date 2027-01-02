#include "../dfc_i.h"
#include <dolphin/dolphin.h>

void dfc_scene_save_success_on_enter(void* context) {
    dolphin_deed(DolphinDeedNfcSave);

    // A big credential is saved as binary (.dfcb); say so, since it reads back on a
    // PC (tests/decompile_dfcb.py) rather than as editable text on the device.
    dfc_show_timed_popup(
        context,
        dfc_credential_storage_last_save_was_binary() ? "Saved (.dfcb)" : "Saved!",
        13,
        22,
        "icons/DolphinNice_96x59.ficon",
        32,
        5);
}
