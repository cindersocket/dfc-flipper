#include "dfc_i.h"
#include "dfc_launch_policy.h"
#include "dfc_loopback.h"
#include "dfc_memory.h"
#include <furi/core/memmgr.h>
#include <gui/icon_i.h>
#include <storage/storage.h>
#include <toolbox/path.h>

#define TAG                       "Dfc"
#define DFC_HARDWARE_PROFILE_PATH DFC_HARDWARE_TEST_DIRECTORY "profile.csv"

typedef struct {
    Icon icon;
    const uint8_t* frame;
    uint8_t data[];
} DfcLoadedIcon;

static void dfc_hardware_profile_write(const Dfc* dfc) {
    const DfcHardwareTiming* timings = dfc_card_host_timings(&dfc->card);
    if(!dfc->hardware_test_mode || !timings) return;
    static const char* const phases[DfcTimingCount] = {
        [DfcTimingReadPrepare] = "read_prepare",
        [DfcTimingReadSend] = "read_send",
        [DfcTimingContinuationPrepare] = "continuation_prepare",
        [DfcTimingContinuationSend] = "continuation_send",
    };
    Storage* storage = dfc_credential_storage_handle();
    File* file = storage_file_alloc(storage);
    if(storage_file_open(file, DFC_HARDWARE_PROFILE_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        char buf[96];
        storage_file_write(file, "cycles_per_us", 13);
        for(size_t i = 0; i < DfcTimingCount; i++) {
            int n = snprintf(
                buf, sizeof(buf), ",%s_count,%s_total,%s_max", phases[i], phases[i], phases[i]);
            if(n > 0 && (size_t)n < sizeof(buf)) storage_file_write(file, buf, (size_t)n);
        }
        int n = snprintf(
            buf,
            sizeof(buf),
            "\n%lu",
            (unsigned long)furi_hal_cortex_instructions_per_microsecond());
        if(n > 0 && (size_t)n < sizeof(buf)) storage_file_write(file, buf, (size_t)n);
        for(size_t i = 0; i < DfcTimingCount; i++) {
            n = snprintf(
                buf,
                sizeof(buf),
                ",%lu,%lu,%lu",
                (unsigned long)timings[i].count,
                (unsigned long)timings[i].total_cycles,
                (unsigned long)timings[i].max_cycles);
            if(n > 0 && (size_t)n < sizeof(buf)) storage_file_write(file, buf, (size_t)n);
        }
        storage_file_write(file, "\n", 1);
    }
    storage_file_close(file);
    storage_file_free(file);
}

void dfc_log_memory(const char* stage) {
    size_t free_heap = memmgr_get_free_heap();
    size_t minimum_heap = memmgr_get_minimum_free_heap();
    size_t largest_block = memmgr_heap_get_max_free_block();
    uint32_t stack_free = furi_thread_get_stack_space(furi_thread_get_current_id());
    FURI_LOG_I(
        "DfcMemory",
        "%s free=%u minimum=%u largest=%u stack_free=%u",
        stage,
        (unsigned)free_heap,
        (unsigned)minimum_heap,
        (unsigned)largest_block,
        (unsigned)stack_free);
#ifdef DFC_MEMORY_PROBE
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    if(storage_file_open(file, APP_DATA_PATH("memory.csv"), FSAM_WRITE, FSOM_OPEN_APPEND)) {
        char line[96];
        int length = snprintf(
            line,
            sizeof(line),
            "%lu,%s,%u,%u,%u\n",
            (unsigned long)furi_get_tick(),
            stage,
            (unsigned)free_heap,
            (unsigned)minimum_heap,
            (unsigned)largest_block);
        if(length > 0 && (size_t)length < sizeof(line)) {
            storage_file_write(file, line, (size_t)length);
        }
    }
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
#endif
}

bool dfc_load_card(Dfc* dfc, const char* path, char* message, size_t message_size) {
    // Frees the memory of the card before, which the text plugin may need.
    dfc_card_host_close(&dfc->card);
    dfc_log_memory("before card load");
    uint8_t* data;
    size_t length;
    DfcFileInfo info;
    DfcLoadStatus status = dfc_credential_storage_read(path, &data, &length, &info);
    if(status == DfcLoadOk) status = dfc_card_host_open(&dfc->card, data, length, &info);
    dfc_log_memory("after card load");
    if(status == DfcLoadOk) return true;
    FURI_LOG_E(TAG, "%s rejected: %u", path, (unsigned)status);
    if(message) dfc_load_error_message(status, &info, message, message_size);
    return false;
}

void dfc_icon_unload(Dfc* dfc) {
    free(dfc->icon);
    dfc->icon = NULL;
}

const Icon* dfc_icon_load(Dfc* dfc, const char* rel_path) {
    dfc_icon_unload(dfc);
    size_t len = 0;
    uint8_t* raw = dfc_asset_read(rel_path, offsetof(DfcLoadedIcon, data), 0, &len);
    if(!raw) return NULL;
    const uint8_t* payload = raw + offsetof(DfcLoadedIcon, data);
    if(len <= 4) {
        free(raw);
        return NULL;
    }
    const uint16_t width = (uint16_t)(payload[0] | ((uint16_t)payload[1] << 8));
    const uint16_t height = (uint16_t)(payload[2] | ((uint16_t)payload[3] << 8));
    const uint8_t* frame = payload + 4;
    const size_t frame_len = len - 4;
    const bool valid =
        width > 0 && height > 0 && width <= 128 && height <= 64 &&
        (frame[0] == 0 || (frame[0] == 1 && frame_len >= 4 &&
                           (size_t)(frame[2] | ((size_t)frame[3] << 8)) + 4u == frame_len));
    if(!valid) {
        free(raw);
        return NULL;
    }
    DfcLoadedIcon* loaded = (DfcLoadedIcon*)raw;
    loaded->frame = frame;
    const Icon header = {
        .width = width,
        .height = height,
        .frame_count = 1,
        .frame_rate = 0,
        .frames = &loaded->frame,
    };
    memcpy(&loaded->icon, &header, sizeof(header));
    dfc->icon = &loaded->icon;
    return dfc->icon;
}

// Kept out of dfc_save_card()'s frame so its 64 B buffer does not sit on the
// app stack while dfc_credential_storage_save_*() runs the text-export plugin.
static __attribute__((noinline)) void
    dfc_show_load_error(DfcLoadStatus status, const DfcFileInfo* info) {
    char message[64];
    dfc_load_error_message(status, info, message, sizeof(message));
    dfc_credential_storage_show_error(message);
}

bool dfc_save_card(Dfc* dfc, const char* name) {
    uint8_t* data;
    size_t length;
    const DfcFileInfo info = dfc->card.info;
    const DfcLoadStatus status = dfc_card_host_encode(&dfc->card, &data, &length);
    if(status != DfcLoadOk) {
        dfc_show_load_error(status, &info);
        return false;
    }
    // The text plugin needs the memory of the card. Close the card first, then
    // settle `data` into the vacated lower gap so the text plugin gets one large block.
    dfc_card_host_close(&dfc->card);
    data = dfc_settle(data, length);
    const bool saved = name ? dfc_credential_storage_save_as(name, data, length) :
                              dfc_credential_storage_save_loaded(data, length);
    if(saved) {
        dfc_discard(data, length);
    } else if(dfc_card_host_open(&dfc->card, data, length, &info) == DfcLoadOk) {
        dfc->card.unsaved = true;
    }
    return saved;
}

void dfc_detach_lazy_view(Dfc* dfc, DfcView view) {
    // Removing the active view calls view_dispatcher_set_current_view(vd, NULL),
    // which calls view_dispatcher_stop() and exits the app on the next loop tick.
    // Switch to the permanent Popup anchor first while the app is still running.
    if(dfc->popup) view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
    view_dispatcher_remove_view(dfc->view_dispatcher, view);
}

void dfc_show_status(Dfc* dfc, const char* title) {
    popup_reset(dfc->popup);
    popup_set_header(dfc->popup, title, 64, 32, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
}

Submenu* dfc_submenu_take(Dfc* dfc) {
    if(!dfc->submenu) {
        dfc->submenu = submenu_alloc();
        view_dispatcher_add_view(
            dfc->view_dispatcher, DfcViewMenu, submenu_get_view(dfc->submenu));
    }
    return dfc->submenu;
}

void dfc_submenu_leave(void* context) {
    Dfc* dfc = context;
    if(!dfc->submenu) return;
    dfc_detach_lazy_view(dfc, DfcViewMenu);
    submenu_free(dfc->submenu);
    dfc->submenu = NULL;
}

Widget* dfc_widget_take(Dfc* dfc) {
    if(!dfc->widget) {
        dfc->widget = widget_alloc();
        view_dispatcher_add_view(
            dfc->view_dispatcher, DfcViewWidget, widget_get_view(dfc->widget));
    }
    return dfc->widget;
}

void dfc_widget_leave(void* context) {
    Dfc* dfc = context;
    if(!dfc->widget) return;
    dfc_detach_lazy_view(dfc, DfcViewWidget);
    widget_free(dfc->widget);
    dfc->widget = NULL;
}

TextInput* dfc_text_input_take(Dfc* dfc) {
    if(!dfc->text_input) {
        dfc->text_input = text_input_alloc();
        view_dispatcher_add_view(
            dfc->view_dispatcher, DfcViewTextInput, text_input_get_view(dfc->text_input));
    }
    return dfc->text_input;
}

void dfc_text_input_leave(Dfc* dfc) {
    if(!dfc->text_input) return;
    dfc_detach_lazy_view(dfc, DfcViewTextInput);
    text_input_free(dfc->text_input);
    dfc->text_input = NULL;
}

void dfc_scene_radio_enter(
    Dfc* dfc,
    const char* title,
    const char* icon_asset,
    const char* fail_text,
    bool started) {
    Popup* popup = dfc->popup;
    if(!started) {
        popup_set_header(popup, "Out of memory", 64, 24, AlignCenter, AlignTop);
        popup_set_text(popup, fail_text, 64, 42, AlignCenter, AlignTop);
        popup_set_icon(popup, 0, 0, NULL);
        view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
        return;
    }
    popup_set_header(popup, title, 68, 30, AlignLeft, AlignTop);
    const Icon* icon = dfc_icon_load(dfc, icon_asset);
    if(icon) popup_set_icon(popup, 0, 3, icon);
    dfc_blink_start(dfc);
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
}

void dfc_scene_card_description_show(Dfc* dfc, Widget* widget, const char* title) {
    const DfcCardDescription* card = &dfc->card.description;
    widget_add_string_element(widget, 64, 5, AlignCenter, AlignCenter, FontPrimary, title);
    widget_add_string_element(widget, 64, 20, AlignCenter, AlignCenter, FontSecondary, card->uid);
    widget_add_string_element(
        widget, 64, 30, AlignCenter, AlignCenter, FontSecondary, card->summary[0]);
    widget_add_string_element(
        widget, 64, 40, AlignCenter, AlignCenter, FontSecondary, card->summary[1]);
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewWidget);
}

void dfc_show_timed_popup(
    Dfc* dfc,
    const char* header,
    uint8_t hx,
    uint8_t hy,
    const char* icon_asset,
    uint8_t ix,
    uint8_t iy) {
    Popup* popup = dfc->popup;
    const Icon* icon = dfc_icon_load(dfc, icon_asset);
    if(icon) popup_set_icon(popup, ix, iy, icon);
    popup_set_header(popup, header, hx, hy, AlignLeft, AlignBottom);
    popup_set_timeout(popup, 1500);
    popup_set_context(popup, dfc);
    popup_set_callback(popup, dfc_popup_exit_callback);
    popup_enable_timeout(popup);
    view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
}

void dfc_scene_popup_on_exit(void* context) {
    Dfc* dfc = context;
    popup_reset(dfc->popup);
    dfc_icon_unload(dfc);
}

void dfc_scene_submenu_popup_on_exit(void* context) {
    Dfc* dfc = context;
    dfc_submenu_leave(dfc);
    popup_reset(dfc->popup);
}

bool dfc_scene_timed_popup_on_event(void* context, SceneManagerEvent event) {
    Dfc* dfc = context;
    if((event.type == SceneManagerEventTypeCustom && event.event == DfcCustomEventViewExit) ||
       event.type == SceneManagerEventTypeBack) {
        if(!scene_manager_search_and_switch_to_previous_scene(
               dfc->scene_manager, DfcSceneMainMenu)) {
            view_dispatcher_stop(dfc->view_dispatcher);
        }
        return true;
    }
    return false;
}

void dfc_card_notify(void* context, DfcCardEvent event) {
    static const uint32_t events[] = {
        [DfcCardEventIdle] = DfcCustomEventEmulate,
        [DfcCardEventAppSelected] = DfcCustomEventAppSelected,
        [DfcCardEventAuthenticated] = DfcCustomEventAuthenticated,
        [DfcCardEventFileRequested] = DfcCustomEventFileRequested,
        [DfcCardEventReadDone] = DfcCustomEventPollerSuccess,
        [DfcCardEventReadFailed] = DfcCustomEventPollerError,
    };
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, events[event]);
}

