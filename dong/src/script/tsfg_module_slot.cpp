#include "tsfg_module_slot.hpp"

#include "script_engine.hpp"
#include "tsfg_host_callbacks.hpp"
#include "../core/log.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace dong::script {

namespace {

std::atomic<uint32_t> g_next_aot_cell_base{0x20000000u};

// Process-wide refcount and shared cell map for loaded native AOT DLL/SO handles.
// LoadLibraryA/dlopen return the same handle across duplicate loads in a process;
// we must not clear the library's global cell map while another live engine still uses it.
struct NativeLibRefEntry {
    uint32_t refcount = 0;
    std::vector<uint32_t> cell_ids;
};
std::mutex g_native_lib_mutex;
std::unordered_map<void*, NativeLibRefEntry> g_native_lib_refs;

// TSFGR05B bytecode opcodes used when skipping no-op `$moduleInit` stubs.
constexpr uint8_t kTbcOpFuel = 1u;
constexpr uint8_t kTbcOpMov  = 4u;
constexpr uint8_t kTbcOpRet  = 36u;

// RAII execution budget guard shared by BOTH VM `.tbc` and AOT `hot-dll` invocations.
// Top-level calls (`call_depth == 0`) reset fuel/depth/trap/exc cleanly;
// nested reentrant calls (e.g. CMD_DOM_ACTION_CLICK -> dispatchEvent) preserve
// the outer call's remaining budget via tsfg_rt_enter_nested_budget / leave.
struct ScopedTsfgCallBudget {
    TsfgEngineHandle eng = nullptr;
    ScriptEngine* owner = nullptr;
    bool nested = false;
    uint32_t prev_max_depth = 64u;

    ScopedTsfgCallBudget(TsfgEngineHandle e,
                         ScriptEngine* own,
                         uint64_t fuel_budget,
                         uint32_t max_depth)
        : eng(e), owner(own) {
        const uint32_t depth = owner ? owner->callDepth() : 0u;
        if (depth == 0u) {
            tsfg_rt_reset_call(eng, fuel_budget, max_depth);
        } else {
            nested = true;
            const uint64_t rem_fuel = tsfg_rt_get_fuel(eng);
            const uint32_t rem_depth = (max_depth > 0u) ? std::min<uint32_t>(max_depth, 32u) : 32u;
            prev_max_depth = tsfg_rt_enter_nested_budget(eng, rem_fuel, rem_depth);
        }
        if (owner) {
            owner->incrementCallDepth();
        }
    }

    ~ScopedTsfgCallBudget() {
        if (owner) {
            owner->decrementCallDepth();
        }
        if (nested && eng) {
            tsfg_rt_leave_nested_budget(eng, prev_max_depth);
        }
    }

