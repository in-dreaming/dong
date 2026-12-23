#include "tsfg_module_slot.hpp"

#include "../core/log.h"
#include "dong_platform.h"

#include <algorithm>
#include <cstring>
#if !defined(__wasm__)
#include <filesystem>
#include <fstream>
#endif

#if defined(__APPLE__)
#if defined(__has_include)
#if __has_include(<TargetConditionals.h>)
#include <TargetConditionals.h>
#endif
#else
#include <TargetConditionals.h>
#endif
#endif

#if defined(__wasm__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
#define DONG_TSFG_NO_DYNAMIC_AOT 1
#else
#define DONG_TSFG_NO_DYNAMIC_AOT 0
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !DONG_TSFG_NO_DYNAMIC_AOT
#include <dlfcn.h>
#endif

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

void* loadRedirectSlotAcquire(void* const* slot_addr) {
#if defined(_MSC_VER)
    return InterlockedCompareExchangePointer(
        const_cast<void* volatile*>(slot_addr), nullptr, nullptr);
#else
    return __atomic_load_n(slot_addr, __ATOMIC_ACQUIRE);
#endif
}

struct TbcExportDesc {
    std::string name;
    uint32_t param_count = 0u;
    uint64_t sig_hash = 0u;
};

struct ByteCursor {
    const uint8_t* ptr = nullptr;
    size_t len = 0u;
    size_t pos = 0u;

    bool skip(size_t n) {
        if (n > len - pos) return false;
        pos += n;
        return true;
    }

    bool readU8(uint8_t& out) {
        if (1u > len - pos) return false;
        out = ptr[pos++];
        return true;
    }

    bool readU16(uint16_t& out) {
        if (2u > len - pos) return false;
        out = static_cast<uint16_t>(ptr[pos]) |
              (static_cast<uint16_t>(ptr[pos + 1]) << 8);
        pos += 2u;
        return true;
    }

    bool readU32(uint32_t& out) {
        if (4u > len - pos) return false;
        out = static_cast<uint32_t>(ptr[pos]) |
              (static_cast<uint32_t>(ptr[pos + 1]) << 8) |
              (static_cast<uint32_t>(ptr[pos + 2]) << 16) |
              (static_cast<uint32_t>(ptr[pos + 3]) << 24);
        pos += 4u;
        return true;
    }

    bool readU64(uint64_t& out) {
        if (8u > len - pos) return false;
        out = 0u;
        for (size_t i = 0; i < 8u; ++i) {
            out |= static_cast<uint64_t>(ptr[pos + i]) << (i * 8u);
        }
        pos += 8u;
        return true;
    }

