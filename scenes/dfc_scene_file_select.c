#include "../dfc_i.h"
#include "../dfc_credential_storage.h"
#include "dfc_credential.h"
#include <toolbox/path.h>
#include <gui/icon.h>
#include <string.h>

static const char* dfc_scene_file_select_load_error_message(DfcCredentialLoadStatus status) {
    switch(status) {
    case DfcCredentialLoadStatusUnsupportedFormat:
        // The file decoded, but names a card feature this build does not emulate.
        return "Card uses a\nfeature off in\nthis build";
    case DfcCredentialLoadStatusUnsupportedAts:
        // The ATS (answer to RATS) cannot be transmitted by this engine.
        return "Card ATS not\nsupported by\nthis radio";
    case DfcCredentialLoadStatusUnsupportedAuthMode:
        return "Card auth mode\nunsupported";
    case DfcCredentialLoadStatusCodecUnavailable:
        // The ~14 KB text decoder plugin would not load: not enough free memory.
        // A .dfcb (binary) card needs no plugin, and a reboot defragments the heap.
        return "Out of memory:\ntext decoder\nwon't load.\nReboot, or use\na .dfcb card";
    case DfcCredentialLoadStatusOpenFailed:
        return "Can not open\nthe file";
    case DfcCredentialLoadStatusCapacity:
        return "Not enough\nmemory to load\nthis card";
    case DfcCredentialLoadStatusMalformedFile:
        return "File could not\nbe decoded:\nnot a valid\ncredential";
    case DfcCredentialLoadStatusOk:
    default:
        return "Can not read\nthe file";
    }
}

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
    const bool is_binary = furi_string_end_with(path, DFC_BINARY_EXTENSION);
    const Icon* glyph = is_binary ? &I_Binary_10px : &I_Nfc_10px;
    memcpy(*icon, icon_get_frame_data(glyph, 0), DFC_BROWSER_ICON_FRAME_SIZE);
    return true;
}

static void dfc_scene_file_select_callback(void* context) {
    Dfc* dfc = context;
    DfcCredential* dfc_credential = dfc->credential;

    // Either encoding may be selected: text is compiled on load, binary is fed
    // to the emulator as it stands.
    if(!furi_string_end_with(dfc_credential_storage_load_path(), DFC_APP_EXTENSION) &&
       !furi_string_end_with(dfc_credential_storage_load_path(), DFC_BINARY_EXTENSION)) {
        dfc_credential_clear(dfc_credential);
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

    DfcCredentialLoadStatus status = DfcCredentialLoadStatusOk;
    if(dfc_credential_load_selected_file(dfc_credential, &status)) {
        scene_manager_next_scene(dfc->scene_manager, DfcSceneSavedMenu);
    } else {
        dfc_credential_storage_show_error(dfc_scene_file_select_load_error_message(status));
        dfc_credential_clear(dfc_credential);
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
    file_browser_set_item_callback(
        dfc->file_browser, dfc_scene_file_select_item_callback, dfc);
    file_browser_start(dfc->file_browser, path);
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewFileBrowser);

    furi_string_free(path);
}

void dfc_scene_file_select_on_exit(void* context) {
    Dfc* dfc = context;
    file_browser_stop(dfc->file_browser);
}
