#pragma once

#include <furi.h>

#define RECORD_STORAGE                 "storage"
#define STORAGE_APP_DATA_PATH_PREFIX   "data"
#define STORAGE_APP_ASSETS_PATH_PREFIX "assets"
#define APP_DATA_PATH(path)            STORAGE_APP_DATA_PATH_PREFIX "/" path

typedef struct Storage Storage;
typedef struct File File;
typedef enum {
    FSAM_READ,
    FSAM_WRITE
} FS_AccessMode;
typedef enum {
    FSOM_OPEN_EXISTING,
    FSOM_CREATE_ALWAYS
} FS_OpenMode;
typedef enum {
    FSE_OK,
    FSE_INTERNAL
} FS_Error;

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(File* file, const char* path, FS_AccessMode access, FS_OpenMode mode);
bool storage_file_close(File* file);
size_t storage_file_read(File* file, void* data, size_t length);
size_t storage_file_write(File* file, const void* data, size_t length);
bool storage_file_seek(File* file, uint32_t offset, bool from_start);
bool storage_file_truncate(File* file);
bool storage_file_sync(File* file);
uint64_t storage_file_size(File* file);
FS_Error storage_file_get_error(File* file);
bool storage_file_exists(Storage* storage, const char* path);
bool storage_simply_remove(Storage* storage, const char* path);
FS_Error storage_common_rename(Storage* storage, const char* from, const char* to);
