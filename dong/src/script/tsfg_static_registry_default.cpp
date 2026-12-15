#include "tsfg_static_registry.h"

#if defined(_WIN32) && defined(_MSC_VER)
// COFF/PE weak-default fallback via /alternatename when compiled with MSVC or clang-cl.
extern "C" const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules_default(size_t* out_count) {
    if (out_count) {
        *out_count = 0u;
    }
    return nullptr;
}
#pragma comment(linker, "/alternatename:dong_tsfg_get_static_modules=dong_tsfg_get_static_modules_default")
#else
extern "C" __attribute__((weak))
const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules(size_t* out_count) {
    if (out_count) {
        *out_count = 0u;
    }
    return nullptr;
}
#endif
