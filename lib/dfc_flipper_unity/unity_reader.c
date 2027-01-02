/* Single translation unit for dfc_reader*.fal combining dfc-core reader,
 * tiny-crypto-c (including CRC), Flipper port helpers, and reader wrapper. */
#define DFC_UNITY_PLUGIN 1

#define externally_visible
#include "../dfc-core/ports/flipper/unity_desfire_reader.c"
#undef externally_visible
#include "../tiny-crypto-c/src/crc.c"
#include "../../port/dfc_port_flipper.c"
#include "../../port/dfc_bytebuf_flipper.c"
#include "../../reader_plugin/dfc_reader_plugin.c"
