// The firmware's strings, as far as the app uses them.
#include <furi.h>
#include <stdarg.h>

struct FuriString {
    char text[8192];
};

static void format_into(FuriString* string, size_t at, const char* format, va_list arguments) {
    const int length = vsnprintf(string->text + at, sizeof(string->text) - at, format, arguments);
    assert(length >= 0 && at + (size_t)length < sizeof(string->text));
}
FuriString* furi_string_alloc(void) {
    return calloc(1, sizeof(FuriString));
}
void furi_string_reserve(FuriString* string, size_t size) {
    assert(string && size < sizeof(string->text));
}
void furi_string_set_str(FuriString* string, const char* text) {
    assert(strlen(text) < sizeof(string->text));
    memmove(string->text, text, strlen(text) + 1);
}
FuriString* furi_string_alloc_set_str(const char* text) {
    FuriString* string = furi_string_alloc();
    furi_string_set_str(string, text);
    return string;
}
FuriString* furi_string_alloc_printf(const char* format, ...) {
    FuriString* string = furi_string_alloc();
    va_list arguments;
    va_start(arguments, format);
    format_into(string, 0, format, arguments);
    va_end(arguments);
    return string;
}
void furi_string_printf(FuriString* string, const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    format_into(string, 0, format, arguments);
    va_end(arguments);
}
void furi_string_cat_str(FuriString* string, const char* text) {
    const size_t at = strlen(string->text);
    const size_t add = strlen(text);
    assert(at + add < sizeof(string->text));
    memcpy(string->text + at, text, add + 1);
}
void furi_string_cat_printf(FuriString* string, const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    format_into(string, strlen(string->text), format, arguments);
    va_end(arguments);
}
void furi_string_free(FuriString* string) {
    free(string);
}
const char* furi_string_get_cstr(const FuriString* string) {
    return string->text;
}
const char* furi_same(const void* text) {
    return text;
}
size_t furi_string_size(const FuriString* string) {
    return strlen(string->text);
}
bool furi_string_empty(const FuriString* string) {
    return !string->text[0];
}
void furi_string_left(FuriString* string, size_t length) {
    if(length < strlen(string->text)) string->text[length] = 0;
}
bool furi_string_end_with_str(const FuriString* string, const char* end) {
    const size_t length = strlen(string->text), wanted = strlen(end);
    return length >= wanted && strcmp(string->text + length - wanted, end) == 0;
}

void furi_string_reset(FuriString* string) {
    string->text[0] = '\0';
}
