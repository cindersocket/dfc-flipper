/* Codec plugin for DESFire: reads a .dfcb file into the memory of a card, says what
 * the card is, and writes it back. It has no part of the emulator. */
#include "dfc_credential_policy.h"
#include "../dfc_card_status.h"

#include <flipper_application/flipper_application.h>
#include <furi.h>

#include "dfc_credential.h"
#include "dfc_der.h"
#include "dfc_model.h"

// The core decodes a card of any generation that uses nothing the build lacks. A
// build without a generation would still answer as that card and then fail its
// commands, so such a card is for a larger build.
static bool generation_is_built(const DfcCredential* credential) {
    switch(credential->card.generation) {
    case DfcGenerationEv1:
        return DFC_ENABLE_GENERATION_EV1;
    case DfcGenerationEv2:
        return DFC_ENABLE_GENERATION_EV2;
    case DfcGenerationEv3:
        return DFC_ENABLE_GENERATION_EV3;
    default:
        return false;
    }
}

static DfcCardStatus check(const DfcCredential* credential) {
    if(!generation_is_built(credential)) return DfcCardUnsupported;
    if(!dfc_credential_uid_is_detectable(credential)) return DfcCardUnsupportedUid;
    if(!dfc_credential_picc_ats_is_consistent(credential) ||
       !dfc_ats_is_radio_supported(credential->picc_ats, credential->picc_ats_len))
        return DfcCardUnsupportedAts;
    return DfcCardOk;
}

static DfcCardStatus card_decode(void* card, const uint8_t* data, size_t length) {
    DfcCredential* credential = card;
    memset(credential, 0, sizeof(*credential));
    DfcCardStatus status = dfc_card_status_of(dfc_der_decode(credential, data, length));
    if(status == DfcCardOk) status = check(credential);
    // A card that is refused leaves no keys behind.
    if(status != DfcCardOk) dfc_credential_clear(credential);
    return status;
}

static bool has_key(const DfcCredential* credential, const DfcApplication* app) {
    const size_t count = app ? app->num_keys : 1;
    const size_t length = app ? app->key_len : credential->picc_key_len;
    for(size_t i = 0; i < count; i++) {
        const uint8_t* key = dfc_credential_key_const(credential, app, i);
        if(!key) continue;
        for(size_t j = 0; j < length; j++)
            if(key[j]) return true;
    }
    return false;
}

static void card_describe(const void* card, DfcCardDescription* description) {
    static const char hex[] = "0123456789ABCDEF";
    const DfcCredential* credential = card;
    const DfcApplication* app = dfc_credential_get_primary_application_const(credential);
    memcpy(description->uid, "UID: ", 5);
    size_t at = 5;
    for(size_t i = 0; i < credential->uid_len && at + 2 < sizeof(description->uid); i++) {
        const uint8_t b = credential->uid[i];
        description->uid[at++] = hex[b >> 4];
        description->uid[at++] = hex[b & 0x0Fu];
    }
    description->uid[at] = '\0';
    if(app)
        snprintf(
            description->summary[0],
            sizeof(description->summary[0]),
            "DESFire, AID %02X%02X%02X",
            app->aid[0],
            app->aid[1],
            app->aid[2]);
    else
        snprintf(description->summary[0], sizeof(description->summary[0]), "DESFire, no AID");
    snprintf(
        description->summary[1],
        sizeof(description->summary[1]),
        "%u app(s), %u file(s)%s",
        (unsigned)credential->num_apps,
        (unsigned)credential->num_files,
        has_key(credential, app) ? " +keys" : "");
}

static DfcCardStatus card_encode(const void* card, uint8_t* out, size_t capacity, size_t* length) {
    if(!out) return dfc_card_status_of(dfc_der_encoded_size(card, length));
    return dfc_card_status_of(dfc_der_encode(card, out, capacity, length));
}

static const DfcCardCodec codec = {
    .layout = DFC_MODEL_LAYOUT,
    .size = sizeof(DfcCredential),
    .decode = card_decode,
    .describe = card_describe,
    .encode = card_encode,
};

static const FlipperAppPluginDescriptor descriptor = {
    .appid = DFC_CARD_CODEC_ID,
    .ep_api_version = DFC_CARD_CODEC_API_VERSION,
    .entry_point = &codec,
};

#ifdef DFC_UNITY_PLUGIN
__attribute__((externally_visible)) const FlipperAppPluginDescriptor*
    dfc_card_codec_ep_impl(void) {
#else
const FlipperAppPluginDescriptor* dfc_card_codec_ep(void) {
#endif
    return &descriptor;
}
