#include <furi.h>
#include <furi/core/memmgr.h>
#include <furi_hal.h>

HostCycleCounter host_cycle_counter;
uint32_t host_tick_ms;

uint32_t furi_get_tick(void) {
    return host_tick_ms;
}

uint32_t furi_kernel_get_tick_frequency(void) {
    return 1000u;
}

// Predictable, so a session can be repeated.
void furi_hal_random_fill_buf(uint8_t* data, size_t length) {
    static uint8_t next = 1;
    for(size_t i = 0; i < length; i++)
        data[i] = next++;
}

size_t host_free_block = 1u << 20;
size_t memmgr_heap_get_max_free_block(void) {
    return host_free_block;
}

#ifndef __APPLE__
size_t strlcpy(char* to, const char* from, size_t size) {
    snprintf(to, size, "%s", from);
    return strlen(from);
}
#endif
