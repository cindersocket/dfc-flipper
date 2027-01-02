#pragma once
#include <furi.h>
#define RECORD_GUI "gui"
typedef struct Gui Gui;
typedef struct View View;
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
    FontPrimary,
    FontSecondary,
} Font;
typedef enum {
    GuiButtonTypeLeft,
    GuiButtonTypeCenter,
    GuiButtonTypeRight,
} GuiButtonType;
typedef enum {
    InputTypeShort,
} InputType;
typedef void (*ButtonCallback)(GuiButtonType result, InputType type, void* context);
