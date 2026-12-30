#include "dfc_credential_policy.h"

bool dfc_ats_is_radio_supported(const uint8_t* ats, size_t length) {
    if(length == 0) return true;
    if(!ats || length < 2 || ats[0] != length) return false;

    const uint8_t t0 = ats[1];
    if((t0 & 0x0F) != 5) return false;

    size_t offset = 2;
    if(t0 & 0x10) {
        if(offset >= length) return false;
        offset++;
    }
    if(t0 & 0x20) {
        if(offset >= length || (ats[offset++] >> 4) < 8) return false;
    } else {
        return false;
    }
    if(t0 & 0x40) {
        if(offset >= length || (ats[offset++] & 0x01)) return false;
    }
    return true;
}
