#include "tsfg_host_callbacks.hpp"

#include "script_engine.hpp"
#include "script_host_bridge.hpp"
#include "script_host_overlay.hpp"
#include "script_host_scene.hpp"
#include "tsfg_cmd_decoder.hpp"
#include "tsfg_module_slot.hpp"

#include "../core/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace dong::script {

namespace {

std::mutex g_owner_mutex;
std::unordered_map<TsfgEngineHandle, ScriptEngine*> g_engine_owners;

inline TsfgVal makeUndef() {
    return TsfgVal{TSFG_TAG_UNDEFINED, 0, 0, 0};
}

inline TsfgVal makeBool(bool b) {
    return TsfgVal{TSFG_TAG_BOOL, 0, 0, b ? 1ULL : 0ULL};
}

inline TsfgVal makeU32(uint32_t v) {
    return TsfgVal{TSFG_TAG_U32, 0, 0, static_cast<uint64_t>(v)};
}

inline TsfgVal makeU64(uint64_t v) {
    return TsfgVal{TSFG_TAG_U64, 0, 0, v};
}

inline TsfgVal makeF64(double d) {
    uint64_t bits = 0;
    if (std::isnan(d)) {
        bits = 0x7ff8000000000000ULL;
    } else {
        std::memcpy(&bits, &d, sizeof(bits));
    }
    return TsfgVal{TSFG_TAG_F64, 0, 0, bits};
}

inline TsfgVal makeVec2f(float x, float y) {
    uint32_t bx = 0;
    uint32_t by = 0;
    if (std::isnan(x)) {
        bx = 0x7fc00000u;
    } else {
        std::memcpy(&bx, &x, sizeof(bx));
    }
    if (std::isnan(y)) {
        by = 0x7fc00000u;
    } else {
        std::memcpy(&by, &y, sizeof(by));
    }
    return TsfgVal{
        TSFG_TAG_VEC2F,
        0,
        0,
        static_cast<uint64_t>(bx) | (static_cast<uint64_t>(by) << 32),
    };
}

inline TsfgVal makeManaged(uint16_t tag, void* obj) {
    if (!obj) return TsfgVal{TSFG_TAG_NULL, 0, 0, 0};
    return TsfgVal{tag, 0, 0, reinterpret_cast<uintptr_t>(obj)};
}

inline uint32_t valAsU32(const TsfgVal& v) {
    switch (v.tag) {
        case TSFG_TAG_U32:
        case TSFG_TAG_I32:
        case TSFG_TAG_U64:
        case TSFG_TAG_I64:
        case TSFG_TAG_BOOL:
            return static_cast<uint32_t>(v.payload);
        case TSFG_TAG_F32: {
            uint32_t bits = static_cast<uint32_t>(v.payload);
            float f = 0.0f;
            std::memcpy(&f, &bits, sizeof(f));
            return static_cast<uint32_t>(f);
        }
        case TSFG_TAG_F64: {
            double d = 0.0;
            std::memcpy(&d, &v.payload, sizeof(d));
            return static_cast<uint32_t>(d);
        }
        default:
            return 0;
    }
}

inline uint64_t valAsU64(const TsfgVal& v) {
    switch (v.tag) {
        case TSFG_TAG_U64:
        case TSFG_TAG_I64:
            return v.payload;
        case TSFG_TAG_U32:
        case TSFG_TAG_BOOL:
            return static_cast<uint64_t>(static_cast<uint32_t>(v.payload));
        case TSFG_TAG_I32: {
            int32_t iv = static_cast<int32_t>(static_cast<uint32_t>(v.payload));
            return static_cast<uint64_t>(static_cast<int64_t>(iv));
        }
        case TSFG_TAG_F64: {
            double d = 0.0;
            std::memcpy(&d, &v.payload, sizeof(d));
            return static_cast<uint64_t>(d);
        }
        case TSFG_TAG_F32: {
            uint32_t bits = static_cast<uint32_t>(v.payload);
            float f = 0.0f;
            std::memcpy(&f, &bits, sizeof(f));
            return static_cast<uint64_t>(f);
        }
        default:
            return 0;
    }
}

inline float valAsF32(const TsfgVal& v) {
    switch (v.tag) {
        case TSFG_TAG_F32: {
            uint32_t bits = static_cast<uint32_t>(v.payload);
            float f = 0.0f;
            std::memcpy(&f, &bits, sizeof(f));
            return f;
        }
        case TSFG_TAG_F64: {
            double d = 0.0;
            std::memcpy(&d, &v.payload, sizeof(d));
            return static_cast<float>(d);
        }
        case TSFG_TAG_I32:
            return static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(v.payload)));
        case TSFG_TAG_U32:
            return static_cast<float>(static_cast<uint32_t>(v.payload));
        case TSFG_TAG_I64:
            return static_cast<float>(static_cast<int64_t>(v.payload));
        case TSFG_TAG_U64:
            return static_cast<float>(v.payload);
        default:
            return 0.0f;
    }
}

