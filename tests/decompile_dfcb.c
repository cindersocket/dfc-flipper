#include <stdio.h>
#include <stdlib.h>

#include "dfc_credential.h"
#include "dfc_der.h"
#include "dfc_text.h"

// Binary (.dfcb) -> text (.dfc): the reverse of compile_dfcb. Runs on a PC, where
// memory is not a constraint, so a credential the Flipper could only save as binary
// can be read and edited here.
int main(int argc, char** argv) {
    if(argc != 3) {
        fprintf(stderr, "usage: %s input.dfcb output.dfc\n", argv[0]);
        return 2;
    }

    FILE* input = fopen(argv[1], "rb");
    if(!input) return 1;
    if(fseek(input, 0, SEEK_END) || ftell(input) < 0) return 1;
    size_t input_len = (size_t)ftell(input);
    rewind(input);
    uint8_t* binary = malloc(input_len);
    if(!binary || fread(binary, 1, input_len, input) != input_len || fclose(input)) return 1;

    if(!dfc_credential_content_is_binary(binary, input_len)) {
        fprintf(
            stderr,
            "%s is text (.dfc) already, not a binary .dfcb; it is readable as is, or "
            "use compile_dfcb to make a .dfcb from it\n",
            argv[1]);
        return 1;
    }

    DfcCredential* credential = dfc_credential_alloc();
    if(!credential) return 1;
    DfcDerStatus decoded = dfc_der_decode(credential, binary, input_len);
    if(decoded != DfcDerOk) {
        fprintf(stderr, "decode: %s\n", dfc_der_status_name(decoded));
        return 1;
    }

    size_t output_len = 0;
    if(dfc_text_write(credential, NULL, 0, &output_len) != DfcTextOk) return 1;
    char* text = malloc(output_len + 1);
    if(!text || dfc_text_write(credential, text, output_len + 1, &output_len) != DfcTextOk)
        return 1;
    FILE* output = fopen(argv[2], "wb");
    if(!output || fwrite(text, 1, output_len, output) != output_len || fclose(output)) return 1;
    printf(
        "%s: %zu applications, %zu files, %zu bytes\n",
        argv[2],
        (size_t)credential->num_apps,
        (size_t)credential->num_files,
        output_len);
    free(text);
    dfc_credential_free(credential);
    free(binary);
    return 0;
}