    bool readBytes(std::string& out, size_t n) {
        if (n > len - pos) return false;
        out.assign(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
};

// Extract exported function descriptors from verified TSFGR05B v3 bytecode in ASCII-sorted order
// matching `aot-patch-redirect.cpp` (`std::map<std::string, ...>`).
bool parseTbcExportDescriptors(const uint8_t* bytes,
                               size_t len,
                               std::vector<TbcExportDesc>& out) {
    out.clear();
    if (!bytes || len < 48u || std::memcmp(bytes, "TSFGR05B", 8) != 0) {
        return false;
    }

    ByteCursor cur{bytes, len, 8u};
    uint32_t wire_ver = 0u;
    uint32_t total_len = 0u;
    if (!cur.readU32(wire_ver) || !cur.readU32(total_len)) return false;
    if (wire_ver < 3u || total_len > len) return false;
    cur.len = total_len;
    if (!cur.skip(32u)) return false; // sha256 digest

    // Payload header: modId(32) + abiH(32) + schemaH(32) + codeVersion(8) + totalGlobals(2)
    if (!cur.skip(32u + 32u + 32u + 8u + 2u)) return false;

    uint16_t req_caps = 0u;
    if (!cur.readU16(req_caps)) return false;
    if (!cur.skip(static_cast<size_t>(req_caps) * 4u)) return false;

    uint16_t f64_count = 0u;
    if (!cur.readU16(f64_count)) return false;
    if (!cur.skip(static_cast<size_t>(f64_count) * 8u)) return false;

    uint16_t str_count = 0u;
    if (!cur.readU16(str_count)) return false;
    for (uint16_t i = 0; i < str_count; ++i) {
        uint32_t u16_len = 0u;
        if (!cur.readU32(u16_len)) return false;
        if (!cur.skip(static_cast<size_t>(u16_len) * 2u)) return false;
    }

    // v3 type_table
    uint16_t type_count = 0u;
    if (!cur.readU16(type_count)) return false;
    for (uint16_t i = 0; i < type_count; ++i) {
        if (!cur.skip(4u + 1u + 2u + 2u)) return false;
        uint16_t vtable_len = 0u;
        if (!cur.readU16(vtable_len)) return false;
        if (!cur.skip(static_cast<size_t>(vtable_len) * 4u)) return false;
    }

    uint16_t fn_count = 0u;
    if (!cur.readU16(fn_count)) return false;
    for (uint16_t i = 0; i < fn_count; ++i) {
        if (!cur.skip(32u)) return false; // functionId
        uint16_t param_count = 0u;
        if (!cur.readU16(param_count)) return false;
        if (!cur.skip(2u + 8u)) return false; // regCount + refRegMask
        uint8_t is_exported = 0u;
        uint16_t name_len = 0u;
        if (!cur.readU8(is_exported) || !cur.readU16(name_len)) return false;
        std::string fn_name;
        if (!cur.readBytes(fn_name, name_len)) return false;
        uint64_t sig_hash_u64 = 0u;
        if (!cur.readU64(sig_hash_u64)) return false;
        if (!cur.skip(24u + 32u + 32u)) return false; // remaining sigHash + effectHash + captureLayoutHash
        uint16_t handler_count = 0u;
        if (!cur.readU16(handler_count)) return false;
        if (!cur.skip(static_cast<size_t>(handler_count) * 13u)) return false;
        uint32_t op_count = 0u;
        if (!cur.readU32(op_count)) return false;
        if (!cur.skip(static_cast<size_t>(op_count) * 20u)) return false;

        if (is_exported != 0u && !fn_name.empty()) {
            out.push_back(TbcExportDesc{std::move(fn_name), static_cast<uint32_t>(param_count), sig_hash_u64});
        }
    }

    std::sort(out.begin(), out.end(), [](const TbcExportDesc& a, const TbcExportDesc& b) {
        return a.name < b.name;
    });
    return !out.empty();
}

} // namespace

bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out) {
    out.clear();
    if (path.empty()) return false;

#if !defined(__wasm__)
    {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (f.is_open()) {
            const std::streamsize sz = f.tellg();
            if (sz > 0) {
                f.seekg(0, std::ios::beg);
                out.resize(static_cast<size_t>(sz));
                if (static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz))) {
                    return true;
                }
                out.clear();
            }
        }
    }
#endif

    if (DongFileSystem* fs = DONG_FS()) {
        DongFileData data{};
        if (dong_fs_read_all(fs, path.c_str(), &data) == DONG_FS_OK && data.data && data.size > 0u) {
            const auto* bytes = static_cast<const uint8_t*>(data.data);
            out.assign(bytes, bytes + data.size);
            dong_fs_free_data(fs, &data);
            return true;
        }
        dong_fs_free_data(fs, &data);
    }

    return false;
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
                         DongTsfgTrapInfoV2& out_info) {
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
    // Unbind PatchRedirectTable BEFORE unloading the shared library / freeing VM redirect backing
    // so tsfg runtime restores slots while backing memory is still mapped.
    if (bound_redirect_table_ && engine_) {
        (void)tsfg_engine_bind_patch_redirect_table(engine_, nullptr, nullptr, 0u);
        bound_redirect_table_ = false;
    }
    if (module_ && engine_) {
        tsfg_engine_unload_module(engine_, module_);
        module_ = nullptr;
    }
    aot_redirect_table_ = nullptr;
    aot_redirect_descs_ = nullptr;
    aot_redirect_count_ = 0u;
    vm_redirect_slot_by_name_.clear();
    vm_redirect_descriptors_.clear();
    vm_redirect_table_.clear();
    vm_redirect_names_.clear();
    tier_ = TsfgModuleTier::None;
    engine_ = nullptr;
    name_.clear();
    source_path_.clear();
    clearLastDiagnostics();
}

