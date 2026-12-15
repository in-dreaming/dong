#include "tsfg_static_registry.h"

#if defined(_WIN32) && defined(_MSC_VER)
// COFF/PE weak-default fallback target referenced via /alternatename in tsfg_static_registry.h.
extern "C" const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules_default(size_t* out_count) {
    if (out_count) {
        *out_count = 0u;
    }
    return nullptr;
}
#else
extern "C" __attribute__((weak))
const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules(size_t* out_count) {
    if (out_count) {
        *out_count = 0u;
    }
    return nullptr;
}
#endif
