#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "tsfg_runtime.h"

namespace dong::script {

enum class TsfgModuleTier : uint8_t {
    None = 0,
    BytecodeVm = 1,
    AotSharedHost = 2,
};

// Read a whole binary file into `out`. Returns false if missing/empty/unreadable.
bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out);

// Returns Dong's populated ABI v1 TsfgHostApi table (v1.0.0-rc.2, 98 fn slots, 792 bytes on x64).
const TsfgHostApi* getDongTsfgHostApi();

// Human-readable name for a TsfgTrapCode.
const char* tsfgTrapCodeName(int32_t trap_code);

// Convert any TsfgVal (including Error objects and strings) into a UTF-8 std::string safely.
std::string tsfgValToUtf8(TsfgEngineHandle eng, const TsfgVal& val);

// Allocate a managed tsfg string from UTF-8 bytes (converts UTF-8 -> UTF-16 code units).
void* tsfgAllocStringFromUtf8(TsfgEngineHandle eng, const char* utf8, size_t len);

// Read a managed tsfg string into a UTF-8 std::string via tsfg_rt_string_copy_utf8_lossy
// (zero GC allocations, zero trap state mutation, safe on lone surrogates).
bool tsfgStringObjToUtf8(TsfgEngineHandle eng, void* str_obj, std::string& out);

// Unified wrapper around either a `.tbc` persistent VM module or an AOT shared-host `.dll`/`.so`.
class TsfgModuleSlot {
public:
    TsfgModuleSlot() = default;
    ~TsfgModuleSlot();

    TsfgModuleSlot(const TsfgModuleSlot&) = delete;
    TsfgModuleSlot& operator=(const TsfgModuleSlot&) = delete;

    // Load a `.tbc` bytecode module from memory and run non-empty `$moduleInit` functions once.
    bool loadBytecode(TsfgEngineHandle engine,
                      const std::string& module_name,
                      const uint8_t* bytes,
                      size_t len,
                      uint64_t init_fuel,
                      uint32_t init_max_depth);

    // Load an AOT shared-host `.dll` / `.so` compiled with `tsfgc aot --mode hot-dll` (or `hot-so`).
    // Binds Dong's TsfgHostApi and runs `$moduleInit` if sibling `.tbc` / `.tmeta` provides init indices.
    bool loadAotLibrary(TsfgEngineHandle engine,
                        const std::string& module_name,
                        const std::string& dll_path,
                        uint64_t init_fuel,
                        uint32_t init_max_depth);

    void unload();

    bool isLoaded() const { return tier_ != TsfgModuleTier::None; }
    TsfgModuleTier tier() const { return tier_; }
    const std::string& name() const { return name_; }
    const std::string& sourcePath() const { return source_path_; }

    bool hasExport(const std::string& export_name) const;

    // Unified export invocation for BOTH VM `.tbc` (`tsfg_module_call`) and AOT `hot-dll`
    // (`tsfg_hot_export_<name>`) with identical fuel/depth budgets and trap/exception isolation.
    bool callExport(const std::string& export_name,
                    const TsfgVal* args,
                    uint32_t argc,
                    TsfgVal* out_val,
                    uint64_t fuel_budget,
                    uint32_t max_depth,
                    bool log_missing = true);

    // Last recorded trap/exception diagnostic from this module.
    int32_t lastTrapCode() const { return last_trap_code_; }
    bool lastHadException() const { return last_had_exception_; }
    const std::string& lastError() const { return last_error_; }

private:
    bool loadSiblingInitIndices(const std::string& dll_path);
    TsfgHotNativeFn resolveAotExport(const std::string& export_name) const;
    void* lookupNativeSymbol(const char* sym_name) const;

    TsfgEngineHandle engine_ = nullptr;
    TsfgModuleTier tier_ = TsfgModuleTier::None;
    std::string name_;
    std::string source_path_;

    // VM state
    TsfgModuleHandle vm_module_ = nullptr;
    std::vector<uint32_t> init_fn_indices_;

    // AOT shared library state
    void* native_lib_ = nullptr;
    mutable std::unordered_map<std::string, TsfgHotNativeFn> aot_exports_;
    std::vector<uint32_t> aot_cell_ids_;

    // Last invocation status
    int32_t last_trap_code_ = TSFG_TRAP_NONE;
    bool last_had_exception_ = false;
    std::string last_error_;
};

} // namespace dong::script