bool dfc_custom_event_callback(void* context, uint32_t event) {
    furi_assert(context);
    Dfc* dfc = context;
#if DFC_ENABLE_LOOPBACK
    if(event == DfcCustomEventLoopback && dfc->link) {
        dfc_loopback_event(dfc->link);
        return true;
    }
#endif
    return dfc->scene_manager ? scene_manager_handle_custom_event(dfc->scene_manager, event) :
                                false;
}

void dfc_submenu_callback(void* context, uint32_t index) {
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, index);
}

void dfc_widget_callback(GuiButtonType result, InputType type, void* context) {
    Dfc* dfc = context;
    if(type == InputTypeShort) {
        view_dispatcher_send_custom_event(dfc->view_dispatcher, result);
    }
}

void dfc_popup_exit_callback(void* context) {
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, DfcCustomEventViewExit);
}

bool dfc_back_event_callback(void* context) {
    furi_assert(context);
    Dfc* dfc = context;
    return dfc->scene_manager ? scene_manager_handle_back_event(dfc->scene_manager) : false;
}

Dfc* dfc_alloc(bool loopback) {
    Dfc* dfc = dfc_try_alloc(sizeof(Dfc));
    if(!dfc) return NULL;
    memset(dfc, 0, sizeof(Dfc));

    dfc->view_dispatcher = view_dispatcher_alloc();
    if(!loopback) dfc->scene_manager = scene_manager_alloc(&dfc_scene_handlers, dfc);
    view_dispatcher_set_event_callback_context(dfc->view_dispatcher, dfc);
    view_dispatcher_set_custom_event_callback(dfc->view_dispatcher, dfc_custom_event_callback);
    view_dispatcher_set_navigation_event_callback(dfc->view_dispatcher, dfc_back_event_callback);

    // Open GUI record
    dfc->gui = furi_record_open(RECORD_GUI);
    view_dispatcher_attach_to_gui(dfc->view_dispatcher, dfc->gui, ViewDispatcherTypeFullscreen);

    // Open Notification record
    dfc->notifications = furi_record_open(RECORD_NOTIFICATION);

    // Popup (only permanent view; Submenu, TextInput, Widget and FileBrowser are lazy)
    dfc->popup = popup_alloc();
    view_dispatcher_add_view(dfc->view_dispatcher, DfcViewPopup, popup_get_view(dfc->popup));

    dfc_credential_storage_init(loopback);

    return dfc;
}

