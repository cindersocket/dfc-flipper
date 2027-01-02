/* Single translation unit for dfc.fap compiled with -fwhole-program so unused
 * helpers are dead-stripped, duplicate string literals merge, and intra-app
 * calls resolve at assembly time without .fast.rel.text relocations. */
#define DFC_UNITY_APP 1

#include "../../dfc_i.h"
#include "../../dfc_launch_policy.h"
#include "../../dfc_plugin_loader.h"

#if defined(__arm__) && defined(__GNUC__) && !defined(__clang__)
/* Firmware APIs called 7+ times in dfc.fap: a single 8 B loader trampoline
 * beats 7+ separate 4 B literal-pool slots + blx sequences in permanent SRAM.
 * Less-frequent FW APIs stay long-call to avoid per-symbol heap trampolines. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wredundant-decls"
extern __typeof__(view_dispatcher_switch_to_view) view_dispatcher_switch_to_view
    __attribute__((short_call));
extern __typeof__(free) free __attribute__((short_call));
extern __typeof__(scene_manager_next_scene) scene_manager_next_scene __attribute__((short_call));
extern __typeof__(memset) memset __attribute__((short_call));
extern __typeof__(popup_reset) popup_reset __attribute__((short_call));
extern __typeof__(furi_string_get_cstr) furi_string_get_cstr __attribute__((short_call));
extern __typeof__(furi_string_free) furi_string_free __attribute__((short_call));
extern __typeof__(scene_manager_previous_scene) scene_manager_previous_scene
    __attribute__((short_call));
extern __typeof__(memmgr_heap_get_max_free_block) memmgr_heap_get_max_free_block
    __attribute__((short_call));
/* Internal app/loader symbols defined later in this unity TU. */
extern __typeof__(dfc_file_probe) dfc_file_probe __attribute__((short_call));
extern __typeof__(dfc_card_type_is_desfire) dfc_card_type_is_desfire __attribute__((short_call));
extern __typeof__(dfc_card_type_name) dfc_card_type_name __attribute__((short_call));
extern __typeof__(dfc_launch_hardware_test_path) dfc_launch_hardware_test_path
    __attribute__((short_call));
extern __typeof__(dfc_launch_emulate_path) dfc_launch_emulate_path __attribute__((short_call));
extern __typeof__(dfc_plugin_open) dfc_plugin_open __attribute__((short_call));
extern __typeof__(dfc_plugin_close) dfc_plugin_close __attribute__((short_call));
extern __typeof__(dfc_card_host_open) dfc_card_host_open __attribute__((short_call));
extern __typeof__(dfc_card_host_close) dfc_card_host_close __attribute__((short_call));
extern __typeof__(dfc_card_host_start) dfc_card_host_start __attribute__((short_call));
extern __typeof__(dfc_card_host_read) dfc_card_host_read __attribute__((short_call));
extern __typeof__(dfc_card_host_stop) dfc_card_host_stop __attribute__((short_call));
extern __typeof__(dfc_card_host_changed) dfc_card_host_changed __attribute__((short_call));
extern __typeof__(dfc_card_host_describe) dfc_card_host_describe __attribute__((short_call));
extern __typeof__(dfc_card_host_encode) dfc_card_host_encode __attribute__((short_call));
extern __typeof__(dfc_card_host_timings) dfc_card_host_timings __attribute__((short_call));
extern __typeof__(dfc_scene_read_on_exit) dfc_scene_read_on_exit __attribute__((short_call));
#pragma GCC diagnostic pop
#endif

#include "../tiny-crypto-c/src/tlv.c"
#undef TAG
#include "../dfc-core/src/dfc_file.c"
#undef TAG

#include "../../dfc_card_catalog.c"
#undef TAG
#include "../../dfc_launch_policy.c"
#undef TAG
#include "../../dfc_plugin_loader.c"
#undef TAG
#include "../../dfc_credential_storage.c"
#undef TAG
#include "../../dfc_card_host.c"
#undef TAG
#include "../../dfc_loopback.c"
#undef TAG

#include "../../scenes/dfc_scene_about.c"
#undef TAG
#include "../../scenes/dfc_scene_blank_card.c"
#undef TAG
#include "../../scenes/dfc_scene_delete.c"
#undef TAG
#include "../../scenes/dfc_scene_delete_success.c"
#undef TAG
#include "../../scenes/dfc_scene_emulate.c"
#undef TAG
#include "../../scenes/dfc_scene_file_select.c"
#undef TAG
#include "../../scenes/dfc_scene_info.c"
#undef TAG
#include "../../scenes/dfc_scene_main_menu.c"
#undef TAG
#include "../../scenes/dfc_scene_mutation_save.c"
#undef TAG
#include "../../scenes/dfc_scene_read.c"
#undef TAG
#include "../../scenes/dfc_scene_read_error.c"
#undef TAG
#include "../../scenes/dfc_scene_read_success.c"
#undef TAG
#include "../../scenes/dfc_scene_save_name.c"
#undef TAG
#include "../../scenes/dfc_scene_save_success.c"
#undef TAG
#include "../../scenes/dfc_scene_saved_menu.c"
#undef TAG
#include "../../scenes/dfc_scene.c"
#undef TAG

#include "../../dfc.c"
