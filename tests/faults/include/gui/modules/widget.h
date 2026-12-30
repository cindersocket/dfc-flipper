#pragma once
#include <gui/gui.h>
Widget* widget_alloc(void);
void widget_free(Widget* widget);
View* widget_get_view(Widget* widget);
void widget_reset(Widget* widget);
void widget_add_string_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    Align h,
    Align v,
    Font font,
    const char* text);
void widget_add_button_element(
    Widget* widget,
    GuiButtonType button,
    const char* text,
    ButtonCallback callback,
    void* context);
void widget_add_text_box_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    uint8_t height,
    Align h,
    Align v,
    const char* text,
    bool strip);
void widget_add_text_scroll_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    uint8_t height,
    const char* text);
void widget_add_icon_element(Widget* widget, uint8_t x, uint8_t y, const Icon* icon);
