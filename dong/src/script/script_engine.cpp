#include "script_engine.hpp"

#include "script_host_bridge.hpp"

#include "../core/log.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace dong::script {

namespace {

uint64_t readEnvU64(const char* name, uint64_t fallback, uint64_t min_val = 1) {
    const char* s = std::getenv(name);
    if (!s || !s[0]) return fallback;
    char* end = nullptr;
    unsigned long long v = std::strtoull(s, &end, 10);
    if (!end || end == s || v < min_val) return fallback;
    return static_cast<uint64_t>(v);
}

bool readEnvBool(const char* name, bool fallback = false) {
    const char* s = std::getenv(name);
    if (!s || !s[0]) return fallback;
    if (std::strcmp(s, "0") == 0 || std::strcmp(s, "false") == 0 || std::strcmp(s, "FALSE") == 0) {
        return false;
    }
    return true;
}

bool endsWithCI(const std::string& str, const std::string& suffix) {
    if (str.size() < suffix.size()) return false;
    const size_t off = str.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(str[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

bool isNativeLibraryPath(const std::string& path) {
    return endsWithCI(path, ".dll") || endsWithCI(path, ".so") || endsWithCI(path, ".dylib");
}

constexpr const char* kHostNativeLibExt =
#if defined(_WIN32)
    ".dll";
#elif defined(__APPLE__)
    ".dylib";
#else
    ".so";
#endif

inline TsfgVal mkF32(float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    return TsfgVal{TSFG_TAG_F32, 0, 0, bits};
}

inline TsfgVal mkF64(double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof(bits));
    return TsfgVal{TSFG_TAG_F64, 0, 0, bits};
}

inline int64_t tsfgValToI64(const TsfgVal& v) {
    switch (v.tag) {
        case TSFG_TAG_I32:
            return static_cast<int64_t>(static_cast<int32_t>(static_cast<uint32_t>(v.payload)));
        case TSFG_TAG_U32:
        case TSFG_TAG_BOOL:
            return static_cast<int64_t>(static_cast<uint32_t>(v.payload));
        case TSFG_TAG_I64:
        case TSFG_TAG_U64:
            return static_cast<int64_t>(v.payload);
        case TSFG_TAG_F64: {
            double d = 0.0;
            std::memcpy(&d, &v.payload, sizeof(d));
            return static_cast<int64_t>(d);
        }
        case TSFG_TAG_F32: {
            uint32_t bits = static_cast<uint32_t>(v.payload);
            float f = 0.0f;
            std::memcpy(&f, &bits, sizeof(f));
            return static_cast<int64_t>(f);
        }
        default:
            return 0;
    }
}

struct ScopedActiveModule {
    uint32_t& slot_ref;
    uint32_t prev_id;
    ScopedActiveModule(uint32_t& ref, uint32_t id) : slot_ref(ref), prev_id(ref) { slot_ref = id; }
    ~ScopedActiveModule() { slot_ref = prev_id; }
};

} // namespace

ScriptEngine::ScriptEngine() {
    const uint32_t abi_ver = tsfg_runtime_abi_version();
    if (abi_ver != TSFG_RUNTIME_ABI_VERSION) {
        DONG_LOG_ERROR("[tsfg] Runtime ABI mismatch: runtime=%u header=%u",
                       abi_ver, TSFG_RUNTIME_ABI_VERSION);
        return;
    }

    const uint64_t heap_mb = readEnvU64("DONG_TSFG_HEAP_MB", 16u, 1u);
    const uint64_t arena_kb = readEnvU64("DONG_TSFG_ARENA_KB", 1024u, 16u);
    call_fuel_budget_ = readEnvU64("DONG_TSFG_FUEL", 500000u, 1u);
    call_max_depth_ = static_cast<uint32_t>(readEnvU64("DONG_TSFG_MAX_DEPTH", 64u, 4u));
    prefer_aot_ = readEnvBool("DONG_TSFG_PREFER_AOT", false);
    profiling_enabled_ = readEnvBool("DONG_PROFILER", false);

    const size_t heap_bytes = static_cast<size_t>(heap_mb) * 1024u * 1024u;
    const size_t arena_bytes = static_cast<size_t>(arena_kb) * 1024u;

    engine_ = tsfg_engine_create(heap_bytes, arena_bytes, 1u);
    if (!engine_) {
        DONG_LOG_ERROR("[tsfg] tsfg_engine_create(%zu, %zu, 1) failed", heap_bytes, arena_bytes);
        return;
    }

    if (profiling_enabled_) {
        tsfg_engine_enable_profiling(engine_, 1u);
    }

    registerTsfgEngineOwner(engine_, this);
    if (!registerDongHostCallbacks(engine_)) {
        DONG_LOG_WARN("[tsfg] Failed to register named dong_host_* FFI callbacks");
    }

    DONG_LOG_INFO("[tsfg] ScriptEngine initialized (abi=%u, heap=%lluMiB, arena=%lluKiB, fuel=%llu, depth=%u, preferAot=%d)",
                  abi_ver,
                  static_cast<unsigned long long>(heap_mb),
                  static_cast<unsigned long long>(arena_kb),
                  static_cast<unsigned long long>(call_fuel_budget_),
                  call_max_depth_,
                  prefer_aot_ ? 1 : 0);
}

ScriptEngine::~ScriptEngine() {
    if (engine_ && profiling_enabled_) {
        const char* prof_out = std::getenv("DONG_TSFG_PROFILE_OUTPUT");
        if (prof_out && prof_out[0]) {
            const std::string json = exportProfileJson();
            if (!json.empty()) {
                std::ofstream out(prof_out, std::ios::binary | std::ios::trunc);
                if (out.is_open()) {
                    out.write(json.data(), static_cast<std::streamsize>(json.size()));
                    DONG_LOG_INFO("[tsfg] Exported tsfg Chrome Trace profile (%zu bytes) to '%s'",
                                  json.size(), prof_out);
                } else {
                    DONG_LOG_WARN("[tsfg] Failed to write tsfg profile JSON to '%s'", prof_out);
                }
            }
        }
    }

    if (lifetime_token_) {
        *lifetime_token_ = false;
        lifetime_token_.reset();
    }
    modules_.clear();
    views_.clear();
    view_name_to_id_.clear();
    if (engine_) {
        unregisterTsfgEngineOwner(engine_);
        tsfg_engine_destroy(engine_);
        engine_ = nullptr;
    }
}

uint32_t ScriptEngine::registerView(ScriptHostBridge* bridge, const std::string& view_name) {
    if (!bridge) return 0;
    for (const auto& kv : views_) {
        if (kv.second.bridge == bridge) {
            if (!view_name.empty()) {
                setViewName(kv.first, view_name);
            }
            return kv.first;
        }
    }

    uint32_t id = next_view_id_++;
    ViewRecord rec;
    rec.view_id = id;
    rec.bridge = bridge;
    rec.name = view_name;
    views_[id] = rec;
    if (!view_name.empty()) {
        view_name_to_id_[view_name] = id;
    }
    if (default_view_id_ == 0) {
        default_view_id_ = id;
    }
    return id;
}

void ScriptEngine::unregisterView(uint32_t view_id) {
    auto it = views_.find(view_id);
    if (it == views_.end()) return;
    if (!it->second.name.empty()) {
        auto nit = view_name_to_id_.find(it->second.name);
        if (nit != view_name_to_id_.end() && nit->second == view_id) {
            view_name_to_id_.erase(nit);
        }
    }
    views_.erase(it);
    unloadModulesForView(view_id);
    if (default_view_id_ == view_id) {
        default_view_id_ = views_.empty() ? 0u : views_.begin()->first;
    }
}

void ScriptEngine::setViewName(uint32_t view_id, const std::string& view_name) {
    auto it = views_.find(view_id);
    if (it == views_.end()) return;
    if (!it->second.name.empty()) {
        auto nit = view_name_to_id_.find(it->second.name);
        if (nit != view_name_to_id_.end() && nit->second == view_id) {
            view_name_to_id_.erase(nit);
        }
    }
    it->second.name = view_name;
    if (!view_name.empty()) {
        view_name_to_id_[view_name] = view_id;
    }
}

ScriptHostBridge* ScriptEngine::getViewBridge(uint32_t view_id) const {
    if (view_id == 0) view_id = default_view_id_;
    auto it = views_.find(view_id);
    return (it != views_.end()) ? it->second.bridge : nullptr;
}

uint32_t ScriptEngine::findViewByName(const std::string& view_name) const {
    auto it = view_name_to_id_.find(view_name);
    return (it != view_name_to_id_.end()) ? it->second : 0u;
}

void ScriptEngine::recordSlotStatus(const TsfgModuleSlot& slot) {
    last_trap_code_ = slot.lastTrapCode();
    last_had_exception_ = slot.lastHadException();
    last_error_ = slot.lastError();
}

void ScriptEngine::flushCommandsIfExported(TsfgModuleSlot& slot) {
    if (!engine_) return;
    if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE || tsfg_rt_has_exc(engine_)) return;
    if (!slot.hasExport("__dong_flush_cmds")) return;

    TsfgVal dummy{};
    if (!slot.callExport("__dong_flush_cmds", nullptr, 0, &dummy,
                         call_fuel_budget_, call_max_depth_, false)) {
        recordSlotStatus(slot);
        clearPendingCommandsAfterFailure(slot);
    }
}

void ScriptEngine::clearPendingCommandsAfterFailure(TsfgModuleSlot& slot) {
    if (!engine_ || !slot.hasExport("__dong_clear_cmds")) return;
    // When nested inside an active call that trapped, defer clearing to the top-level unwind
    // so we do not reset the active trap state mid-call.
    if (call_depth_ > 0u && tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        return;
    }
    TsfgVal dummy{};
    (void)slot.callExport("__dong_clear_cmds", nullptr, 0, &dummy,
                          call_fuel_budget_, call_max_depth_, false);
}

bool ScriptEngine::initializeLoadedSlot(TsfgModuleSlot& slot, uint32_t module_id, uint32_t view_id) {
    ScopedActiveModule active_guard(active_module_id_, module_id);
    const uint32_t eff_view = view_id ? view_id : default_view_id_;

    if (slot.hasExport("__dong_init")) {
        TsfgVal init_arg{TSFG_TAG_U32, 0, 0, eff_view};
        TsfgVal ret{};
        if (!slot.callExport("__dong_init", &init_arg, 1, &ret,
                             call_fuel_budget_, call_max_depth_, false)) {
            recordSlotStatus(slot);
            return false;
        }
    }

    if (slot.hasExport("main")) {
        TsfgVal ret{};
        if (!slot.callExport("main", nullptr, 0, &ret,
                             call_fuel_budget_, call_max_depth_, false)) {
            recordSlotStatus(slot);
            clearPendingCommandsAfterFailure(slot);
            return false;
        }
        flushCommandsIfExported(slot);
    }

    return true;
}

bool ScriptEngine::loadModuleFromFile(uint32_t view_id,
                                      const std::string& module_path,
                                      const std::string& aot_path) {
    if (!engine_) return false;
    namespace fs = std::filesystem;
    std::error_code ec;

    // Decide between AOT shared-host library and `.tbc` VM bytecode.
    // On Linux/macOS, HTML tags may specify `data-aot="foo.dll"`; automatically probe
    // replacing the extension with the host platform shared-library extension (.dll/.dylib/.so).
    std::string chosen_aot;
    auto probeHostAotPath = [&](const std::string& base_path) -> std::string {
        if (base_path.empty()) return {};
        if (fs::exists(base_path, ec)) return base_path;
        ec.clear();
        fs::path probe(base_path);
        probe.replace_extension(kHostNativeLibExt);
        if (fs::exists(probe, ec)) return probe.string();
        ec.clear();
        return {};
    };

    if (isNativeLibraryPath(module_path)) {
        std::string probed = probeHostAotPath(module_path);
        chosen_aot = !probed.empty() ? std::move(probed) : module_path;
    } else if (prefer_aot_) {
        if (!aot_path.empty()) {
            chosen_aot = probeHostAotPath(aot_path);
        }
        if (chosen_aot.empty() && !module_path.empty()) {
            fs::path probe(module_path);
            probe.replace_extension(kHostNativeLibExt);
            if (fs::exists(probe, ec)) {
                chosen_aot = probe.string();
            }
            ec.clear();
        }
    }

    if (!chosen_aot.empty()) {
        const uint32_t mod_id = next_module_id_++;
        ScopedActiveModule active_guard(active_module_id_, mod_id);
        auto slot = std::make_unique<TsfgModuleSlot>();
        if (!slot->loadAotLibrary(engine_, chosen_aot, chosen_aot, call_fuel_budget_, call_max_depth_)) {
            recordSlotStatus(*slot);
            return false;
        }
        TsfgModuleSlot* raw_slot = slot.get();
        modules_.push_back(LoadedModule{mod_id, view_id, std::move(slot)});
        return initializeLoadedSlot(*raw_slot, mod_id, view_id);
    }

    if (module_path.empty()) {
        DONG_LOG_ERROR("[tsfg] loadModuleFromFile: empty module path");
        return false;
    }

    std::vector<uint8_t> bytes;
    if (!readBinaryFile(module_path, bytes)) {
        DONG_LOG_ERROR("[tsfg] Failed to read tsfg bytecode file: %s", module_path.c_str());
        return false;
    }
    return loadModuleFromBytecode(view_id, module_path, bytes.data(), bytes.size());
}

bool ScriptEngine::loadModuleFromBytecode(uint32_t view_id,
                                          const std::string& module_name,
                                          const uint8_t* bytecode_ptr,
                                          size_t bytecode_len) {
    if (!engine_ || !bytecode_ptr || bytecode_len == 0) return false;

    const uint32_t mod_id = next_module_id_++;
    ScopedActiveModule active_guard(active_module_id_, mod_id);
    auto slot = std::make_unique<TsfgModuleSlot>();
    if (!slot->loadBytecode(engine_, module_name, bytecode_ptr, bytecode_len,
                            call_fuel_budget_, call_max_depth_)) {
        recordSlotStatus(*slot);
        return false;
    }

    TsfgModuleSlot* raw_slot = slot.get();
    modules_.push_back(LoadedModule{mod_id, view_id, std::move(slot)});
    return initializeLoadedSlot(*raw_slot, mod_id, view_id);
}

void ScriptEngine::unloadModulesForView(uint32_t view_id) {
    modules_.erase(
        std::remove_if(modules_.begin(), modules_.end(),
                       [view_id](const LoadedModule& m) { return m.owner_view_id == view_id; }),
        modules_.end());
}

const ScriptEngine::LoadedModule* ScriptEngine::findModuleWithExport(
    uint32_t view_id,
    uint32_t preferred_module_id,
    const std::string& export_name) const {
    if (preferred_module_id != 0u) {
        for (const auto& m : modules_) {
            if (m.module_id == preferred_module_id) {
                return (m.slot && m.slot->hasExport(export_name)) ? &m : nullptr;
            }
        }
        // The originating module was unloaded; do not misroute its callback IDs to another module.
        return nullptr;
    }

    // Prefer the most recently loaded module belonging to `view_id`, then fall back to any module.
    for (auto it = modules_.rbegin(); it != modules_.rend(); ++it) {
        if (it->owner_view_id == view_id && it->slot && it->slot->hasExport(export_name)) {
            return &(*it);
        }
    }
    for (auto it = modules_.rbegin(); it != modules_.rend(); ++it) {
        if (it->slot && it->slot->hasExport(export_name)) {
            return &(*it);
        }
    }
    return nullptr;
}

TsfgModuleSlot* ScriptEngine::findSlotWithExport(uint32_t view_id, const std::string& export_name) const {
    const LoadedModule* mod = findModuleWithExport(view_id, 0u, export_name);
    return mod ? mod->slot.get() : nullptr;
}

bool ScriptEngine::callExport(uint32_t view_id,
                              const std::string& export_name,
                              const dong_script_arg_t* args,
                              uint32_t argc,
                              int64_t* out_i64_result) {
    if (!engine_ || export_name.empty()) return false;
    const LoadedModule* mod = findModuleWithExport(view_id, 0u, export_name);
    TsfgModuleSlot* slot = mod ? mod->slot.get() : nullptr;
    if (!slot) {
        last_trap_code_ = TSFG_TRAP_NONE;
        last_had_exception_ = false;
        last_error_ = "export-not-found";
        DONG_LOG_WARN("[tsfg] Export '%s' not found in any loaded module", export_name.c_str());
        return false;
    }

    ScopedActiveModule active_guard(active_module_id_, mod->module_id);

    if (call_depth_ == 0u) {
        tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
    } else if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        return false;
    }

