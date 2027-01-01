/* Flipper implementation of the engine's response buffer.
 *
 * The radio stack has its own BitBuffer. The engine writes here first and the
 * listener copies the finished response across, so neither type leaks into the
 * other.
 */
#include "dfc_bytebuf.h"
#include "dfc_port.h"

#include <string.h>

#include <furi.h>
#include <furi/core/memmgr.h>

DfcByteBuf* dfc_bytebuf_alloc(size_t max_size) {
    if(max_size > DFC_BYTEBUF_MAX || sizeof(DfcByteBuf) > memmgr_heap_get_max_free_block())
        return NULL;
    DfcByteBuf* buffer = malloc(sizeof(DfcByteBuf));
    if(buffer) memset(buffer, 0, sizeof(DfcByteBuf));
    return buffer;
}

void dfc_bytebuf_free(DfcByteBuf* b) {
    free(b);
}

#if !defined(DFC_BYTEBUF_IN_UNITY) || !DFC_BYTEBUF_IN_UNITY
void dfc_bytebuf_reset(DfcByteBuf* b) {
    b->size_bytes = 0;
#ifdef DFC_BYTEBUF_TRACKS_OVERFLOW
    b->overflowed = false;
#endif
}

void dfc_bytebuf_append_bytes(DfcByteBuf* b, const uint8_t* data, size_t len) {
    if(!b || (!data && len > 0) || b->size_bytes > DFC_BYTEBUF_MAX ||
       len > DFC_BYTEBUF_MAX - b->size_bytes) {
#ifdef DFC_BYTEBUF_TRACKS_OVERFLOW
        if(b) b->overflowed = true;
#endif
        return;
    }
    if(len == 0) return;
    memcpy(b->data + b->size_bytes, data, len);
    b->size_bytes += len;
}

void dfc_bytebuf_append_byte(DfcByteBuf* b, uint8_t byte) {
    if(!b || b->size_bytes >= DFC_BYTEBUF_MAX) {
#ifdef DFC_BYTEBUF_TRACKS_OVERFLOW
        if(b) b->overflowed = true;
#endif
        return;
    }
    b->data[b->size_bytes++] = byte;
}

size_t dfc_bytebuf_get_size_bytes(const DfcByteBuf* b) {
    return b->size_bytes;
}

const uint8_t* dfc_bytebuf_get_data(const DfcByteBuf* b) {
    return b->data;
}

uint8_t dfc_bytebuf_get_byte(const DfcByteBuf* b, size_t index) {
    return b && index < b->size_bytes ? b->data[index] : 0;
}

#ifdef DFC_BYTEBUF_TRACKS_OVERFLOW
bool dfc_bytebuf_overflowed(const DfcByteBuf* b) {
    return b && b->overflowed;
}
#endif
#endif