inline double valAsF64(const TsfgVal& v) {
    switch (v.tag) {
        case TSFG_TAG_F64: {
            double d = 0.0;
            std::memcpy(&d, &v.payload, sizeof(d));
            return d;
        }
        case TSFG_TAG_F32:
            return static_cast<double>(valAsF32(v));
        case TSFG_TAG_I32:
            return static_cast<double>(static_cast<int32_t>(static_cast<uint32_t>(v.payload)));
        case TSFG_TAG_U32:
            return static_cast<double>(static_cast<uint32_t>(v.payload));
        case TSFG_TAG_I64:
            return static_cast<double>(static_cast<int64_t>(v.payload));
        case TSFG_TAG_U64:
            return static_cast<double>(v.payload);
        default:
            return 0.0;
    }
}

inline bool valAsBool(const TsfgVal& v) {
    if (v.tag == TSFG_TAG_UNDEFINED || v.tag == TSFG_TAG_NULL) return false;
    return v.payload != 0;
}

inline bool valAsUtf8(TsfgEngineHandle eng, const TsfgVal& v, std::string& out) {
    out.clear();
    if (v.tag == TSFG_TAG_STRING && v.payload != 0) {
        return tsfgStringObjToUtf8(eng, reinterpret_cast<void*>(v.payload), out);
    }
    return false;
}

inline ScriptHostBridge* resolveBridge(TsfgEngineHandle eng, uint32_t view_id) {
    ScriptEngine* se = lookupTsfgEngineOwner(eng);
    if (!se) return nullptr;
    return se->getViewBridge(view_id);
}

// ============================================================================
// Channel 1 Synchronous Host Native Callbacks (`TsfgHotNativeFn`)
// ============================================================================

// host_get_view(name: string) -> u32
int32_t cbHostGetView(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    ScriptEngine* se = lookupTsfgEngineOwner(eng);
    uint32_t vid = 0;
    if (se && argc >= 1 && args) {
        std::string name;
        valAsUtf8(eng, args[0], name);
        vid = se->findViewByName(name);
    }
    if (out_val) *out_val = makeU32(vid);
    return 0;
}

// host_get_by_id(viewId: u32, id: string) -> u64
int32_t cbHostGetById(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    uint64_t nid = 0;
    if (argc >= 2 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            std::string id;
            valAsUtf8(eng, args[1], id);
            nid = br->getElementById(id);
        }
    }
    if (out_val) *out_val = makeU64(nid);
    return 0;
}

// host_query_selector(viewId: u32, rootId: u64, sel: string) -> u64
int32_t cbHostQuerySelector(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    uint64_t nid = 0;
    if (argc >= 3 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            uint64_t root_id = valAsU64(args[1]);
            std::string sel;
            valAsUtf8(eng, args[2], sel);
            nid = br->querySelector(root_id, sel);
        }
    }
    if (out_val) *out_val = makeU64(nid);
    return 0;
}

