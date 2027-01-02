#pragma once

#include <stddef.h>

// Tests lower it to run out of memory.
extern size_t host_free_block;
size_t memmgr_heap_get_max_free_block(void);
size_t memmgr_get_free_heap(void);