    ScopedTsfgCallBudget(const ScopedTsfgCallBudget&) = delete;
    ScopedTsfgCallBudget& operator=(const ScopedTsfgCallBudget&) = delete;
};

static_assert(sizeof(TsfgHostApi) == 8u + 98u * sizeof(void*),
              "TsfgHostApi struct size mismatch against tsfg v1.0.0-rc.2 ABI v1 (98 fn slots)");
static_assert(sizeof(void*) != 8u || sizeof(TsfgHostApi) == 792u,
              "TsfgHostApi must be 792 bytes on 64-bit platforms");

inline uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

std::string sanitizeExportSym(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    return out;
}

bool isModuleInitName(const std::string& name) {
    if (name == "$moduleInit") return true;
    constexpr const char* kSuffix = "::$moduleInit";
    constexpr size_t kSuffixLen = 13u;
    return name.size() >= kSuffixLen &&
           name.compare(name.size() - kSuffixLen, kSuffixLen, kSuffix) == 0;
}

// Collect non-empty non-exported `$moduleInit` / `*::$moduleInit` function indices from a
// TSFGR05B v3 bytecode buffer so module-level globals are initialized once on load
// (`tsfg_engine_load_module` does not auto-run `$moduleInit`, and `tsfg_module_find_export`
// only resolves `is_exported == true` functions).
bool collectTbcInitFnIndices(const uint8_t* bytes, size_t len, std::vector<uint32_t>& out_indices) {
    out_indices.clear();
    if (!bytes || len < 48u || std::memcmp(bytes, "TSFGR05B", 8) != 0) {
        return false;
    }
    size_t pos = 8u;
    auto need = [&](size_t n) -> bool { return n <= len - pos; };

    if (!need(4 + 4 + 32 + 32 + 32 + 32 + 8 + 2 + 2)) return false;
    const uint32_t ver = readU32LE(bytes + pos); pos += 4;
    const uint32_t total_len = readU32LE(bytes + pos); pos += 4;
    if (total_len != len || ver < 1u || ver > 3u) return false;
    pos += 32 + 32 + 32 + 32 + 8 + 2;

    const uint16_t cap_count = readU16LE(bytes + pos); pos += 2;
    if (static_cast<size_t>(cap_count) > (len - pos) / 4u) return false;
    pos += static_cast<size_t>(cap_count) * 4u;

    if (!need(2u)) return false;
    const uint16_t f64_count = readU16LE(bytes + pos); pos += 2;
    if (static_cast<size_t>(f64_count) > (len - pos) / 8u) return false;
    pos += static_cast<size_t>(f64_count) * 8u;

    if (ver >= 2u) {
        if (!need(2u)) return false;
        const uint16_t str_count = readU16LE(bytes + pos); pos += 2;
        for (uint16_t i = 0; i < str_count; ++i) {
            if (!need(4u)) return false;
            const uint32_t slen = readU32LE(bytes + pos); pos += 4;
            if (static_cast<size_t>(slen) > (len - pos) / 2u) return false;
            pos += static_cast<size_t>(slen) * 2u;
        }
    }

    if (ver >= 3u) {
        if (!need(2u)) return false;
        const uint16_t type_count = readU16LE(bytes + pos); pos += 2;
        for (uint16_t i = 0; i < type_count; ++i) {
            if (!need(11u)) return false;
            pos += 9u;
            const uint16_t vt_len = readU16LE(bytes + pos); pos += 2;
            if (static_cast<size_t>(vt_len) > (len - pos) / 4u) return false;
            pos += static_cast<size_t>(vt_len) * 4u;
        }
    }

    if (!need(2u)) return false;
    const uint16_t fn_count = readU16LE(bytes + pos); pos += 2;
    for (uint16_t fi = 0; fi < fn_count; ++fi) {
        if (!need(32 + 2 + 2 + 8)) return false;
        pos += 32 + 2 + 2 + 8;

        std::string fn_name;
        if (ver >= 3u) {
            if (!need(1 + 2)) return false;
            pos += 1; // is_exported
            const uint16_t name_len = readU16LE(bytes + pos); pos += 2;
            if (!need(static_cast<size_t>(name_len) + 96u)) return false;
            if (name_len > 0) {
                fn_name.assign(reinterpret_cast<const char*>(bytes + pos), name_len);
                pos += name_len;
            }
            pos += 96u;
        }

        if (!need(2u)) return false;
        const uint16_t handler_count = readU16LE(bytes + pos); pos += 2;
        if (static_cast<size_t>(handler_count) > (len - pos) / 13u) return false;
        pos += static_cast<size_t>(handler_count) * 13u;

        if (!need(4u)) return false;
        const uint32_t op_count = readU32LE(bytes + pos); pos += 4;
        if (static_cast<size_t>(op_count) > (len - pos) / 20u) return false;

        if (isModuleInitName(fn_name)) {
            const bool is_empty_init =
                (op_count == 2u && bytes[pos] == kTbcOpFuel && bytes[pos + 20u] == kTbcOpRet) ||
                (op_count == 3u && bytes[pos] == kTbcOpFuel && bytes[pos + 20u] == kTbcOpMov &&
                 bytes[pos + 40u] == kTbcOpRet);
            if (!is_empty_init) {
                out_indices.push_back(fi);
            }
        }
        pos += static_cast<size_t>(op_count) * 20u;
    }
    return true;
}

bool utf8ToUtf16(const char* src, size_t len, std::vector<uint16_t>& out) {
    out.clear();
    if (!src || len == 0) return true;
    out.reserve(len);
    size_t i = 0;
    while (i < len) {
        uint8_t c = static_cast<uint8_t>(src[i]);
        uint32_t cp = 0;
        if (c < 0x80u) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < len) {
            uint8_t c1 = static_cast<uint8_t>(src[i + 1]);
            if ((c1 & 0xC0u) == 0x80u) {
                cp = ((static_cast<uint32_t>(c & 0x1Fu)) << 6) | (c1 & 0x3Fu);
                i += 2;
            } else {
                cp = 0xFFFDu;
                i += 1;
            }
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < len) {
            uint8_t c1 = static_cast<uint8_t>(src[i + 1]);
            uint8_t c2 = static_cast<uint8_t>(src[i + 2]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
                cp = ((static_cast<uint32_t>(c & 0x0Fu)) << 12) |
                     ((static_cast<uint32_t>(c1 & 0x3Fu)) << 6) |
                     (c2 & 0x3Fu);
                i += 3;
            } else {
                cp = 0xFFFDu;
                i += 1;
            }
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < len) {
            uint8_t c1 = static_cast<uint8_t>(src[i + 1]);
            uint8_t c2 = static_cast<uint8_t>(src[i + 2]);
            uint8_t c3 = static_cast<uint8_t>(src[i + 3]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u) {
                cp = ((static_cast<uint32_t>(c & 0x07u)) << 18) |
                     ((static_cast<uint32_t>(c1 & 0x3Fu)) << 12) |
                     ((static_cast<uint32_t>(c2 & 0x3Fu)) << 6) |
                     (c3 & 0x3Fu);
                i += 4;
            } else {
                cp = 0xFFFDu;
                i += 1;
            }
        } else {
            cp = 0xFFFDu;
            i += 1;
        }

        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<uint16_t>(cp));
        } else if (cp <= 0x10FFFFu) {
            uint32_t u = cp - 0x10000u;
            out.push_back(static_cast<uint16_t>(0xD800u | (u >> 10)));
            out.push_back(static_cast<uint16_t>(0xDC00u | (u & 0x3FFu)));
        } else {
            out.push_back(0xFFFDu);
        }
    }
    return true;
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

