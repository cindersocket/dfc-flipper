#pragma once
#include_next <lib/nfc/nfc.h>
Nfc* nfc_alloc(void);
void nfc_free(Nfc* nfc);
