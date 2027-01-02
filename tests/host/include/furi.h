/* The few firmware functions the plugins use, for running them on a computer. */
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)            ((void)(x))
#define COUNT_OF(x)          (sizeof(x) / sizeof((x)[0]))
#define MIN(a, b)            ((a) < (b) ? (a) : (b))
#define furi_assert(x)       assert(x)
#define furi_check(x)        assert(x)
#define furi_crash(message)  (fputs(message, stderr), abort())
#define FURI_LOG_E(tag, ...) (fprintf(stderr, tag ": " __VA_ARGS__), fputc('\n', stderr))
#define FURI_LOG_W(tag, ...) FURI_LOG_E(tag, __VA_ARGS__)

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

typedef struct FuriString FuriString;
FuriString* furi_string_alloc(void);
void furi_string_reserve(FuriString* string, size_t size);
FuriString* furi_string_alloc_set_str(const char* text);
FuriString* furi_string_alloc_printf(const char* format, ...);
void furi_string_free(FuriString* string);
void furi_string_reset(FuriString* string);
const char* furi_string_get_cstr(const FuriString* string);
size_t furi_string_size(const FuriString* string);
bool furi_string_empty(const FuriString* string);
void furi_string_set_str(FuriString* string, const char* text);
void furi_string_printf(FuriString* string, const char* format, ...);
void furi_string_cat_str(FuriString* string, const char* text);
void furi_string_cat_printf(FuriString* string, const char* format, ...);
void furi_string_left(FuriString* string, size_t length);
bool furi_string_end_with_str(const FuriString* string, const char* end);
#define FURI_TEXT(value) \
    _Generic((value), FuriString *: furi_string_get_cstr, default: furi_same)((const void*)(value))
const char* furi_same(const void* text);
#define furi_string_set(string, value)  furi_string_set_str(string, FURI_TEXT(value))
#define furi_string_alloc_set(value)    furi_string_alloc_set_str(FURI_TEXT(value))
#define furi_string_end_with(string, e) furi_string_end_with_str(string, e)

typedef enum {
    FuriStatusOk,
    FuriStatusError,
} FuriStatus;
typedef enum {
    FuriMutexTypeNormal,
} FuriMutexType;
typedef struct FuriMutex FuriMutex;
typedef struct FuriSemaphore FuriSemaphore;
typedef struct FuriStreamBuffer FuriStreamBuffer;
FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* mutex);
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* mutex);
FuriSemaphore* furi_semaphore_alloc(uint32_t max_count, uint32_t initial_count);
void furi_semaphore_free(FuriSemaphore* semaphore);
FuriStatus furi_semaphore_acquire(FuriSemaphore* semaphore, uint32_t timeout);
FuriStatus furi_semaphore_release(FuriSemaphore* semaphore);
FuriStreamBuffer* furi_stream_buffer_alloc(size_t size, size_t trigger_level);
void furi_stream_buffer_free(FuriStreamBuffer* stream);
size_t furi_stream_buffer_send(
    FuriStreamBuffer* stream,
    const void* data,
    size_t length,
    uint32_t timeout);
size_t furi_stream_buffer_receive(
    FuriStreamBuffer* stream,
    void* data,
    size_t length,
    uint32_t timeout);
void furi_stream_buffer_reset(FuriStreamBuffer* stream);
void furi_delay_ms(uint32_t milliseconds);
uint32_t furi_get_tick(void);
uint32_t furi_kernel_get_tick_frequency(void);
extern uint32_t host_tick_ms;

#ifndef __APPLE__
size_t strlcpy(char* to, const char* from, size_t size);
#endif
