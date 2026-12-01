#include "../dfc_i.h"
#include "../dfc_credential_storage.h"
#include "dfc_credential.h"
#include <toolbox/path.h>
#include <gui/icon.h>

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
        return "Text codec\ncould not load";
    case DfcCredentialLoadStatusOpenFailed:
        return "Can not open\nthe file";
    case DfcCredentialLoadStatusCapacity:
        return "Card too large\nfor this build";
    case DfcCredentialLoadStatusMalformedFile:
        return "File is not a\nvalid credential";
    case DfcCredentialLoadStatusOk:
    default:
        return "Can not read\nthe file";
    }
}

// Per-item drawing: a binary (.dfcb) credential gets the chip icon, a text
// (.dfc) one keeps the NFC icon, so the two are told apart at a glance. Without
// this the browser draws one icon for every file and hides the extension, which
// leaves them indistinguishable. The name is shown without its extension, as the
// default hidden-extension display would.
static bool dfc_scene_file_select_item_callback(
    FuriString* path,
    void* context,
    uint8_t** icon,
    FuriString* item_name) {
    UNUSED(context);
    const bool is_binary = furi_string_end_with(path, DFC_BINARY_EXTENSION);
    *icon = (uint8_t*)icon_get_data(is_binary ? &I_Binary_10px : &I_Nfc_10px);
    path_extract_filename(path, item_name, true);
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