void TsfgModuleSlot::clearLastDiagnostics() noexcept {
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();
}

DongScriptTierV2 TsfgModuleSlot::publicTier() const noexcept {
    switch (tier_) {
        case TsfgModuleTier::BytecodeVm:    return DONG_SCRIPT_TIER_VM;
        case TsfgModuleTier::AotSharedHost: return DONG_SCRIPT_TIER_AOT_DYNAMIC;
        case TsfgModuleTier::AotStatic:     return DONG_SCRIPT_TIER_AOT_STATIC;
        default:                            return DONG_SCRIPT_TIER_NONE;
    }
}

bool TsfgModuleSlot::hasRedirectTableData() const noexcept {
    if (tier_ == TsfgModuleTier::AotSharedHost) {
        return aot_redirect_table_ != nullptr && aot_redirect_descs_ != nullptr && aot_redirect_count_ > 0u;
    }
    if (tier_ == TsfgModuleTier::BytecodeVm) {
        return !vm_redirect_table_.empty() &&
               vm_redirect_table_.size() == vm_redirect_descriptors_.size();
    }
    return false;
}

bool TsfgModuleSlot::activateRedirectTable(bool force) {
    if (!engine_ || tier_ == TsfgModuleTier::AotStatic) return false;
    if (bound_redirect_table_ && !force) return true;

    void** table_ptr = nullptr;
    const TsfgPatchRedirectEntry* descs_ptr = nullptr;
    uint32_t count = 0u;
    if (tier_ == TsfgModuleTier::AotSharedHost) {
        table_ptr = aot_redirect_table_;
        descs_ptr = aot_redirect_descs_;
        count = aot_redirect_count_;
    } else if (tier_ == TsfgModuleTier::BytecodeVm && !vm_redirect_table_.empty()) {
        table_ptr = vm_redirect_table_.data();
        descs_ptr = vm_redirect_descriptors_.data();
        count = static_cast<uint32_t>(vm_redirect_table_.size());
    }
    if (!table_ptr || !descs_ptr || count == 0u) return false;

    const int32_t rc = tsfg_engine_bind_patch_redirect_table(engine_, table_ptr, descs_ptr, count);
    if (rc == TSFG_TPAK_OK) {
        bound_redirect_table_ = true;
        return true;
    }
    DONG_LOG_WARN("[tsfg] tsfg_engine_bind_patch_redirect_table failed (rc=%d, slots=%u) for '%s'",
                  rc, count, name_.c_str());
    return false;
}

