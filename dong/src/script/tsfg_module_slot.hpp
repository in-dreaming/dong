#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "dong_script_v2.h"
#include "tsfg_host_bindings_gen.hpp"
#include "tsfg_runtime.h"
#include "tsfg_static_registry.h"
#include "tsfg_val_helpers.h"

namespace dong::script {

enum class TsfgModuleTier : uint8_t {
    None = 0,
    BytecodeVm = 1,
    AotSharedHost = 2,
    AotStatic = 3,
};

// Read a whole binary file into `out` (routes through DongFileSystem on wasm32 and as native fallback).
bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out);

// Format any managed tsfg exception or value as UTF-8 via `tsfg_rt_format_exception_utf8`.
std::string tsfgFormatExceptionUtf8(TsfgEngineHandle eng, const TsfgVal& exc);

// Capture rich trap diagnostics from `tsfg_engine_get_last_trap_info` into `out_info`.
// Always populates `out_info` when `trap_code != TSFG_TRAP_NONE`.
void captureTsfgTrapInfo(TsfgEngineHandle eng,
                         int32_t trap_code,
                         const char* fallback_fn,
                         DongTsfgTrapInfoV2& out_info);

// Unified wrapper around a tsfg `TsfgModuleHandle`
// (covers `.tbc` persistent VM modules, AOT `hot-dll`/`.so` shared-host modules,
//  and statically linked multi-module AOT objects via `tsfg_engine_load_static_hot_module_ex`).
class TsfgModuleSlot {
public:
    TsfgModuleSlot() = default;
    ~TsfgModuleSlot();

    TsfgModuleSlot(const TsfgModuleSlot&) = delete;
    TsfgModuleSlot& operator=(const TsfgModuleSlot&) = delete;

    // Load a `.tbc` bytecode module from memory (optionally deferring `$moduleInit` and redirect table binding).
    // Always parses & stores per-slot redirect descriptors so per-module PatchRedirectTable can be
    // activated across multi-module engines.
    bool loadBytecode(TsfgEngineHandle engine,
                      const std::string& module_name,
                      const uint8_t* bytes,
                      size_t len,
                      bool auto_init = true,
                      bool bind_redirect_table = true);

    // Run `$moduleInit` on a module previously loaded with `auto_init = false`.
    bool runModuleInit();

    // Prepare / activate this slot's PatchRedirectTable on the engine (dynamic capacity, no 256 cap).
    void bindVmRedirectTable(const uint8_t* bytes, size_t len, bool activate_now = true);
    bool activateRedirectTable(bool force = false);
    bool hasRedirectTableData() const noexcept;
    void transferRedirectFrom(TsfgModuleSlot& other);

    // Load an AOT shared-host `.dll`/`.so` via `tsfg_engine_load_hot_library_ex(..., TSFG_LOAD_AUTO_INIT)`.
    bool loadAotLibrary(TsfgEngineHandle engine,
                        const std::string& module_name,
                        const std::string& dll_path,
                        bool bind_redirect_table = true);

    // Load a statically linked AOT module via `tsfg_engine_load_static_hot_module_ex(..., TSFG_LOAD_AUTO_INIT)`.
    bool loadStaticModule(TsfgEngineHandle engine,
                          const DongStaticTsfgModuleEntry& entry);

    void unload();

    void setModuleId(uint64_t id) noexcept { module_id_ = id; }
    uint64_t moduleId() const noexcept { return module_id_; }

    void setDefaultCallBudget(uint64_t fuel, uint32_t max_depth) {
        default_fuel_budget_ = fuel;
        default_max_depth_ = max_depth;
    }

    bool isLoaded() const { return tier_ != TsfgModuleTier::None && module_ != nullptr; }
    bool hasBoundRedirectTable() const { return bound_redirect_table_; }
    void clearRedirectOwnership() { bound_redirect_table_ = false; }
    TsfgModuleTier tier() const { return tier_; }
    DongScriptTierV2 publicTier() const noexcept;
    const std::string& name() const { return name_; }
    const std::string& sourcePath() const { return source_path_; }

    bool hasExport(const std::string& export_name) const;

    // Strongly-typed generated `__dong_*` script export invoker (`tsfgc bindgen --exports`).
    gen::DongScriptExports& exports() { return exports_; }
    const gen::DongScriptExports& exports() const { return exports_; }

    // Record trap/exception/status diagnostics after calling a generated method on `exports()`.
    bool finishTypedCall(const char* export_name, int32_t rc);

    // Unified export invocation for BOTH VM `.tbc` and AOT `hot-dll`/`.so` via `tsfg_module_call`.
    // Engine-configured default budget & reentrant nested budget are managed by tsfg runtime.
    bool callExport(const std::string& export_name,
                    const TsfgVal* args,
                    uint32_t argc,
                    TsfgVal* out_val,
                    bool log_missing = true,
                    bool is_top_level = true);

    // Last recorded trap/exception diagnostic from this module.
    void clearLastDiagnostics() noexcept;
    int32_t lastTrapCode() const { return last_trap_code_; }
    bool lastHadException() const { return last_had_exception_; }
    bool hasLastTrapInfo() const { return has_last_trap_info_; }
    const DongTsfgTrapInfoV2& lastTrapInfo() const { return last_trap_info_; }
    const std::string& lastError() const { return last_error_; }

private:
    void recordLoadFailureDiagnostics(TsfgEngineHandle engine, const char* tier_tag);
    void captureAotPatchRedirectTable(const std::string& dll_path, bool activate_now);
    void captureVmPatchRedirectTable(const uint8_t* bytes, size_t len, bool activate_now);

    TsfgEngineHandle engine_ = nullptr;
    TsfgModuleHandle module_ = nullptr;
    uint64_t module_id_ = 0u;
    TsfgModuleTier tier_ = TsfgModuleTier::None;
    bool bound_redirect_table_ = false;
    uint64_t default_fuel_budget_ = 500000u;
    uint32_t default_max_depth_ = 64u;
    gen::DongScriptExports exports_{};
    std::string name_;
    std::string source_path_;

    // AOT shared-host PatchRedirectTable pointers (owned by loaded DLL/SO until unload).
    void** aot_redirect_table_ = nullptr;
    const TsfgPatchRedirectEntry* aot_redirect_descs_ = nullptr;
    uint32_t aot_redirect_count_ = 0u;

    // VM `.tbc` synthetic PatchRedirectTable backing (dynamic capacity, no 256 cap).
    std::vector<std::string> vm_redirect_names_;
    std::vector<void*> vm_redirect_table_;
    std::vector<TsfgPatchRedirectEntry> vm_redirect_descriptors_;
    std::unordered_map<std::string, uint32_t> vm_redirect_slot_by_name_;

    // Last invocation status
    int32_t last_trap_code_ = TSFG_TRAP_NONE;
    bool last_had_exception_ = false;
    bool has_last_trap_info_ = false;
    DongTsfgTrapInfoV2 last_trap_info_{};
    std::string last_error_;
};

} // namespace dong::script
