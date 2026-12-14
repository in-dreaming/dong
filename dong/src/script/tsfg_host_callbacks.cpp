#include "tsfg_host_callbacks.hpp"

#include "script_engine.hpp"
#include "script_host_bridge.hpp"
#include "script_host_overlay.hpp"
#include "script_host_scene.hpp"
#include "tsfg_cmd_decoder.hpp"
#include "tsfg_host_bindings_gen.hpp"

#include "../core/log.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace dong::script {

// ============================================================================
// Typed Host FFI Implementations invoked by `gen::DongHostBindings<ScriptEngine>`
// (Zero manual TsfgVal unboxing/boxing, zero global mutex/map lookups!)
// ============================================================================

uint32_t ScriptEngine::dong_host_get_view(std::string_view name) {
    return findViewByName(std::string(name));
}

uint64_t ScriptEngine::dong_host_get_by_id(uint32_t view_id, std::string_view id) {
    if (auto* br = getViewBridge(view_id)) {
        return br->getElementById(std::string(id));
    }
    return 0u;
}

uint64_t ScriptEngine::dong_host_query_selector(uint32_t view_id,
                                                uint64_t root_id,
                                                std::string_view sel) {
    if (auto* br = getViewBridge(view_id)) {
        return br->querySelector(root_id, std::string(sel));
    }
    return 0u;
}

uint32_t ScriptEngine::dong_host_query_selector_all(uint32_t view_id,
                                                    uint64_t root_id,
                                                    std::string_view sel,
                                                    void* out_ids) {
    if (!engine_ || !out_ids) return 0u;
    auto* br = getViewBridge(view_id);
    if (!br) return 0u;

    std::vector<uint64_t> matches = br->querySelectorAll(root_id, std::string(sel));

    // Root `out_ids` across GC-allocating array resize/push calls.
    alignas(8) TsfgVal rooted[1] = {tsfg_val_array(out_ids)};
    tsfg::ScopedShadowFrame sf(engine_, rooted, 1);

    tsfg_rt_array_resize(engine_, tsfg_val_as_ptr(rooted[0]), 0);
    for (uint64_t id : matches) {
        if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) break;
        tsfg_rt_array_push(engine_, tsfg_val_as_ptr(rooted[0]), tsfg_val_u64(id));
    }
    return static_cast<uint32_t>(matches.size());
}

uint64_t ScriptEngine::dong_host_create_element(uint32_t view_id, std::string_view tag) {
    if (auto* br = getViewBridge(view_id)) {
        return br->createElement(std::string(tag));
    }
    return 0u;
}

uint64_t ScriptEngine::dong_host_create_text(uint32_t view_id, std::string_view text) {
    if (auto* br = getViewBridge(view_id)) {
        return br->createTextNode(std::string(text));
    }
    return 0u;
}

uint64_t ScriptEngine::dong_host_clone_node(uint32_t view_id, uint64_t node_id, bool deep) {
    if (auto* br = getViewBridge(view_id)) {
        return br->cloneNodeId(node_id, deep);
    }
    return 0u;
}

std::string ScriptEngine::dong_host_get_str_prop(uint32_t view_id,
                                                 uint64_t node_id,
                                                 uint32_t prop_kind,
                                                 std::string_view key) {
    if (auto* br = getViewBridge(view_id)) {
        return br->getStringProp(node_id, prop_kind, std::string(key));
    }
    return {};
}

bool ScriptEngine::dong_host_get_bool_prop(uint32_t view_id,
                                           uint64_t node_id,
                                           uint32_t prop_kind,
                                           std::string_view key) {
    if (auto* br = getViewBridge(view_id)) {
        return br->getBoolProp(node_id, prop_kind, std::string(key));
    }
    return false;
}

double ScriptEngine::dong_host_get_metric(uint32_t view_id,
                                          uint64_t node_id,
                                          uint32_t metric_id) {
    if (auto* br = getViewBridge(view_id)) {
        return br->getMetric(node_id, metric_id);
    }
    return 0.0;
}

gen::Vec2f ScriptEngine::dong_host_measure_text(uint32_t view_id,
                                                std::string_view text,
                                                float font_size,
                                                float max_width) {
    if (auto* br = getViewBridge(view_id)) {
        const OverlayTextMetrics m = br->overlay().measureTextFast(std::string(text), font_size, max_width);
        return gen::Vec2f{m.width, m.height};
    }
    return gen::Vec2f{0.0f, 0.0f};
}

