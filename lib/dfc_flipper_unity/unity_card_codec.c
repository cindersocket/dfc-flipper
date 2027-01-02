/* Single translation unit for dfc_codec_desfire*.fal combining dfc-core
 * codec, Flipper port helpers, credential policy, and codec wrapper. */
#define DFC_UNITY_PLUGIN 1

#define externally_visible
#include "../dfc-core/ports/flipper/unity_desfire_codec.c"
#undef externally_visible
#include "../../port/dfc_port_flipper.c"
#include "../../card_plugin/dfc_credential_policy.c"
#include "../../card_plugin/dfc_card_codec.c"