    constexpr uint32_t kMaxArgs = 32u;
    const uint32_t n = args ? std::min(argc, kMaxArgs) : 0u;
    alignas(8) TsfgVal tsfg_args[kMaxArgs] = {};
    ScopedTsfgShadowFrame sf(engine_, tsfg_args, n);

    for (uint32_t i = 0; i < n; ++i) {
        const dong_script_arg_t& a = args[i];
        switch (a.kind) {
            case DONG_SCRIPT_ARG_I32:
                tsfg_args[i] = TsfgVal{TSFG_TAG_I32, 0, 0, static_cast<uint32_t>(a.i32_val)};
                break;
            case DONG_SCRIPT_ARG_I64:
                tsfg_args[i] = TsfgVal{TSFG_TAG_I64, 0, 0, static_cast<uint64_t>(a.i64_val)};
                break;
            case DONG_SCRIPT_ARG_F64:
                tsfg_args[i] = mkF64(a.f64_val);
                break;
            case DONG_SCRIPT_ARG_BOOL:
                tsfg_args[i] = TsfgVal{TSFG_TAG_BOOL, 0, 0, a.bool_val ? 1ULL : 0ULL};
                break;
            case DONG_SCRIPT_ARG_UTF8: {
                const char* s = a.utf8_str ? a.utf8_str : "";
                void* str_obj = tsfgAllocStringFromUtf8(engine_, s, std::strlen(s));
                tsfg_args[i] = str_obj
                    ? TsfgVal{TSFG_TAG_STRING, 0, 0, reinterpret_cast<uintptr_t>(str_obj)}
                    : TsfgVal{TSFG_TAG_NULL, 0, 0, 0};
                break;
            }
            default:
                tsfg_args[i] = TsfgVal{TSFG_TAG_UNDEFINED, 0, 0, 0};
                break;
        }
    }

