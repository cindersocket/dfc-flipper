#include "../dfc_i.h"
#include "../dfc_memory.h"
#include <storage/storage.h>

#define DFC_ABOUT_FALLBACK_TEXT "github.com/cindersocket/dfc-flipper"
#define DFC_ABOUT_MAX_SIZE      1024u

// The full URL and trademark notice live in files/about.txt so the text does
// not sit in permanent dfc.fap .rodata while emulating or reading cards.
static char* dfc_scene_about_read_text(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    char* text = NULL;
    if(storage_file_open(file, APP_ASSETS_PATH("about.txt"), FSAM_READ, FSOM_OPEN_EXISTING)) {
        const uint64_t file_size = storage_file_size(file);
        if(file_size > 0 && file_size <= DFC_ABOUT_MAX_SIZE) {
            text = dfc_try_alloc((size_t)file_size + 1);
            if(text) {
                const size_t got = storage_file_read(file, text, (size_t)file_size);
                if(got == (size_t)file_size) {
                    text[got] = '\0';
                } else {
                    free(text);
                    text = NULL;
                }
            }
        }
    }
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return text;
}

void dfc_scene_about_on_enter(void* context) {
    Dfc* dfc = context;
    Widget* widget = dfc_widget_take(dfc);

    // Title across the top.
    widget_add_string_element(
        widget, 64, 1, AlignCenter, AlignTop, FontPrimary, "DFC " DFC_VERSION);

    // QR code to the repository on the left, so the link can be opened by
    // scanning instead of reading the URL.
    widget_add_icon_element(widget, 0, 16, &I_RepoQr);

    // URL and the full trademark notice to the right of the QR, scrollable so
    // the whole original text is kept rather than truncated to fit.
    char* about_text = dfc_scene_about_read_text();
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
}
