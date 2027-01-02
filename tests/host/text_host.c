/* Runs a text plugin on a computer: text_host INPUT OUTPUT */
#include <furi.h>
#include <flipper_application/flipper_application.h>

#include "../../dfc_text_codec_plugin.h"
#include "dfc_file.h"

const FlipperAppPluginDescriptor* dfc_text_codec_ep(void);

#ifdef DFC_TEXT_IMPORT_PLUGIN
static bool read_piece(void* context, char* out, size_t capacity, size_t* length) {
    *length = fread(out, 1, capacity, context);
    return !ferror((FILE*)context);
}
#else
static bool put(void* context, const char* data, size_t length) {
    return fwrite(data, 1, length, context) == length;
}
#endif

int main(int argc, char** argv) {
    FILE* input = argc == 3 ? fopen(argv[1], "rb") : NULL;
    if(!input) {
        fprintf(stderr, "usage: %s input output\n", argv[0]);
        return 2;
    }
    static uint8_t raw[1u << 16];
    size_t length = fread(raw, 1, sizeof(raw), input);
    DfcFileInfo info;
    DfcModelStatus probed = dfc_file_probe(raw, length, &info);
    if(probed != DfcModelOk) {
        fprintf(
            stderr,
            "%s: %s (version %u, card type %02X)\n",
            argv[1],
            dfc_der_status_name(probed),
            info.version,
            info.card_type);
        return 1;
    }
    if(!dfc_card_type_is_desfire(info.card_type)) {
        fprintf(
            stderr, "%s: %s is not a DESFire card\n", argv[1], dfc_card_type_name(info.card_type));
        return 1;
    }
    const DfcTextCodecPlugin* codec = dfc_text_codec_ep()->entry_point;
#ifdef DFC_TEXT_IMPORT_PLUGIN
    if(!info.text) {
        fprintf(stderr, "%s is a binary .dfcb already; use decompile_dfcb for text\n", argv[1]);
        return 1;
    }
    rewind(input);
    uint8_t* data;
    DfcTextProblem problem;
    const DfcCardStatus status = codec->parse(read_piece, input, length, &data, &length, &problem);
    if(status != DfcCardOk) {
        fprintf(stderr, "line %u: %s\n", problem.line, problem.message);
        return 1;
    }
    FILE* output = fopen(argv[2], "wb");
    if(!output || fwrite(data, 1, length, output) != length || fclose(output)) return 1;
    free(data);
#else
    if(info.text) {
        fprintf(stderr, "%s is text already; use compile_dfcb for a .dfcb\n", argv[1]);
        return 1;
    }
    FILE* output = fopen(argv[2], "wb");
    const DfcCardStatus status = codec->write(raw, length, put, output);
    if(!output || fclose(output) || status != DfcCardOk) {
        fprintf(stderr, "cannot write: %u\n", (unsigned)status);
        return 1;
    }
#endif
    fclose(input);
    printf("%s: %s\n", argv[2], dfc_card_type_name(info.card_type));
    return 0;
}
