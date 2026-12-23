#pragma once

#include <stddef.h>
#include <stdint.h>

#include "tsfg_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

// Descriptor for a statically linked tsfg AOT module compiled with:
//   tsfgc aot <entry.ts> --mode static-obj --static-module <slug> ...
// Generated `tsfg_static_modules_gen.cpp` provides an explicit registration
// function calling `dong_script_v2_register_static_modules(kModules, count)`
// (avoiding fragile MinGW PE/COFF `__attribute__((weak))` symbol overrides).
// All fields are compile-time constants / function pointers so `kModules[]` stays in pure `.rodata`.
typedef struct DongStaticTsfgModuleEntry {
    const char* slug;
    const char* module_name;
    const TsfgHotModuleDesc* (*get_desc)(void);
    void** (*get_redirect_table_ptr)(void);
    uint32_t (*get_redirect_table_len)(void);
    const TsfgPatchRedirectEntry* (*get_redirect_descriptors_ptr)(void);
    const uint8_t* (*companion_tbc_ptr_fn)(void);
    size_t (*companion_tbc_len_fn)(void);
    uint32_t (*aot_fn_count_fn)(void);
    void* (*aot_get_fn)(uint32_t fn_idx);
} DongStaticTsfgModuleEntry;

// Explicitly register the static AOT module table (passing NULL/0 clears the registry).
void dong_tsfg_set_static_modules(const DongStaticTsfgModuleEntry* entries, size_t count);

// Returns pointer to the explicitly registered static AOT module table and writes entry count to `out_count`.
const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules(size_t* out_count);

#ifdef __cplusplus
}
#endif
