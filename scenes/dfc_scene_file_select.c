#include "../dfc_i.h"
#include <toolbox/path.h>
#include <gui/icon.h>
#include <string.h>

// Per-item drawing: a binary (.dfcb) credential gets the chip icon, a text
// (.dfc) one keeps the NFC icon, so the two are told apart at a glance. Without
// this the browser draws one icon for every file and hides the extension, which
// leaves them indistinguishable.
//
// The browser hands us *icon pointing at a buffer it pre-allocated (32 bytes)
// and frees itself. We must COPY the icon bytes INTO that buffer and leave the
// pointer alone: pointing *icon at the icon's flash data would make the browser
// later free() a flash address and corrupt the heap (that froze the list on
// open). canvas_draw_bitmap decodes exactly the blob icon_get_data() returns, so
// the whole compiled frame is copied, leading compression-flag byte included. A
// 10x10 1-bit icon is 1 + ((10+7)/8)*10 = 21 bytes, within the 32-byte buffer.
// The name is left empty so the browser fills it (extension hidden by config).
#define DFC_BROWSER_ICON_FRAME_SIZE (1u + ((10u + 7u) / 8u) * 10u)

static bool dfc_scene_file_select_item_callback(
    FuriString* path,
    void* context,
    uint8_t** icon,
    FuriString* item_name) {
    UNUSED(context);
    UNUSED(item_name);
    const bool is_binary =
        dfc_path_has_extension(furi_string_get_cstr(path), DFC_BINARY_EXTENSION);
    const Icon* glyph = is_binary ? &I_Binary_10px : &I_Nfc_10px;
    memcpy(*icon, icon_get_frame_data(glyph, 0), DFC_BROWSER_ICON_FRAME_SIZE);
    return true;
}

static void dfc_scene_file_select_callback(void* context) {
    Dfc* dfc = context;

    // Either encoding may be selected: text is compiled on load, binary is fed
    // to the emulator as it stands.
    if(!dfc_path_is_card(furi_string_get_cstr(dfc_credential_storage_load_path()))) {
        scene_manager_search_and_switch_to_previous_scene(dfc->scene_manager, DfcSceneMainMenu);
        return;
    }

    // NB: do NOT stop the file browser here. This callback runs inside the
    // browser's own selection dispatch, so tearing its worker down mid-dispatch
    // leaves the heap/loader disturbed and the ~14 KB text-codec plugin then
    // fails to load - breaking every .dfc load while .dfcb (no plugin) still
    // works. The browser is freed safely in on_exit instead.
    FuriString* filename = furi_string_alloc();
    path_extract_filename(dfc_credential_storage_load_path(), filename, true);
    snprintf(
        dfc->credential_name, sizeof(dfc->credential_name), "%s", furi_string_get_cstr(filename));
    furi_string_free(filename);

    char message[64];
    const char* path = furi_string_get_cstr(dfc_credential_storage_load_path());
    if(dfc_load_card(dfc, path, message, sizeof(message))) {
        scene_manager_next_scene(dfc->scene_manager, DfcSceneSavedMenu);
    } else {
        dfc_credential_storage_show_error(message);
        dfc->credential_name[0] = '\0';
        scene_manager_search_and_switch_to_previous_scene(dfc->scene_manager, DfcSceneMainMenu);
    }
}

bool dfc_scene_file_select_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void dfc_scene_file_select_on_enter(void* context) {
    Dfc* dfc = context;
    FuriString* path = furi_string_alloc_set(STORAGE_APP_DATA_PATH_PREFIX);

    file_browser_configure(
        dfc->file_browser,
        DFC_APP_EXTENSION "|" DFC_BINARY_EXTENSION,
        STORAGE_APP_DATA_PATH_PREFIX,
        true,
        true,
        &I_Nfc_10px,
        true);
    file_browser_set_callback(dfc->file_browser, dfc_scene_file_select_callback, dfc);
    file_browser_set_item_callback(dfc->file_browser, dfc_scene_file_select_item_callback, dfc);
    file_browser_start(dfc->file_browser, path);
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewFileBrowser);

    furi_string_free(path);
}

void dfc_scene_file_select_on_exit(void* context) {
    Dfc* dfc = context;
    file_browser_stop(dfc->file_browser);
}
