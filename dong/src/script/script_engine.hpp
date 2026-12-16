#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "dong.h"
#include "tsfg_host_bindings_gen.hpp"
#include "tsfg_host_callbacks.hpp"
#include "tsfg_module_slot.hpp"
#include "tsfg_runtime.h"
#include "tsfg_val_helpers.h"

namespace dong::script {

class ScriptHostBridge;
struct DongUiEventInfo;

// Single-engine static TypeScript runtime built exclusively on `tsfg v1.0.0-rc.7`.
// Owns one `TsfgEngineHandle` (GenGc heap + ValueArena + HotReloadRuntime + named host FFI)
// and may be shared across multiple `EngineView` instances (`dong_engine_create_shared_script`).
class ScriptEngine {
public:
    ScriptEngine();
    ~ScriptEngine();

    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;

    // Configure process-wide default GC heap & scratch arena quotas for subsequently created engines.
    static void setDefaultHeapQuota(size_t heap_bytes, size_t arena_bytes);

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
    // Module Loading & Export Invocation (`.tbc` VM, AOT `hot-dll`/`.so`, & Static AOT)
    // ========================================================================

    // Load a `.tbc` bytecode module, statically linked AOT module, or AOT `.dll`/`.so` module.
    // Checks statically linked `DongStaticTsfgModuleEntry` registry first (unless DONG_TSFG_FORCE_VM=1),
    // then native AOT shared library when `DONG_TSFG_PREFER_AOT=1`, then `.tbc` VM bytecode.
    bool loadModuleFromFile(uint32_t view_id,
                            const std::string& module_path,
                            const std::string& aot_path = "");

    // Load a precompiled `.tbc` bytecode module from a memory buffer.
    bool loadModuleFromBytecode(uint32_t view_id,
                                const std::string& module_name,
                                const uint8_t* bytecode_ptr,
                                size_t bytecode_len);

    // Load a statically linked AOT module by slug from `dong_tsfg_get_static_modules()`.
    bool loadStaticModule(uint32_t view_id, const std::string& slug);

    // Hot-reload a `.tbc` bytecode module in memory (verifies before swapping, preserves DOM & atlases).
    bool hotReloadBytecode(uint32_t view_id,
                           const std::string& module_name,
                           const uint8_t* ptr,
                           size_t len);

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

    // Snapshot of tsfg runtime heap, arena, allocation, and fuel statistics (`tsfg_engine_get_stats`).
    bool getRuntimeStats(TsfgEngineStats& out_stats) const;

    // Export Chrome Trace JSON captured by the tsfg runtime profiler (`DONG_PROFILER=1`).
    std::string exportProfileJson() const;

    bool preferAot() const { return prefer_aot_; }
    uint64_t fuelBudget() const { return call_fuel_budget_; }
    uint32_t maxDepth() const { return call_max_depth_; }

    int32_t lastTrapCode() const { return last_trap_code_; }
    bool lastHadException() const { return last_had_exception_; }
    bool getLastTrapInfo(dong_tsfg_trap_info_t& out_info) const;
    const std::string& lastError() const { return last_error_; }
    // True when the most recent `loadModuleFromFile()` failed strictly because the file could not be read
    // (as opposed to a static/native/bytecode module being found and failing verification or script init).
    bool lastLoadWasFileNotFound() const { return last_load_was_file_not_found_; }

    size_t loadedModuleCount() const { return modules_.size(); }

    // ========================================================================
    // Signed `.tpak` Production Live-Patching (ECP-0013 / ECP-0014)
    // ========================================================================

    bool setTpakPublicKey(const uint8_t* pubkey32);
    bool setTpakBaseHash(const uint8_t* base_hash32);
    bool mountTpak(const uint8_t* tpak_ptr, size_t tpak_len, uint64_t* out_epoch = nullptr);
    bool mountTpakFile(const std::string& tpak_path, uint64_t* out_epoch = nullptr);
    bool rollbackTpak(uint64_t* out_epoch = nullptr);
    bool getTpakStatus(dong_tsfg_tpak_status_t& out_status) const;

    // ========================================================================
    // Frame-End Quiescent Batch Hot-Reload Commit (ECP-0013)
    // ========================================================================

