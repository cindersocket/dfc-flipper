#pragma once

#include <stddef.h>
#include <stdint.h>

void furi_hal_random_fill_buf(uint8_t* data, size_t length);

typedef struct {
    uint32_t CYCCNT;
} HostCycleCounter;
extern HostCycleCounter host_cycle_counter;
#define DWT (&host_cycle_counter)

uint32_t furi_hal_cortex_instructions_per_microsecond(void);