    if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        last_trap_code_ = tsfg_rt_get_trap(engine_);
        last_had_exception_ = false;
        last_error_ = std::string("trap:") + tsfgTrapCodeName(last_trap_code_);
        return false;
    }

    TsfgVal ret{};
    const bool ok = slot->callExport(export_name, n > 0 ? tsfg_args : nullptr, n, &ret,
                                     call_fuel_budget_, call_max_depth_);
    recordSlotStatus(*slot);
    if (ok) {
        flushCommandsIfExported(*slot);
        if (out_i64_result) {
            *out_i64_result = tsfgValToI64(ret);
        }
    } else {
        clearPendingCommandsAfterFailure(*slot);
    }
    return ok;
}

void ScriptEngine::dispatchEvent(uint32_t view_id, uint32_t listener_id,
                                 DongUiEventInfo& event_info, uint32_t module_id) {
    if (!engine_) return;
    const LoadedModule* mod = findModuleWithExport(view_id, module_id, "__dong_on_event");
    TsfgModuleSlot* slot = mod ? mod->slot.get() : nullptr;
    if (!slot) return;

    ScopedActiveModule active_guard(active_module_id_, mod->module_id);

    const uint32_t eff_view = view_id ? view_id : default_view_id_;
    if (call_depth_ > 0u && tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        return;
    }

    if (slot->hasExport("__dong_set_event_info")) {
        if (call_depth_ == 0u) {
            tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
        }
        alignas(8) TsfgVal ev_args[17] = {};
        ScopedTsfgShadowFrame sf(engine_, ev_args, 17);

        auto mkStr = [&](const std::string& s) -> TsfgVal {
            void* obj = tsfgAllocStringFromUtf8(engine_, s.data(), s.size());
            return obj ? TsfgVal{TSFG_TAG_STRING, 0, 0, reinterpret_cast<uintptr_t>(obj)}
                       : TsfgVal{TSFG_TAG_NULL, 0, 0, 0};
        };

        ev_args[0]  = TsfgVal{TSFG_TAG_U64, 0, 0, event_info.target_node_id};
        ev_args[1]  = TsfgVal{TSFG_TAG_U64, 0, 0, event_info.current_target_node_id};
        ev_args[2]  = TsfgVal{TSFG_TAG_U64, 0, 0, event_info.related_node_id};
        ev_args[3]  = mkStr(event_info.type);
        ev_args[4]  = TsfgVal{TSFG_TAG_I32, 0, 0, static_cast<uint32_t>(event_info.x)};
        ev_args[5]  = TsfgVal{TSFG_TAG_I32, 0, 0, static_cast<uint32_t>(event_info.y)};
        ev_args[6]  = TsfgVal{TSFG_TAG_I32, 0, 0, static_cast<uint32_t>(event_info.offset_x)};
        ev_args[7]  = TsfgVal{TSFG_TAG_I32, 0, 0, static_cast<uint32_t>(event_info.offset_y)};
        ev_args[8]  = TsfgVal{TSFG_TAG_I32, 0, 0, static_cast<uint32_t>(event_info.button)};
        ev_args[9]  = mkF32(event_info.delta_x);
        ev_args[10] = mkF32(event_info.delta_y);
        ev_args[11] = TsfgVal{TSFG_TAG_U32, 0, 0, event_info.key_code};
        ev_args[12] = mkStr(event_info.key);
        ev_args[13] = mkStr(event_info.code);
        ev_args[14] = TsfgVal{TSFG_TAG_U32, 0, 0, event_info.modifiers};
        ev_args[15] = mkStr(event_info.input_type);
        ev_args[16] = mkStr(event_info.data);

        if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
            last_trap_code_ = tsfg_rt_get_trap(engine_);
            last_had_exception_ = false;
            last_error_ = std::string("trap:") + tsfgTrapCodeName(last_trap_code_);
            return;
        }
        TsfgVal dummy{};
        (void)slot->callExport("__dong_set_event_info", ev_args, 17, &dummy,
                               call_fuel_budget_, call_max_depth_, false);
    }

    TsfgVal args[2] = {
        TsfgVal{TSFG_TAG_I32, 0, 0, eff_view},
        TsfgVal{TSFG_TAG_I32, 0, 0, listener_id},
    };
    TsfgVal ret{};
    const bool ok = slot->callExport("__dong_on_event", args, 2, &ret,
                                     call_fuel_budget_, call_max_depth_, false);
    recordSlotStatus(*slot);
    if (ok) {
        const uint32_t flags = static_cast<uint32_t>(tsfgValToI64(ret));
        if (flags & 1u) event_info.default_prevented = true;
        if (flags & 2u) event_info.propagation_stopped = true;
        if (flags & 4u) event_info.immediate_propagation_stopped = true;
        flushCommandsIfExported(*slot);
    } else {
        clearPendingCommandsAfterFailure(*slot);
    }
}

