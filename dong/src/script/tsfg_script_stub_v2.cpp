// SPDX-License-Identifier: MIT
// Stub implementation of dong_script_v2.h (and dong_tsfg_get_static_modules)
// compiled when building Dong v2 with `-Dtsfg=false`.

#include "dong_script_v2.h"

#include <cstring>

extern "C" {

DONG_API void dong_script_v2_set_default_heap_quota(size_t heap_bytes, size_t arena_bytes) {
    (void)heap_bytes;
    (void)arena_bytes;
}

DONG_API DongScriptEngineV2* dong_script_v2_create(DongView* primary_view,
                                                   const char* primary_view_name) {
    (void)primary_view;
    (void)primary_view_name;
    return nullptr;
}

DONG_API void dong_script_v2_destroy(DongScriptEngineV2* engine) {
    (void)engine;
}

DONG_API DongResult dong_script_v2_attach_view(DongScriptEngineV2* engine,
                                               DongView* view,
                                               const char* view_name,
                                               uint32_t* out_view_id) {
    (void)engine;
    (void)view;
    (void)view_name;
    if (out_view_id) *out_view_id = 0u;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_detach_view(DongScriptEngineV2* engine,
                                               DongView* view) {
    (void)engine;
    (void)view;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_set_allocator(DongScriptEngineV2* engine,
                                                 const DongTsfgAllocatorV2* allocator) {
    (void)engine;
    (void)allocator;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_set_host_event_callback(DongScriptEngineV2* engine,
                                                           DongHostEventCallbackV2 cb,
                                                           void* user_data) {
    (void)engine;
    (void)cb;
    (void)user_data;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_set_fetch_callback(DongScriptEngineV2* engine,
                                                      DongFetchCallbackV2 cb,
                                                      void* user_data) {
    (void)engine;
    (void)cb;
    (void)user_data;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_complete_fetch(DongScriptEngineV2* engine,
                                                  uint32_t req_id,
                                                  int32_t status,
                                                  const uint8_t* body_ptr,
                                                  size_t body_len,
                                                  const char* err_utf8) {
    (void)engine;
    (void)req_id;
    (void)status;
    (void)body_ptr;
    (void)body_len;
    (void)err_utf8;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_load_scripts_from_view(DongScriptEngineV2* engine,
                                                          DongView* view) {
    (void)engine;
    (void)view;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_load_module(DongScriptEngineV2* engine,
                                               const char* module_path) {
    (void)engine;
    (void)module_path;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_load_bytecode(DongScriptEngineV2* engine,
                                                 const char* module_name,
                                                 const uint8_t* ptr,
                                                 size_t len) {
    (void)engine;
    (void)module_name;
    (void)ptr;
    (void)len;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_register_static_modules(const DongStaticTsfgModuleEntry* entries,
                                                             size_t count) {
    (void)entries;
    (void)count;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_load_static_module(DongScriptEngineV2* engine,
                                                      const char* module_slug) {
    (void)engine;
    (void)module_slug;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API uint32_t dong_script_v2_get_module_count(const DongScriptEngineV2* engine) {
    (void)engine;
    return 0u;
}

DONG_API DongScriptTierV2 dong_script_v2_get_loaded_tier(const DongScriptEngineV2* engine,
                                                         uint32_t module_index) {
    (void)engine;
    (void)module_index;
    return DONG_SCRIPT_TIER_NONE;
}

DONG_API DongResult dong_script_v2_hot_reload_bytecode(DongScriptEngineV2* engine,
                                                       const char* module_name,
                                                       const uint8_t* ptr,
                                                       size_t len) {
    (void)engine;
    (void)module_name;
    (void)ptr;
    (void)len;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_call(DongScriptEngineV2* engine,
                                        const char* export_name,
                                        const DongScriptArgV2* args,
                                        uint32_t argc,
                                        int64_t* out_i64_result) {
    (void)engine;
    (void)export_name;
    (void)args;
    (void)argc;
    if (out_i64_result) *out_i64_result = 0;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_tick(DongScriptEngineV2* engine, float dt_ms) {
    (void)engine;
    (void)dt_ms;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_tick_view(DongScriptEngineV2* engine,
                                             DongView* view,
                                             float dt_ms) {
    (void)engine;
    (void)view;
    (void)dt_ms;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_set_tpak_public_key(DongScriptEngineV2* engine,
                                                       const uint8_t pubkey32[32]) {
    (void)engine;
    (void)pubkey32;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_set_tpak_base_hash(DongScriptEngineV2* engine,
                                                      const uint8_t base_hash32[32]) {
    (void)engine;
    (void)base_hash32;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_mount_tpak(DongScriptEngineV2* engine,
                                              const uint8_t* tpak_ptr,
                                              size_t tpak_len,
                                              uint64_t* out_epoch) {
    (void)engine;
    (void)tpak_ptr;
    (void)tpak_len;
    if (out_epoch) *out_epoch = 0u;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_mount_tpak_file(DongScriptEngineV2* engine,
                                                   const char* tpak_path,
                                                   uint64_t* out_epoch) {
    (void)engine;
    (void)tpak_path;
    if (out_epoch) *out_epoch = 0u;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_rollback_tpak(DongScriptEngineV2* engine,
                                                 uint64_t* out_epoch) {
    (void)engine;
    if (out_epoch) *out_epoch = 0u;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_get_tpak_status(const DongScriptEngineV2* engine,
                                                   DongTsfgTpakStatusV2* out_status) {
    (void)engine;
    if (out_status) std::memset(out_status, 0, sizeof(*out_status));
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongBool dong_script_v2_has_pending_hot_reload(const DongScriptEngineV2* engine) {
    (void)engine;
    return DONG_FALSE;
}

DONG_API DongResult dong_script_v2_commit_pending_hot_reload(DongScriptEngineV2* engine,
                                                             DongTsfgHotReloadStatsV2* out_stats) {
    (void)engine;
    if (out_stats) std::memset(out_stats, 0, sizeof(*out_stats));
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API DongResult dong_script_v2_discard_pending_hot_reload(DongScriptEngineV2* engine) {
    (void)engine;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API uint64_t dong_script_v2_get_gc_alloc_count(const DongScriptEngineV2* engine) {
    (void)engine;
    return 0u;
}

DONG_API int32_t dong_script_v2_get_last_trap(const DongScriptEngineV2* engine) {
    (void)engine;
    return 0;
}

DONG_API DongBool dong_script_v2_get_last_trap_info(const DongScriptEngineV2* engine,
                                                    DongTsfgTrapInfoV2* out_info) {
    (void)engine;
    if (out_info) std::memset(out_info, 0, sizeof(*out_info));
    return DONG_FALSE;
}

DONG_API DongResult dong_script_v2_get_last_error(const DongScriptEngineV2* engine,
                                                  char* out_buf,
                                                  size_t out_cap,
                                                  size_t* out_len) {
    (void)engine;
    if (out_buf && out_cap > 0u) out_buf[0] = '\0';
    if (out_len) *out_len = 0u;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API void dong_script_v2_clear_last_error(DongScriptEngineV2* engine) {
    (void)engine;
}

DONG_API DongResult dong_script_v2_export_profile_json(const DongScriptEngineV2* engine,
                                                       char* out_buf,
                                                       size_t out_cap,
                                                       size_t* out_len) {
    (void)engine;
    if (out_buf && out_cap > 0u) out_buf[0] = '\0';
    if (out_len) *out_len = 0u;
    return DONG_RESULT_ERR_NOT_IMPLEMENTED;
}

DONG_API void dong_tsfg_set_static_modules(const DongStaticTsfgModuleEntry* entries, size_t count) {
    (void)entries;
    (void)count;
}

DONG_API const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules(size_t* out_count) {
    if (out_count) *out_count = 0u;
    return nullptr;
}

} // extern "C"
