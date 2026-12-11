#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "dong.h"
#include "tsfg_host_callbacks.hpp"
#include "tsfg_module_slot.hpp"
#include "tsfg_runtime.h"

namespace dong::script {

class ScriptHostBridge;
struct DongUiEventInfo;

// Single-engine static TypeScript runtime built exclusively on `tsfg v1.0.0-rc.2`.
// Owns one `TsfgEngineHandle` (GenGc heap + ValueArena + HotReloadRuntime + named host FFI)
// and may be shared across multiple `EngineView` instances (`dong_engine_create_shared_script`).
class ScriptEngine {
public:
    ScriptEngine();
    ~ScriptEngine();

    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;

    bool isValid() const { return engine_ != nullptr; }
    TsfgEngineHandle rawEngine() const { return engine_; }

    // ========================================================================
    // Multi-View Registry
    // ========================================================================

    uint32_t registerView(ScriptHostBridge* bridge, const std::string& view_name = "");
    void unregisterView(uint32_t view_id);
    void setViewName(uint32_t view_id, const std::string& view_name);

    ScriptHostBridge* getViewBridge(uint32_t view_id) const;
    uint32_t findViewByName(const std::string& view_name) const;
    uint32_t defaultViewId() const { return default_view_id_; }

    // ========================================================================
    // Module Loading & Export Invocation (`.tbc` VM and AOT `hot-dll`/`.so`)
    // ========================================================================

    // Load a `.tbc` bytecode module or AOT `.dll`/`.so` module from disk.
    // When `DONG_TSFG_PREFER_AOT=1` and `aot_path` exists, loads the AOT library directly.
    bool loadModuleFromFile(uint32_t view_id,
                            const std::string& module_path,
                            const std::string& aot_path = "");

    // Load a precompiled `.tbc` bytecode module from a memory buffer.
    bool loadModuleFromBytecode(uint32_t view_id,
                                const std::string& module_name,
                                const uint8_t* bytecode_ptr,
                                size_t bytecode_len);

    // Unload all script modules attached to `view_id` (e.g. on HTML reload).
    void unloadModulesForView(uint32_t view_id);

    // Call an exported function by name across loaded modules for `view_id` (or shared modules).
    // Passes all `dong_script_arg_t` types (`I32`, `I64`, `F64`, `BOOL`, `UTF8`) identically in VM & AOT.
    bool callExport(uint32_t view_id,
                    const std::string& export_name,
                    const dong_script_arg_t* args = nullptr,
                    uint32_t argc = 0,
                    int64_t* out_i64_result = nullptr);

    // Lifetime token guarded by weak_ptr in external callbacks (e.g. global SceneGraph).
    std::weak_ptr<bool> lifetimeToken() const { return lifetime_token_; }

    // Active script call nesting depth (shared across VM & AOT for reentrant nested budget guards).
    uint32_t callDepth() const { return call_depth_; }
    void incrementCallDepth() { ++call_depth_; }
    void decrementCallDepth() { if (call_depth_ > 0) --call_depth_; }

    // Currently executing TsfgModuleSlot identifier (0 when no script frame is active).
    // Used by ScriptHostBridge to bind listeners/timers/rAFs/fetches to their originating module.
    uint32_t activeModuleId() const { return active_module_id_; }

    // ========================================================================
    // Host -> Script Lifecycle Dispatchers (invoked by ScriptHostBridge / EngineView)
    // ========================================================================

    void dispatchEvent(uint32_t view_id, uint32_t listener_id, DongUiEventInfo& event_info,
                       uint32_t module_id = 0);
    void dispatchTimer(uint32_t view_id, uint32_t timer_id, uint32_t module_id = 0);
    void dispatchAnimationFrame(uint32_t view_id, uint32_t raf_id, double timestamp_ms,
                                uint32_t module_id = 0);
    void dispatchFrame(uint32_t view_id, double dt_ms);
    void dispatchFetchComplete(uint32_t view_id,
                               uint32_t req_id,
                               int32_t status,
                               bool ok,
                               const std::string& body,
                               const std::string& error_msg,
                               uint32_t module_id = 0);

    // ========================================================================
    // Budgets, Diagnostics, Profiler Export & Zero-GC Telemetry
    // ========================================================================

    // Cumulative GenGc object allocation counter (`tsfg_rt_gc_alloc_count`) for zero-GC verification.
    uint64_t gcAllocCount() const;

    // Export Chrome Trace JSON captured by the tsfg runtime profiler (`DONG_PROFILER=1`).
    std::string exportProfileJson() const;

    bool preferAot() const { return prefer_aot_; }
    uint64_t fuelBudget() const { return call_fuel_budget_; }
    uint32_t maxDepth() const { return call_max_depth_; }

    int32_t lastTrapCode() const { return last_trap_code_; }
    bool lastHadException() const { return last_had_exception_; }
    const std::string& lastError() const { return last_error_; }

    size_t loadedModuleCount() const { return modules_.size(); }

private:
    struct LoadedModule {
        uint32_t module_id = 0;
        uint32_t owner_view_id = 0;
        std::unique_ptr<TsfgModuleSlot> slot;
    };

    struct ViewRecord {
        uint32_t view_id = 0;
        ScriptHostBridge* bridge = nullptr;
        std::string name;
    };

    bool initializeLoadedSlot(TsfgModuleSlot& slot, uint32_t module_id, uint32_t view_id);
    const LoadedModule* findModuleWithExport(uint32_t view_id,
                                             uint32_t preferred_module_id,
                                             const std::string& export_name) const;
    TsfgModuleSlot* findSlotWithExport(uint32_t view_id, const std::string& export_name) const;
    void recordSlotStatus(const TsfgModuleSlot& slot);
    void flushCommandsIfExported(TsfgModuleSlot& slot);
    void clearPendingCommandsAfterFailure(TsfgModuleSlot& slot);

    TsfgEngineHandle engine_ = nullptr;
    std::shared_ptr<bool> lifetime_token_ = std::make_shared<bool>(true);
    uint32_t call_depth_ = 0u;
    uint32_t active_module_id_ = 0u;
    uint32_t next_module_id_ = 1u;

    uint64_t call_fuel_budget_ = 500000u;
    uint32_t call_max_depth_ = 64u;
    bool prefer_aot_ = false;
    bool profiling_enabled_ = false;

    uint32_t next_view_id_ = 1u;
    uint32_t default_view_id_ = 0u;
    std::unordered_map<uint32_t, ViewRecord> views_;
    std::unordered_map<std::string, uint32_t> view_name_to_id_;

    std::vector<LoadedModule> modules_;

    int32_t last_trap_code_ = TSFG_TRAP_NONE;
    bool last_had_exception_ = false;
    std::string last_error_;
};

using ScriptEnginePtr = std::unique_ptr<ScriptEngine>;

} // namespace dong::script