void ScriptEngine::dispatchTimer(uint32_t view_id, uint32_t timer_id, uint32_t module_id) {
    if (!engine_) return;
    const LoadedModule* mod = findModuleWithExport(view_id, module_id, "__dong_on_timer");
    TsfgModuleSlot* slot = mod ? mod->slot.get() : nullptr;
    if (!slot) return;

    ScopedActiveModule active_guard(active_module_id_, mod->module_id);
    const uint32_t eff_view = view_id ? view_id : default_view_id_;
    TsfgVal args[2] = {
        TsfgVal{TSFG_TAG_I32, 0, 0, eff_view},
        TsfgVal{TSFG_TAG_I32, 0, 0, timer_id},
    };
    TsfgVal ret{};
    const bool ok = slot->callExport("__dong_on_timer", args, 2, &ret,
                                     call_fuel_budget_, call_max_depth_, false);
    recordSlotStatus(*slot);
    if (ok) {
        flushCommandsIfExported(*slot);
    } else {
        clearPendingCommandsAfterFailure(*slot);
    }
}

void ScriptEngine::dispatchAnimationFrame(uint32_t view_id, uint32_t raf_id, double timestamp_ms,
                                          uint32_t module_id) {
    if (!engine_) return;
    const LoadedModule* mod = findModuleWithExport(view_id, module_id, "__dong_on_raf");
    TsfgModuleSlot* slot = mod ? mod->slot.get() : nullptr;
    if (!slot) return;

    ScopedActiveModule active_guard(active_module_id_, mod->module_id);
    TsfgVal args[2] = {
        TsfgVal{TSFG_TAG_I32, 0, 0, raf_id},
        mkF64(timestamp_ms),
    };
    TsfgVal ret{};
    const bool ok = slot->callExport("__dong_on_raf", args, 2, &ret,
                                     call_fuel_budget_, call_max_depth_, false);
    recordSlotStatus(*slot);
    if (ok) {
        flushCommandsIfExported(*slot);
    } else {
        clearPendingCommandsAfterFailure(*slot);
    }
}

