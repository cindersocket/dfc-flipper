#pragma once
typedef enum {
    DolphinDeedNfcRead,
    DolphinDeedNfcReadSuccess,
    DolphinDeedNfcSave,
    DolphinDeedNfcEmulate,
} DolphinDeed;
void dolphin_deed(DolphinDeed deed);
