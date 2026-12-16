#include "script_engine.hpp"

#include "script_host_bridge.hpp"
#include "tsfg_static_registry.h"

#include "../core/dong_threading.hpp"
#include "../core/log.h"

#include <algorithm>
#if !DONG_SINGLE_THREADED_WASM
#include <atomic>
#endif
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <vector>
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

namespace dong::script {

namespace {

#if DONG_SINGLE_THREADED_WASM
size_t g_default_heap_bytes = 8u * 1024u * 1024u;
size_t g_default_arena_bytes = 512u * 1024u;
#elif defined(__wasm__)
std::atomic<size_t> g_default_heap_bytes{8u * 1024u * 1024u};
std::atomic<size_t> g_default_arena_bytes{512u * 1024u};
#else
std::atomic<size_t> g_default_heap_bytes{16u * 1024u * 1024u};
std::atomic<size_t> g_default_arena_bytes{1024u * 1024u};
#endif

#if !defined(__wasm__)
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
#endif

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

std::string sanitizeModuleSlug(std::string_view raw) {
    std::string out;
    out.reserve(raw.size() + 2u);
    for (unsigned char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    if (out.empty() || (out[0] >= '0' && out[0] <= '9')) {
        out.insert(0u, "m_");
    }
    return out;
}

std::string extractModuleSlugCandidate(const std::string& path_or_slug) {
    if (path_or_slug.empty()) return {};
    size_t start = 0u;
    const size_t slash = path_or_slug.find_last_of("/\\");
    if (slash != std::string::npos) {
        start = slash + 1u;
    }
    std::string stem = path_or_slug.substr(start);
    static constexpr const char* kExts[] = { ".tbc", ".dll", ".so", ".dylib", ".wasm", ".o" };
    for (const char* ext : kExts) {
        const std::string ext_s(ext);
        if (endsWithCI(stem, ext_s) && stem.size() > ext_s.size()) {
            stem.resize(stem.size() - ext_s.size());
            break;
        }
    }
    return stem;
}

bool staticEntryMatchesName(const DongStaticTsfgModuleEntry& ent, const std::string& candidate) {
    if (candidate.empty()) return false;
    if (ent.slug && candidate == ent.slug) return true;
    if (ent.module_name && ent.module_name[0] && candidate == ent.module_name) return true;
    return false;
}

const DongStaticTsfgModuleEntry* findStaticModuleEntry(const std::string& query) {
    if (query.empty()) return nullptr;
    size_t count = 0u;
    const DongStaticTsfgModuleEntry* entries = dong_tsfg_get_static_modules(&count);
    if (!entries || count == 0u) return nullptr;

    const std::string stem = extractModuleSlugCandidate(query);
    const std::string san_stem = stem.empty() ? std::string() : sanitizeModuleSlug(stem);
    const std::string san_query = sanitizeModuleSlug(query);

    for (size_t i = 0u; i < count; ++i) {
        if (staticEntryMatchesName(entries[i], query)) {
            return &entries[i];
        }
    }
    if (!stem.empty()) {
        for (size_t i = 0u; i < count; ++i) {
            if (staticEntryMatchesName(entries[i], stem)) {
                return &entries[i];
            }
        }
    }
    if (!san_stem.empty()) {
        for (size_t i = 0u; i < count; ++i) {
            if (staticEntryMatchesName(entries[i], san_stem)) {
                return &entries[i];
            }
        }
    }
    if (!san_query.empty()) {
        for (size_t i = 0u; i < count; ++i) {
            if (staticEntryMatchesName(entries[i], san_query)) {
                return &entries[i];
            }
        }
    }
    return nullptr;
}

bool moduleNamesMatch(const std::string& loaded_name, const std::string& query) {
    if (loaded_name.empty() || query.empty()) return false;
    if (loaded_name == query) return true;
    const std::string a = extractModuleSlugCandidate(loaded_name);
    const std::string b = extractModuleSlugCandidate(query);
    if (!a.empty() && a == b) return true;
    if (a.empty() || b.empty()) return false;
    const std::string sa = sanitizeModuleSlug(a);
    const std::string sb = sanitizeModuleSlug(b);
    return sa == sb;
}

bool isNativeLibraryPath(const std::string& path) {
    return endsWithCI(path, ".dll") || endsWithCI(path, ".so") || endsWithCI(path, ".dylib");
}

#if !defined(__wasm__)
constexpr const char* kHostNativeLibExt =
#if defined(_WIN32)
    ".dll";
#elif defined(__APPLE__)
    ".dylib";
#else
    ".so";
#endif
#endif

inline TsfgVal allocUtf8StringVal(TsfgEngineHandle eng, const char* data, size_t len) {
    void* obj = tsfg_rt_alloc_string_utf8(
        eng,
        reinterpret_cast<const uint8_t*>(data),
        static_cast<uint32_t>(len));
    return tsfg_val_string(obj);
}

void dongTsfgLogCallback(TsfgEngineHandle /*eng*/,
                         int32_t level,
                         const uint8_t* utf8,
                         uint32_t len,
                         void* /*user_data*/) {
    if (!utf8) return;
    const int n = static_cast<int>(len);
    const char* s = reinterpret_cast<const char*>(utf8);
    if (level >= 2) {
        DONG_LOG_ERROR("[tsfg:console] %.*s", n, s);
    } else if (level == 1) {
        DONG_LOG_WARN("[tsfg:console] %.*s", n, s);
    } else {
        DONG_LOG_INFO("[tsfg:console] %.*s", n, s);
    }
}

struct ScopedActiveModule {
    uint32_t& slot_ref;
    uint32_t prev_id;
    ScopedActiveModule(uint32_t& ref, uint32_t id) : slot_ref(ref), prev_id(ref) { slot_ref = id; }
    ~ScopedActiveModule() { slot_ref = prev_id; }
};

const char* tpakErrorName(int32_t rc) {
    switch (rc) {
        case TSFG_TPAK_OK: return "ok";
        case TSFG_TPAK_ERR_INVALID_ENG: return "tpak-invalid-engine";
        case TSFG_TPAK_ERR_INVALID_ARG: return "tpak-invalid-arg";
        case TSFG_TPAK_ERR_NO_PUBLIC_KEY: return "tpak-no-public-key";
        case TSFG_TPAK_ERR_FORMAT: return "tpak-invalid-format";
        case TSFG_TPAK_ERR_SIGNATURE: return "tpak-invalid-signature";
        case TSFG_TPAK_ERR_BASE_HASH_MISMATCH: return "tpak-base-hash-mismatch";
        case TSFG_TPAK_ERR_DOWNGRADE: return "tpak-downgrade-rejected";
        case TSFG_TPAK_ERR_DIGEST_MISMATCH: return "tpak-digest-mismatch";
        case TSFG_TPAK_ERR_VERIFY: return "tpak-bytecode-verify-failed";
        case TSFG_TPAK_ERR_NOT_COLD_MOUNT: return "tpak-not-cold-mount";
        case TSFG_TPAK_ERR_WX_FORBIDDEN: return "tpak-wx-forbidden";
        case TSFG_TPAK_ERR_NO_ROLLBACK: return "tpak-no-rollback";
        case TSFG_TPAK_ERR_OOM: return "tpak-oom";
        case TSFG_TPAK_ERR_ABI_VERSION: return "tpak-abi-version-mismatch";
        case TSFG_TPAK_ERR_SLOT_MISMATCH: return "tpak-slot-mismatch";
        default: return "tpak-unknown-error";
    }
}

const char* hotReloadErrorName(int32_t rc) {
    switch (rc) {
        case TSFG_HOT_RELOAD_OK: return "ok";
        case TSFG_HOT_RELOAD_ERR_INVALID_ENG: return "hot-reload-invalid-engine";
        case TSFG_HOT_RELOAD_ERR_INVALID_ARG: return "hot-reload-invalid-arg";
        case TSFG_HOT_RELOAD_ERR_CONTRACT: return "hot-reload-contract-mismatch";
        case TSFG_HOT_RELOAD_ERR_OOM: return "hot-reload-oom";
        case TSFG_HOT_RELOAD_ERR_VERIFY: return "hot-reload-verify-failed";
        case TSFG_HOT_RELOAD_ERR_STOPPED: return "hot-reload-stopped";
        case TSFG_HOT_RELOAD_ERR_BUSY: return "hot-reload-busy";
        case TSFG_HOT_RELOAD_ERR_MIGRATION: return "hot-reload-migration-failed";
        default: return "hot-reload-unknown-error";
    }
}

bool hasNonZeroHash32(const uint8_t hash[32]) {
    for (size_t i = 0; i < 32u; ++i) {
        if (hash[i] != 0u) return true;
    }
    return false;
}

} // namespace

void ScriptEngine::setDefaultHeapQuota(size_t heap_bytes, size_t arena_bytes) {
    if (heap_bytes >= 64u * 1024u) {
#if DONG_SINGLE_THREADED_WASM
        g_default_heap_bytes = heap_bytes;
#else
        g_default_heap_bytes.store(heap_bytes, std::memory_order_relaxed);
#endif
    }
    if (arena_bytes >= 16u * 1024u) {
#if DONG_SINGLE_THREADED_WASM
        g_default_arena_bytes = arena_bytes;
#else
        g_default_arena_bytes.store(arena_bytes, std::memory_order_relaxed);
#endif
    }
}

ScriptEngine::ScriptEngine() {
    const uint32_t abi_ver = tsfg_runtime_abi_version();
    if (abi_ver != TSFG_RUNTIME_ABI_VERSION) {
        DONG_LOG_ERROR("[tsfg] Runtime ABI mismatch: runtime=%u header=%u",
                       abi_ver, TSFG_RUNTIME_ABI_VERSION);
        return;
    }

#if DONG_SINGLE_THREADED_WASM
    size_t heap_bytes = g_default_heap_bytes;
    size_t arena_bytes = g_default_arena_bytes;
#else
    size_t heap_bytes = g_default_heap_bytes.load(std::memory_order_relaxed);
    size_t arena_bytes = g_default_arena_bytes.load(std::memory_order_relaxed);
#endif

#if defined(__wasm__)
    call_fuel_budget_ = 500000u;
    call_max_depth_ = 64u;
    prefer_aot_ = false;
    profiling_enabled_ = false;
#else
    if (const char* env_heap = std::getenv("DONG_TSFG_HEAP_MB"); env_heap && env_heap[0]) {
        const uint64_t fallback_mb = std::max<uint64_t>(1u, heap_bytes / (1024u * 1024u));
        heap_bytes = static_cast<size_t>(readEnvU64("DONG_TSFG_HEAP_MB", fallback_mb, 1u)) * 1024u * 1024u;
    }
    if (const char* env_arena = std::getenv("DONG_TSFG_ARENA_KB"); env_arena && env_arena[0]) {
        const uint64_t fallback_kb = std::max<uint64_t>(16u, arena_bytes / 1024u);
        arena_bytes = static_cast<size_t>(readEnvU64("DONG_TSFG_ARENA_KB", fallback_kb, 16u)) * 1024u;
    }
    call_fuel_budget_ = readEnvU64("DONG_TSFG_FUEL", 500000u, 1u);
    call_max_depth_ = static_cast<uint32_t>(readEnvU64("DONG_TSFG_MAX_DEPTH", 64u, 4u));
    prefer_aot_ = readEnvBool("DONG_TSFG_PREFER_AOT", false);
    profiling_enabled_ = readEnvBool("DONG_PROFILER", false);
#endif

    engine_ = tsfg_engine_create(heap_bytes, arena_bytes, 1u);
    if (!engine_) {
        DONG_LOG_ERROR("[tsfg] tsfg_engine_create(%zu, %zu, 1) failed", heap_bytes, arena_bytes);
        return;
    }

    tsfg_engine_set_call_budget(engine_, call_fuel_budget_, call_max_depth_);
    tsfg_engine_set_user_data(engine_, this);
    tsfg_engine_set_log_callback(engine_, &dongTsfgLogCallback, this);

    if (profiling_enabled_) {
        tsfg_engine_enable_profiling(engine_, 1u);
    }

    // Named `dong_host_*` FFI callbacks are registered lazily on first script load
    // so `dong_engine_set_tsfg_allocator()` can switch allocators cleanly before scripts load.

    DONG_LOG_INFO("[tsfg] ScriptEngine initialized (abi=%u, heap=%zuKiB, arena=%zuKiB, fuel=%llu, depth=%u, preferAot=%d)",
                  abi_ver,
                  heap_bytes / 1024u,
                  arena_bytes / 1024u,
                  static_cast<unsigned long long>(call_fuel_budget_),
                  call_max_depth_,
                  prefer_aot_ ? 1 : 0);
}

ScriptEngine::~ScriptEngine() {
#if !defined(__wasm__)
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
#endif

    if (lifetime_token_) {
        *lifetime_token_ = false;
        lifetime_token_.reset();
    }
    modules_.clear();
    views_.clear();
    view_name_to_id_.clear();
    if (engine_) {
        tsfg_engine_set_log_callback(engine_, nullptr, nullptr);
        tsfg_engine_set_user_data(engine_, nullptr);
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
    if (default_view_id_ == view_id) {
        default_view_id_ = views_.empty() ? 0u : views_.begin()->first;
    }
    if (views_.empty()) {
        unloadModulesForView(view_id);
    } else {
        // Surviving views share this ScriptEngine: keep shared modules alive and re-home ownership.
        const uint32_t survivor_id = default_view_id_ ? default_view_id_ : views_.begin()->first;
        for (auto& m : modules_) {
            if (m.owner_view_id == view_id) {
                m.owner_view_id = survivor_id;
            }
        }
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

bool ScriptEngine::getLastTrapInfo(dong_tsfg_trap_info_t& out_info) const {
    if (!has_last_trap_info_ || last_trap_code_ == TSFG_TRAP_NONE) {
        out_info = {};
        return false;
    }
    out_info = last_trap_info_;
    return true;
}

void ScriptEngine::clearDiagnostics() {
    last_trap_code_ = TSFG_TRAP_NONE;
    last_had_exception_ = false;
    has_last_trap_info_ = false;
    last_trap_info_ = {};
    last_error_.clear();
}

void ScriptEngine::recordSlotStatus(const TsfgModuleSlot& slot) {
    last_trap_code_ = slot.lastTrapCode();
    last_had_exception_ = slot.lastHadException();
    has_last_trap_info_ = slot.hasLastTrapInfo();
    last_trap_info_ = slot.lastTrapInfo();
    last_error_ = slot.lastError();
}

void ScriptEngine::eraseModuleById(uint32_t module_id) {
    modules_.erase(
        std::remove_if(modules_.begin(), modules_.end(),
                       [module_id](const LoadedModule& m) { return m.module_id == module_id; }),
        modules_.end());
}

bool ScriptEngine::hasOtherViewBoundRedirectTable(uint32_t view_id) const {
    for (const auto& m : modules_) {
        if (m.owner_view_id != view_id && m.slot && m.slot->hasBoundRedirectTable()) {
            return true;
        }
    }
    return false;
}

bool ScriptEngine::hasAnyBoundRedirectTable() const {
    for (const auto& m : modules_) {
        if (m.slot && m.slot->hasBoundRedirectTable()) {
            return true;
        }
    }
    return false;
}

void ScriptEngine::recordEngineTrap(const char* fallback_fn) {
    const int32_t trap = engine_ ? tsfg_rt_get_trap(engine_) : TSFG_TRAP_NONE;
    last_trap_code_ = trap;
    last_had_exception_ = false;
    if (trap != TSFG_TRAP_NONE) {
        has_last_trap_info_ = true;
        captureTsfgTrapInfo(engine_, trap, fallback_fn, last_trap_info_);
        last_error_ = last_trap_info_.message;
    } else {
        has_last_trap_info_ = false;
        last_trap_info_ = {};
        last_error_.clear();
    }
}

void ScriptEngine::flushCommandsIfExported(TsfgModuleSlot& slot) {
    if (!engine_) return;
    if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE || tsfg_rt_has_exc(engine_)) return;
    if (!slot.exports().has___dong_flush_cmds()) return;

    (void)slot.exports().__dong_flush_cmds();
    if (!slot.finishTypedCall("__dong_flush_cmds", slot.exports().last_status)) {
        recordSlotStatus(slot);
        clearPendingCommandsAfterFailure(slot);
    }
}

void ScriptEngine::clearPendingCommandsAfterFailure(TsfgModuleSlot& slot) {
    if (!engine_ || !slot.exports().has___dong_clear_cmds()) return;
    // `tsfg_module_call` preserves an outer active trap when nested, and resets cleanly
    // at top-level without touching our cached `last_trap_info_`.
    (void)slot.exports().__dong_clear_cmds();
}

bool ScriptEngine::initializeLoadedSlot(TsfgModuleSlot& slot, uint32_t module_id, uint32_t view_id) {
    ScopedActiveModule active_guard(active_module_id_, module_id);
    const uint32_t eff_view = view_id ? view_id : default_view_id_;

    if (slot.exports().has___dong_init()) {
        (void)slot.exports().__dong_init(eff_view);
        if (!slot.finishTypedCall("__dong_init", slot.exports().last_status)) {
            recordSlotStatus(slot);
            return false;
        }
    }

    if (slot.hasExport("main")) {
        TsfgVal ret = tsfg_val_undef();
        if (!slot.callExport("main", nullptr, 0, &ret, false)) {
            recordSlotStatus(slot);
            clearPendingCommandsAfterFailure(slot);
            return false;
        }
        flushCommandsIfExported(slot);
    }

    return true;
}

bool ScriptEngine::ensureHostCallbacksRegistered() {
    if (!engine_) return false;
    if (host_callbacks_registered_) return true;
    if (!registerDongHostCallbacks(engine_)) {
        DONG_LOG_WARN("[tsfg] Failed to register named dong_host_* FFI callbacks");
        return false;
    }
    host_callbacks_registered_ = true;
    return true;
}

bool ScriptEngine::loadModuleFromFile(uint32_t view_id,
                                      const std::string& module_path,
                                      const std::string& aot_path) {
    last_load_was_file_not_found_ = false;
    if (!engine_) {
        clearDiagnostics();
        last_error_ = "engine-invalid";
        return false;
    }
    (void)ensureHostCallbacksRegistered();

    // 1. Check statically linked multi-module AOT registry first (works on wasm32 AND native
    //    without dlopen/dlsym or filesystem lookups). Allow DONG_TSFG_FORCE_VM=1 escape hatch.
    const bool force_vm =
#if defined(__wasm__)
        false;
#else
        readEnvBool("DONG_TSFG_FORCE_VM", false);
#endif
    if (!force_vm) {
        const DongStaticTsfgModuleEntry* static_entry = findStaticModuleEntry(module_path);
        if (!static_entry && !aot_path.empty()) {
            static_entry = findStaticModuleEntry(aot_path);
        }
        if (static_entry && static_entry->slug) {
            return loadStaticModule(view_id, static_entry->slug);
        }
    }

    // 2. Decide between AOT shared-host library and `.tbc` VM bytecode.
    // Always route explicit native shared-library paths (`.dll`/`.so`/`.dylib`) through
    // `loadAotLibrary` (including on wasm32/iOS, where it fails closed with trap 17).
    std::string chosen_aot;
#if !defined(__wasm__)
    namespace fs = std::filesystem;
    std::error_code ec;

    // On Linux/macOS, HTML tags may specify `data-aot="foo.dll"`; automatically probe
    // replacing the extension with the host platform shared-library extension (.dll/.dylib/.so).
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
#else
    (void)aot_path;
#endif

    if (isNativeLibraryPath(module_path)) {
#if !defined(__wasm__)
        std::string probed = probeHostAotPath(module_path);
        chosen_aot = !probed.empty() ? std::move(probed) : module_path;
#else
        chosen_aot = module_path;
#endif
    }
#if !defined(__wasm__)
    else if (prefer_aot_) {
#if !(defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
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
#endif
    }
#endif

    if (!chosen_aot.empty()) {
        const uint32_t mod_id = next_module_id_++;
        ScopedActiveModule active_guard(active_module_id_, mod_id);
        auto slot = std::make_unique<TsfgModuleSlot>();
        slot->setDefaultCallBudget(call_fuel_budget_, call_max_depth_);
        const bool allow_bind_redirect = !hasOtherViewBoundRedirectTable(view_id);
        if (!slot->loadAotLibrary(engine_, chosen_aot, chosen_aot, allow_bind_redirect)) {
            recordSlotStatus(*slot);
            return false;
        }
        if (slot->hasBoundRedirectTable()) {
            for (auto& m : modules_) {
                if (m.owner_view_id == view_id && m.slot) {
                    m.slot->clearRedirectOwnership();
                }
            }
        }
        TsfgModuleSlot* raw_slot = slot.get();
        modules_.push_back(LoadedModule{mod_id, view_id, std::move(slot)});
        if (!initializeLoadedSlot(*raw_slot, mod_id, view_id)) {
            eraseModuleById(mod_id);
            return false;
        }
        return true;
    }

    // 3. Fallback to `.tbc` VM bytecode via readBinaryFile (uses DongFileSystem on wasm32).
    if (module_path.empty()) {
        clearDiagnostics();
        last_error_ = "module-file-not-found";
        last_load_was_file_not_found_ = true;
        DONG_LOG_ERROR("[tsfg] loadModuleFromFile: empty module path");
        return false;
    }

    std::vector<uint8_t> bytes;
    if (!readBinaryFile(module_path, bytes)) {
        clearDiagnostics();
        last_error_ = "module-file-not-found";
        last_load_was_file_not_found_ = true;
        DONG_LOG_ERROR("[tsfg] Failed to read tsfg bytecode file: %s", module_path.c_str());
        return false;
    }
    return loadModuleFromBytecode(view_id, module_path, bytes.data(), bytes.size());
}

bool ScriptEngine::loadModuleFromBytecode(uint32_t view_id,
                                          const std::string& module_name,
                                          const uint8_t* bytecode_ptr,
                                          size_t bytecode_len) {
    last_load_was_file_not_found_ = false;
    if (!engine_ || !bytecode_ptr || bytecode_len == 0) {
        clearDiagnostics();
        last_error_ = "bytecode-invalid-arg";
        return false;
    }
    (void)ensureHostCallbacksRegistered();

    const uint32_t mod_id = next_module_id_++;
    ScopedActiveModule active_guard(active_module_id_, mod_id);
    auto slot = std::make_unique<TsfgModuleSlot>();
    slot->setDefaultCallBudget(call_fuel_budget_, call_max_depth_);
    const bool allow_bind_redirect = !hasOtherViewBoundRedirectTable(view_id);
    if (!slot->loadBytecode(engine_, module_name, bytecode_ptr, bytecode_len,
                            /*auto_init=*/true, allow_bind_redirect)) {
        recordSlotStatus(*slot);
        return false;
    }
    if (slot->hasBoundRedirectTable()) {
        for (auto& m : modules_) {
            if (m.owner_view_id == view_id && m.slot) {
                m.slot->clearRedirectOwnership();
            }
        }
    }

    TsfgModuleSlot* raw_slot = slot.get();
    modules_.push_back(LoadedModule{mod_id, view_id, std::move(slot)});
    if (!initializeLoadedSlot(*raw_slot, mod_id, view_id)) {
        eraseModuleById(mod_id);
        return false;
    }
    return true;
}

bool ScriptEngine::loadStaticModule(uint32_t view_id, const std::string& slug) {
    last_load_was_file_not_found_ = false;
    if (!engine_ || slug.empty()) {
        clearDiagnostics();
        last_error_ = "static-module-invalid-arg";
        return false;
    }
    (void)ensureHostCallbacksRegistered();

    const DongStaticTsfgModuleEntry* entry = findStaticModuleEntry(slug);
    if (!entry) {
        clearDiagnostics();
        last_error_ = "static-module-not-found";
        DONG_LOG_WARN("[tsfg] Static AOT module '%s' not found in linked registry", slug.c_str());
        return false;
    }

    const uint32_t mod_id = next_module_id_++;
    ScopedActiveModule active_guard(active_module_id_, mod_id);
    auto slot = std::make_unique<TsfgModuleSlot>();
    slot->setDefaultCallBudget(call_fuel_budget_, call_max_depth_);
    if (!slot->loadStaticModule(engine_, *entry)) {
        recordSlotStatus(*slot);
        return false;
    }

    TsfgModuleSlot* raw_slot = slot.get();
    modules_.push_back(LoadedModule{mod_id, view_id, std::move(slot)});
    if (!initializeLoadedSlot(*raw_slot, mod_id, view_id)) {
        eraseModuleById(mod_id);
        return false;
    }
    return true;
}

bool ScriptEngine::hotReloadBytecode(uint32_t view_id,
                                     const std::string& module_name,
                                     const uint8_t* ptr,
                                     size_t len) {
    last_load_was_file_not_found_ = false;
    if (!engine_ || !ptr || len < 48u || std::memcmp(ptr, "TSFGR05B", 8) != 0) {
        clearDiagnostics();
        last_error_ = "hot-reload-invalid-bytecode";
        DONG_LOG_ERROR("[tsfg] hotReloadBytecode: invalid TSFGR05B bytecode buffer (%zu bytes)", len);
        return false;
    }
    (void)ensureHostCallbacksRegistered();

    const std::string effective_name = module_name.empty() ? std::string("hot_reload.tbc") : module_name;
    const uint32_t eff_view = view_id ? view_id : default_view_id_;
    const uint32_t mod_id = next_module_id_++;

    // Step 1: Verify & load candidate bytecode with flags=0 (NO `$moduleInit`, NO redirect table bind)
    // BEFORE tearing down the active module so bad bytecode never mutates running script state,
    // DOM callbacks, or sibling views' PatchRedirectTable ownership.
    auto slot = std::make_unique<TsfgModuleSlot>();
    slot->setDefaultCallBudget(call_fuel_budget_, call_max_depth_);
    if (!slot->loadBytecode(engine_, effective_name, ptr, len,
                            /*auto_init=*/false, /*bind_redirect_table=*/false)) {
        recordSlotStatus(*slot);
        return false;
    }

    // Step 2: Determine whether a specific module in this view matches `module_name`; otherwise replace
    // all modules owned by `view_id` (matching live_reloader behavior). Never touch sibling views.
    bool has_named_match = false;
    size_t view_module_count = 0u;
    size_t matched_count = 0u;
    for (const auto& m : modules_) {
        if (m.owner_view_id == view_id) {
            ++view_module_count;
            if (m.slot && moduleNamesMatch(m.slot->name(), effective_name)) {
                has_named_match = true;
                ++matched_count;
            }
        }
    }

    const bool replacing_all_for_view = (!has_named_match) || (matched_count == view_module_count);
    modules_.erase(
        std::remove_if(modules_.begin(), modules_.end(),
                       [&](const LoadedModule& m) {
                           if (m.owner_view_id != view_id) return false;
                           if (!has_named_match) return true;
                           return m.slot && moduleNamesMatch(m.slot->name(), effective_name);
                       }),
        modules_.end());

    // Step 3: Clear callbacks for `eff_view` ONLY, BEFORE running `$moduleInit` / `__dong_init` / `main`
    // so any listeners, timers, rAFs, or scene nodes registered during `$moduleInit` survive hot-reload.
    if (replacing_all_for_view) {
        if (ScriptHostBridge* bridge = getViewBridge(eff_view)) {
            bridge->clearScriptCallbacksForHotReload();
        }
    }

    // Bind synthetic VM redirect table ONLY when no surviving module (on this view or a sibling view)
    // owns the engine's primary redirect table AND no active `.tpak` is mounted (so an older `.tpak`
    // cannot immediately hijack newly hot-reloaded VM exports).
    TsfgTpakStatus tpak_status{};
    tpak_status.struct_size = sizeof(TsfgTpakStatus);
    const bool has_active_tpak =
        (tsfg_engine_get_tpak_status(engine_, &tpak_status) == TSFG_TPAK_OK &&
         tpak_status.has_active_tpak != 0u);
    if (!hasAnyBoundRedirectTable() && !has_active_tpak) {
        slot->bindVmRedirectTable(ptr, len);
    }

    // Step 4: Publish slot, then run `$moduleInit` + `__dong_init` + `main`; erase on failure.
    TsfgModuleSlot* raw_slot = slot.get();
    modules_.push_back(LoadedModule{mod_id, view_id, std::move(slot)});
    {
        ScopedActiveModule active_guard(active_module_id_, mod_id);
        if (!raw_slot->runModuleInit()) {
            recordSlotStatus(*raw_slot);
            eraseModuleById(mod_id);
            return false;
        }
    }
    if (!initializeLoadedSlot(*raw_slot, mod_id, view_id)) {
        eraseModuleById(mod_id);
        return false;
    }
    return true;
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
        has_last_trap_info_ = false;
        last_trap_info_ = {};
        last_error_ = "export-not-found";
        DONG_LOG_WARN("[tsfg] Export '%s' not found in any loaded module", export_name.c_str());
        return false;
    }

    const bool is_top_level = (active_module_id_ == 0u);
    ScopedActiveModule active_guard(active_module_id_, mod->module_id);

    constexpr uint32_t kMaxArgs = 32u;
    const uint32_t n = args ? std::min(argc, kMaxArgs) : 0u;
    bool has_utf8_arg = false;
    for (uint32_t i = 0; i < n; ++i) {
        if (args[i].kind == DONG_SCRIPT_ARG_UTF8) {
            has_utf8_arg = true;
            break;
        }
    }

    bool reset_armed = false;
    if (has_utf8_arg) {
        if (is_top_level) {
            if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
                tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
                reset_armed = true;
            }
        } else if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
            return false;
        }
    }

