#include "dfc_launch_policy.h"

#include "dfc_paths.h"

#define DFC_EMULATE_ARGUMENT       "--emulate "
#define DFC_HARDWARE_TEST_ARGUMENT "--hardware-test "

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

    const bool usable = allow_text ? dfc_path_is_card(path) :
                                     dfc_path_has_extension(path, DFC_BINARY_EXTENSION);
    return usable ? path : NULL;
}

const char* dfc_launch_emulate_path(const char* args) {
    return dfc_launch_path(args, DFC_EMULATE_ARGUMENT, DFC_APP_DATA_DIRECTORY, true);
}

const char* dfc_launch_hardware_test_path(const char* args) {
    return dfc_launch_path(args, DFC_HARDWARE_TEST_ARGUMENT, DFC_HARDWARE_TEST_DIRECTORY, false);
}
