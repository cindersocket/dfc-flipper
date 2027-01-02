#pragma once
#include <furi.h>
void path_extract_dirname(const char* path, FuriString* directory);
void path_extract_filename(FuriString* path, FuriString* name, bool trim_extension);
void path_extract_filename_no_ext(const char* path, FuriString* name);