void ScriptEngine::dispatchFrame(uint32_t view_id, double dt_ms) {
    if (!engine_) return;

    // Collect matching modules by ID first so mutations to modules_ during callbacks are safe.
    std::vector<uint32_t> target_mod_ids;
    for (const auto& m : modules_) {
        if (m.owner_view_id == view_id && m.slot && m.slot->hasExport("__dong_on_frame")) {
            target_mod_ids.push_back(m.module_id);
        }
    }
    if (target_mod_ids.empty()) {
        for (const auto& m : modules_) {
            if (m.slot && m.slot->hasExport("__dong_on_frame")) {
                target_mod_ids.push_back(m.module_id);
            }
        }
    }
    if (target_mod_ids.empty()) return;

    const uint32_t eff_view = view_id ? view_id : default_view_id_;
    for (uint32_t mod_id : target_mod_ids) {
        const LoadedModule* mod = findModuleWithExport(view_id, mod_id, "__dong_on_frame");
        TsfgModuleSlot* slot = mod ? mod->slot.get() : nullptr;
        if (!slot) continue;

        ScopedActiveModule active_guard(active_module_id_, mod_id);
        TsfgVal args[2] = {
            TsfgVal{TSFG_TAG_I32, 0, 0, eff_view},
            mkF32(static_cast<float>(dt_ms)),
        };
        TsfgVal ret{};
        const bool ok = slot->callExport("__dong_on_frame", args, 2, &ret,
                                         call_fuel_budget_, call_max_depth_, false);
        recordSlotStatus(*slot);
        if (ok) {
            flushCommandsIfExported(*slot);
        } else {
            clearPendingCommandsAfterFailure(*slot);
        }
    }
}

