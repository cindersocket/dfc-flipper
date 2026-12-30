#pragma once
#include <gui/gui.h>
#include <storage/storage.h> // As the firmware's headers bring it along
extern const Icon I_Binary_10px, I_Nfc_10px, I_RFIDDolphinSend_97x61, I_RFIDDolphinReceive_97x61,
    I_DolphinNice_96x59, I_RepoQr, I_DolphinMafia_115x62;
const uint8_t* icon_get_frame_data(const Icon* icon, uint32_t frame);
