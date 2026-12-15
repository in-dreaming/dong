#define DONG_DISABLE_VIEW_API
#include "dong.h"
#include "dong_drawlist.h"

#include "core/dong_context.hpp"
#include "core/engine_view.hpp"
#include "core/profiler.h"
#include "render/text_renderer_mode.hpp"
#include "render/drawlist_emitter.hpp"
#include "render/font_resolver.hpp"
#include "render/gpu_ir.hpp"
#include "script/script_engine.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

namespace {

static inline bool pluginCanLog(const dong_plugin_vtable_t* plugin) {
    return plugin && plugin->log;
}

static inline void pluginLog(const dong_plugin_vtable_t* plugin, void* plugin_user,
                             dong_log_level_t level, const char* msg) {
    if (!pluginCanLog(plugin) || !msg) {
        return;
    }
    plugin->log(plugin_user, level, msg);
}

template <typename SE>
void callSetDefaultHeapQuotaIfAvailable(size_t heap_bytes, size_t arena_bytes) {
    if constexpr (requires { SE::setDefaultHeapQuota(heap_bytes, arena_bytes); }) {
        SE::setDefaultHeapQuota(heap_bytes, arena_bytes);
    } else {
        (void)heap_bytes;
        (void)arena_bytes;
    }
}

} // namespace

extern "C" {

struct dong_context_t {
    std::shared_ptr<dong::DongContext> impl;
};

struct dong_engine_t {
    const dong_plugin_vtable_t* plugin = nullptr;
    void* plugin_user = nullptr;

    uint32_t width = 960;
    uint32_t height = 540;

    std::unique_ptr<dong::EngineView> view;
};

static inline dong_engine_t* asEngine(dong_engine_t* engine) {
    return engine;
}

static inline const dong_engine_t* asEngineConst(const dong_engine_t* engine) {
    return engine;
}

dong_result_t dong_engine_create(const dong_engine_desc_t* desc, dong_engine_t** out_engine) {
    if (!desc || !out_engine) {
        return DONG_ERR_INVALID_ARG;
    }
    *out_engine = nullptr;

    if (desc->api_version != DONG_API_VERSION) {
        return DONG_ERR_VERSION_MISMATCH;
    }

    if (desc->plugin) {
        if (desc->plugin_api_version != DONG_PLUGIN_API_VERSION) {
            return DONG_ERR_VERSION_MISMATCH;
        }
        if (desc->plugin->info.plugin_api_version != DONG_PLUGIN_API_VERSION) {
            return DONG_ERR_VERSION_MISMATCH;
        }
    }

    const uint32_t w = desc->width > 0 ? desc->width : 960;
    const uint32_t h = desc->height > 0 ? desc->height : 540;

    auto* engine = new (std::nothrow) dong_engine_t();
    if (!engine) {
        return DONG_ERR_INTERNAL;
    }
    engine->plugin = desc->plugin;
    engine->plugin_user = desc->plugin_user;
    engine->width = w;
    engine->height = h;

    auto shared_ctx = desc->context
        ? dong::unwrapDongContext(desc->context)
        : dong::DongContext::defaultContext();
    engine->view.reset(new (std::nothrow) dong::EngineView(w, h, std::move(shared_ctx)));
    if (!engine->view || !engine->view->isInitialized()) {
        delete engine;
        return DONG_ERR_INTERNAL;
    }

    if (engine->plugin) {
        engine->view->setPlugin(engine->plugin, engine->plugin_user);
    }

    if (desc->html) {
        (void)engine->view->loadHTML(desc->html);
    }

    if (pluginCanLog(engine->plugin)) {
        char msg[256];
        std::snprintf(msg, sizeof(msg), "Engine created (%ux%u, html=%s)",
                      engine->width, engine->height, desc->html ? "loaded" : "none");
        pluginLog(engine->plugin, engine->plugin_user, DONG_LOG_INFO, msg);
    }

    *out_engine = engine;
    return DONG_OK;
}

void dong_engine_destroy(dong_engine_t* engine) {
    auto* e = asEngine(engine);
    if (!e) {
        return;
    }

    if (dong_profiler_is_enabled()) {
        const char* path = std::getenv("DONG_PROFILER_OUTPUT");
        if (!path || !path[0]) path = std::getenv("DONG_PROFILE_OUTPUT");
        const char* out = (path && path[0]) ? path : "dong_profile.json";
        if (dong_profiler_dump(out) == 0) {
            fprintf(stderr, "[Profiler] Trace saved to %s\n", out);
        }
    }

    if (pluginCanLog(e->plugin)) {
        pluginLog(e->plugin, e->plugin_user, DONG_LOG_INFO, "Engine destroyed");
    }

    delete e;
}

dong_result_t dong_engine_tick(dong_engine_t* engine) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    return e->view->tick() ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_load_html(dong_engine_t* engine, const char* html) {
    auto* e = asEngine(engine);
    if (!e || !e->view || !html) {
        return DONG_ERR_INVALID_ARG;
    }

    if (!e->view->loadHTML(html)) {
        return DONG_ERR_INTERNAL;
    }

    if (pluginCanLog(e->plugin)) {
        pluginLog(e->plugin, e->plugin_user, DONG_LOG_INFO, "HTML loaded");
    }

    return DONG_OK;
}

dong_result_t dong_engine_resize(dong_engine_t* engine, uint32_t width, uint32_t height) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->width = width;
    e->height = height;
    e->view->resize(width, height);
    return DONG_OK;
}

