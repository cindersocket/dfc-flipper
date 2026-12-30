#pragma once
#include <stdint.h>

typedef struct ViewDispatcher ViewDispatcher;
void view_dispatcher_send_custom_event(ViewDispatcher* dispatcher, uint32_t event);
void view_dispatcher_switch_to_view(ViewDispatcher* dispatcher, uint32_t view);