// host_query_selector_all(viewId: u32, rootId: u64, sel: string, outIds: u64[]) -> u32
int32_t cbHostQuerySelectorAll(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    uint32_t count = 0;
    if (argc >= 4 && args && args[3].tag == TSFG_TAG_ARRAY && args[3].payload != 0) {
        auto* br = resolveBridge(eng, valAsU32(args[0]));
        if (br) {
            uint64_t root_id = valAsU64(args[1]);
            std::string sel;
            valAsUtf8(eng, args[2], sel);
            std::vector<uint64_t> matches = br->querySelectorAll(root_id, sel);

            // Root outIds across GC-allocating array resize/push calls.
            alignas(8) TsfgVal rooted[1] = {args[3]};
            ScopedTsfgShadowFrame sf(eng, rooted, 1);

            tsfg_rt_array_resize(eng, reinterpret_cast<void*>(rooted[0].payload), 0);
            for (uint64_t id : matches) {
                if (tsfg_rt_get_trap(eng) != TSFG_TRAP_NONE) break;
                tsfg_rt_array_push(eng, reinterpret_cast<void*>(rooted[0].payload), makeU64(id));
            }
            count = static_cast<uint32_t>(matches.size());
        }
    }
    if (out_val) *out_val = makeU32(count);
    return 0;
}

// host_create_element(viewId: u32, tag: string) -> u64
int32_t cbHostCreateElement(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    uint64_t nid = 0;
    if (argc >= 2 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            std::string tag;
            valAsUtf8(eng, args[1], tag);
            nid = br->createElement(tag);
        }
    }
    if (out_val) *out_val = makeU64(nid);
    return 0;
}

// host_create_text(viewId: u32, text: string) -> u64
int32_t cbHostCreateText(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    uint64_t nid = 0;
    if (argc >= 2 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            std::string text;
            valAsUtf8(eng, args[1], text);
            nid = br->createTextNode(text);
        }
    }
    if (out_val) *out_val = makeU64(nid);
    return 0;
}

// host_clone_node(viewId: u32, nodeId: u64, deep: bool) -> u64
int32_t cbHostCloneNode(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    uint64_t nid = 0;
    if (argc >= 3 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            nid = br->cloneNodeId(valAsU64(args[1]), valAsBool(args[2]));
        }
    }
    if (out_val) *out_val = makeU64(nid);
    return 0;
}

// host_get_str_prop(viewId: u32, nodeId: u64, propKind: u32, key: string) -> string
int32_t cbHostGetStrProp(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    std::string result;
    if (argc >= 4 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            uint64_t nid = valAsU64(args[1]);
            uint32_t kind = valAsU32(args[2]);
            std::string key;
            valAsUtf8(eng, args[3], key);
            result = br->getStringProp(nid, kind, key);
        }
    }
    void* str_obj = tsfgAllocStringFromUtf8(eng, result.data(), result.size());
    if (out_val) *out_val = makeManaged(TSFG_TAG_STRING, str_obj);
    return 0;
}

// host_get_bool_prop(viewId: u32, nodeId: u64, propKind: u32, key: string) -> bool
int32_t cbHostGetBoolProp(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    bool result = false;
    if (argc >= 4 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            uint64_t nid = valAsU64(args[1]);
            uint32_t kind = valAsU32(args[2]);
            std::string key;
            valAsUtf8(eng, args[3], key);
            result = br->getBoolProp(nid, kind, key);
        }
    }
    if (out_val) *out_val = makeBool(result);
    return 0;
}

// host_get_metric(viewId: u32, nodeId: u64, metricId: u32) -> f64
int32_t cbHostGetMetric(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    double result = 0.0;
    if (argc >= 3 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            result = br->getMetric(valAsU64(args[1]), valAsU32(args[2]));
        }
    }
    if (out_val) *out_val = makeF64(result);
    return 0;
}

// host_listen(viewId: u32, nodeId: u64, eventType: string, listenerId: u32) -> void
int32_t cbHostListen(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    if (argc >= 4 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            uint64_t nid = valAsU64(args[1]);
            std::string ev_type;
            valAsUtf8(eng, args[2], ev_type);
            uint32_t lid = valAsU32(args[3]);
            br->addEventListener(nid, ev_type, lid);
        }
    }
    if (out_val) *out_val = makeUndef();
    return 0;
}

