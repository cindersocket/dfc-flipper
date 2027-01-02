#include <dfc_icons.h>
#include <stdint.h>

#if defined(__arm__) && defined(__GNUC__) && !defined(__clang__)
__attribute__((short_call))
#endif
int32_t
    dfc_app_main(void* p);

int32_t dfc_app(void* p) {
    return dfc_app_main(p);
}
