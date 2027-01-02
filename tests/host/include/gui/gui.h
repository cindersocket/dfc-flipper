/* As much of the firmware's GUI as the menu scenes and dfc_i.h name. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct Gui Gui;
typedef struct Popup Popup;
typedef struct Loading Loading;
typedef struct TextInput TextInput;
typedef struct Widget Widget;
typedef struct FileBrowser FileBrowser;
typedef struct Icon Icon;

typedef enum {
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignCenter,
} Align;
typedef enum {
    GuiButtonTypeLeft,
    GuiButtonTypeCenter,
    GuiButtonTypeRight,
} GuiButtonType;
typedef enum {
    InputTypeShort,
} InputType;