void ScriptEngine::dispatchFetchComplete(uint32_t view_id,
                                         uint32_t req_id,
                                         int32_t status,
                                         bool ok,
                                         const std::string& body,
                                         const std::string& error_msg,
                                         uint32_t module_id) {
    if (!engine_) return;
    const LoadedModule* mod = findModuleWithExport(view_id, module_id, "__dong_on_fetch");
    TsfgModuleSlot* slot = mod ? mod->slot.get() : nullptr;
    if (!slot) return;

    ScopedActiveModule active_guard(active_module_id_, mod->module_id);

    if (call_depth_ == 0u) {
        tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
    } else if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        return;
    }

    alignas(8) TsfgVal args[5] = {};
    ScopedTsfgShadowFrame sf(engine_, args, 5);
    args[0] = TsfgVal{TSFG_TAG_U32, 0, 0, req_id};
    args[1] = TsfgVal{TSFG_TAG_I32, 0, 0, static_cast<uint32_t>(status)};
    args[2] = TsfgVal{TSFG_TAG_BOOL, 0, 0, ok ? 1ULL : 0ULL};
    // Root `bobj` into shadowed `args[3]` BEFORE allocating `eobj` (moving GenGc!).
    void* bobj = tsfgAllocStringFromUtf8(engine_, body.data(), body.size());
    args[3] = bobj ? TsfgVal{TSFG_TAG_STRING, 0, 0, reinterpret_cast<uintptr_t>(bobj)}
                   : TsfgVal{TSFG_TAG_NULL, 0, 0, 0};
    void* eobj = tsfgAllocStringFromUtf8(engine_, error_msg.data(), error_msg.size());
    args[4] = eobj ? TsfgVal{TSFG_TAG_STRING, 0, 0, reinterpret_cast<uintptr_t>(eobj)}
                   : TsfgVal{TSFG_TAG_NULL, 0, 0, 0};

    if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        last_trap_code_ = tsfg_rt_get_trap(engine_);
        last_had_exception_ = false;
        last_error_ = std::string("trap:") + tsfgTrapCodeName(last_trap_code_);
        return;
    }

    TsfgVal ret{};
    const bool call_ok = slot->callExport("__dong_on_fetch", args, 5, &ret,
                                          call_fuel_budget_, call_max_depth_, false);
    recordSlotStatus(*slot);
    if (call_ok) {
        flushCommandsIfExported(*slot);
    } else {
        clearPendingCommandsAfterFailure(*slot);
    }
}

uint64_t ScriptEngine::gcAllocCount() const {
    return engine_ ? tsfg_rt_gc_alloc_count(engine_) : 0u;
}

std::string ScriptEngine::exportProfileJson() const {
    if (!engine_) return {};
    char* json_ptr = nullptr;
    size_t json_len = 0;
    if (tsfg_engine_export_profile_json(engine_, &json_ptr, &json_len) != 0 || !json_ptr) {
        return {};
    }
    std::string out(json_ptr, json_len);
    tsfg_engine_free_buffer(engine_, json_ptr, json_len);
    return out;
}

struct ScopedActiveModule {
    uint32_t& slot_ref;
    uint32_t prev_id;
    ScopedActiveModule(uint32_t& ref, uint32_t id) : slot_ref(ref), prev_id(ref) { slot_ref = id; }
    ~ScopedActiveModule() { slot_ref = prev_id; }
};

} // namespace dong::script
