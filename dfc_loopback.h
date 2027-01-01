// SPDX-License-Identifier: AGPL-3.0-only
/* The development link: the CLI command `dfc` drives the emulated card without a
 * radio. Only in a build with DFC_ENABLE_LOOPBACK. */
#pragma once

#include "dfc_i.h"

#if DFC_ENABLE_LOOPBACK

#define DFC_LOOPBACK_ARGUMENT "--loopback"

typedef struct DfcLink DfcLink;

// Registers the command. NULL without memory.
DFC_SHORT_CALL DfcLink* dfc_loopback_start(Dfc* dfc);
// Runs the waiting line. On the app's thread, for DfcCustomEventLoopback.
DFC_SHORT_CALL void dfc_loopback_event(DfcLink* link);
// Removes the command and waits for one in progress. After the view dispatcher
// stopped and while it still exists.
DFC_SHORT_CALL void dfc_loopback_stop(DfcLink* link);

#endif