uint32_t ScriptEngine::dong_host_scene_add(uint32_t view_id,
                                           uint32_t kind,
                                           uint32_t parent_id,
                                           std::string_view name) {
    if (auto* br = getViewBridge(view_id)) {
        return br->sceneAddNode(kind, parent_id, std::string(name));
    }
    return 0u;
}

void ScriptEngine::dong_host_fetch_start(uint32_t view_id,
                                         uint32_t req_id,
                                         std::string_view url) {
    if (auto* br = getViewBridge(view_id)) {
        br->startFetch(req_id, std::string(url));
    }
}

void ScriptEngine::dong_host_listen(uint32_t view_id,
                                    uint64_t node_id,
                                    std::string_view event_type,
                                    uint32_t listener_id) {
    if (auto* br = getViewBridge(view_id)) {
        br->addEventListener(node_id, std::string(event_type), listener_id);
    }
}

void ScriptEngine::dong_host_unlisten(uint32_t view_id,
                                      uint64_t node_id,
                                      std::string_view event_type,
                                      uint32_t listener_id) {
    if (auto* br = getViewBridge(view_id)) {
        br->removeEventListener(node_id, std::string(event_type), listener_id);
    }
}

void ScriptEngine::dong_host_timer_set(uint32_t view_id,
                                       uint32_t timer_id,
                                       double delay_ms,
                                       bool repeat) {
    if (auto* br = getViewBridge(view_id)) {
        br->setTimer(timer_id, delay_ms, repeat);
    }
}

void ScriptEngine::dong_host_timer_clear(uint32_t view_id, uint32_t timer_id) {
    if (auto* br = getViewBridge(view_id)) {
        br->clearTimer(timer_id);
    }
}

void ScriptEngine::dong_host_raf_request(uint32_t view_id, uint32_t raf_id) {
    if (auto* br = getViewBridge(view_id)) {
        br->requestAnimationFrame(raf_id);
    }
}

uint32_t ScriptEngine::dong_host_flush_cmds(uint32_t view_id,
                                            gen::ByteSlice buf,
                                            uint32_t byte_len) {
    // Packed `Array<u8>` returns a direct pointer into the GenGc heap (`tsfg_rt_byte_array_data`),
    // and `@dong/ui` resets `gCmdLen = 0` prior to invoking this host call. Reentrant DOM events
    // (e.g. CMD_DOM_ACTION click/focus/blur) can both overwrite `gCmdBuf[0..]` in place and
    // trigger moving minor GC relocation. Snapshot the payload into a local stack/heap buffer first.
    auto* br = getViewBridge(view_id);
    const uint32_t n = std::min(byte_len, buf.len);
    if (!br || !buf.data || n == 0u) return 0u;
    if (n <= 4096u) {
        uint8_t stack_copy[4096];
        std::memcpy(stack_copy, buf.data, n);
        return executeTsfgCommandBuffer(br, stack_copy, n);
    }
    std::vector<uint8_t> heap_copy(buf.data, buf.data + n);
    return executeTsfgCommandBuffer(br, heap_copy.data(), n);
}

uint32_t ScriptEngine::dong_host_flush_scratch(uint32_t view_id,
                                               gen::ByteSlice buf,
                                               uint32_t byte_len) {
    // Strictly zero-copy & zero GenGc allocations: `buf.data` points directly into the
    // non-moving ValueArena ScratchSpan via `tsfg_rt_scratch_span_bytes`.
    auto* br = getViewBridge(view_id);
    const uint32_t n = std::min(byte_len, buf.len);
    if (!br || !buf.data || n == 0u) return 0u;
    return executeTsfgCommandBuffer(br, buf.data, n);
}

void ScriptEngine::dong_host_emit_event(uint32_t view_id,
                                        std::string_view event_name,
                                        std::string_view payload) {
    if (auto* br = getViewBridge(view_id)) {
        br->emitHostEvent(event_name, payload);
    }
}

bool registerDongHostCallbacks(TsfgEngineHandle eng) {
    if (!eng) return false;
    if (!gen::DongHostBindings<ScriptEngine>::registerAll(eng)) {
        DONG_LOG_ERROR("[tsfg] Failed to register generated dong_host_* FFI callbacks");
        return false;
    }
    return true;
}

} // namespace dong::script