void dfc_free(Dfc* dfc) {
    furi_assert(dfc);

    // The loader can close the app in any scene, and only leaving the scene stops
    // what it started.
    if(dfc->scene_manager) scene_manager_stop(dfc->scene_manager);
    dfc_card_host_stop(&dfc->card, dfc->hardware_test_mode);
    dfc_hardware_profile_write(dfc);
    dfc_card_host_close(&dfc->card);

    // Lazy views
    dfc_submenu_leave(dfc);
    dfc_text_input_leave(dfc);
    dfc_widget_leave(dfc);

    if(dfc->file_browser) {
        file_browser_stop(dfc->file_browser);
        dfc_detach_lazy_view(dfc, DfcViewFileBrowser);
        file_browser_free(dfc->file_browser);
        dfc->file_browser = NULL;
    }

    // Popup (removed last as the anchor view)
    view_dispatcher_remove_view(dfc->view_dispatcher, DfcViewPopup);
    popup_free(dfc->popup);
    dfc->popup = NULL;
    dfc_icon_unload(dfc);

    // View Dispatcher
    view_dispatcher_free(dfc->view_dispatcher);

    // Scene Manager
    if(dfc->scene_manager) scene_manager_free(dfc->scene_manager);

    // GUI
    furi_record_close(RECORD_GUI);
    dfc->gui = NULL;

    // Notifications
    furi_record_close(RECORD_NOTIFICATION);
    dfc->notifications = NULL;

    dfc_credential_storage_deinit();

    free(dfc);
}