    bool hasPendingHotReload() const;
    bool commitPendingHotReload(dong_tsfg_hot_reload_stats_t* out_stats = nullptr);
    bool discardPendingHotReload();

    // ========================================================================
    // Host Allocator Delegation (ECP-0014)
    // ========================================================================

    bool setAllocator(const dong_tsfg_allocator_t* allocator);

    // ========================================================================
    // Generated Host FFI Targets (`gen::DongHostBindings<ScriptEngine>`, tsfg_host_callbacks.cpp)
    // ========================================================================

    uint32_t dong_host_get_view(std::string_view name);
    uint64_t dong_host_get_by_id(uint32_t view_id, std::string_view id);
    uint64_t dong_host_query_selector(uint32_t view_id, uint64_t root_id, std::string_view sel);
    uint32_t dong_host_query_selector_all(uint32_t view_id, uint64_t root_id, std::string_view sel, void* out_ids);
    uint64_t dong_host_create_element(uint32_t view_id, std::string_view tag);
    uint64_t dong_host_create_text(uint32_t view_id, std::string_view text);
    uint64_t dong_host_clone_node(uint32_t view_id, uint64_t node_id, bool deep);
    std::string dong_host_get_str_prop(uint32_t view_id, uint64_t node_id, uint32_t prop_kind, std::string_view key);
    bool dong_host_get_bool_prop(uint32_t view_id, uint64_t node_id, uint32_t prop_kind, std::string_view key);
    double dong_host_get_metric(uint32_t view_id, uint64_t node_id, uint32_t metric_id);
    gen::Vec2f dong_host_measure_text(uint32_t view_id, std::string_view text, float font_size, float max_width);
    uint32_t dong_host_scene_add(uint32_t view_id, uint32_t kind, uint32_t parent_id, std::string_view name);
    void dong_host_fetch_start(uint32_t view_id, uint32_t req_id, std::string_view url);
    void dong_host_listen(uint32_t view_id, uint64_t node_id, std::string_view event_type, uint32_t listener_id);
    void dong_host_unlisten(uint32_t view_id, uint64_t node_id, std::string_view event_type, uint32_t listener_id);
    void dong_host_timer_set(uint32_t view_id, uint32_t timer_id, double delay_ms, bool repeat);
    void dong_host_timer_clear(uint32_t view_id, uint32_t timer_id);
    void dong_host_raf_request(uint32_t view_id, uint32_t raf_id);
    uint32_t dong_host_flush_cmds(uint32_t view_id, gen::ByteSlice buf, uint32_t byte_len);
    uint32_t dong_host_flush_scratch(uint32_t view_id, gen::ByteSlice buf, uint32_t byte_len);
    void dong_host_emit_event(uint32_t view_id, std::string_view event_name, std::string_view payload);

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

    bool ensureHostCallbacksRegistered();
    bool initializeLoadedSlot(TsfgModuleSlot& slot, uint32_t module_id, uint32_t view_id);
    void eraseModuleById(uint32_t module_id);
    bool hasOtherViewBoundRedirectTable(uint32_t view_id) const;
    bool hasAnyBoundRedirectTable() const;
    const LoadedModule* findModuleWithExport(uint32_t view_id,
                                             uint32_t preferred_module_id,
                                             const std::string& export_name) const;
    TsfgModuleSlot* findSlotWithExport(uint32_t view_id, const std::string& export_name) const;
    void clearDiagnostics();
    void recordSlotStatus(const TsfgModuleSlot& slot);
    void recordEngineTrap(const char* fallback_fn);
    void flushCommandsIfExported(TsfgModuleSlot& slot);
    void clearPendingCommandsAfterFailure(TsfgModuleSlot& slot);

    TsfgEngineHandle engine_ = nullptr;
    std::shared_ptr<bool> lifetime_token_ = std::make_shared<bool>(true);
    bool host_callbacks_registered_ = false;
    bool has_tpak_base_hash_ = false;
    uint32_t hot_reload_rollback_count_ = 0u;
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
    bool has_last_trap_info_ = false;
    dong_tsfg_trap_info_t last_trap_info_{};
    std::string last_error_;
    bool last_load_was_file_not_found_ = false;
};

using ScriptEnginePtr = std::unique_ptr<ScriptEngine>;

} // namespace dong::script
