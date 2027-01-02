/* What the app and the text plugins say to each other. Import turns .dfc text into
 * .dfcb octets and export does the reverse. */
#pragma once

#include "dfc_card_plugin.h"

#define DFC_TEXT_IMPORT_PLUGIN_ID         "dfc_text_import"
#define DFC_TEXT_EXPORT_PLUGIN_ID         "dfc_text_export"
#define DFC_TEXT_IMPORT_FULL_PLUGIN_NAME  "dfc_text_import_full"
#define DFC_TEXT_EXPORT_FULL_PLUGIN_NAME  "dfc_text_export_full"
#define DFC_TEXT_CODEC_PLUGIN_API_VERSION 5

// Gives the next octets, up to `capacity`, and zero at the end.
typedef bool (*DfcTextRead)(void* context, char* out, size_t capacity, size_t* length);
typedef bool (*DfcTextPut)(void* context, const char* data, size_t length);

typedef struct {
    unsigned line; // Zero when no line is to blame
    char message[64];
} DfcTextProblem;

typedef struct {
    // Allocates `*data`, which the caller frees. `size` is that of the whole text.
    DfcCardStatus (*parse)(
        DfcTextRead read,
        void* context,
        size_t size,
        uint8_t** data,
        size_t* length,
        DfcTextProblem* problem);
    // May use `data` as working memory without changing it.
    DfcCardStatus (*write)(uint8_t* data, size_t length, DfcTextPut put, void* context);
} DfcTextCodecPlugin;