dong_result_t dong_engine_set_gpu(dong_engine_t* engine, void* gpu_device, void* window) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    if (!e->view->setGPU(gpu_device, window)) {
        return DONG_ERR_INTERNAL;
    }

    if (pluginCanLog(e->plugin)) {
        pluginLog(e->plugin, e->plugin_user, DONG_LOG_INFO, "GPU device set");
    }

    return DONG_OK;
}

dong_result_t dong_engine_set_resource_root(dong_engine_t* engine, const char* root) {
    auto* e = asEngine(engine);
    if (!e || !e->view || !root) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->setResourceRoot(root);
    return DONG_OK;
}

const char* dong_engine_get_cursor_at(dong_engine_t* engine, int32_t x, int32_t y) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return "auto";
    }

    return e->view->getCursorAt(x, y);
}

dong_result_t dong_engine_send_mouse_move(dong_engine_t* engine, int32_t x, int32_t y) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->sendMouseMove(x, y);
    return DONG_OK;
}

dong_result_t dong_engine_send_mouse_button(dong_engine_t* engine, int32_t button, int pressed) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->sendMouseButton(button, pressed != 0);
    return DONG_OK;
}

dong_result_t dong_engine_send_mouse_wheel(dong_engine_t* engine, float delta_x, float delta_y) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->sendMouseWheel(delta_x, delta_y);
    return DONG_OK;
}

dong_result_t dong_engine_send_key(dong_engine_t* engine, uint32_t key_code, int pressed) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->sendKey(key_code, pressed != 0);
    return DONG_OK;
}

dong_result_t dong_engine_send_text(dong_engine_t* engine, const char* text) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->sendText(text);
    return DONG_OK;
}

dong_result_t dong_engine_send_text_editing(dong_engine_t* engine, const char* text, int32_t cursor, int32_t selection_length) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->sendTextEditing(text, cursor, selection_length);
    return DONG_OK;
}