const TsfgHostApi* getDongTsfgHostApi() {
    static const TsfgHostApi kHostApi = {
        TSFG_HOST_API_ABI_VERSION,
        static_cast<uint32_t>(sizeof(TsfgHostApi)),
        &tsfg_rt_reset_call,
        &tsfg_rt_get_fuel,
        &tsfg_rt_fuel_step,
        &tsfg_rt_set_trap,
        &tsfg_rt_get_trap,
        &tsfg_rt_throw,
        &tsfg_rt_has_exc,
        &tsfg_rt_take_exc,
        &tsfg_rt_push_shadow_frame,
        &tsfg_rt_pop_shadow_frame,
        &tsfg_rt_gc_safepoint,
        &tsfg_rt_alloc_obj,
        &tsfg_rt_obj_type_id,
        &tsfg_rt_obj_get_scalar,
        &tsfg_rt_obj_set_scalar,
        &tsfg_rt_obj_get_ref,
        &tsfg_rt_obj_set_ref,
        &tsfg_rt_alloc_array,
        &tsfg_rt_array_len,
        &tsfg_rt_array_get,
        &tsfg_rt_array_set,
        &tsfg_rt_array_push,
        &tsfg_rt_array_pop,
        &tsfg_rt_array_resize,
        &tsfg_rt_alloc_span,
        &tsfg_rt_span_release,
        &tsfg_rt_span_len,
        &tsfg_rt_span_get,
        &tsfg_rt_span_set,
        &tsfg_rt_alloc_string_u16,
        &tsfg_rt_string_len,
        &tsfg_rt_string_char_code_at,
        &tsfg_rt_string_concat,
        &tsfg_rt_string_slice,
        &tsfg_rt_string_to_strict_view,
        &tsfg_rt_val_to_string_parts,
        &tsfg_rt_alloc_env,
        &tsfg_rt_alloc_closure,
        &tsfg_rt_alloc_map,
        &tsfg_rt_map_get,
        &tsfg_rt_map_set,
        &tsfg_rt_map_has,
        &tsfg_rt_map_delete,
        &tsfg_rt_map_size,
        &tsfg_rt_alloc_set,
        &tsfg_rt_set_add,
        &tsfg_rt_set_has,
        &tsfg_rt_set_delete,
        &tsfg_rt_set_size,
        &tsfg_rt_global_get,
        &tsfg_rt_global_set,
        &tsfg_rt_div_i32,
        &tsfg_rt_rem_i32,
        &tsfg_rt_div_i64,
        &tsfg_rt_rem_i64,
        &tsfg_rt_shift_check,
        &tsfg_rt_register_hot_native,
        &tsfg_rt_register_dynamic_hot_fn,
        &tsfg_rt_call_hot,
        &tsfg_rt_map_clear,
        &tsfg_rt_set_clear,
        &tsfg_rt_enter_nested_budget,
        &tsfg_rt_leave_nested_budget,
        &tsfg_rt_call_hot_local,
        &tsfg_rt_string_to_case,
        &tsfg_rt_console_write,
        &tsfg_rt_string_view_byte_len,
        &tsfg_rt_string_view_byte_at,
        &tsfg_rt_string_to_lossy_view,
        &tsfg_rt_map_entries,
        &tsfg_rt_set_values,
        &tsfg_rt_round_f16,
        &tsfg_rt_f16_to_u16_bits,
        &tsfg_rt_u16_bits_to_f16,
        &tsfg_rt_arena_mark,
        &tsfg_rt_arena_rewind,
        &tsfg_rt_arena_reset,
        &tsfg_rt_arena_used_bytes,
        &tsfg_rt_arena_peak_bytes,
        &tsfg_rt_arena_alloc_span,
        &tsfg_rt_arena_span_get,
        &tsfg_rt_arena_span_set,
        &tsfg_rt_span_is_mutable,
        &tsfg_rt_span_get_unchecked,
        &tsfg_rt_span_set_unchecked,
        &tsfg_rt_scratch_mark_gen,
        &tsfg_rt_scratch_rewind_gen,
        &tsfg_rt_scratch_alloc_span_h,
        &tsfg_rt_scratch_alloc_read_span_h,
        &tsfg_rt_scratch_span_len_h,
        &tsfg_rt_scratch_span_get_h,
        &tsfg_rt_scratch_span_set_h,
        &tsfg_rt_vec_op,
        &tsfg_rt_vec_field_get,
        &tsfg_rt_byte_view_new,
        &tsfg_rt_byte_view_release,
        &tsfg_rt_byte_op,
        &tsfg_rt_call_host_fn,
    };
    return &kHostApi;
}

