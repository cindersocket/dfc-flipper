/* Credential files.
 *
 * Call dfc_credential_storage_init once at startup and
 * dfc_credential_storage_deinit at shutdown; everything else uses the handles
 * those open. Cards pass through here as the octets of a .dfcb file.
 */
#pragma once

#include <stdbool.h>

#include <furi.h>

#include "dfc_card_catalog.h"
#include "dfc_paths.h"

#define DFC_FILE_NAME_MAX_LENGTH 32

// The path the loaded credential came from, empty when none was loaded. Owned
// by the storage module; the caller reads it and does not free it.
DFC_SHORT_CALL FuriString* dfc_credential_storage_load_path(void);

// Shows a storage error to the user through the application's dialog handle.
DFC_SHORT_CALL void dfc_credential_storage_show_error(const char* message);

DFC_SHORT_CALL void dfc_credential_storage_init(bool loopback);
DFC_SHORT_CALL void dfc_credential_storage_deinit(void);

// Reads either kind of file and says what it holds. The caller frees `*data` with
// dfc_discard. `info` holds what was found out, even on failure.
DFC_SHORT_CALL DfcLoadStatus dfc_credential_storage_read(
    const char* path,
    uint8_t** data,
    size_t* length,
    DfcFileInfo* info);

// Writes a card as text, or as .dfcb when that fails, and makes that file the
// loaded one. No other file than the loaded one is ever replaced. Shows its own errors. The first gives the card a new name, the
// second updates the loaded file.
DFC_SHORT_CALL bool dfc_credential_storage_save_as(const char* name, uint8_t* data, size_t length);
DFC_SHORT_CALL bool dfc_credential_storage_save_loaded(uint8_t* data, size_t length);
// True when the last successful save had to use .dfcb. The UI says so.
DFC_SHORT_CALL bool dfc_credential_storage_last_save_was_binary(void);

#if DFC_ENABLE_LOOPBACK
// Writes text or .dfcb as the extension of `path` says, replacing what is there.
// The development link asks its user before that.
DFC_SHORT_CALL bool dfc_credential_storage_export(const char* path, uint8_t* data, size_t length);
#endif

DFC_SHORT_CALL bool dfc_credential_delete(const char* name, bool use_load_path);
