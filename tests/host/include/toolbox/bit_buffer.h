#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct BitBuffer BitBuffer;

BitBuffer* bit_buffer_alloc(size_t capacity);
void bit_buffer_free(BitBuffer* buffer);
void bit_buffer_copy_bits(BitBuffer* buffer, const uint8_t* data, size_t bits);
void bit_buffer_reset(BitBuffer* buffer);
void bit_buffer_set_size(BitBuffer* buffer, size_t bits);
void bit_buffer_copy_bytes(BitBuffer* buffer, const uint8_t* data, size_t length);
size_t bit_buffer_get_size_bytes(const BitBuffer* buffer);
size_t bit_buffer_get_size(const BitBuffer* buffer);
const uint8_t* bit_buffer_get_data(const BitBuffer* buffer);