const char* tsfgTrapCodeName(int32_t trap_code) {
    switch (trap_code) {
        case TSFG_TRAP_NONE:            return "none";
        case TSFG_TRAP_FUEL:            return "r01-t-fuel";
        case TSFG_TRAP_DEPTH:           return "r01-t-depth";
        case TSFG_TRAP_DIVIDE_ZERO:     return "r01-t-divide-zero";
        case TSFG_TRAP_BOUNDS:          return "r01-t-bounds";
        case TSFG_TRAP_BORROW_CONFLICT: return "r01-t-borrow-conflict";
        case TSFG_TRAP_SPAN_EXPIRED:    return "r01-t-span-expired";
        case TSFG_TRAP_SPAN_READONLY:   return "r01-t-span-readonly";
        case TSFG_TRAP_SPAN_ESCAPE:     return "r01-t-span-escape";
        case TSFG_TRAP_UNDEF_NUMERIC:   return "r01-t-undefined-numeric-use";
        case TSFG_TRAP_TDZ:             return "r01-t-tdz";
        case TSFG_TRAP_NARROW:          return "r01-t-narrow";
        case TSFG_TRAP_OOM:             return "r05-execution-abort-oom";
        case TSFG_TRAP_INVALID_HANDLE:  return "r01-t-invalid-handle";
        case TSFG_TRAP_REMAINDER_ZERO:  return "r01-t-remainder-zero";
        case TSFG_TRAP_SHIFT_COUNT:     return "r01-t-shift-count";
        case TSFG_TRAP_INVALID_UTF8:    return "r01-t-invalid-utf8";
        default:                        return "unknown-trap";
    }
}

void* tsfgAllocStringFromUtf8(TsfgEngineHandle eng, const char* utf8, size_t len) {
    if (!eng) return nullptr;
    if (!utf8 || len == 0) {
        return tsfg_rt_alloc_string_u16(eng, nullptr, 0);
    }
    std::vector<uint16_t> units;
    utf8ToUtf16(utf8, len, units);
    return tsfg_rt_alloc_string_u16(eng, units.data(), static_cast<uint32_t>(units.size()));
}

bool tsfgStringObjToUtf8(TsfgEngineHandle eng, void* str_obj, std::string& out) {
    (void)eng;
    out.clear();
    if (!str_obj) return false;
    const size_t total = tsfg_rt_string_copy_utf8_lossy(str_obj, nullptr, 0u);
    if (total == 0u) return true;
    out.resize(total);
    tsfg_rt_string_copy_utf8_lossy(str_obj, reinterpret_cast<uint8_t*>(out.data()), total);
    return true;
}

std::string tsfgValToUtf8(TsfgEngineHandle eng, const TsfgVal& val) {
    if (!eng) return "";

    alignas(8) TsfgVal rooted[3] = {
        val,
        TsfgVal{TSFG_TAG_UNDEFINED, 0, 0, 0},
        TsfgVal{TSFG_TAG_UNDEFINED, 0, 0, 0},
    };
    ScopedTsfgShadowFrame sf(eng, rooted, 3);

    if (rooted[0].tag == TSFG_TAG_STRING && rooted[0].payload != 0) {
        std::string s;
        if (tsfgStringObjToUtf8(eng, reinterpret_cast<void*>(rooted[0].payload), s)) {
            return s;
        }
    }
    if (rooted[0].tag == TSFG_TAG_REF && rooted[0].payload != 0) {
        void* obj = reinterpret_cast<void*>(rooted[0].payload);
        void* ref0 = tsfg_rt_obj_get_ref(obj, 0);
        void* ref1 = tsfg_rt_obj_get_ref(obj, 1);
        if (ref0) rooted[1] = TsfgVal{TSFG_TAG_REF, 0, 0, reinterpret_cast<uintptr_t>(ref0)};
        if (ref1) rooted[2] = TsfgVal{TSFG_TAG_REF, 0, 0, reinterpret_cast<uintptr_t>(ref1)};

        std::string name_s;
        std::string msg_s;
        void* cur0 = (rooted[1].tag == TSFG_TAG_REF) ? reinterpret_cast<void*>(rooted[1].payload) : nullptr;
        void* cur1 = (rooted[2].tag == TSFG_TAG_REF) ? reinterpret_cast<void*>(rooted[2].payload) : nullptr;
        const bool has0 = (cur0 != nullptr && tsfg_rt_string_len(cur0) > 0u &&
                           tsfgStringObjToUtf8(eng, cur0, name_s));
        const bool has1 = (cur1 != nullptr && tsfg_rt_string_len(cur1) > 0u &&
                           tsfgStringObjToUtf8(eng, cur1, msg_s));
        if (has0 && has1) {
            return name_s + ": " + msg_s;
        }
        if (has1) return msg_s;
        if (has0) return name_s;
    }

    void* str_obj = tsfg_rt_val_to_string(eng, rooted[0]);
    if (str_obj) {
        rooted[1] = TsfgVal{TSFG_TAG_STRING, 0, 0, reinterpret_cast<uintptr_t>(str_obj)};
        std::string s;
        if (tsfgStringObjToUtf8(eng, reinterpret_cast<void*>(rooted[1].payload), s)) {
            return s;
        }
    }
    return "";
}

