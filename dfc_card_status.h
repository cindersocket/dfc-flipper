#pragma once

#include "dfc_card_plugin.h"
#include "dfc_file.h"

static inline DfcCardStatus dfc_card_status_of(DfcModelStatus status) {
    switch(status) {
    case DfcModelOk:
        return DfcCardOk;
    case DfcModelUnsupported:
        return DfcCardUnsupported;
    case DfcModelCapacity:
        return DfcCardCapacity;
    default:
        return DfcCardMalformed;
    }
}
