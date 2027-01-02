#include <flipper_application/flipper_application.h>

#if defined(__arm__) && defined(__GNUC__) && !defined(__clang__)
__attribute__((short_call))
#endif
const FlipperAppPluginDescriptor*
    dfc_text_codec_ep_impl(void);

const FlipperAppPluginDescriptor* dfc_text_codec_ep(void) {
    return dfc_text_codec_ep_impl();
}
