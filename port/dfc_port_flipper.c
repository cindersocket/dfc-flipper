/* Flipper implementation of the engine's platform interface. */
#include "dfc_port.h"
#include "dfc_build_config.h"
#if DFC_ENABLE_LOOPBACK && DFC_ENABLE_EMULATOR
#include "dfc_loopback_card.h"
#endif

#include <furi.h>
#include <furi/core/memmgr.h>
#include <furi_hal.h>
#include <string.h>
#include <tiny_crypto/config_aes.h>
#include <tiny_crypto/config_des.h>

// The library's default ciphers compute their S-boxes. On the WB55 a long enciphered read
// then starts far later than a reader waits, so card emulator builds without the tables
// must not ship. Reader plugins act as the PCD (no FWT deadline) and may use compact S-boxes.
#if DFC_ENABLE_EMULATOR && !DFC_ENABLE_READER
#if TC_AES_SBOX_MODE != TC_AES_SBOX_MODE_FAST || TC_DES_SBOX_MODE != TC_DES_SBOX_MODE_FAST
#error "Build dfc-flipper with the FAST AES and DES S-box modes"
#endif
#endif

bool dfc_random_fill(uint8_t* buf, size_t len) {
#if DFC_ENABLE_LOOPBACK && DFC_ENABLE_EMULATOR
    // The development link can script a card's challenges.
    bool ok;
    if(dfc_loopback_random_take(buf, len, &ok)) return ok;
#endif
    furi_hal_random_fill_buf(buf, len);
    return true;
}

#if !defined(DFC_PORT_RANDOM_NO_RETRY) || !DFC_PORT_RANDOM_NO_RETRY
void dfc_random_operation_begin(void) {
}

bool dfc_random_failure_is_retryable(void) {
    return false;
}
#endif

void* dfc_platform_alloc(size_t size, DfcAllocTag tag) {
    DFC_UNUSED(tag);
    if(size > memmgr_heap_get_max_free_block()) return NULL;
    void* block = malloc(size);
    if(block) memset(block, 0, size);
    return block;
}

void dfc_platform_free(void* ptr) {
    free(ptr);
}

void dfc_assert_fail(const char* file, int line) {
    FURI_LOG_E("DFC", "Core assertion failed at %s:%d", file, line);
    furi_crash("DFC core assertion failed");
}