void TsfgModuleSlot::captureAotPatchRedirectTable(const std::string& dll_path, bool activate_now) {
#if DONG_TSFG_NO_DYNAMIC_AOT
    (void)dll_path;
    (void)activate_now;
    return;
#else
    if (!engine_ || dll_path.empty()) return;

    using TablePtrFn = void** (*)();
    using TableLenFn = uint32_t (*)();
    using DescsPtrFn = const TsfgPatchRedirectEntry* (*)();

    TablePtrFn get_table_ptr = nullptr;
    TableLenFn get_table_len = nullptr;
    DescsPtrFn get_descs_ptr = nullptr;

    void** table_ptr = nullptr;
    const TsfgPatchRedirectEntry* descs_ptr = nullptr;
    uint32_t table_len = 0u;

#if defined(_WIN32)
    HMODULE hmod = GetModuleHandleA(dll_path.c_str());
    if (!hmod) {
        std::error_code ec;
        const std::string fname = std::filesystem::path(dll_path).filename().string();
        if (!fname.empty()) {
            hmod = GetModuleHandleA(fname.c_str());
        }
    }
    if (!hmod) return;

    FARPROC raw_ptr = GetProcAddress(hmod, "tsfg_patch_redirect_table_ptr");
    FARPROC raw_len = GetProcAddress(hmod, "tsfg_patch_redirect_table_len");
    FARPROC raw_descs = GetProcAddress(hmod, "tsfg_patch_redirect_descriptors_ptr");
    if (raw_ptr && raw_len && raw_descs) {
        std::memcpy(&get_table_ptr, &raw_ptr, sizeof(get_table_ptr));
        std::memcpy(&get_table_len, &raw_len, sizeof(get_table_len));
        std::memcpy(&get_descs_ptr, &raw_descs, sizeof(get_descs_ptr));
        table_ptr = get_table_ptr();
        table_len = get_table_len();
        descs_ptr = get_descs_ptr();
    }
#else
    void* hmod = dlopen(dll_path.c_str(), RTLD_NOLOAD | RTLD_NOW);
    if (!hmod) {
        std::error_code ec;
        const std::string canon = std::filesystem::weakly_canonical(dll_path, ec).string();
        if (!ec && !canon.empty() && canon != dll_path) {
            hmod = dlopen(canon.c_str(), RTLD_NOLOAD | RTLD_NOW);
        }
    }
    if (!hmod) return;

    void* raw_ptr = dlsym(hmod, "tsfg_patch_redirect_table_ptr");
    void* raw_len = dlsym(hmod, "tsfg_patch_redirect_table_len");
    void* raw_descs = dlsym(hmod, "tsfg_patch_redirect_descriptors_ptr");
    if (raw_ptr && raw_len && raw_descs) {
        std::memcpy(&get_table_ptr, &raw_ptr, sizeof(get_table_ptr));
        std::memcpy(&get_table_len, &raw_len, sizeof(get_table_len));
        std::memcpy(&get_descs_ptr, &raw_descs, sizeof(get_descs_ptr));
        table_ptr = get_table_ptr();
        table_len = get_table_len();
        descs_ptr = get_descs_ptr();
    }
    dlclose(hmod);
#endif

    if (table_ptr && descs_ptr && table_len > 0u) {
        aot_redirect_table_ = table_ptr;
        aot_redirect_descs_ = descs_ptr;
        aot_redirect_count_ = table_len;
        if (activate_now && activateRedirectTable(/*force=*/true)) {
            DONG_LOG_INFO("[tsfg] Bound AOT PatchRedirectTable (%u slots) for '%s'",
                          table_len, name_.c_str());
        }
    }
#endif
}

void TsfgModuleSlot::captureVmPatchRedirectTable(const uint8_t* bytes, size_t len, bool activate_now) {
    if (!engine_ || !bytes || len == 0u) return;

    std::vector<TbcExportDesc> parsed;
    if (!parseTbcExportDescriptors(bytes, len, parsed) || parsed.empty()) return;

    const uint32_t count = static_cast<uint32_t>(parsed.size());
    vm_redirect_names_.clear();
    vm_redirect_table_.assign(count, nullptr);
    vm_redirect_descriptors_.clear();
    vm_redirect_slot_by_name_.clear();

    vm_redirect_names_.reserve(count);
    vm_redirect_descriptors_.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        vm_redirect_names_.push_back(parsed[i].name);
        vm_redirect_slot_by_name_[vm_redirect_names_.back()] = i;
        TsfgPatchRedirectEntry ent{};
        ent.fn_id = i;
        ent.param_count = parsed[i].param_count;
        ent.sig_hash = parsed[i].sig_hash;
        ent.fn_name = vm_redirect_names_.back().c_str();
        ent.original_fn_ptr = nullptr;
        vm_redirect_descriptors_.push_back(ent);
    }

    if (activate_now) {
        if (activateRedirectTable(/*force=*/true)) {
            DONG_LOG_INFO("[tsfg] Bound VM PatchRedirectTable (%u slots) for '%s'",
                          count, name_.c_str());
        }
    }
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
                                  size_t len,
                                  bool auto_init,
                                  bool bind_redirect_table) {
    unload();
    if (!engine || !bytes || len == 0) {
        last_error_ = "bytecode-invalid-arg";
        DONG_LOG_ERROR("[tsfg] loadBytecode: invalid arguments for '%s'", module_name.c_str());
        return false;
    }

    name_ = module_name;
    source_path_ = module_name;

    tsfg_rt_clear_trap_if_idle(engine);
    const uint32_t load_flags = auto_init ? TSFG_LOAD_AUTO_INIT : 0u;
    TsfgModuleHandle mh = tsfg_engine_load_module_ex(engine, bytes, len, load_flags);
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
    captureVmPatchRedirectTable(bytes, len, bind_redirect_table);

    DONG_LOG_INFO("[tsfg] Loaded VM bytecode module '%s' (%zu bytes, %u/%u typed __dong_* exports, autoInit=%d)",
                  name_.c_str(), len, exports_.bound_count, gen::DongScriptExports::kExportCount,
                  auto_init ? 1 : 0);
    return true;
}