    alignas(8) TsfgVal tsfg_args[kMaxArgs] = {};
    tsfg::ScopedShadowFrame sf(engine_, tsfg_args, n);

    for (uint32_t i = 0; i < n; ++i) {
        const dong_script_arg_t& a = args[i];
        switch (a.kind) {
            case DONG_SCRIPT_ARG_I32:
                tsfg_args[i] = tsfg_val_i32(a.i32_val);
                break;
            case DONG_SCRIPT_ARG_I64:
                tsfg_args[i] = tsfg_val_i64(a.i64_val);
                break;
            case DONG_SCRIPT_ARG_F64:
                tsfg_args[i] = tsfg_val_f64(a.f64_val);
                break;
            case DONG_SCRIPT_ARG_BOOL:
                tsfg_args[i] = tsfg_val_bool(a.bool_val != 0);
                break;
            case DONG_SCRIPT_ARG_UTF8: {
                const char* s = a.utf8_str ? a.utf8_str : "";
                tsfg_args[i] = allocUtf8StringVal(engine_, s, std::strlen(s));
                break;
            }
            default:
                tsfg_args[i] = tsfg_val_undef();
                break;
        }
    }

    if (has_utf8_arg && tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        recordEngineTrap(export_name.c_str());
        if (reset_armed) {
            // Clear the trap while keeping the armed budget fresh so the next top-level
            // `tsfg_module_call` cannot inherit a stale trap from aborted arg allocation.
            tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
        }
        return false;
    }

