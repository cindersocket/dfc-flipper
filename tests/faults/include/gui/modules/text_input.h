#pragma once
#include <gui/gui.h>
typedef void (*TextInputCallback)(void* context);
typedef bool (*TextInputValidatorCallback)(const char* text, FuriString* error, void* context);
TextInput* text_input_alloc(void);
void text_input_free(TextInput* input);
View* text_input_get_view(TextInput* input);
void text_input_reset(TextInput* input);
void text_input_set_header_text(TextInput* input, const char* text);
void text_input_set_result_callback(
    TextInput* input,
    TextInputCallback callback,
    void* context,
    char* buffer,
    size_t size,
    bool clear);
void text_input_set_validator(TextInput* input, TextInputValidatorCallback callback, void* context);
void* text_input_get_validator_callback_context(TextInput* input);
