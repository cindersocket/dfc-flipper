#pragma once
#include <gui/gui.h>
Loading* loading_alloc(void);
void loading_free(Loading* loading);
View* loading_get_view(Loading* loading);