    TsfgVal ret = tsfg_val_undef();
    const bool ok = slot->callExport(export_name, n > 0 ? tsfg_args : nullptr, n, &ret, true, is_top_level);
    recordSlotStatus(*slot);
    if (ok) {
        flushCommandsIfExported(*slot);
        if (out_i64_result) {
            *out_i64_result = tsfg_val_as_i64(ret);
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
    if (!slot || !slot->exports().has___dong_on_event()) return;

    const bool is_top_level = (active_module_id_ == 0u);
    ScopedActiveModule active_guard(active_module_id_, mod->module_id);

    const uint32_t eff_view = view_id ? view_id : default_view_id_;
    if (!is_top_level && tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        return;
    }

    if (slot->exports().has___dong_set_event_info()) {
        bool reset_armed = false;
        if (is_top_level && tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
            tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
            reset_armed = true;
        }
        (void)slot->exports().__dong_set_event_info(
            event_info.target_node_id,
            event_info.current_target_node_id,
            event_info.related_node_id,
            event_info.type,
            event_info.x,
            event_info.y,
            event_info.offset_x,
            event_info.offset_y,
            event_info.button,
            event_info.delta_x,
            event_info.delta_y,
            event_info.key_code,
            event_info.key,
            event_info.code,
            event_info.modifiers,
            event_info.input_type,
            event_info.data);
        if (slot->exports().last_status != 0) {
            (void)slot->finishTypedCall("__dong_set_event_info", slot->exports().last_status);
            recordSlotStatus(*slot);
            if (reset_armed && tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
                tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
            }
            return;
        }
    }

    const int32_t mask = slot->exports().__dong_on_event(
        static_cast<int32_t>(eff_view),
        static_cast<int32_t>(listener_id));
    const bool ok = slot->finishTypedCall("__dong_on_event", slot->exports().last_status);
    recordSlotStatus(*slot);
    if (ok) {
        const uint32_t flags = static_cast<uint32_t>(mask);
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
    if (!slot || !slot->exports().has___dong_on_timer()) return;

    ScopedActiveModule active_guard(active_module_id_, mod->module_id);
    const uint32_t eff_view = view_id ? view_id : default_view_id_;
    (void)slot->exports().__dong_on_timer(
        static_cast<int32_t>(eff_view),
        static_cast<int32_t>(timer_id));
    const bool ok = slot->finishTypedCall("__dong_on_timer", slot->exports().last_status);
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
    if (!slot || !slot->exports().has___dong_on_raf()) return;

    ScopedActiveModule active_guard(active_module_id_, mod->module_id);
    (void)slot->exports().__dong_on_raf(static_cast<int32_t>(raf_id), timestamp_ms);
    const bool ok = slot->finishTypedCall("__dong_on_raf", slot->exports().last_status);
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
        if (m.owner_view_id == view_id && m.slot && m.slot->exports().has___dong_on_frame()) {
            target_mod_ids.push_back(m.module_id);
        }
    }
    if (target_mod_ids.empty()) {
        for (const auto& m : modules_) {
            if (m.slot && m.slot->exports().has___dong_on_frame()) {
                target_mod_ids.push_back(m.module_id);
            }
        }
    }
    if (target_mod_ids.empty()) return;

    const uint32_t eff_view = view_id ? view_id : default_view_id_;
    for (uint32_t mod_id : target_mod_ids) {
        const LoadedModule* mod = findModuleWithExport(view_id, mod_id, "__dong_on_frame");
        TsfgModuleSlot* slot = mod ? mod->slot.get() : nullptr;
        if (!slot || !slot->exports().has___dong_on_frame()) continue;

        ScopedActiveModule active_guard(active_module_id_, mod_id);
        (void)slot->exports().__dong_on_frame(
            static_cast<int32_t>(eff_view),
            static_cast<float>(dt_ms));
        const bool ok = slot->finishTypedCall("__dong_on_frame", slot->exports().last_status);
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
    if (!slot || !slot->exports().has___dong_on_fetch()) return;

    const bool is_top_level = (active_module_id_ == 0u);
    ScopedActiveModule active_guard(active_module_id_, mod->module_id);

    bool reset_armed = false;
    if (is_top_level) {
        if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
            tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
            reset_armed = true;
        }
    } else if (tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
        return;
    }

    (void)slot->exports().__dong_on_fetch(req_id, status, ok, body, error_msg);
    const bool call_ok = slot->finishTypedCall("__dong_on_fetch", slot->exports().last_status);
    recordSlotStatus(*slot);
    if (call_ok) {
        flushCommandsIfExported(*slot);
    } else {
        clearPendingCommandsAfterFailure(*slot);
        if (reset_armed && tsfg_rt_get_trap(engine_) != TSFG_TRAP_NONE) {
            tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);
        }
    }
}

uint64_t ScriptEngine::gcAllocCount() const {
    return engine_ ? tsfg_rt_gc_alloc_count(engine_) : 0u;
}

bool ScriptEngine::getRuntimeStats(TsfgEngineStats& out_stats) const {
    out_stats = {};
    if (!engine_) return false;
    return tsfg_engine_get_stats(engine_, &out_stats);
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

// ============================================================================
// Signed `.tpak` Production Live-Patching (ECP-0013 / ECP-0014)
// ============================================================================

bool ScriptEngine::setTpakPublicKey(const uint8_t* pubkey32) {
    if (!engine_) return false;
    const int32_t rc = tsfg_engine_set_tpak_public_key(engine_, pubkey32);
    if (rc != TSFG_TPAK_OK) {
        last_error_ = tpakErrorName(rc);
        DONG_LOG_ERROR("[tsfg] tsfg_engine_set_tpak_public_key failed: rc=%d (%s)", rc, last_error_.c_str());
        return false;
    }
    return true;
}

bool ScriptEngine::setTpakBaseHash(const uint8_t* base_hash32) {
    if (!engine_) return false;
    const int32_t rc = tsfg_engine_set_tpak_base_hash(engine_, base_hash32);
    if (rc != TSFG_TPAK_OK) {
        last_error_ = tpakErrorName(rc);
        DONG_LOG_ERROR("[tsfg] tsfg_engine_set_tpak_base_hash failed: rc=%d (%s)", rc, last_error_.c_str());
        return false;
    }
    has_tpak_base_hash_ = (base_hash32 != nullptr);
    return true;
}

bool ScriptEngine::mountTpak(const uint8_t* tpak_ptr, size_t tpak_len, uint64_t* out_epoch) {
    if (out_epoch) *out_epoch = 0u;
    if (!engine_ || !tpak_ptr || tpak_len == 0u) {
        last_error_ = "tpak-invalid-arg";
        return false;
    }

    TsfgTpakStatus raw{};
    raw.struct_size = sizeof(TsfgTpakStatus);
    const int32_t rc = tsfg_engine_mount_tpak(engine_, tpak_ptr, tpak_len, &raw);
    if (rc != TSFG_TPAK_OK) {
        last_error_ = tpakErrorName(rc);
        DONG_LOG_ERROR("[tsfg] tsfg_engine_mount_tpak failed (%zu bytes): rc=%d (%s)",
                       tpak_len, rc, last_error_.c_str());
        return false;
    }

    (void)ensureHostCallbacksRegistered();
    if (out_epoch) {
        *out_epoch = raw.active_epoch;
    }
    DONG_LOG_INFO("[tsfg] Mounted signed .tpak archive (epoch=%llu, patched_fns=%u, redirect_slots=%u)",
                  static_cast<unsigned long long>(raw.active_epoch),
                  raw.active_entry_count,
                  raw.active_redirect_slots);
    return true;
}

bool ScriptEngine::mountTpakFile(const std::string& tpak_path, uint64_t* out_epoch) {
    if (out_epoch) *out_epoch = 0u;
    if (!engine_ || tpak_path.empty()) {
        last_error_ = "tpak-invalid-arg";
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!readBinaryFile(tpak_path, bytes)) {
        last_error_ = "tpak-read-failed";
        DONG_LOG_ERROR("[tsfg] Failed to read .tpak file: %s", tpak_path.c_str());
        return false;
    }
    return mountTpak(bytes.data(), bytes.size(), out_epoch);
}

bool ScriptEngine::rollbackTpak(uint64_t* out_epoch) {
    if (out_epoch) *out_epoch = 0u;
    if (!engine_) {
        last_error_ = "tpak-invalid-engine";
        return false;
    }

    TsfgTpakStatus raw{};
    raw.struct_size = sizeof(TsfgTpakStatus);
    const int32_t rc = tsfg_engine_rollback_tpak(engine_, &raw);
    if (rc != TSFG_TPAK_OK) {
        last_error_ = tpakErrorName(rc);
        DONG_LOG_ERROR("[tsfg] tsfg_engine_rollback_tpak failed: rc=%d (%s)", rc, last_error_.c_str());
        return false;
    }

    if (out_epoch) {
        *out_epoch = raw.active_epoch;
    }
    DONG_LOG_INFO("[tsfg] Rolled back .tpak archive (active_tpak=%u, active_epoch=%llu, rollbacks=%u)",
                  raw.has_active_tpak,
                  static_cast<unsigned long long>(raw.active_epoch),
                  raw.rollback_count);
    return true;
}

bool ScriptEngine::getTpakStatus(dong_tsfg_tpak_status_t& out_status) const {
    out_status = {};
    if (!engine_) return false;

    TsfgTpakStatus raw{};
    raw.struct_size = sizeof(TsfgTpakStatus);
    const int32_t rc = tsfg_engine_get_tpak_status(engine_, &raw);
    if (rc != TSFG_TPAK_OK) {
        return false;
    }

    out_status.has_public_key = raw.has_public_key;
    out_status.has_base_hash = (has_tpak_base_hash_ || hasNonZeroHash32(raw.pinned_base_build_hash)) ? 1u : 0u;
    out_status.has_active_tpak = raw.has_active_tpak;
    out_status.has_last_known_good = raw.has_last_known_good;
    out_status.active_epoch = raw.active_epoch;
    out_status.last_known_good_epoch = raw.last_known_good_epoch;
    out_status.patched_fn_count = raw.active_entry_count;
    out_status.rollback_count = raw.rollback_count;
    out_status.consecutive_traps = raw.crash_sentinel_traps;
    return true;
}

// ============================================================================
// Frame-End Quiescent Batch Hot-Reload Commit (ECP-0013)
// ============================================================================

bool ScriptEngine::hasPendingHotReload() const {
    return engine_ != nullptr && tsfg_engine_has_pending_hot_reload(engine_) != 0;
}

bool ScriptEngine::commitPendingHotReload(dong_tsfg_hot_reload_stats_t* out_stats) {
    if (out_stats) *out_stats = {};
    if (!engine_) {
        last_error_ = "hot-reload-invalid-engine";
        return false;
    }

    TsfgHotReloadCommitStats raw{};
    raw.struct_size = sizeof(TsfgHotReloadCommitStats);
    const int32_t rc = tsfg_engine_commit_pending_hot_reload(engine_, &raw);
    if (rc != TSFG_HOT_RELOAD_OK) {
        if (rc == TSFG_HOT_RELOAD_ERR_MIGRATION || rc == TSFG_HOT_RELOAD_ERR_VERIFY ||
            rc == TSFG_HOT_RELOAD_ERR_CONTRACT) {
            ++hot_reload_rollback_count_;
        }
        last_error_ = hotReloadErrorName(rc);
        DONG_LOG_ERROR("[tsfg] tsfg_engine_commit_pending_hot_reload failed: rc=%d (%s)",
                       rc, last_error_.c_str());
        if (out_stats) {
            out_stats->rollback_count = hot_reload_rollback_count_;
        }
        return false;
    }

    if (out_stats) {
        out_stats->batch_id = raw.batch_id;
        out_stats->functions_swapped = raw.functions_committed;
        out_stats->modules_committed = raw.modules_committed;
        out_stats->rollback_count = hot_reload_rollback_count_;
    }
    return true;
}

bool ScriptEngine::discardPendingHotReload() {
    if (!engine_) {
        last_error_ = "hot-reload-invalid-engine";
        return false;
    }
    const int32_t rc = tsfg_engine_discard_pending_hot_reload(engine_);
    if (rc != TSFG_HOT_RELOAD_OK) {
        last_error_ = hotReloadErrorName(rc);
        DONG_LOG_ERROR("[tsfg] tsfg_engine_discard_pending_hot_reload failed: rc=%d (%s)",
                       rc, last_error_.c_str());
        return false;
    }
    return true;
}

// ============================================================================
// Host Allocator Delegation (ECP-0014)
// ============================================================================

bool ScriptEngine::setAllocator(const dong_tsfg_allocator_t* allocator) {
    if (!engine_) {
        last_error_ = "allocator-invalid-engine";
        return false;
    }

    int32_t rc = 0;
    if (allocator == nullptr) {
        rc = tsfg_engine_set_allocator(engine_, nullptr);
    } else {
        if (!allocator->alloc || !allocator->free) {
            last_error_ = "allocator-invalid-desc";
            return false;
        }
        TsfgAllocatorDesc desc{};
        desc.struct_size = sizeof(TsfgAllocatorDesc);
        desc.reserved = 0u;
        desc.user_data = allocator->user_data;
        desc.alloc = allocator->alloc;
        desc.realloc = allocator->realloc;
        desc.free = allocator->free;
        rc = tsfg_engine_set_allocator(engine_, &desc);
    }

    if (rc != 0) {
        last_error_ = (rc == -3) ? "allocator-engine-busy"
                    : (rc == -2) ? "allocator-invalid-desc"
                    : (rc == -4) ? "allocator-oom"
                                 : "allocator-invalid-engine";
        DONG_LOG_ERROR("[tsfg] tsfg_engine_set_allocator failed: rc=%d (%s)", rc, last_error_.c_str());
        return false;
    }

    DONG_LOG_INFO("[tsfg] %s custom host allocator for tsfg runtime",
                  allocator ? "Installed" : "Restored default");
    return true;
}

} // namespace dong::script
