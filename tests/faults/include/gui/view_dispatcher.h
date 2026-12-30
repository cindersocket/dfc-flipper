#pragma once
#include <gui/gui.h>
typedef struct ViewDispatcher ViewDispatcher;
typedef enum {
    ViewDispatcherTypeFullscreen,
} ViewDispatcherType;
typedef bool (*ViewDispatcherCustomEventCallback)(void* context, uint32_t event);
typedef bool (*ViewDispatcherNavigationEventCallback)(void* context);
typedef void (*ViewDispatcherTickEventCallback)(void* context);
ViewDispatcher* view_dispatcher_alloc(void);
void view_dispatcher_free(ViewDispatcher* dispatcher);
void view_dispatcher_set_event_callback_context(ViewDispatcher* dispatcher, void* context);
void view_dispatcher_set_custom_event_callback(
    ViewDispatcher* dispatcher,
    ViewDispatcherCustomEventCallback callback);
void view_dispatcher_set_navigation_event_callback(
    ViewDispatcher* dispatcher,
    ViewDispatcherNavigationEventCallback callback);
void view_dispatcher_set_tick_event_callback(
    ViewDispatcher* dispatcher,
    ViewDispatcherTickEventCallback callback,
    uint32_t period);
void view_dispatcher_attach_to_gui(ViewDispatcher* dispatcher, Gui* gui, ViewDispatcherType type);
void view_dispatcher_add_view(ViewDispatcher* dispatcher, uint32_t id, View* view);
void view_dispatcher_remove_view(ViewDispatcher* dispatcher, uint32_t id);
void view_dispatcher_send_custom_event(ViewDispatcher* dispatcher, uint32_t event);
void view_dispatcher_switch_to_view(ViewDispatcher* dispatcher, uint32_t id);
void view_dispatcher_run(ViewDispatcher* dispatcher);
void view_dispatcher_stop(ViewDispatcher* dispatcher);
