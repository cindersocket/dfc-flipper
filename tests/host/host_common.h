/* What the programs that run the card plugins share. */
#pragma once

#include <furi.h>
#include <toolbox/bit_buffer.h>

#include "../../dfc_card_plugin.h"

struct BitBuffer {
    uint8_t data[512];
    size_t bits;
    size_t capacity;
};

BitBuffer* bit_buffer_alloc(size_t capacity) {
    BitBuffer* buffer = calloc(1, sizeof(*buffer));
    assert(buffer && capacity <= sizeof(buffer->data));
    buffer->capacity = capacity;
    return buffer;
}
void bit_buffer_free(BitBuffer* buffer) {
    free(buffer);
}
void bit_buffer_copy_bits(BitBuffer* buffer, const uint8_t* data, size_t bits) {
    assert((bits + 7) / 8 <= buffer->capacity);
    memcpy(buffer->data, data, (bits + 7) / 8);
    buffer->bits = bits;
}
size_t bit_buffer_get_size(const BitBuffer* buffer) {
    return buffer->bits;
}
const uint8_t* bit_buffer_get_data(const BitBuffer* buffer) {
    return buffer->data;
}

void bit_buffer_reset(BitBuffer* buffer) {
    buffer->bits = 0;
}
void bit_buffer_set_size(BitBuffer* buffer, size_t bits) {
    assert((bits + 7) / 8 <= buffer->capacity);
    buffer->bits = bits;
}
void bit_buffer_copy_bytes(BitBuffer* buffer, const uint8_t* data, size_t length) {
    bit_buffer_copy_bits(buffer, data, length * 8);
}
size_t bit_buffer_get_size_bytes(const BitBuffer* buffer) {
    return (buffer->bits + 7) / 8;
}

static uint8_t* read_file(const char* path, size_t* length) {
    FILE* file = fopen(path, "rb");
    if(!file) return NULL;
    uint8_t* data = malloc(1u << 16);
    *length = fread(data, 1, 1u << 16, file);
    fclose(file);
    return data;
}

// Fills a card from a file. The file's octets are freed at once, and the card is moved
// as the app moves it, so that a pointer kept into either would be caught.
static inline void* read_card(const DfcCardCodec* codec, const char* path, DfcCardStatus* status) {
    size_t length;
    uint8_t* data = read_file(path, &length);
    *status = DfcCardMalformed;
    if(!data) return NULL;
    void* first = malloc(codec->size);
    *status = codec->decode(first, data, length);
    free(data);
    void* card = NULL;
    if(*status == DfcCardOk) {
        card = malloc(codec->size);
        memcpy(card, first, codec->size);
    }
    free(first);
    return card;
}

static inline bool write_card(const DfcCardCodec* codec, const void* card, const char* path) {
    size_t length;
    if(codec->encode(card, NULL, 0, &length) != DfcCardOk) return false;
    uint8_t* data = malloc(length);
    bool ok = codec->encode(card, data, length, &length) == DfcCardOk;
    FILE* file = ok ? fopen(path, "wb") : NULL;
    ok = file && fwrite(data, 1, length, file) == length;
    ok = file && fclose(file) == 0 && ok;
    free(data);
    return ok;
}