dong_result_t dong_engine_load_tsfg_module(dong_engine_t* engine, const char* module_path) {
    auto* e = asEngine(engine);
    if (!e || !e->view || !module_path || !module_path[0]) {
        return DONG_ERR_INVALID_ARG;
    }

    return e->view->loadTsfgModule(module_path) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_load_tsfg_bytecode(dong_engine_t* engine,
                                             const char* module_name,
                                             const uint8_t* bytecode_ptr,
                                             size_t bytecode_len) {
    auto* e = asEngine(engine);
    if (!e || !e->view || !bytecode_ptr || bytecode_len == 0) {
        return DONG_ERR_INVALID_ARG;
    }

    const char* name = (module_name && module_name[0]) ? module_name : "memory.tbc";
    return e->view->loadTsfgBytecode(name, bytecode_ptr, bytecode_len) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_call_tsfg(dong_engine_t* engine,
                                    const char* export_name,
                                    const dong_script_arg_t* args,
                                    uint32_t argc,
                                    int64_t* out_i64_result) {
    auto* e = asEngine(engine);
    if (!e || !e->view || !export_name || !export_name[0] || (argc > 0 && !args)) {
        return DONG_ERR_INVALID_ARG;
    }

    return e->view->callTsfg(export_name, args, argc, out_i64_result) ? DONG_OK : DONG_ERR_INTERNAL;
}

uint64_t dong_engine_get_gc_alloc_count(dong_engine_t* engine) {
    const auto* e = asEngineConst(engine);
    if (!e || !e->view) {
        return 0;
    }
    return e->view->getGcAllocCount();
}

int32_t dong_engine_get_last_tsfg_trap(dong_engine_t* engine) {
    const auto* e = asEngineConst(engine);
    if (!e || !e->view) {
        return 0;
    }
    return e->view->getLastTsfgTrap();
}

int dong_engine_get_last_tsfg_trap_info(dong_engine_t* engine,
                                        dong_tsfg_trap_info_t* out_info) {
    if (!out_info) {
        return 0;
    }
    *out_info = {};
    const auto* e = asEngineConst(engine);
    if (!e || !e->view) {
        return 0;
    }
    return e->view->getLastTsfgTrapInfo(*out_info) ? 1 : 0;
}

dong_result_t dong_engine_get_last_tsfg_error(dong_engine_t* engine,
                                              char* out_buf,
                                              size_t out_cap,
                                              size_t* out_len) {
    const auto* e = asEngineConst(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    if ((!out_buf || out_cap == 0) && !out_len) {
        return DONG_ERR_INVALID_ARG;
    }
    const std::string err = e->view->getLastTsfgError();
    if (out_len) {
        *out_len = err.size();
    }
    if (out_buf && out_cap > 0) {
        const size_t copy_len = std::min(err.size(), out_cap - 1u);
        if (copy_len > 0) {
            std::memcpy(out_buf, err.data(), copy_len);
        }
        out_buf[copy_len] = '\0';
    }
    return DONG_OK;
}

dong_result_t dong_engine_export_tsfg_profile_json(dong_engine_t* engine,
                                                   char* out_buf,
                                                   size_t out_cap,
                                                   size_t* out_len) {
    const auto* e = asEngineConst(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    if ((!out_buf || out_cap == 0) && !out_len) {
        return DONG_ERR_INVALID_ARG;
    }
    const std::string json = e->view->exportTsfgProfileJson();
    if (out_len) {
        *out_len = json.size();
    }
    if (out_buf && out_cap > 0) {
        const size_t copy_len = std::min(json.size(), out_cap - 1u);
        if (copy_len > 0) {
            std::memcpy(out_buf, json.data(), copy_len);
        }
        out_buf[copy_len] = '\0';
    }
    return DONG_OK;
}

dong_result_t dong_engine_set_tsfg_tpak_public_key(dong_engine_t* engine,
                                                   const uint8_t pubkey32[32]) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->setTsfgTpakPublicKey(pubkey32) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_set_tsfg_tpak_base_hash(dong_engine_t* engine,
                                                  const uint8_t base_hash32[32]) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->setTsfgTpakBaseHash(base_hash32) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_mount_tsfg_tpak(dong_engine_t* engine,
                                          const uint8_t* tpak_ptr,
                                          size_t tpak_len,
                                          uint64_t* out_epoch) {
    if (out_epoch) *out_epoch = 0u;
    auto* e = asEngine(engine);
    if (!e || !e->view || !tpak_ptr || tpak_len == 0u) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->mountTsfgTpak(tpak_ptr, tpak_len, out_epoch) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_mount_tsfg_tpak_file(dong_engine_t* engine,
                                               const char* tpak_path,
                                               uint64_t* out_epoch) {
    if (out_epoch) *out_epoch = 0u;
    auto* e = asEngine(engine);
    if (!e || !e->view || !tpak_path || !tpak_path[0]) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->mountTsfgTpakFile(tpak_path, out_epoch) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_rollback_tsfg_tpak(dong_engine_t* engine,
                                             uint64_t* out_epoch) {
    if (out_epoch) *out_epoch = 0u;
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->rollbackTsfgTpak(out_epoch) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_get_tsfg_tpak_status(const dong_engine_t* engine,
                                               dong_tsfg_tpak_status_t* out_status) {
    if (out_status) *out_status = {};
    const auto* e = asEngineConst(engine);
    if (!e || !e->view || !out_status) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->getTsfgTpakStatus(*out_status) ? DONG_OK : DONG_ERR_INTERNAL;
}

int dong_engine_has_pending_tsfg_hot_reload(const dong_engine_t* engine) {
    const auto* e = asEngineConst(engine);
    if (!e || !e->view) {
        return 0;
    }
    return e->view->hasPendingTsfgHotReload() ? 1 : 0;
}

dong_result_t dong_engine_commit_pending_tsfg_hot_reload(dong_engine_t* engine,
                                                         dong_tsfg_hot_reload_stats_t* out_stats) {
    if (out_stats) *out_stats = {};
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->commitPendingTsfgHotReload(out_stats) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_discard_pending_tsfg_hot_reload(dong_engine_t* engine) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->discardPendingTsfgHotReload() ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_set_tsfg_allocator(dong_engine_t* engine,
                                             const dong_tsfg_allocator_t* allocator) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    if (allocator && (!allocator->alloc || !allocator->free)) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->setTsfgAllocator(allocator) ? DONG_OK : DONG_ERR_INTERNAL;
}

const void* dong_engine_get_command_list(dong_engine_t* engine) {
    const auto* e = asEngineConst(engine);
    if (!e || !e->view) {
        return nullptr;
    }

    return e->view->getCommandList();
}

void dong_engine_invalidate_commands(dong_engine_t* engine) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return;
    }

    e->view->invalidateCommands();
}

uint32_t dong_get_api_version(void) {
    return DONG_API_VERSION;
}

dong_result_t dong_engine_set_text_renderer_mode(dong_engine_t* engine,
                                                  dong_text_renderer_mode_t mode) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->setTextRendererMode(static_cast<dong::render::TextRendererMode>(mode));
    return DONG_OK;
}

dong_text_renderer_mode_t dong_engine_get_text_renderer_mode(dong_engine_t* engine) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_TEXT_RENDERER_AUTO;
    }

    return static_cast<dong_text_renderer_mode_t>(e->view->getTextRendererMode());
}

dong_result_t dong_engine_focus_nav(dong_engine_t* engine, dong_nav_dir_t dir) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    bool moved = e->view->focusNav(static_cast<int>(dir));
    return moved ? DONG_OK : DONG_ERR_INVALID_ARG;
}

dong_result_t dong_engine_send_gamepad_button(dong_engine_t* engine,
                                              int32_t gamepad_id,
                                              dong_gamepad_button_t button,
                                              int pressed) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }

    e->view->sendGamepadButton(gamepad_id, static_cast<int>(button), pressed != 0);
    return DONG_OK;
}