// host_unlisten(viewId: u32, nodeId: u64, eventType: string, listenerId: u32) -> void
int32_t cbHostUnlisten(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    if (argc >= 4 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            uint64_t nid = valAsU64(args[1]);
            std::string ev_type;
            valAsUtf8(eng, args[2], ev_type);
            uint32_t lid = valAsU32(args[3]);
            br->removeEventListener(nid, ev_type, lid);
        }
    }
    if (out_val) *out_val = makeUndef();
    return 0;
}

// host_timer_set(viewId: u32, timerId: u32, delayMs: f64, repeat: bool) -> void
int32_t cbHostTimerSet(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    if (argc >= 4 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            br->setTimer(valAsU32(args[1]), valAsF64(args[2]), valAsBool(args[3]));
        }
    }
    if (out_val) *out_val = makeUndef();
    return 0;
}

// host_timer_clear(viewId: u32, timerId: u32) -> void
int32_t cbHostTimerClear(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    if (argc >= 2 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            br->clearTimer(valAsU32(args[1]));
        }
    }
    if (out_val) *out_val = makeUndef();
    return 0;
}

// host_raf_request(viewId: u32, rafId: u32) -> void
int32_t cbHostRafRequest(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    if (argc >= 2 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            br->requestAnimationFrame(valAsU32(args[1]));
        }
    }
    if (out_val) *out_val = makeUndef();
    return 0;
}

// host_measure_text(viewId: u32, text: string, fontSize: f32, maxWidth: f32) -> Vec2f
int32_t cbHostMeasureText(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    OverlayTextMetrics m{};
    if (argc >= 4 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            std::string text;
            valAsUtf8(eng, args[1], text);
            m = br->overlay().measureTextFast(text, valAsF32(args[2]), valAsF32(args[3]));
        }
    }
    if (out_val) *out_val = makeVec2f(m.width, m.height);
    return 0;
}

// host_scene_add(viewId: u32, kind: u32, parentId: u32, name: string) -> u32
int32_t cbHostSceneAdd(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    uint32_t scene_id = 0;
    if (argc >= 4 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            std::string name;
            valAsUtf8(eng, args[3], name);
            scene_id = br->sceneAddNode(valAsU32(args[1]), valAsU32(args[2]), name);
        }
    }
    if (out_val) *out_val = makeU32(scene_id);
    return 0;
}

// host_fetch_start(viewId: u32, reqId: u32, url: string) -> void
int32_t cbHostFetchStart(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    if (argc >= 3 && args) {
        if (auto* br = resolveBridge(eng, valAsU32(args[0]))) {
            uint32_t req_id = valAsU32(args[1]);
            std::string url;
            valAsUtf8(eng, args[2], url);
            br->startFetch(req_id, url);
        }
    }
    if (out_val) *out_val = makeUndef();
    return 0;
}

// host_flush_cmds(viewId: u32, buf: ScratchSpan<u8>|ReadSpan<u8>|u8[], byteLen: u32) -> u32
// Strictly zero GenGc allocations on hot Direct Draw paths!
int32_t cbHostFlushCmds(TsfgEngineHandle eng, void*, const TsfgVal* args, uint32_t argc, TsfgVal* out_val) {
    uint32_t executed = 0;
    if (argc >= 3 && args) {
        auto* br = resolveBridge(eng, valAsU32(args[0]));
        const TsfgVal& buf = args[1];
        uint32_t byte_len = valAsU32(args[2]);
        if (br && byte_len > 0) {
            constexpr uint32_t kStackCap = 4096u;
            uint8_t stack_buf[kStackCap];
            std::vector<uint8_t> heap_buf;
            uint8_t* dst = stack_buf;

            uint32_t avail = 0;
            if (buf.tag == TSFG_TAG_SCRATCH_SPAN) {
                avail = tsfg_rt_scratch_span_len_h(eng, buf.payload);
            } else if (buf.tag == TSFG_TAG_SPAN && buf.payload != 0) {
                avail = tsfg_rt_span_len(eng, reinterpret_cast<void*>(buf.payload));
            } else if (buf.tag == TSFG_TAG_ARRAY && buf.payload != 0) {
                avail = tsfg_rt_array_len(reinterpret_cast<void*>(buf.payload));
            }

            const uint32_t n = std::min(byte_len, avail);
            if (n > 0) {
                if (n > kStackCap) {
                    heap_buf.resize(n);
                    dst = heap_buf.data();
                }

                if (buf.tag == TSFG_TAG_SCRATCH_SPAN) {
                    for (uint32_t i = 0; i < n; ++i) {
                        TsfgVal elem{};
                        tsfg_rt_scratch_span_get_h(eng, buf.payload, i, &elem);
                        dst[i] = static_cast<uint8_t>(elem.payload & 0xFFu);
                    }
                } else if (buf.tag == TSFG_TAG_SPAN) {
                    void* sp = reinterpret_cast<void*>(buf.payload);
                    for (uint32_t i = 0; i < n; ++i) {
                        TsfgVal elem = tsfg_rt_span_get_unchecked(eng, sp, i);
                        dst[i] = static_cast<uint8_t>(elem.payload & 0xFFu);
                    }
                } else if (buf.tag == TSFG_TAG_ARRAY) {
                    void* arr = reinterpret_cast<void*>(buf.payload);
                    for (uint32_t i = 0; i < n; ++i) {
                        TsfgVal elem = tsfg_rt_array_get(eng, arr, i);
                        dst[i] = static_cast<uint8_t>(elem.payload & 0xFFu);
                    }
                }

                if (tsfg_rt_get_trap(eng) == TSFG_TRAP_NONE) {
                    executed = executeTsfgCommandBuffer(br, dst, n);
                }
            }
        }
    }
    if (out_val) *out_val = makeU32(executed);
    return 0;
}

} // namespace

