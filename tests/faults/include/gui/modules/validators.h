#pragma once
#include <furi.h>
typedef struct ValidatorIsFile ValidatorIsFile;
ValidatorIsFile*
    validator_is_file_alloc_init(const char* folder, const char* extension, const char* current);
void validator_is_file_free(ValidatorIsFile* validator);
bool validator_is_file_callback(const char* text, FuriString* error, void* context);
