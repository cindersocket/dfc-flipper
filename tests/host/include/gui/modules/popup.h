#pragma once
#include <gui/gui.h>

void popup_reset(Popup* popup);
void popup_set_header(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical);