// ============================================================================
// DevTools Diagnostics & Live Inspector API (Priority 1.2)
// ============================================================================

dong_result_t dong_engine_get_devtools_stats(const dong_engine_t* engine,
                                             dong_devtools_frame_stats_t* out_stats) {
    const auto* e = asEngineConst(engine);
    if (!e || !e->view || !out_stats) {
        return DONG_ERR_INVALID_ARG;
    }
    e->view->getDevtoolsStats(*out_stats);
    return DONG_OK;
}

dong_result_t dong_engine_hit_test_node(dong_engine_t* engine,
                                        int32_t x,
                                        int32_t y,
                                        uint64_t* out_node_id) {
    auto* e = asEngine(engine);
    if (!e || !e->view || !out_node_id) {
        return DONG_ERR_INVALID_ARG;
    }
    *out_node_id = e->view->hitTestNodeId(x, y);
    return DONG_OK;
}

dong_result_t dong_engine_inspect_node_json(dong_engine_t* engine,
                                            uint64_t node_id,
                                            char* out_buf,
                                            size_t out_cap,
                                            size_t* out_len) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    if ((!out_buf || out_cap == 0) && !out_len) {
        return DONG_ERR_INVALID_ARG;
    }
    std::string json;
    if (!e->view->inspectNodeJson(node_id, json)) {
        if (out_len) *out_len = 0;
        if (out_buf && out_cap > 0) out_buf[0] = '\0';
        return DONG_ERR_INVALID_ARG;
    }
    if (out_len) {
        *out_len = json.size();
    }
    if (out_buf && out_cap > 0) {
        const size_t copy_len = std::min(json.size(), out_cap - 1u);
        if (copy_len > 0) {
            std::memcpy(out_buf, json.data(), copy_len);
        }
        out_buf[copy_len] = '\0';
    }
    return DONG_OK;
}

