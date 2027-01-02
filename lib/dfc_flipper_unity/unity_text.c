/* Single translation unit for dfc_text_{import,export}*.fal combining dfc-core
 * text codec, Flipper port helpers, and text plugin wrapper. */
#define DFC_UNITY_PLUGIN 1

#define externally_visible
#define Storage dfc_mifare_text_storage_t
#include "../dfc-core/ports/flipper/unity_text.c"
#undef Storage
#undef externally_visible
#include "../../port/dfc_port_flipper.c"
#include "../../text_plugin/dfc_text_codec.c"