bool TsfgModuleSlot::runModuleInit() {
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();

    if (!engine_ || !module_ || tier_ == TsfgModuleTier::None) {
        last_error_ = "module-not-loaded";
        return false;
    }

    const char* tier_tag = (tier_ == TsfgModuleTier::BytecodeVm) ? "VM"
                         : (tier_ == TsfgModuleTier::AotStatic) ? "StaticAOT"
                                                                : "AOT";
    tsfg_rt_clear_trap_if_idle(engine_);
    const int32_t rc = tsfg_module_run_init(engine_, module_);
    if (rc != 0) {
        recordLoadFailureDiagnostics(engine_, tier_tag);
        if (last_error_.empty() || last_error_ == "module-load-failed") {
            last_error_ = "module-init-failed";
        }
        DONG_LOG_ERROR("[tsfg] tsfg_module_run_init failed (rc=%d) for '%s'", rc, name_.c_str());
        return false;
    }
    return true;
}

void TsfgModuleSlot::bindVmRedirectTable(const uint8_t* bytes, size_t len, bool activate_now) {
    if (tier_ != TsfgModuleTier::BytecodeVm) return;
    if (vm_redirect_table_.empty()) {
        captureVmPatchRedirectTable(bytes, len, activate_now);
    } else if (activate_now) {
        (void)activateRedirectTable(/*force=*/true);
    }
}

void TsfgModuleSlot::transferRedirectFrom(TsfgModuleSlot& other) {
    other.clearRedirectOwnership();
}

bool TsfgModuleSlot::loadAotLibrary(TsfgEngineHandle engine,
                                    const std::string& module_name,
                                    const std::string& dll_path,
                                    bool bind_redirect_table) {
    unload();
#if !DONG_TSFG_NO_DYNAMIC_AOT
    if (tsfg_runtime_dynamic_native_code_allowed() != 0u) {
        if (!engine || dll_path.empty()) {
            last_error_ = "aot-invalid-arg";
            DONG_LOG_ERROR("[tsfg] loadAotLibrary: invalid arguments for '%s'", module_name.c_str());
            return false;
        }

        name_ = module_name;
        source_path_ = dll_path;

        tsfg_rt_clear_trap_if_idle(engine);
        TsfgModuleHandle mh = tsfg_engine_load_hot_library_ex(engine, dll_path.c_str(), TSFG_LOAD_AUTO_INIT);
        if (!mh) {
            recordLoadFailureDiagnostics(engine, "AOT");
            tsfg_rt_clear_trap_if_idle(engine);
            DONG_LOG_ERROR("[tsfg] tsfg_engine_load_hot_library_ex failed for '%s'", dll_path.c_str());
            name_.clear();
            source_path_.clear();
            return false;
        }

        engine_ = engine;
        module_ = mh;
        tier_ = TsfgModuleTier::AotSharedHost;
        (void)exports_.bind(engine_, module_);
        captureAotPatchRedirectTable(dll_path, bind_redirect_table);

        DONG_LOG_INFO("[tsfg] Loaded AOT shared-host module '%s' from '%s' (%u/%u typed __dong_* exports)",
                      name_.c_str(), dll_path.c_str(), exports_.bound_count, gen::DongScriptExports::kExportCount);
        return true;
    }
#endif
    (void)dll_path;
    (void)bind_redirect_table;
    const char* err_msg =
#if defined(__wasm__)
        "dynamic-aot-unsupported-on-wasm";
#elif defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
        "dynamic-aot-unsupported-on-ios";
#else
        "dynamic-aot-capability-denied";
#endif
    const char* trap_name = tsfg_trap_code_name(TSFG_TRAP_CAPABILITY_DENIED);
    if (!trap_name || !trap_name[0]) {
        trap_name = "r01-t-capability-denied";
    }
    if (engine) {
        // Ensure no stale trap remains armed on engine so subsequent flush/tick calls remain healthy.
        tsfg_rt_clear_trap_if_idle(engine);
    }
    last_trap_code_ = TSFG_TRAP_CAPABILITY_DENIED;
    last_had_exception_ = false;
    has_last_trap_info_ = true;
    last_trap_info_ = {};
    last_trap_info_.trap_code = TSFG_TRAP_CAPABILITY_DENIED;
    copyCString(last_trap_info_.trap_name, sizeof(last_trap_info_.trap_name), trap_name);
    copyCString(last_trap_info_.function_name, sizeof(last_trap_info_.function_name), "tsfg_engine_load_hot_library");
    copyCString(last_trap_info_.message, sizeof(last_trap_info_.message), err_msg);
    last_error_ = err_msg;
    DONG_LOG_ERROR("[tsfg] Dynamic AOT shared libraries are unsupported on this platform ('%s', trap=%d %s): %s; use static AOT or .tbc",
                   module_name.c_str(),
                   last_trap_info_.trap_code,
                   last_trap_info_.trap_name,
                   err_msg);
    return false;
}

