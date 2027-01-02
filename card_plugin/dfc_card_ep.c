#include <flipper_application/flipper_application.h>

#if defined(__arm__) && defined(__GNUC__) && !defined(__clang__)
__attribute__((short_call))
#endif
const FlipperAppPluginDescriptor*
    dfc_card_plugin_ep_impl(void);

const FlipperAppPluginDescriptor* dfc_card_plugin_ep(void) {
    return dfc_card_plugin_ep_impl();
}
