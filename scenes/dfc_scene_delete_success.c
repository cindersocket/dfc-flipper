#include "../dfc_i.h"

void dfc_scene_delete_success_on_enter(void* context) {
    dfc_show_timed_popup(context, "Deleted", 83, 19, "icons/DolphinMafia_115x62.ficon", 0, 2);
}