bool TsfgModuleSlot::loadStaticModule(TsfgEngineHandle engine,
                                      const DongStaticTsfgModuleEntry& entry) {
    unload();
    if (!engine || !entry.slug || !entry.slug[0] || !entry.get_desc) {
        last_error_ = "static-module-invalid-arg";
        DONG_LOG_ERROR("[tsfg] loadStaticModule: invalid arguments");
        return false;
    }

#if !defined(TSFG_HAS_STATIC_HOT_MODULE_EX)
    last_error_ = "static-aot-unsupported-by-tsfg-sdk";
    DONG_LOG_ERROR("[tsfg] loadStaticModule('%s'): installed tsfg SDK header lacks "
                   "TSFG_HAS_STATIC_HOT_MODULE_EX (requires tsfg v1.0.0-rc.6+)",
                   entry.slug);
    return false;
#else
    const TsfgHotModuleDesc* desc = entry.get_desc();
    if (!desc) {
        last_error_ = "static-module-null-desc";
        DONG_LOG_ERROR("[tsfg] loadStaticModule: null TsfgHotModuleDesc for '%s'", entry.slug);
        return false;
    }

    name_ = entry.slug;
    source_path_ = std::string("static://") + entry.slug;

    TsfgStaticHotModuleBind bind{};
    bind.struct_size = static_cast<uint32_t>(sizeof(TsfgStaticHotModuleBind));
    bind.reserved = 0u;
    bind.desc = desc;

    void** table_ptr = entry.get_redirect_table_ptr ? entry.get_redirect_table_ptr() : nullptr;
    const uint32_t table_len = entry.get_redirect_table_len ? entry.get_redirect_table_len() : 0u;
    const TsfgPatchRedirectEntry* descs_ptr =
        entry.get_redirect_descriptors_ptr ? entry.get_redirect_descriptors_ptr() : nullptr;
    if (table_ptr != nullptr && descs_ptr != nullptr && table_len > 0u) {
        bind.patch_redirect_table = table_ptr;
        bind.patch_redirect_descs = descs_ptr;
        bind.patch_redirect_count = table_len;
    }

    const uint8_t* companion_ptr =
        entry.companion_tbc_ptr_fn ? entry.companion_tbc_ptr_fn() : nullptr;
    const size_t companion_len =
        entry.companion_tbc_len_fn ? entry.companion_tbc_len_fn() : 0u;
    if (companion_ptr != nullptr && companion_len > 0u) {
        bind.companion_tbc_ptr = companion_ptr;
        bind.companion_tbc_len = companion_len;
    }

#if defined(TSFG_STATIC_HOT_MODULE_BIND_V2)
    bind.module_name = (entry.module_name && entry.module_name[0]) ? entry.module_name : entry.slug;
    bind.aot_fn_count = entry.aot_fn_count_fn ? entry.aot_fn_count_fn() : 0u;
    bind.aot_fn_reserved = 0u;
    bind.aot_get_fn = entry.aot_get_fn;
#endif

    tsfg_rt_clear_trap_if_idle(engine);
    TsfgModuleHandle mh = tsfg_engine_load_static_hot_module_ex(engine, &bind, TSFG_LOAD_AUTO_INIT);
    if (!mh) {
        recordLoadFailureDiagnostics(engine, "StaticAOT");
        DONG_LOG_ERROR("[tsfg] tsfg_engine_load_static_hot_module_ex failed for '%s'", entry.slug);
        name_.clear();
        source_path_.clear();
        return false;
    }

    engine_ = engine;
    module_ = mh;
    tier_ = TsfgModuleTier::AotStatic;
    // Static redirect table binding & unbinding are owned by `tsfg_engine_load_static_hot_module_ex`
    // and `tsfg_engine_unload_module` so multiple static modules can stay bound simultaneously.
    bound_redirect_table_ = false;
    (void)exports_.bind(engine_, module_);

    DONG_LOG_INFO("[tsfg] Loaded static AOT module '%s' (exports=%u, redirect_slots=%u, companion_tbc=%zu bytes, %u/%u typed __dong_* exports)",
                  name_.c_str(),
                  desc->export_count,
                  bind.patch_redirect_count,
                  bind.companion_tbc_len,
                  exports_.bound_count,
                  gen::DongScriptExports::kExportCount);
    return true;
#endif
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

    const char* tier_tag = (tier_ == TsfgModuleTier::BytecodeVm) ? "VM"
                         : (tier_ == TsfgModuleTier::AotStatic) ? "StaticAOT"
                                                                : "AOT";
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
                                bool log_missing,
                                bool is_top_level) {
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();

    if (!engine_ || !module_ || tier_ == TsfgModuleTier::None) {
        return false;
    }

    const char* tier_tag = (tier_ == TsfgModuleTier::BytecodeVm) ? "VM"
                         : (tier_ == TsfgModuleTier::AotStatic) ? "StaticAOT"
                                                                : "AOT";

    uint32_t fn_idx = 0;
    if (tsfg_module_find_export(module_, export_name.c_str(), &fn_idx) != 0) {
        if (log_missing) {
            DONG_LOG_WARN("[tsfg] %s export '%s' not found in module '%s'",
                          tier_tag, export_name.c_str(), name_.c_str());
        }
        return false;
    }

    TsfgVal ret = tsfg_val_undef();
    int32_t rc = 0;
    bool dispatched_via_tpak_redirect = false;
    if (tier_ == TsfgModuleTier::BytecodeVm && !vm_redirect_slot_by_name_.empty()) {
        auto it = vm_redirect_slot_by_name_.find(export_name);
        if (it != vm_redirect_slot_by_name_.end() && it->second < vm_redirect_table_.size()) {
            void* patched_ptr = loadRedirectSlotAcquire(&vm_redirect_table_[it->second]);
            if (patched_ptr != nullptr) {
                if (is_top_level) {
                    tsfg_rt_clear_trap_if_idle(engine_);
                    tsfg_rt_reset_call(engine_, default_fuel_budget_, default_max_depth_);
                }
                TsfgHotNativeFn patched_fn = nullptr;
                std::memcpy(&patched_fn, &patched_ptr, sizeof(patched_fn));
                rc = tsfg_rt_call_hot_local(engine_, patched_fn, nullptr, args, argc, &ret);
                dispatched_via_tpak_redirect = true;
            }
        }
    }
    if (!dispatched_via_tpak_redirect) {
        rc = tsfg_module_call(module_, export_name.c_str(), args, argc, &ret);
    }

    if (!finishTypedCall(export_name.c_str(), rc)) {
        return false;
    }

    if (out_val) {
        *out_val = ret;
    }
    return true;
}

} // namespace dong::script