dong_result_t dong_engine_devtools_set_inline_style(dong_engine_t* engine,
                                                    uint64_t node_id,
                                                    const char* prop,
                                                    const char* value) {
    auto* e = asEngine(engine);
    if (!e || !e->view || node_id == 0 || !prop || !prop[0]) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->devtoolsSetInlineStyle(node_id, prop, value) ? DONG_OK : DONG_ERR_INVALID_ARG;
}

dong_result_t dong_engine_set_host_event_callback(
    dong_engine_t* engine,
    dong_host_event_callback_t callback,
    void* user_data) {
    auto* e = asEngine(engine);
    if (!e || !e->view) {
        return DONG_ERR_INVALID_ARG;
    }
    e->view->setHostEventCallback(callback, user_data);
    return DONG_OK;
}

dong_result_t dong_engine_create_shared_script(
    const dong_engine_desc_t* desc,
    dong_engine_t* script_source,
    const char* view_name,
    dong_engine_t** out_engine) {

    if (!desc || !script_source || !view_name || !out_engine) {
        return DONG_ERR_INVALID_ARG;
    }
    *out_engine = nullptr;

    if (desc->api_version != DONG_API_VERSION) {
        return DONG_ERR_VERSION_MISMATCH;
    }

    if (desc->plugin) {
        if (desc->plugin_api_version != DONG_PLUGIN_API_VERSION) {
            return DONG_ERR_VERSION_MISMATCH;
        }
        if (desc->plugin->info.plugin_api_version != DONG_PLUGIN_API_VERSION) {
            return DONG_ERR_VERSION_MISMATCH;
        }
    }

    if (!script_source->view) {
        return DONG_ERR_INVALID_ARG;
    }

    auto shared_se_owner = script_source->view->getSharedScriptEngine();
    auto* shared_se_raw = script_source->view->getScriptEngine();
    if (!shared_se_owner && !shared_se_raw) {
        return DONG_ERR_INTERNAL;
    }

    const uint32_t w = desc->width > 0 ? desc->width : 960;
    const uint32_t h = desc->height > 0 ? desc->height : 540;

    auto* engine = new (std::nothrow) dong_engine_t();
    if (!engine) {
        return DONG_ERR_INTERNAL;
    }
    engine->plugin = desc->plugin ? desc->plugin : script_source->plugin;
    engine->plugin_user = desc->plugin ? desc->plugin_user : script_source->plugin_user;
    engine->width = w;
    engine->height = h;

    auto shared_ctx = desc->context
        ? dong::unwrapDongContext(desc->context)
        : script_source->view->getContext();
    if (!shared_ctx) {
        shared_ctx = dong::DongContext::defaultContext();
    }
    if (shared_se_owner) {
        engine->view.reset(new (std::nothrow) dong::EngineView(
            w, h, std::move(shared_se_owner), std::move(shared_ctx)));
    } else {
        engine->view.reset(new (std::nothrow) dong::EngineView(
            w, h, shared_se_raw, std::move(shared_ctx)));
    }
    if (!engine->view || !engine->view->isInitialized()) {
        delete engine;
        return DONG_ERR_INTERNAL;
    }

    engine->view->setViewName(view_name);

    if (engine->plugin) {
        engine->view->setPlugin(engine->plugin, engine->plugin_user);
    }

    if (desc->html) {
        (void)engine->view->loadHTML(desc->html);
    }

    if (pluginCanLog(engine->plugin)) {
        char msg[256];
        std::snprintf(msg, sizeof(msg),
                      "Engine created (shared-script, %ux%u, view='%s')",
                      engine->width, engine->height, view_name);
        pluginLog(engine->plugin, engine->plugin_user, DONG_LOG_INFO, msg);
    }

    *out_engine = engine;
    return DONG_OK;
}

