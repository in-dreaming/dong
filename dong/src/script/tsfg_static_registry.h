#pragma once

#include <stddef.h>
#include <stdint.h>

#include "tsfg_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

// Descriptor for a statically linked tsfg AOT module compiled with:
//   tsfgc aot <entry.ts> --mode static-obj --static-module <slug> ...
// Generated registrations in `tsfg_static_modules_gen.cpp` override the weak
// default `dong_tsfg_get_static_modules` symbol with all linked modules.
typedef struct DongStaticTsfgModuleEntry {
    const char* slug;
    const TsfgHotModuleDesc* (*get_desc)(void);
    void** (*get_redirect_table_ptr)(void);
    uint32_t (*get_redirect_table_len)(void);
    const TsfgPatchRedirectEntry* (*get_redirect_descriptors_ptr)(void);
    const uint8_t* companion_tbc_ptr;
    size_t companion_tbc_len;
} DongStaticTsfgModuleEntry;

// Returns pointer to the static AOT module table and writes entry count to `out_count`.
// Weak default returns NULL and sets `*out_count = 0`.
const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules(size_t* out_count);

#ifdef __cplusplus
}
#endif
