#include "dfc_card_catalog.h"

#include <stdio.h>

DfcLoadStatus dfc_load_status_of_probe(DfcModelStatus status, const DfcFileInfo* info) {
    switch(status) {
    case DfcModelOk:
        return dfc_card_type_is_desfire(info->card_type) ? DfcLoadOk :
               dfc_card_type_name(info->card_type)       ? DfcLoadNotDesfire :
                                                           DfcLoadUnknownCard;
    case DfcModelUnsupported:
        return info->version > DFC_FORMAT_VERSION          ? DfcLoadNewerVersion :
               info->version < DFC_MIN_READ_FORMAT_VERSION ? DfcLoadUnsupportedFeature :
                                                             DfcLoadUnknownCard;
    default:
        return DfcLoadMalformed;
    }
}

DfcLoadStatus dfc_load_status_of_card(DfcCardStatus status) {
    switch(status) {
    case DfcCardOk:
        return DfcLoadOk;
    case DfcCardUnsupported:
        return DfcLoadUnsupportedFeature;
    case DfcCardCapacity:
        return DfcLoadTooLarge;
    case DfcCardOutOfMemory:
        return DfcLoadOutOfMemory;
    case DfcCardUnsupportedAts:
        return DfcLoadUnsupportedAts;
    case DfcCardUnsupportedUid:
        return DfcLoadUnsupportedUid;
    default:
        return DfcLoadMalformed;
    }
}

void dfc_load_error_message(
    DfcLoadStatus status,
    const DfcFileInfo* info,
    char* out,
    size_t capacity) {
    const char* text = "Can not read\nthe file";
    switch(status) {
    case DfcLoadNewerVersion:
        snprintf(
            out,
            capacity,
            "File version %u is\nnewer than this\napp. Update DFC",
            (unsigned)info->version);
        return;
    case DfcLoadUnknownCard:
        snprintf(out, capacity, "Unknown card\ntype %02X.\nUpdate DFC", (unsigned)info->card_type);
        return;
    case DfcLoadNotDesfire:
        snprintf(
            out,
            capacity,
            "%s:\nthis app is for\nDESFire only",
            dfc_card_type_name(info->card_type));
        return;
    case DfcLoadPluginMissing:
        text = "Plugin missing.\nReinstall DFC";
        break;
    case DfcLoadOpenFailed:
        text = "Can not open\nthe file";
        break;
    case DfcLoadMalformed:
        text = "File is damaged\nor not a\ncredential";
        break;
    case DfcLoadUnsupportedFeature:
        text = "Card uses a\nfeature off in\nthis build";
        break;
    case DfcLoadUnsupportedAts:
        text = "Card ATS not\nsupported by\nthis radio";
        break;
    case DfcLoadUnsupportedUid:
        text = "Invalid UID:\nuse 7 bytes\nstarting with 04";
        break;
    case DfcLoadTooLarge:
        text = "Card is too\nlarge for\nthis app";
        break;
    case DfcLoadOutOfMemory:
        text = "Out of memory.\nReboot and\ntry again";
        break;
    case DfcLoadOk:
        break;
    }
    snprintf(out, capacity, "%s", text);
}

static const DfcCardBuild builds[] = {
    // Without what came after EV1
    {"dfc_codec_desfire_ev1", "dfc_card_desfire_ev1", "dfc_reader_ev1"},
    // EV2 and EV3 as access control uses them
    {"dfc_codec_desfire", "dfc_card_desfire", "dfc_reader"},
    // With a transaction MAC, secure dynamic messaging and all else the core has
    {"dfc_codec_desfire_full", "dfc_card_desfire_full", "dfc_reader_full"},
};

const DfcCardBuild* dfc_card_builds(uint8_t card_type, size_t* count) {
    const size_t all = sizeof(builds) / sizeof(builds[0]);
    const size_t first = card_type == DfcCardDesfireEv1 ? 0 : 1;
    *count = dfc_card_type_is_desfire(card_type) ? all - first : 0;
    return builds + first;
}

const DfcBlankCard dfc_blank_cards[] = {
    {"DESFire EV3 8K", "blank/blank-ev3-8k.dfcb"},
    {"DESFire EV3 for doors", "blank/blank-ev3-8k-door.dfcb"},
    {"DESFire EV2 4K", "blank/blank-ev2-4k.dfcb"},
    {"DESFire EV1 2K", "blank/blank-ev1-2k.dfcb"},
};
const size_t dfc_blank_card_count = sizeof(dfc_blank_cards) / sizeof(dfc_blank_cards[0]);