// ============================================================================
// Shared Context API
// ============================================================================

dong_result_t dong_context_create(const dong_context_desc_t* desc, dong_context_t** out_ctx) {
    if (!out_ctx) {
        return DONG_ERR_INVALID_ARG;
    }
    *out_ctx = nullptr;

    if (desc && desc->api_version != 0 && desc->api_version != DONG_API_VERSION) {
        return DONG_ERR_VERSION_MISMATCH;
    }

    auto ctx = std::make_shared<dong::DongContext>();
    if (desc && desc->gpu_driver) {
        if (!ctx->initializeGlyphAtlas(desc->gpu_driver)) {
            return DONG_ERR_INTERNAL;
        }
    }
    auto* wrapper = new (std::nothrow) dong_context_t{std::move(ctx)};
    if (!wrapper) {
        return DONG_ERR_INTERNAL;
    }
    *out_ctx = wrapper;
    return DONG_OK;
}

void dong_context_destroy(dong_context_t* ctx) {
    delete ctx;
}

dong_result_t dong_context_get_stats(const dong_context_t* ctx, dong_context_stats_t* out_stats) {
    if (!out_stats) {
        return DONG_ERR_INVALID_ARG;
    }
    auto shared = ctx ? ctx->impl : dong::DongContext::defaultContext();
    if (!shared) {
        return DONG_ERR_INVALID_ARG;
    }
    shared->getStats(out_stats);
    return DONG_OK;
}

// ============================================================================
// Static AOT, Memory Hot-Reload, Script Quotas & Memory Font API
// ============================================================================

dong_result_t dong_engine_load_tsfg_static_module(dong_engine_t* engine,
                                                  const char* module_slug) {
    auto* e = asEngine(engine);
    if (!e || !e->view || !module_slug || !module_slug[0]) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->loadTsfgStaticModule(module_slug) ? DONG_OK : DONG_ERR_INTERNAL;
}

dong_result_t dong_engine_hot_reload_tsfg_bytecode(dong_engine_t* engine,
                                                   const char* module_name,
                                                   const uint8_t* bytecode_ptr,
                                                   size_t bytecode_len) {
    auto* e = asEngine(engine);
    if (!e || !e->view || !bytecode_ptr || bytecode_len == 0) {
        return DONG_ERR_INVALID_ARG;
    }
    return e->view->hotReloadTsfgBytecode(module_name, bytecode_ptr, bytecode_len)
        ? DONG_OK
        : DONG_ERR_INTERNAL;
}

void dong_engine_set_tsfg_default_heap_quota(size_t heap_bytes, size_t arena_bytes) {
    callSetDefaultHeapQuotaIfAvailable<dong::script::ScriptEngine>(heap_bytes, arena_bytes);
}

dong_result_t dong_font_register_memory(const char* family,
                                        int32_t weight,
                                        int32_t italic,
                                        const uint8_t* font_bytes,
                                        size_t font_len) {
    if (!family || !family[0] || !font_bytes || font_len == 0) {
        return DONG_ERR_INVALID_ARG;
    }
    return dong::render::registerMemoryFont(
        family, static_cast<int>(weight), italic != 0, font_bytes, font_len)
        ? DONG_OK
        : DONG_ERR_INTERNAL;
}

