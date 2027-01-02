/* Single translation unit for dfc_card_desfire*.fal combining dfc-core,
 * tiny-crypto-c (including CRC), Flipper port helpers, radio transport,
 * and the card engine wrapper. */
#define DFC_UNITY_PLUGIN 1

/* All core callers live in this unity TU; let -fwhole-program internalize
 * core entry points (only dfc_card_plugin_ep_impl is exported below). */
#define externally_visible
#include "../dfc-core/ports/flipper/unity_desfire_engine.c"
#undef externally_visible
#include "../tiny-crypto-c/src/crc.c"
#include "../../port/dfc_port_flipper.c"
#include "../../port/dfc_bytebuf_flipper.c"
#include "../../card_plugin/dfc_card_radio.c"
#include "../../card_plugin/dfc_card_desfire.c"
