#pragma once

#define RECORD_DIALOGS "dialogs"

typedef struct DialogsApp DialogsApp;

void dialog_message_show_storage_error(DialogsApp* dialogs, const char* text);