// ============================================================================
// Draw List API
// ============================================================================

const dong_draw_cmd_t* dong_drawlist_get_commands(dong_engine_t* engine,
                                                   uint32_t* out_count) {
    if (!engine || !engine->view || !out_count) {
        if (out_count) *out_count = 0;
        return nullptr;
    }

    return engine->view->getDrawListCommands(out_count);
}

uint32_t dong_drawlist_get_abi_version(void) {
    return DONG_DRAWLIST_ABI_VERSION;
}

dong_draw_cmd_type_t dong_draw_cmd_get_type(const dong_draw_cmd_t* cmd) {
    if (!cmd) return DONG_DRAW_CMD_RECT;
    return cmd->type;
}

int dong_engine_get_drawlist_texture_info(dong_engine_t* engine,
                                          uint32_t image_id,
                                          dong_drawlist_texture_info_t* out_info) {
    if (!engine || !engine->view || !out_info || image_id == 0) {
        return 0;
    }
    return engine->view->getDrawListTextureInfo(image_id, out_info) ? 1 : 0;
}

int dong_engine_set_drawlist_image_dimensions(dong_engine_t* engine,
                                              uint32_t image_id,
                                              uint32_t width,
                                              uint32_t height) {
    if (!engine || !engine->view || image_id == 0) {
        return 0;
    }
    return engine->view->setDrawListImageDimensions(image_id, width, height) ? 1 : 0;
}

const char* dong_engine_get_drawlist_font_path(dong_engine_t* engine,
                                               uint32_t font_id) {
    if (!engine || !engine->view || font_id == 0) {
        return nullptr;
    }
    return engine->view->getDrawListFontPath(font_id);
}

int dong_engine_rasterize_glyph_bitmap(dong_engine_t* engine,
                                       uint32_t font_id,
                                       uint32_t glyph_id,
                                       float font_size_px,
                                       uint8_t* out_buf,
                                       uint32_t out_cap,
                                       dong_glyph_bitmap_info_t* out_info) {
    if (!engine || !engine->view || font_id == 0 || !out_info) {
        return 0;
    }
    return engine->view->rasterizeGlyphBitmap(
        font_id, glyph_id, font_size_px, out_buf, out_cap, out_info) ? 1 : 0;
}

const dong_draw_glyph_t* dong_draw_cmd_get_glyphs(const dong_draw_cmd_t* cmd,
                                                  uint32_t* out_count) {
    if (out_count) {
        *out_count = 0;
    }
    if (!cmd || cmd->type != DONG_DRAW_CMD_TEXT || cmd->glyph_count == 0 || !cmd->glyph_data) {
        return nullptr;
    }
    if (out_count) {
        *out_count = cmd->glyph_count;
    }
    return static_cast<const dong_draw_glyph_t*>(cmd->glyph_data);
}

const dong_draw_gradient_stop_t* dong_draw_cmd_get_gradient_stops(const dong_draw_cmd_t* cmd,
                                                                  uint32_t* out_count) {
    if (out_count) {
        *out_count = 0;
    }
    if (!cmd ||
        (cmd->type != DONG_DRAW_CMD_GRADIENT && cmd->type != DONG_DRAW_CMD_CONIC_GRADIENT) ||
        cmd->stop_count == 0 || !cmd->stop_data) {
        return nullptr;
    }
    if (out_count) {
        *out_count = cmd->stop_count;
    }
    return static_cast<const dong_draw_gradient_stop_t*>(cmd->stop_data);
}

} // extern "C"

namespace dong {

EngineView* getEngineView(dong_engine_t* engine) {
    return (engine && engine->view) ? engine->view.get() : nullptr;
}

std::shared_ptr<DongContext> unwrapDongContext(const dong_context_t* ctx) {
    return ctx ? ctx->impl : nullptr;
}

} // namespace dong