TsfgModuleSlot::~TsfgModuleSlot() {
    unload();
}

void TsfgModuleSlot::unload() {
    if (vm_module_ && engine_) {
        tsfg_engine_unload_module(engine_, vm_module_);
        vm_module_ = nullptr;
    }
    if (engine_ && !aot_cell_ids_.empty()) {
        for (uint32_t cell_id : aot_cell_ids_) {
            (void)tsfg_rt_register_hot_native(engine_, cell_id, nullptr);
        }
        aot_cell_ids_.clear();
    }
    if (native_lib_) {
        bool is_last_ref = false;
        {
            std::lock_guard<std::mutex> lock(g_native_lib_mutex);
            auto it = g_native_lib_refs.find(native_lib_);
            if (it != g_native_lib_refs.end()) {
                if (it->second.refcount <= 1u) {
                    g_native_lib_refs.erase(it);
                    is_last_ref = true;
                } else {
                    --it->second.refcount;
                }
            } else {
                is_last_ref = true;
            }
        }
        if (is_last_ref) {
            using BindCellMapFn = void (*)(const uint32_t*, uint32_t);
            if (auto bind_cell_map = reinterpret_cast<BindCellMapFn>(lookupNativeSymbol("tsfg_hot_bind_cell_map"))) {
                bind_cell_map(nullptr, 0);
            }
        }
#if defined(_WIN32)
        FreeLibrary(static_cast<HMODULE>(native_lib_));
#else
        dlclose(native_lib_);
#endif
        native_lib_ = nullptr;
    }
    init_fn_indices_.clear();
    aot_exports_.clear();
    tier_ = TsfgModuleTier::None;
    engine_ = nullptr;
    name_.clear();
    source_path_.clear();
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    last_error_.clear();
}

