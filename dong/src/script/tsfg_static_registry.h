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
// All fields are compile-time constants / function pointers so `kModules[]` stays in pure `.rodata`
// (zero dynamic local-static initialization / zero `__cxa_guard_acquire`).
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

// Returns pointer to the static AOT module table and writes entry count to `out_count`.
// Weak default returns NULL and sets `*out_count = 0`.
const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules(size_t* out_count);

#if defined(_WIN32) && defined(_MSC_VER)
// COFF/PE weak-default fallback placed in referencing TUs so linking against static `dong_core.lib`
// extracts `dong_tsfg_get_static_modules_default` when no strong `dong_tsfg_get_static_modules`
// override is linked, while strong overrides still win.
const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules_default(size_t* out_count);
#  if defined(_M_IX86)
#    pragma comment(linker, "/alternatename:_dong_tsfg_get_static_modules=_dong_tsfg_get_static_modules_default")
#  else
#    pragma comment(linker, "/alternatename:dong_tsfg_get_static_modules=dong_tsfg_get_static_modules_default")
#  endif
#endif

#ifdef __cplusplus
}
#endif
