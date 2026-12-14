#include "tsfg_module_slot.hpp"

#include "../core/log.h"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace dong::script {

namespace {

void copyCString(char* dst, size_t dst_cap, const char* src) {
    if (!dst || dst_cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    const size_t n = std::min(std::strlen(src), dst_cap - 1u);
    if (n > 0) {
        std::memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

} // namespace

bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out) {
    out.clear();
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    std::streamsize sz = f.tellg();
    if (sz <= 0) return false;
    f.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

std::string tsfgFormatExceptionUtf8(TsfgEngineHandle eng, const TsfgVal& exc) {
    if (!eng) return "";
    char stack_buf[256];
    const size_t total = tsfg_rt_format_exception_utf8(
        eng, exc, reinterpret_cast<uint8_t*>(stack_buf), sizeof(stack_buf));
    if (total == 0u) return "";
    if (total <= sizeof(stack_buf)) {
        return std::string(stack_buf, total);
    }
    std::string out(total, '\0');
    tsfg_rt_format_exception_utf8(
        eng, exc, reinterpret_cast<uint8_t*>(out.data()), total);
    return out;
}

void captureTsfgTrapInfo(TsfgEngineHandle eng,
                         int32_t trap_code,
                         const char* fallback_fn,
                         dong_tsfg_trap_info_t& out_info) {
    out_info = {};
    if (trap_code == TSFG_TRAP_NONE) return;

    TsfgTrapInfo raw{};
    if (eng && tsfg_engine_get_last_trap_info(eng, &raw) && raw.trap_code != TSFG_TRAP_NONE) {
        out_info.trap_code = raw.trap_code;
        out_info.pc = raw.pc;
        out_info.line = raw.line;
        out_info.column = raw.column;
        copyCString(out_info.trap_name, sizeof(out_info.trap_name),
                    raw.trap_name ? raw.trap_name : tsfg_trap_code_name(raw.trap_code));
        copyCString(out_info.function_name, sizeof(out_info.function_name),
                    (raw.function_name && raw.function_name[0]) ? raw.function_name : fallback_fn);
        if (raw.message[0]) {
            copyCString(out_info.message, sizeof(out_info.message), raw.message);
        } else {
            std::string fallback_msg = std::string("trap:") + out_info.trap_name;
            if (raw.file && raw.file[0] && raw.line > 0u) {
                fallback_msg += " at ";
                fallback_msg += raw.file;
                fallback_msg += ":";
                fallback_msg += std::to_string(raw.line);
                if (raw.column > 0u) {
                    fallback_msg += ":";
                    fallback_msg += std::to_string(raw.column);
                }
            }
            copyCString(out_info.message, sizeof(out_info.message), fallback_msg.c_str());
        }
        return;
    }

    const char* tname = tsfg_trap_code_name(trap_code);
    out_info.trap_code = trap_code;
    copyCString(out_info.trap_name, sizeof(out_info.trap_name), tname);
    copyCString(out_info.function_name, sizeof(out_info.function_name), fallback_fn);
    const std::string fallback_msg = std::string("trap:") + (tname ? tname : "unknown-trap");
    copyCString(out_info.message, sizeof(out_info.message), fallback_msg.c_str());
}

TsfgModuleSlot::~TsfgModuleSlot() {
    unload();
}

void TsfgModuleSlot::unload() {
    exports_.reset();
    if (module_ && engine_) {
        tsfg_engine_unload_module(engine_, module_);
        module_ = nullptr;
    }
    tier_ = TsfgModuleTier::None;
    engine_ = nullptr;
    name_.clear();
    source_path_.clear();
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();
}

void TsfgModuleSlot::recordLoadFailureDiagnostics(TsfgEngineHandle engine, const char* tier_tag) {
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();

    if (!engine) return;

    const int32_t trap = tsfg_rt_get_trap(engine);
    if (trap != TSFG_TRAP_NONE) {
        last_trap_code_ = trap;
        has_last_trap_info_ = true;
        captureTsfgTrapInfo(engine, trap, "$moduleInit", last_trap_info_);
        last_error_ = last_trap_info_.message;
        DONG_LOG_ERROR("[tsfg] %s module '%s' load/$moduleInit trapped: code=%d (%s) fn='%s' line=%u:%u pc=%u (%s)",
                       tier_tag, name_.c_str(),
                       last_trap_info_.trap_code,
                       last_trap_info_.trap_name,
                       last_trap_info_.function_name,
                       last_trap_info_.line,
                       last_trap_info_.column,
                       last_trap_info_.pc,
                       last_trap_info_.message);
        return;
    }

    if (tsfg_rt_has_exc(engine)) {
        last_had_exception_ = true;
        TsfgVal exc = tsfg_rt_take_exc(engine);
        last_error_ = tsfgFormatExceptionUtf8(engine, exc);
        DONG_LOG_ERROR("[tsfg] %s module '%s' load/$moduleInit threw uncaught exception: %s",
                       tier_tag, name_.c_str(), last_error_.c_str());
        return;
    }

    last_error_ = "module-load-failed";
}

bool TsfgModuleSlot::loadBytecode(TsfgEngineHandle engine,
                                  const std::string& module_name,
                                  const uint8_t* bytes,
                                  size_t len) {
    unload();
    if (!engine || !bytes || len == 0) {
        DONG_LOG_ERROR("[tsfg] loadBytecode: invalid arguments for '%s'", module_name.c_str());
        return false;
    }

    name_ = module_name;
    source_path_ = module_name;

    TsfgModuleHandle mh = tsfg_engine_load_module_ex(engine, bytes, len, TSFG_LOAD_AUTO_INIT);
    if (!mh) {
        recordLoadFailureDiagnostics(engine, "VM");
        DONG_LOG_ERROR("[tsfg] tsfg_engine_load_module_ex failed for '%s'", module_name.c_str());
        name_.clear();
        source_path_.clear();
        return false;
    }

    engine_ = engine;
    module_ = mh;
    tier_ = TsfgModuleTier::BytecodeVm;
    (void)exports_.bind(engine_, module_);

    DONG_LOG_INFO("[tsfg] Loaded VM bytecode module '%s' (%zu bytes, %u/%u typed __dong_* exports)",
                  name_.c_str(), len, exports_.bound_count, gen::DongScriptExports::kExportCount);
    return true;
}

bool TsfgModuleSlot::loadAotLibrary(TsfgEngineHandle engine,
                                    const std::string& module_name,
                                    const std::string& dll_path) {
    unload();
    if (!engine || dll_path.empty()) {
        DONG_LOG_ERROR("[tsfg] loadAotLibrary: invalid arguments for '%s'", module_name.c_str());
        return false;
    }

    name_ = module_name;
    source_path_ = dll_path;

    TsfgModuleHandle mh = tsfg_engine_load_hot_library_ex(engine, dll_path.c_str(), TSFG_LOAD_AUTO_INIT);
    if (!mh) {
        recordLoadFailureDiagnostics(engine, "AOT");
        DONG_LOG_ERROR("[tsfg] tsfg_engine_load_hot_library_ex failed for '%s'", dll_path.c_str());
        name_.clear();
        source_path_.clear();
        return false;
    }

    engine_ = engine;
    module_ = mh;
    tier_ = TsfgModuleTier::AotSharedHost;
    (void)exports_.bind(engine_, module_);

    DONG_LOG_INFO("[tsfg] Loaded AOT shared-host module '%s' from '%s' (%u/%u typed __dong_* exports)",
                  name_.c_str(), dll_path.c_str(), exports_.bound_count, gen::DongScriptExports::kExportCount);
    return true;
}

bool TsfgModuleSlot::hasExport(const std::string& export_name) const {
    if (!module_ || tier_ == TsfgModuleTier::None) return false;
    uint32_t fn_idx = 0;
    return tsfg_module_find_export(module_, export_name.c_str(), &fn_idx) == 0;
}

bool TsfgModuleSlot::finishTypedCall(const char* export_name, int32_t rc) {
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();

    if (!engine_ || !module_ || tier_ == TsfgModuleTier::None) {
        return false;
    }

    const char* tier_tag = (tier_ == TsfgModuleTier::BytecodeVm) ? "VM" : "AOT";
    const char* fn_label = (export_name && export_name[0]) ? export_name : "<export>";

    const int32_t trap = tsfg_rt_get_trap(engine_);
    if (trap != TSFG_TRAP_NONE) {
        last_trap_code_ = trap;
        has_last_trap_info_ = true;
        captureTsfgTrapInfo(engine_, trap, fn_label, last_trap_info_);
        last_error_ = last_trap_info_.message;
        DONG_LOG_ERROR("[tsfg] Runtime trap code=%d (%s) fn='%s' line=%u:%u pc=%u during %s '%s::%s': %s (rc=%d)",
                       last_trap_info_.trap_code,
                       last_trap_info_.trap_name,
                       last_trap_info_.function_name,
                       last_trap_info_.line,
                       last_trap_info_.column,
                       last_trap_info_.pc,
                       tier_tag, name_.c_str(), fn_label,
                       last_trap_info_.message, rc);
        return false;
    }

    if (tsfg_rt_has_exc(engine_)) {
        last_had_exception_ = true;
        TsfgVal exc = tsfg_rt_take_exc(engine_);
        last_error_ = tsfgFormatExceptionUtf8(engine_, exc);
        DONG_LOG_ERROR("[tsfg] Uncaught managed exception during %s '%s::%s': %s",
                       tier_tag, name_.c_str(), fn_label, last_error_.c_str());
        return false;
    }

    if (rc != 0) {
        last_error_ = (tier_ == TsfgModuleTier::BytecodeVm) ? "vm-call-failed" : "aot-call-failed";
        DONG_LOG_ERROR("[tsfg] %s '%s::%s' returned error rc=%d",
                       tier_tag, name_.c_str(), fn_label, rc);
        return false;
    }

    return true;
}

bool TsfgModuleSlot::callExport(const std::string& export_name,
                                const TsfgVal* args,
                                uint32_t argc,
                                TsfgVal* out_val,
                                bool log_missing) {
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();

    if (!engine_ || !module_ || tier_ == TsfgModuleTier::None) {
        return false;
    }

    const char* tier_tag = (tier_ == TsfgModuleTier::BytecodeVm) ? "VM" : "AOT";

    uint32_t fn_idx = 0;
    if (tsfg_module_find_export(module_, export_name.c_str(), &fn_idx) != 0) {
        if (log_missing) {
            DONG_LOG_WARN("[tsfg] %s export '%s' not found in module '%s'",
                          tier_tag, export_name.c_str(), name_.c_str());
        }
        return false;
    }

    TsfgVal ret = tsfg_val_undef();
    const int32_t rc = tsfg_module_call(module_, export_name.c_str(), args, argc, &ret);
    if (!finishTypedCall(export_name.c_str(), rc)) {
        return false;
    }

    if (out_val) {
        *out_val = ret;
    }
    return true;
}

} // namespace dong::script