bool TsfgModuleSlot::loadSiblingInitIndices(const std::string& dll_path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path p(dll_path);

    // 1. Check sibling `.tbc` (authoritative `$moduleInit` indices)
    fs::path tbc_path = p;
    tbc_path.replace_extension(".tbc");
    if (fs::exists(tbc_path, ec)) {
        std::vector<uint8_t> bytes;
        if (readBinaryFile(tbc_path.string(), bytes)) {
            if (collectTbcInitFnIndices(bytes.data(), bytes.size(), init_fn_indices_)) {
                return true;
            }
        }
    }

    // 2. Fallback: check sibling `.tmeta` JSON for `"initFnIndices":[...]`
    fs::path tmeta_path = p;
    tmeta_path.replace_extension(".tmeta");
    if (fs::exists(tmeta_path, ec)) {
        std::vector<uint8_t> bytes;
        if (readBinaryFile(tmeta_path.string(), bytes)) {
            std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            const std::string key = "\"initFnIndices\"";
            size_t kpos = text.find(key);
            if (kpos != std::string::npos) {
                size_t lb = text.find('[', kpos + key.size());
                size_t rb = (lb != std::string::npos) ? text.find(']', lb + 1) : std::string::npos;
                if (lb != std::string::npos && rb != std::string::npos) {
                    std::string arr = text.substr(lb + 1, rb - lb - 1);
                    size_t i = 0;
                    while (i < arr.size()) {
                        while (i < arr.size() && !std::isdigit(static_cast<unsigned char>(arr[i]))) ++i;
                        if (i >= arr.size()) break;
                        uint32_t idx = 0;
                        while (i < arr.size() && std::isdigit(static_cast<unsigned char>(arr[i]))) {
                            idx = idx * 10u + static_cast<uint32_t>(arr[i] - '0');
                            ++i;
                        }
                        init_fn_indices_.push_back(idx);
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

bool TsfgModuleSlot::loadBytecode(TsfgEngineHandle engine,
                                  const std::string& module_name,
                                  const uint8_t* bytes,
                                  size_t len,
                                  uint64_t init_fuel,
                                  uint32_t init_max_depth) {
    unload();
    if (!engine || !bytes || len == 0) {
        DONG_LOG_ERROR("[tsfg] loadBytecode: invalid arguments for '%s'", module_name.c_str());
        return false;
    }

    TsfgModuleHandle mh = tsfg_engine_load_module(engine, bytes, len);
    if (!mh) {
        DONG_LOG_ERROR("[tsfg] tsfg_engine_load_module failed verification for '%s'", module_name.c_str());
        return false;
    }

    engine_ = engine;
    vm_module_ = mh;
    tier_ = TsfgModuleTier::BytecodeVm;
    name_ = module_name;
    source_path_ = module_name;

    (void)collectTbcInitFnIndices(bytes, len, init_fn_indices_);

    // Run non-empty `$moduleInit` functions once so module globals are initialized.
    ScriptEngine* owner = lookupTsfgEngineOwner(engine_);
    for (uint32_t init_idx : init_fn_indices_) {
        int32_t dummy_out = 0;
        int32_t rc = 0;
        {
            ScopedTsfgCallBudget budget(engine_, owner, init_fuel, init_max_depth);
            rc = tsfg_module_eval_i32(vm_module_, init_idx, 0, 0, &dummy_out);
        }
        const int32_t trap = tsfg_rt_get_trap(engine_);
        if (trap != TSFG_TRAP_NONE || tsfg_rt_has_exc(engine_) || rc != 0) {
            std::string exc_msg;
            if (tsfg_rt_has_exc(engine_)) {
                TsfgVal exc = tsfg_rt_take_exc(engine_);
                exc_msg = tsfgValToUtf8(engine_, exc);
            }
            DONG_LOG_ERROR("[tsfg] VM module '%s' $moduleInit (fn#%u) failed (rc=%d trap=%d exc='%s')",
                           name_.c_str(), init_idx, rc, trap, exc_msg.c_str());
            unload();
            return false;
        }
    }

    DONG_LOG_INFO("[tsfg] Loaded VM bytecode module '%s' (%zu bytes, %zu inits)",
                  name_.c_str(), len, init_fn_indices_.size());
    return true;
}

void* TsfgModuleSlot::lookupNativeSymbol(const char* sym_name) const {
    if (!native_lib_ || !sym_name) return nullptr;
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(native_lib_), sym_name));
#else
    return dlsym(native_lib_, sym_name);
#endif
}

bool TsfgModuleSlot::loadAotLibrary(TsfgEngineHandle engine,
                                    const std::string& module_name,
                                    const std::string& dll_path,
                                    uint64_t init_fuel,
                                    uint32_t init_max_depth) {
    unload();
    if (!engine || dll_path.empty()) {
        DONG_LOG_ERROR("[tsfg] loadAotLibrary: invalid arguments for '%s'", module_name.c_str());
        return false;
    }

#if defined(_WIN32)
    HMODULE mod = LoadLibraryA(dll_path.c_str());
    if (!mod) {
        DONG_LOG_ERROR("[tsfg] LoadLibraryA failed for '%s' (err=%lu)",
                       dll_path.c_str(), static_cast<unsigned long>(GetLastError()));
        return false;
    }
    native_lib_ = static_cast<void*>(mod);
#else
    void* mod = dlopen(dll_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        DONG_LOG_ERROR("[tsfg] dlopen failed for '%s': %s", dll_path.c_str(), dlerror());
        return false;
    }
    native_lib_ = mod;
#endif

    engine_ = engine;
    name_ = module_name;
    source_path_ = dll_path;
    tier_ = TsfgModuleTier::AotSharedHost;

    bool is_first_handle_ref = false;
    std::vector<uint32_t> existing_cell_ids;
    {
        std::lock_guard<std::mutex> lock(g_native_lib_mutex);
        auto& entry = g_native_lib_refs[native_lib_];
        ++entry.refcount;
        is_first_handle_ref = (entry.refcount == 1u);
        if (!is_first_handle_ref) {
            existing_cell_ids = entry.cell_ids;
        }
    }

    // Bind Dong's host runtime API table into the shared-host hot-patch DLL.
    using BindHostApiFn = int32_t (*)(const TsfgHostApi*);
    auto bind_host_api = reinterpret_cast<BindHostApiFn>(lookupNativeSymbol("tsfg_hot_bind_host_api"));
    if (!bind_host_api) {
        DONG_LOG_ERROR("[tsfg] AOT module '%s' lacks 'tsfg_hot_bind_host_api'; rebuild with 'tsfgc aot --mode hot-dll'",
                       dll_path.c_str());
        unload();
        return false;
    }
    int32_t bind_rc = bind_host_api(getDongTsfgHostApi());
    if (bind_rc != 0) {
        DONG_LOG_ERROR("[tsfg] tsfg_hot_bind_host_api failed for '%s' (rc=%d, abi=%u, size=%zu)",
                       dll_path.c_str(), bind_rc, TSFG_HOST_API_ABI_VERSION, sizeof(TsfgHostApi));
        unload();
        return false;
    }

    // Bind every local AOT module function directly into `eng.aot.hot_native_cells`
    // via `tsfg_hot_bind_cell_map` for local closure calls.
    using BindCellMapFn = void (*)(const uint32_t*, uint32_t);
    using GetFnCountFn = int32_t (*)();
    using GetFnByIdx = void* (*)(int32_t);
    auto bind_cell_map = reinterpret_cast<BindCellMapFn>(lookupNativeSymbol("tsfg_hot_bind_cell_map"));
    auto get_fn_count = reinterpret_cast<GetFnCountFn>(lookupNativeSymbol("tsfg_hot_module_fn_count"));
    auto get_fn_by_idx = reinterpret_cast<GetFnByIdx>(lookupNativeSymbol("tsfg_hot_module_get_fn"));

    if (bind_cell_map) {
        int32_t fn_count = get_fn_count ? get_fn_count() : 0;
        if (get_fn_by_idx && fn_count > 0 && fn_count <= 65536) {
            const uint32_t ucount = static_cast<uint32_t>(fn_count);
            std::vector<uint32_t> cell_map;
            if (!is_first_handle_ref && existing_cell_ids.size() == ucount) {
                cell_map = existing_cell_ids;
                aot_cell_ids_.reserve(ucount);
                for (uint32_t i = 0; i < ucount; ++i) {
                    auto fn_ptr = reinterpret_cast<TsfgHotNativeFn>(get_fn_by_idx(static_cast<int32_t>(i)));
                    if (fn_ptr && cell_map[i] != 0xFFFFFFFFu) {
                        if (tsfg_rt_register_hot_native(engine_, cell_map[i], fn_ptr) == 0) {
                            aot_cell_ids_.push_back(cell_map[i]);
                        }
                    }
                }
            } else {
                uint32_t base = g_next_aot_cell_base.fetch_add(ucount + 16u, std::memory_order_relaxed);
                if (base >= 0x70000000u) {
                    base = 0x20000000u;
                    g_next_aot_cell_base.store(base + ucount + 16u, std::memory_order_relaxed);
                }
                cell_map.assign(ucount, 0xFFFFFFFFu);
                aot_cell_ids_.reserve(ucount);
                for (uint32_t i = 0; i < ucount; ++i) {
                    auto fn_ptr = reinterpret_cast<TsfgHotNativeFn>(get_fn_by_idx(static_cast<int32_t>(i)));
                    if (fn_ptr) {
                        const uint32_t cell_id = base + i;
                        if (tsfg_rt_register_hot_native(engine_, cell_id, fn_ptr) == 0) {
                            cell_map[i] = cell_id;
                            aot_cell_ids_.push_back(cell_id);
                        }
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(g_native_lib_mutex);
                    auto it = g_native_lib_refs.find(native_lib_);
                    if (it != g_native_lib_refs.end()) {
                        it->second.cell_ids = cell_map;
                    }
                }
                bind_cell_map(cell_map.data(), ucount);
            }
        } else if (is_first_handle_ref) {
            bind_cell_map(nullptr, 0);
        }
    }

    // Run `$moduleInit` functions if sibling `.tbc` / `.tmeta` provides them.
    if (get_fn_by_idx && loadSiblingInitIndices(dll_path)) {
        ScriptEngine* owner = lookupTsfgEngineOwner(engine_);
        for (uint32_t init_idx : init_fn_indices_) {
            auto init_fn = reinterpret_cast<TsfgHotNativeFn>(get_fn_by_idx(static_cast<int32_t>(init_idx)));
            if (!init_fn) continue;
            int32_t rc = 0;
            TsfgVal ret{TSFG_TAG_UNDEFINED, 0, 0, 0};
            {
                ScopedTsfgCallBudget budget(engine_, owner, init_fuel, init_max_depth);
                rc = init_fn(engine_, nullptr, nullptr, 0, &ret);
            }
            const int32_t trap = tsfg_rt_get_trap(engine_);
            if (trap != TSFG_TRAP_NONE || tsfg_rt_has_exc(engine_) || rc != 0) {
                std::string exc_msg;
                if (tsfg_rt_has_exc(engine_)) {
                    TsfgVal exc = tsfg_rt_take_exc(engine_);
                    exc_msg = tsfgValToUtf8(engine_, exc);
                }
                DONG_LOG_ERROR("[tsfg] AOT module '%s' $moduleInit (fn#%u) failed (rc=%d trap=%d exc='%s')",
                               name_.c_str(), init_idx, rc, trap, exc_msg.c_str());
                unload();
                return false;
            }
        }
    }

    DONG_LOG_INFO("[tsfg] Loaded AOT shared-host module '%s' from '%s' (%zu inits)",
                  name_.c_str(), dll_path.c_str(), init_fn_indices_.size());
    return true;
}

TsfgHotNativeFn TsfgModuleSlot::resolveAotExport(const std::string& export_name) const {
    auto it = aot_exports_.find(export_name);
    if (it != aot_exports_.end()) {
        return it->second;
    }
    const std::string safe = sanitizeExportSym(export_name);
    std::string sym = "tsfg_hot_export_" + safe;
    void* raw = lookupNativeSymbol(sym.c_str());
    if (!raw) {
        sym = "tsfg_hot_" + safe;
        raw = lookupNativeSymbol(sym.c_str());
    }
    auto fn = reinterpret_cast<TsfgHotNativeFn>(raw);
    aot_exports_[export_name] = fn;
    return fn;
}

bool TsfgModuleSlot::hasExport(const std::string& export_name) const {
    if (tier_ == TsfgModuleTier::BytecodeVm) {
        uint32_t fn_idx = 0;
        return vm_module_ && (tsfg_module_find_export(vm_module_, export_name.c_str(), &fn_idx) == 0);
    }
    if (tier_ == TsfgModuleTier::AotSharedHost) {
        return resolveAotExport(export_name) != nullptr;
    }
    return false;
}

bool TsfgModuleSlot::callExport(const std::string& export_name,
                                const TsfgVal* args,
                                uint32_t argc,
                                TsfgVal* out_val,
                                uint64_t fuel_budget,
                                uint32_t max_depth,
                                bool log_missing) {
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    last_error_.clear();

    if (!engine_ || tier_ == TsfgModuleTier::None) {
        return false;
    }

    TsfgHotNativeFn aot_fn = nullptr;
    if (tier_ == TsfgModuleTier::AotSharedHost) {
        aot_fn = resolveAotExport(export_name);
        if (!aot_fn) {
            if (log_missing) {
                DONG_LOG_WARN("[tsfg] AOT export '%s' not found in module '%s'",
                              export_name.c_str(), name_.c_str());
            }
            return false;
        }
    } else if (tier_ == TsfgModuleTier::BytecodeVm) {
        if (!vm_module_) return false;
        uint32_t fn_idx = 0;
        if (tsfg_module_find_export(vm_module_, export_name.c_str(), &fn_idx) != 0) {
            if (log_missing) {
                DONG_LOG_WARN("[tsfg] VM export '%s' not found in module '%s'",
                              export_name.c_str(), name_.c_str());
            }
            return false;
        }
    }

    ScriptEngine* owner = lookupTsfgEngineOwner(engine_);
    TsfgVal ret{TSFG_TAG_UNDEFINED, 0, 0, 0};
    int32_t rc = 0;
    {
        ScopedTsfgCallBudget budget(engine_, owner, fuel_budget, max_depth);
        if (tier_ == TsfgModuleTier::BytecodeVm) {
            rc = tsfg_module_call(vm_module_, export_name.c_str(), args, argc, &ret);
        } else {
            rc = aot_fn(engine_, nullptr, args, argc, &ret);
        }
    }

    const char* tier_tag = (tier_ == TsfgModuleTier::BytecodeVm) ? "VM" : "AOT";

    const int32_t trap = tsfg_rt_get_trap(engine_);
    if (trap != TSFG_TRAP_NONE) {
        last_trap_code_ = trap;
        last_error_ = std::string("trap:") + tsfgTrapCodeName(trap);
        DONG_LOG_ERROR("[tsfg] Runtime trap code=%d (%s) during %s '%s::%s' (rc=%d)",
                       trap, tsfgTrapCodeName(trap), tier_tag, name_.c_str(), export_name.c_str(), rc);
        return false;
    }

    if (tsfg_rt_has_exc(engine_)) {
        last_had_exception_ = true;
        TsfgVal exc = tsfg_rt_take_exc(engine_);
        last_error_ = tsfgValToUtf8(engine_, exc);
        DONG_LOG_ERROR("[tsfg] Uncaught managed exception during %s '%s::%s': %s",
                       tier_tag, name_.c_str(), export_name.c_str(), last_error_.c_str());
        return false;
    }

    if (rc != 0) {
        last_error_ = (tier_ == TsfgModuleTier::BytecodeVm) ? "vm-call-failed" : "aot-call-failed";
        DONG_LOG_ERROR("[tsfg] %s '%s::%s' returned error rc=%d",
                       tier_tag, name_.c_str(), export_name.c_str(), rc);
        return false;
    }

    if (out_val) {
        *out_val = ret;
    }
    return true;
}

} // namespace dong::script
