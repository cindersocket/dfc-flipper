#include "dfc_launch_policy.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define DFC_EMULATE_ARGUMENT         "--emulate "
#define DFC_HARDWARE_TEST_ARGUMENT   "--hardware-test "
#define DFC_APP_DATA_DIRECTORY       "/ext/apps_data/dfc/"
#define DFC_HARDWARE_TEST_DIRECTORY  DFC_APP_DATA_DIRECTORY ".hardware-test/"
#define DFC_TEXT_EXTENSION           ".dfc"
#define DFC_BINARY_EXTENSION_LITERAL ".dfcb"

static bool dfc_path_has_extension(const char* path, const char* extension) {
    const size_t path_length = strlen(path);
    const size_t extension_length = strlen(extension);
    return path_length > extension_length &&
           strcmp(path + path_length - extension_length, extension) == 0;
}

static bool dfc_path_has_parent_component(const char* path) {
    for(const char* segment = path; segment && *segment;) {
        const char* end = strchr(segment, '/');
        const size_t length = end ? (size_t)(end - segment) : strlen(segment);
        if(length == 2 && segment[0] == '.' && segment[1] == '.') return true;
        segment = end ? end + 1 : NULL;
    }
    return false;
}

static const char* dfc_launch_path(
    const char* args,
    const char* argument,
    const char* directory,
    bool allow_text) {
    if(!args) return NULL;
    const size_t argument_length = strlen(argument);
    if(strncmp(args, argument, argument_length) != 0) return NULL;

    const char* path = args + argument_length;
    const size_t directory_length = strlen(directory);
    if(strncmp(path, directory, directory_length) != 0 || path[directory_length] == '\0' ||
       dfc_path_has_parent_component(path)) {
        return NULL;
    }

    if(dfc_path_has_extension(path, DFC_BINARY_EXTENSION_LITERAL) ||
       (allow_text && dfc_path_has_extension(path, DFC_TEXT_EXTENSION))) {
        return path;
    }
    return NULL;
}

const char* dfc_launch_emulate_path(const char* args) {
    return dfc_launch_path(args, DFC_EMULATE_ARGUMENT, DFC_APP_DATA_DIRECTORY, true);
}

const char* dfc_launch_hardware_test_path(const char* args) {
    return dfc_launch_path(args, DFC_HARDWARE_TEST_ARGUMENT, DFC_HARDWARE_TEST_DIRECTORY, false);
}
