/**
 * @file dong_script_v2.h
 * @brief Public C11/C++20 API for Dong v2 tsfg (v1.0.0-rc.8) Script Engine.
 *
 * Strictly standalone on top of DongView (`dong_view_v2.h`) and `dong_tsfg_abi.h`.
 * Supports VM `.tbc` bytecode, AOT `hot-dll`/`hot-so`, static multi-module AOT `.o`,
 * signed `.tpak` live patching & rollback, quiescent frame-end hot-reload,
 * multi-view shared script engines, timers, requestAnimationFrame, async fetch,
 * SceneGraph, and zero-GC DirectDraw.
 */

#ifndef DONG_SCRIPT_V2_H
#define DONG_SCRIPT_V2_H

#include "dong_view_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DongScriptEngineV2 DongScriptEngineV2;
typedef struct DongStaticTsfgModuleEntry DongStaticTsfgModuleEntry;

typedef enum DongScriptTierV2 {
    DONG_SCRIPT_TIER_NONE        = 0,
    DONG_SCRIPT_TIER_VM          = 1,
    DONG_SCRIPT_TIER_AOT_DYNAMIC = 2,
    DONG_SCRIPT_TIER_AOT_STATIC  = 3,
} DongScriptTierV2;

typedef enum DongScriptArgTypeV2 {
    DONG_SCRIPT_ARG_NONE   = 0,
    DONG_SCRIPT_ARG_I32    = 1,
    DONG_SCRIPT_ARG_I64    = 2,
    DONG_SCRIPT_ARG_U32    = 3,
    DONG_SCRIPT_ARG_U64    = 4,
    DONG_SCRIPT_ARG_F32    = 5,
    DONG_SCRIPT_ARG_F64    = 6,
    DONG_SCRIPT_ARG_BOOL   = 7,
    DONG_SCRIPT_ARG_STRING = 8,
} DongScriptArgTypeV2;

typedef struct DongScriptArgV2 {
    DongScriptArgTypeV2 type;
    union {
        int32_t i32;
        int64_t i64;
        uint32_t u32;
        uint64_t u64;
        float f32;
        double f64;
        int32_t boolean;
        const char* str;
    } value;
} DongScriptArgV2;

typedef struct DongTsfgTrapInfoV2 {
    int32_t trap_code;
    uint32_t pc;
    uint32_t line;
    uint32_t column;
    char trap_name[64];
    char function_name[128];
    char message[256];
} DongTsfgTrapInfoV2;

typedef struct DongTsfgTpakStatusV2 {
    uint8_t mounted;
    uint8_t has_pubkey;
    uint8_t has_base_hash;
    uint8_t reserved;
    uint64_t current_epoch;
    uint32_t patched_fn_count;
    uint32_t vm_fallback_fn_count;
    uint32_t active_module_count;
    uint32_t rollback_count;
    uint32_t consecutive_traps;
} DongTsfgTpakStatusV2;

typedef struct DongTsfgHotReloadStatsV2 {
    uint64_t batch_id;
    uint32_t functions_committed;
    uint32_t committed_modules;
    uint32_t failed_modules;
    uint32_t pending_remaining;
    uint64_t reload_epoch;
} DongTsfgHotReloadStatsV2;

typedef struct DongTsfgAllocatorV2 {
    void* (*alloc)(void* user_data, size_t size, size_t align);
    void* (*realloc)(void* user_data, void* ptr, size_t old_size, size_t new_size, size_t align);
    void (*free)(void* user_data, void* ptr, size_t size, size_t align);
    void* user_data;
} DongTsfgAllocatorV2;

typedef void (*DongHostEventCallbackV2)(const char* event_name,
                                        const char* payload_utf8,
                                        void* user_data);

typedef void (*DongFetchCallbackV2)(DongScriptEngineV2* engine,
                                    uint32_t view_id,
                                    uint32_t req_id,
                                    const char* url_utf8,
                                    void* user_data);

/* ============================================================================
 * Lifecycle, Quota, Allocator & Multi-View Binding
 * ============================================================================ */

DONG_API void dong_script_v2_set_default_heap_quota(size_t heap_bytes, size_t arena_bytes);

DONG_API DongScriptEngineV2* dong_script_v2_create(DongView* primary_view,
                                                   const char* primary_view_name);
DONG_API void dong_script_v2_destroy(DongScriptEngineV2* engine);

DONG_API DongResult dong_script_v2_attach_view(DongScriptEngineV2* engine,
                                               DongView* view,
                                               const char* view_name,
                                               uint32_t* out_view_id);
DONG_API DongResult dong_script_v2_detach_view(DongScriptEngineV2* engine,
                                               DongView* view);

DONG_API DongResult dong_script_v2_set_allocator(DongScriptEngineV2* engine,
                                                 const DongTsfgAllocatorV2* allocator);
