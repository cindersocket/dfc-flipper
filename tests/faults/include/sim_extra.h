/* Firmware names the host stubs of the plugin tests do not have. */
#pragma once
#include <furi.h>
typedef enum {
    FuriTimerThreadPriorityNormal,
    FuriTimerThreadPriorityElevated,
} FuriTimerThreadPriority;
void furi_timer_set_thread_priority(FuriTimerThreadPriority priority);
uint32_t furi_get_tick(void);
uint32_t furi_kernel_get_tick_frequency(void);
typedef void* FuriThreadId;
FuriThreadId furi_thread_get_current_id(void);
uint32_t furi_thread_get_stack_space(FuriThreadId thread_id);
// Dropped, but still a use of what is named.
static inline void sim_log(const char* format, ...) {
    (void)format;
}
#define FURI_LOG_I(tag, ...) sim_log(__VA_ARGS__)
#define FURI_LOG_D(tag, ...) sim_log(__VA_ARGS__)
