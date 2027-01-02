/* Memory for keys and card data, used by the app and its plugins. */
#pragma once

#include <stdint.h>
#include <string.h>

#include <furi.h>
#include <furi/core/memmgr.h>

// malloc stops the app when memory runs out. This returns NULL.
static inline void* dfc_try_alloc(size_t size) {
    return size && size <= memmgr_heap_get_max_free_block() ? malloc(size) : NULL;
}

// Wipes in place without freeing.
static inline void dfc_wipe(void* data, size_t size) {
    if(!data || !size) return;
    memset(data, 0, size);
    __asm__ volatile("" : : "r"(data) : "memory");
}

// Wipes and frees. NULL is fine.
static inline void dfc_discard(void* data, size_t size) {
    if(!data) return;
    memset(data, 0, size);
    // Keeps the compiler from dropping a memset whose result nothing reads.
    __asm__ volatile("" : : "r"(data) : "memory");
    free(data);
}

// A block made while a plugin was loaded lies behind it and splits the memory that
// the plugin leaves. Moved to the lowest gap, it lets a large plugin load again.
// Only for memory without a pointer into itself.
static inline void* dfc_settle(void* data, size_t size) {
    void* moved = data ? dfc_try_alloc(size) : NULL;
    if(!moved) return data;
    if((uintptr_t)moved >= (uintptr_t)data) {
        free(moved);
        return data;
    }
    memcpy(moved, data, size);
    dfc_discard(data, size);
    return moved;
}