DONG_API DongResult dong_script_v2_set_host_event_callback(DongScriptEngineV2* engine,
                                                           DongHostEventCallbackV2 cb,
                                                           void* user_data);
DONG_API DongResult dong_script_v2_set_fetch_callback(DongScriptEngineV2* engine,
                                                      DongFetchCallbackV2 cb,
                                                      void* user_data);
DONG_API DongResult dong_script_v2_complete_fetch(DongScriptEngineV2* engine,
                                                  uint32_t req_id,
                                                  int32_t status,
                                                  const uint8_t* body_ptr,
                                                  size_t body_len,
                                                  const char* err_utf8);

/* ============================================================================
 * Module Loading, HTML <script type="application/tsfg"> Discovery & Calls
 * ============================================================================ */

DONG_API DongResult dong_script_v2_load_scripts_from_view(DongScriptEngineV2* engine,
                                                          DongView* view);
DONG_API DongResult dong_script_v2_load_module(DongScriptEngineV2* engine,
                                               const char* module_path);
DONG_API DongResult dong_script_v2_load_bytecode(DongScriptEngineV2* engine,
                                                 const char* module_name,
                                                 const uint8_t* ptr,
                                                 size_t len);
DONG_API DongResult dong_script_v2_register_static_modules(const DongStaticTsfgModuleEntry* entries,
                                                             size_t count);
DONG_API DongResult dong_script_v2_load_static_module(DongScriptEngineV2* engine,
                                                      const char* module_slug);
DONG_API uint32_t dong_script_v2_get_module_count(const DongScriptEngineV2* engine);
DONG_API DongScriptTierV2 dong_script_v2_get_loaded_tier(const DongScriptEngineV2* engine,
                                                         uint32_t module_index);
DONG_API DongResult dong_script_v2_hot_reload_bytecode(DongScriptEngineV2* engine,
                                                       const char* module_name,
                                                       const uint8_t* ptr,
                                                       size_t len);
DONG_API DongResult dong_script_v2_call(DongScriptEngineV2* engine,
                                        const char* export_name,
                                        const DongScriptArgV2* args,
                                        uint32_t argc,
                                        int64_t* out_i64_result);

/* ============================================================================
 * Frame Tick, Events, Quiescent Hot-Reload & Signed .tpak Live-Patching
 * ============================================================================ */

DONG_API DongResult dong_script_v2_tick(DongScriptEngineV2* engine, float dt_ms);
DONG_API DongResult dong_script_v2_tick_view(DongScriptEngineV2* engine, DongView* view, float dt_ms);

DONG_API DongResult dong_script_v2_set_tpak_public_key(DongScriptEngineV2* engine,
                                                       const uint8_t pubkey32[32]);
DONG_API DongResult dong_script_v2_set_tpak_base_hash(DongScriptEngineV2* engine,
                                                      const uint8_t base_hash32[32]);
DONG_API DongResult dong_script_v2_mount_tpak(DongScriptEngineV2* engine,
                                              const uint8_t* tpak_ptr,
                                              size_t tpak_len,
                                              uint64_t* out_epoch);
DONG_API DongResult dong_script_v2_mount_tpak_file(DongScriptEngineV2* engine,
                                                   const char* tpak_path,
                                                   uint64_t* out_epoch);
DONG_API DongResult dong_script_v2_rollback_tpak(DongScriptEngineV2* engine,
                                                 uint64_t* out_epoch);
DONG_API DongResult dong_script_v2_get_tpak_status(const DongScriptEngineV2* engine,
                                                   DongTsfgTpakStatusV2* out_status);

DONG_API DongBool dong_script_v2_has_pending_hot_reload(const DongScriptEngineV2* engine);
DONG_API DongResult dong_script_v2_commit_pending_hot_reload(DongScriptEngineV2* engine,
                                                             DongTsfgHotReloadStatsV2* out_stats);
DONG_API DongResult dong_script_v2_discard_pending_hot_reload(DongScriptEngineV2* engine);

/* ============================================================================
 * Diagnostics & Telemetry
 * ============================================================================ */

DONG_API uint64_t dong_script_v2_get_gc_alloc_count(const DongScriptEngineV2* engine);
DONG_API int32_t dong_script_v2_get_last_trap(const DongScriptEngineV2* engine);
DONG_API DongBool dong_script_v2_get_last_trap_info(const DongScriptEngineV2* engine,
                                                    DongTsfgTrapInfoV2* out_info);
DONG_API DongResult dong_script_v2_get_last_error(const DongScriptEngineV2* engine,
                                                  char* out_buf,
                                                  size_t out_cap,
                                                  size_t* out_len);
DONG_API void dong_script_v2_clear_last_error(DongScriptEngineV2* engine);
DONG_API DongResult dong_script_v2_export_profile_json(const DongScriptEngineV2* engine,
                                                       char* out_buf,
                                                       size_t out_cap,
                                                       size_t* out_len);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* DONG_SCRIPT_V2_H */