void dfc_blink_start(Dfc* dfc) {
    notification_message(dfc->notifications, &sequence_blink_start_blue);
}

void dfc_blink_stop(Dfc* dfc) {
    notification_message(dfc->notifications, &sequence_blink_stop);
}

#ifdef DFC_UNITY_APP
__attribute__((externally_visible)) int32_t dfc_app_main(void* p) {
#else
int32_t dfc_app(void* p) {
#endif
    const char* args = p;
    bool loopback = false;
#if DFC_ENABLE_LOOPBACK
    loopback = args && strcmp(args, DFC_LOOPBACK_ARGUMENT) == 0;
#endif
    dfc_log_memory("before app alloc");
    Dfc* dfc = dfc_alloc(loopback);
    if(!dfc) return -1;
    dfc_log_memory("after app alloc");

#if DFC_ENABLE_LOOPBACK
    // No scene and no radio: the card is driven over the CLI and back leaves the app.
    if(loopback) {
        popup_set_header(dfc->popup, "Loopback", 64, 20, AlignCenter, AlignTop);
        popup_set_text(dfc->popup, "CLI command: dfc", 64, 40, AlignCenter, AlignTop);
        view_dispatcher_switch_to_view(dfc->view_dispatcher, DfcViewPopup);
        dfc->link = dfc_loopback_start(dfc);
        if(dfc->link) {
            view_dispatcher_run(dfc->view_dispatcher);
            dfc_loopback_stop(dfc->link);
            dfc->link = NULL;
        } else {
            dfc_credential_storage_show_error("Out of memory");
        }
        dfc_free(dfc);
        return 0;
    }
#endif

    if(args && args[0]) {
        const char* fixture_path = dfc_launch_hardware_test_path(args);
        const char* emulate_path = fixture_path ? NULL : dfc_launch_emulate_path(args);
        if(fixture_path || emulate_path) {
            const char* path = fixture_path ? fixture_path : emulate_path;
            if(!dfc_load_card(dfc, path, NULL, 0)) {
                dfc_free(dfc);
                return 1;
            }
            furi_string_set_str(dfc_credential_storage_load_path(), path);
            // A hardware-test fixture keeps its special mutation handling; a plain
            // "--emulate" credential behaves like one chosen from the menu, and is
            // named from its file so the UI and navigation markers identify it.
            if(fixture_path) {
                dfc->hardware_test_mode = true;
            } else {
                FuriString* filename = furi_string_alloc();
                path_extract_filename_no_ext(path, filename);
                strlcpy(
                    dfc->credential_name,
                    furi_string_get_cstr(filename),
                    sizeof(dfc->credential_name));
                furi_string_free(filename);
            }
            scene_manager_next_scene(dfc->scene_manager, DfcSceneEmulate);
        } else {
            FURI_LOG_E(TAG, "unrecognized launch argument");
            scene_manager_next_scene(dfc->scene_manager, DfcSceneMainMenu);
        }
    } else {
        scene_manager_next_scene(dfc->scene_manager, DfcSceneMainMenu);
    }

    view_dispatcher_run(dfc->view_dispatcher);

    dfc_free(dfc);

    return 0;
}