void registerTsfgEngineOwner(TsfgEngineHandle eng, ScriptEngine* owner) {
    if (!eng || !owner) return;
    std::lock_guard<std::mutex> lock(g_owner_mutex);
    g_engine_owners[eng] = owner;
}

void unregisterTsfgEngineOwner(TsfgEngineHandle eng) {
    if (!eng) return;
    std::lock_guard<std::mutex> lock(g_owner_mutex);
    g_engine_owners.erase(eng);
}

ScriptEngine* lookupTsfgEngineOwner(TsfgEngineHandle eng) {
    if (!eng) return nullptr;
    std::lock_guard<std::mutex> lock(g_owner_mutex);
    auto it = g_engine_owners.find(eng);
    return (it != g_engine_owners.end()) ? it->second : nullptr;
}

bool registerDongHostCallbacks(TsfgEngineHandle eng) {
    if (!eng) return false;

    struct HostFnEntry {
        const char* name;
        TsfgHotNativeFn fn;
    };

    static const HostFnEntry kHostFns[] = {
        {"dong_host_get_view",           &cbHostGetView},
        {"dong_host_get_by_id",          &cbHostGetById},
        {"dong_host_query_selector",     &cbHostQuerySelector},
        {"dong_host_query_selector_all", &cbHostQuerySelectorAll},
        {"dong_host_create_element",     &cbHostCreateElement},
        {"dong_host_create_text",        &cbHostCreateText},
        {"dong_host_clone_node",         &cbHostCloneNode},
        {"dong_host_get_str_prop",       &cbHostGetStrProp},
        {"dong_host_get_bool_prop",      &cbHostGetBoolProp},
        {"dong_host_get_metric",         &cbHostGetMetric},
        {"dong_host_measure_text",       &cbHostMeasureText},
        {"dong_host_scene_add",          &cbHostSceneAdd},
        {"dong_host_fetch_start",        &cbHostFetchStart},
        {"dong_host_listen",             &cbHostListen},
        {"dong_host_unlisten",           &cbHostUnlisten},
        {"dong_host_timer_set",          &cbHostTimerSet},
        {"dong_host_timer_clear",        &cbHostTimerClear},
        {"dong_host_raf_request",        &cbHostRafRequest},
        {"dong_host_flush_cmds",         &cbHostFlushCmds},
        {"dong_host_flush_scratch",      &cbHostFlushCmds},
    };

    for (const auto& entry : kHostFns) {
        if (tsfg_rt_register_host_fn(eng, entry.name, entry.fn) != 0) {
            DONG_LOG_ERROR("[tsfg] Failed to register host FFI callback '%s'", entry.name);
            return false;
        }
    }
    return true;
}

} // namespace dong::script
