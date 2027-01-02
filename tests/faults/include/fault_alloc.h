/* Forced into the app, the plugins and the core: their memory goes through the simulator. */
#pragma once

#include <stdlib.h>
#include <string.h>

void* sim_malloc(size_t size, const char* file, int line);
void* sim_calloc(size_t count, size_t size, const char* file, int line);
void sim_free(void* pointer, const char* file, int line);

#define malloc(size)        sim_malloc(size, __FILE__, __LINE__)
#define calloc(count, size) sim_calloc(count, size, __FILE__, __LINE__)
#define free(pointer)       sim_free(pointer, __FILE__, __LINE__)

#include <furi.h>

#ifndef SIM_NO_NOTES
/* The firmware allocates for these too, and stops the device when it can not. */
void sim_note(const char* what, const char* file, int line);
#define SIM_NOTE(call, what)            (sim_note(what, __FILE__, __LINE__), call)
#define furi_string_alloc()             SIM_NOTE(furi_string_alloc(), "furi_string")
#define furi_string_alloc_set_str(text) SIM_NOTE(furi_string_alloc_set_str(text), "furi_string")
#define furi_string_alloc_printf(...) \
    SIM_NOTE(furi_string_alloc_printf(__VA_ARGS__), "furi_string")
#endif
