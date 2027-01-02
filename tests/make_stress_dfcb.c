#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dfc_credential.h"
#include "dfc_der.h"

int main(int argc, char** argv) {
    if(argc < 4 || argc > 6) {
        fprintf(
            stderr,
            "usage: %s output.dfcb app-count file-bytes [generation [file-count]]\n",
            argv[0]);
        return 2;
    }

    char* end = NULL;
    unsigned long app_count = strtoul(argv[2], &end, 10);
    if(*end || app_count == 0 || app_count > DFC_MAX_APPS) return 2;
    unsigned long file_bytes = strtoul(argv[3], &end, 10);
    if(*end || file_bytes > DFC_FILE_POOL_SIZE || file_bytes > DfcStorage8KByteCount) return 2;
    unsigned long generation = 1;
    if(argc >= 5) generation = strtoul(argv[4], &end, 10);
    if((argc >= 5 && *end) || generation < 1 || generation > 3) return 2;
    unsigned long file_count = 0;
    if(argc == 6) {
        file_count = strtoul(argv[5], &end, 10);
        if(*end || file_count > DFC_MAX_FILES || (file_count == 0) != (file_bytes == 0)) return 2;
    } else if(file_bytes) {
        file_count = (file_bytes + DFC_MAX_FILE_DATA - 1) / DFC_MAX_FILE_DATA;
    }

    DfcCredential* credential = dfc_credential_alloc();
    if(!credential) return 1;
    dfc_credential_init_factory(credential);
    credential->card.generation = (DfcGeneration)generation;
    credential->card.storage = file_bytes > DfcStorage4KByteCount ? DfcStorage8KByteCount :
                                                                    DfcStorage4KByteCount;
    memcpy(credential->uid, (const uint8_t[]){0x04, 0x53, 0x54, 0x52, 0x45, 0x53, 0x53}, 7);

    for(unsigned long i = 0; i < app_count; i++) {
        const uint8_t aid[3] = {(uint8_t)(i + 1), 0, 0};
        if(!dfc_credential_create_application_desfire_order(
               credential, aid, 0x0F, DFC_KEY_TYPE_DES_2K3DES | 1)) {
            fprintf(stderr, "cannot add application %lu\n", i);
            return 1;
        }
    }

    unsigned long remaining = file_bytes;
    for(unsigned long i = 0; i < file_count; i++) {
        const unsigned long files_left = file_count - i;
        size_t length = (remaining + files_left - 1) / files_left;
        if(length > DFC_MAX_FILE_DATA) length = DFC_MAX_FILE_DATA;
        const size_t app_index = i % app_count;
        const uint8_t number = (uint8_t)(i / app_count);
        DfcFile* file = dfc_credential_create_file(credential, app_index, number);
        if(!file || !dfc_file_resize(credential, file, length)) {
            fprintf(stderr, "cannot add file %u to application %zu\n", number, app_index);
            return 1;
        }
        file->type = 0x00;
        file->comm_settings = DFC_COMM_PLAIN;
        file->access_rights = 0xEEEE;
        if(!dfc_file_set_declared_size(file, length)) return 1;
        file->contents_complete = true;
        memset(dfc_file_data(credential, file), (int)number, length);
        remaining -= length;
    }

    size_t size = 0;
    DfcDerStatus status = dfc_der_encoded_size(credential, &size);
    if(status != DfcDerOk) {
        fprintf(stderr, "credential rejected: %s\n", dfc_der_status_name(status));
        return 1;
    }
    uint8_t* data = malloc(size);
    if(!data || dfc_der_encode(credential, data, size, &size) != DfcDerOk) return 1;

    FILE* output = fopen(argv[1], "wb");
    if(!output || fwrite(data, 1, size, output) != size || fclose(output)) return 1;
    printf(
        "%s: %lu apps, %lu files, %lu file bytes, %zu encoded bytes\n",
        argv[1],
        app_count,
        file_count,
        file_bytes,
        size);
    free(data);
    dfc_credential_free(credential);
    return 0;
}
