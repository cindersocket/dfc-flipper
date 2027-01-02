#include "../dfc_text_codec_plugin.h"

#include <flipper_application/flipper_application.h>
#include <furi.h>

#include "../dfc_card_status.h"
#include "../dfc_memory.h"
#include "dfc_der.h"
#include "dfc_text.h"

#if defined(DFC_TEXT_IMPORT_PLUGIN)

// Fits the longest representable line: key + ": " + DFC_MAX_FILE_DATA hex pairs + LF.
#define DFC_TEXT_WINDOW_MAX (DFC_TEXT_KEY_MAX + 2u + (DFC_MAX_FILE_DATA * 3u) + 1u)

static DfcCardStatus parse_credential(
    DfcTextRead read,
    void* context,
    size_t size,
    uint8_t** data,
    size_t* length,
    DfcTextError* error) {
    DfcCardStatus status = DfcCardOutOfMemory;
    DfcCredential* credential = dfc_try_alloc(sizeof(DfcCredential));
    // Leave one byte of headroom when the file is shorter than the cap so a
    // final line without trailing LF reaches EOF instead of looking overlong.
    const size_t window_size = size < DFC_TEXT_WINDOW_MAX ? size + 1u :
                                                            (size_t)DFC_TEXT_WINDOW_MAX;
    char* window = credential ? dfc_try_alloc(window_size) : NULL;
    if(window) {
        memset(credential, 0, sizeof(*credential));
        status = dfc_card_status_of(
            dfc_text_parse_stream(credential, read, context, window, window_size, error));
        dfc_discard(window, window_size);
    }
    if(status == DfcCardOk) status = dfc_card_status_of(dfc_der_encoded_size(credential, length));
    if(status == DfcCardOk && !(*data = dfc_try_alloc(*length))) status = DfcCardOutOfMemory;
    if(status == DfcCardOk)
        status = dfc_card_status_of(dfc_der_encode(credential, *data, *length, length));
    dfc_discard(credential, sizeof(*credential));
    return status;
}

static DfcCardStatus plugin_parse(
    DfcTextRead read,
    void* context,
    size_t size,
    uint8_t** data,
    size_t* length,
    DfcTextProblem* problem) {
    DfcTextError error = {0};
    *data = NULL;
    *length = 0;
    const DfcCardStatus status = parse_credential(read, context, size, data, length, &error);
    problem->line = error.line;
    strlcpy(problem->message, error.message, sizeof(problem->message));
    if(status != DfcCardOk) {
        dfc_discard(*data, *length);
        *data = NULL;
    }
    return status;
}

static const DfcTextCodecPlugin codec = {.parse = plugin_parse};
#define PLUGIN_ID DFC_TEXT_IMPORT_PLUGIN_ID

#else

static DfcCardStatus plugin_write(uint8_t* data, size_t length, DfcTextPut put, void* context) {
    DfcCredential* credential = dfc_try_alloc(sizeof(DfcCredential));
    if(!credential) return DfcCardOutOfMemory;
    memset(credential, 0, sizeof(*credential));
    DfcModelStatus status = dfc_der_decode(credential, data, length);
    if(status == DfcModelOk) status = dfc_text_write_stream(credential, put, context);
    dfc_discard(credential, sizeof(*credential));
    return dfc_card_status_of(status);
}

static const DfcTextCodecPlugin codec = {.write = plugin_write};
#define PLUGIN_ID DFC_TEXT_EXPORT_PLUGIN_ID

#endif

static const FlipperAppPluginDescriptor descriptor = {
    .appid = PLUGIN_ID,
    .ep_api_version = DFC_TEXT_CODEC_PLUGIN_API_VERSION,
    .entry_point = &codec,
};

#ifdef DFC_UNITY_PLUGIN
__attribute__((externally_visible)) const FlipperAppPluginDescriptor*
    dfc_text_codec_ep_impl(void) {
#else
const FlipperAppPluginDescriptor* dfc_text_codec_ep(void) {
#endif
    return &descriptor;
}
