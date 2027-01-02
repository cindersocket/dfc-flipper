/* Where the app keeps its files and how they are named. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define DFC_APP_EXTENSION           ".dfc"
#define DFC_BINARY_EXTENSION        ".dfcb"
#define DFC_APP_DATA_DIRECTORY      "/ext/apps_data/dfc/"
#define DFC_HARDWARE_TEST_DIRECTORY DFC_APP_DATA_DIRECTORY ".hardware-test/"

static inline bool dfc_path_has_extension(const char* path, const char* extension) {
    const size_t path_length = strlen(path);
    const size_t extension_length = strlen(extension);
    return path_length > extension_length &&
           strcmp(path + path_length - extension_length, extension) == 0;
}

static inline bool dfc_path_is_card(const char* path) {
    return dfc_path_has_extension(path, DFC_APP_EXTENSION) ||
           dfc_path_has_extension(path, DFC_BINARY_EXTENSION);
}
