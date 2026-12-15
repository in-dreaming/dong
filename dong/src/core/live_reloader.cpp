#include "live_reloader.hpp"
#include "engine_view_impl.hpp"
#include "hit_tester.hpp"
#include "log.h"
#include "profiler.h"

#include "dong_platform.h"
#include "dong_file_system.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#if !defined(__wasm__)
#include <filesystem>
#endif
#include <utility>
#include <vector>

namespace dong {

namespace {

template <typename SE>
bool callLoadStaticModuleIfAvailable(SE& se, uint32_t vid, const std::string& slug) {
    if constexpr (requires(SE& s) { s.loadStaticModule(vid, slug); }) {
        return se.loadStaticModule(vid, slug);
    } else {
        (void)se;
        (void)vid;
        (void)slug;
        return false;
    }
}

template <typename SE>
bool callHotReloadBytecodeIfAvailable(SE& se, uint32_t vid, const std::string& name,
                                      const uint8_t* ptr, size_t len) {
    if constexpr (requires(SE& s) { s.hotReloadBytecode(vid, name, ptr, len); }) {
        return se.hotReloadBytecode(vid, name, ptr, len);
    } else {
        se.unloadModulesForView(vid);
        return se.loadModuleFromBytecode(vid, name, ptr, len);
    }
}

} // namespace

bool isTsfgScript(const dom::DOMNodePtr& script_node) {
    if (!script_node) return false;
    std::string type = script_node->getAttribute("type");
    std::transform(type.begin(), type.end(), type.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return (type == "application/tsfg");
}

std::string resolveScriptPath(const std::string& path, const std::string& resource_root) {
    if (path.empty()) {
        return {};
    }
    return joinResourcePath(resource_root, path);
}

bool isNativeScriptLibraryPath(const std::string& path) {
    auto endsWithCI = [](const std::string& s, const char* suf) {
        const size_t sl = std::strlen(suf);
        if (s.size() < sl) return false;
        const size_t off = s.size() - sl;
        for (size_t i = 0; i < sl; ++i) {
            if (std::tolower(static_cast<unsigned char>(s[off + i])) !=
                std::tolower(static_cast<unsigned char>(suf[i]))) {
                return false;
            }
        }
        return true;
    };
    return endsWithCI(path, ".dll") || endsWithCI(path, ".so") || endsWithCI(path, ".dylib");
}

bool isLiveReloadEnvEnabled() {
    auto truthy = [](const char* name) {
        const char* v = std::getenv(name);
        return v && v[0] != '\0' && std::strcmp(v, "0") != 0 &&
               std::strcmp(v, "false") != 0 && std::strcmp(v, "FALSE") != 0;
    };
    return truthy("DONG_LIVE_RELOAD") || truthy("DONG_HOT_RELOAD");
}

bool readTextFileFromPlatformFS(const std::string& path,
                                const std::string& resource_root,
                                std::string& out) {
    out.clear();
    if (path.empty()) {
        return false;
    }

    const std::string resolved = resolveScriptPath(path, resource_root);

    DongPlatform* platform = dong_platform_get();
    DongFileSystem* fs = platform ? dong_platform_get_file_system(platform) : nullptr;
    if (!fs) {
        return false;
    }

    DongFileData data{};
    DongFileSystemResult r = dong_fs_read_all(fs, resolved.c_str(), &data);
    if (r != DONG_FS_OK || !data.data || data.size == 0) {
        dong_fs_free_data(fs, &data);
        return false;
    }

    out.assign(static_cast<const char*>(data.data), data.size);
    dong_fs_free_data(fs, &data);
    return true;
}

void EngineView::Impl::loadDocumentTsfgScripts() {
    DONG_LOG_INFO("[EngineView] tsfg script loading starting, script_engine=%p, dom_manager=%p",
                  static_cast<void*>(script_engine), static_cast<void*>(dom_manager.get()));
    if (!script_engine || !dom_manager) {
        DONG_LOG_WARN("[EngineView] Cannot execute scripts: script_engine or dom_manager is null");
        return;
    }

    const char* disable_scripts_env = std::getenv("DONG_DISABLE_SCRIPTS");
    const bool scripts_disabled =
        (disable_scripts_env && disable_scripts_env[0] != '\0' && std::strcmp(disable_scripts_env, "0") != 0);
    if (scripts_disabled) {
        DONG_LOG_WARN("[EngineView] Script execution disabled by DONG_DISABLE_SCRIPTS");
        return;
    }

    ensureScriptBridgeInitialized();

    auto scripts = dom_manager->getElementsByTagName("script");
    DONG_LOG_INFO("[EngineView] Found %zu <script> tag(s)", scripts.size());

    for (const auto& script : scripts) {
        if (!script) continue;

        const std::string type = script->getAttribute("type");
        const std::string src = script->getAttribute("src");
        const std::string aot = script->getAttribute("data-aot");

        if (!isTsfgScript(script)) {
            DONG_LOG_WARN(
                "[EngineView] Ignoring legacy non-tsfg <script> tag (type='%s', src='%s'); "
                "Dong requires <script type=\"application/tsfg\" src=\"...\">",
                type.c_str(), src.c_str());
            continue;
        }

        if (src.empty() && aot.empty()) {
            DONG_LOG_WARN(
                "[EngineView] <script type=\"application/tsfg\"> requires src or data-aot attribute");
            continue;
        }

        DONG_PROFILE_SCOPE_CAT("Script::loadTsfgTag", "init");
        const char* mod_arg = !src.empty() ? src.c_str() : aot.c_str();
        const char* aot_arg = (!src.empty() && !aot.empty()) ? aot.c_str() : nullptr;
        if (loadTsfgModule(mod_arg, aot_arg)) {
            DONG_LOG_INFO("[EngineView] Loaded tsfg module: src='%s' aot='%s'",
                          src.c_str(), aot.c_str());
        } else {
            DONG_LOG_ERROR("[EngineView] Failed to load tsfg module: src='%s' aot='%s'",
                           src.c_str(), aot.c_str());
        }
    }

    if (script_bridge) {
        auto bodies = dom_manager->getElementsByTagName("body");
        dom::DOMNodePtr doc_target = !bodies.empty() ? bodies[0] : dom_manager->getRoot();
        if (doc_target) {
            uint64_t nid = script_bridge->getNodeIdFor(doc_target);
            if (nid) {
                script_bridge->dispatchSimpleEvent(nid, "DOMContentLoaded");
                script_bridge->dispatchSimpleEvent(nid, "load");
            }
        }
    }
}

void EngineView::Impl::pollLiveReloadTsfgModules() {
#if defined(__wasm__)
    return;
#else
    if (!script_engine || !script_bridge || watched_tsfg_modules_.empty()) return;
    if (!isLiveReloadEnvEnabled()) return;

    const auto now = std::chrono::steady_clock::now();
    if (last_live_reload_poll_.time_since_epoch().count() != 0 &&
        (now - last_live_reload_poll_) < std::chrono::milliseconds(80)) {
        return;
    }
    last_live_reload_poll_ = now;

    namespace fs = std::filesystem;
    bool any_changed = false;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> reloaded_payloads;
    for (auto& w : watched_tsfg_modules_) {
        std::error_code ec;
        auto mtime = fs::last_write_time(w.disk_tbc_path, ec);
        if (ec) continue;
        if (!w.has_mtime || mtime != w.last_mtime) {
            std::vector<uint8_t> bytes;
            // Guard against reading a partially written `.tbc`: validate TSFGR05B header.
            if (script::readBinaryFile(w.disk_tbc_path, bytes) &&
                bytes.size() >= 48u && std::memcmp(bytes.data(), "TSFGR05B", 8) == 0) {
                w.last_mtime = mtime;
                w.has_mtime = true;
                any_changed = true;
            }
        }
    }
    if (!any_changed) return;

    // Read all watched `.tbc` modules for this view before swapping so a partial write aborts cleanly.
    reloaded_payloads.reserve(watched_tsfg_modules_.size());
    for (const auto& w : watched_tsfg_modules_) {
        std::vector<uint8_t> bytes;
        if (!script::readBinaryFile(w.disk_tbc_path, bytes) ||
            bytes.size() < 48u || std::memcmp(bytes.data(), "TSFGR05B", 8) != 0) {
            return;
        }
        reloaded_payloads.emplace_back(w.disk_tbc_path, std::move(bytes));
    }

    const uint32_t vid = script_bridge->getViewId();
    DONG_LOG_INFO("[EngineView] DONG_LIVE_RELOAD: hot-reloading %zu tsfg module(s) for view=%u (preserving DOM & GPU atlases)",
                  reloaded_payloads.size(), vid);

    script_engine->unloadModulesForView(vid);
    script_bridge->clearScriptCallbacksForHotReload();

    for (const auto& item : reloaded_payloads) {
        if (!script_engine->loadModuleFromBytecode(vid, item.first, item.second.data(), item.second.size())) {
            DONG_LOG_ERROR("[EngineView] DONG_LIVE_RELOAD: failed to reload '%s'", item.first.c_str());
        }
    }
    flushStyleLayoutAfterScripts();
#endif
}

void EngineView::Impl::tickProcessScriptTasks() {
    if (!script_engine || !script_bridge) return;
    DONG_PROFILE_SCOPE_CAT("Script::processTasks", "script");

    pollLiveReloadTsfgModules();

    // Drain completed async fetch requests (thread-safe handoff from worker threads)
    script_bridge->processFetches();

    auto now = std::chrono::steady_clock::now();
    double elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        now - script_bridge->script_start_time_).count() / 1e6;
    script_bridge->tickTimers(elapsed);
    script_bridge->tickAnimationFrames(elapsed * 1000.0);

    // Per-frame zero-GC hook for tsfg modules exporting __dong_on_frame
    script_engine->dispatchFrame(script_bridge->getViewId(), last_delta_time_sec_ * 1000.0);

    flushStyleLayoutAfterScripts();

    // Strictly quiescent frame-end batch hot-reload commit (ECP-0013):
    // O(1) steady-state fast path via single relaxed atomic load when idle.
    if (script_engine->hasPendingHotReload()) {
        dong_tsfg_hot_reload_stats_t hr_stats{};
        if (script_engine->commitPendingHotReload(&hr_stats)) {
            DONG_LOG_INFO(
                "[EngineView] Committed quiescent tsfg hot-reload batch=%llu (fns=%u, modules=%u, rollbacks=%u)",
                static_cast<unsigned long long>(hr_stats.batch_id),
                hr_stats.functions_swapped,
                hr_stats.modules_committed,
                hr_stats.rollback_count);
            flushStyleLayoutAfterScripts();
        }
    }
}

void EngineView::Impl::flushStyleLayoutAfterScripts() {
    if (scene_mode_active_) return;
    if (!dom_manager) return;
    if (script_bridge) {
        script_bridge->flushPendingStyles();
    }
    auto root = dom_manager->getRoot();
    if (!root) return;

    bool style_work = false;
    bool layout_work = false;

    if (root->isStyleDirty() || root->isStyleSubtreeDirty()) {
        if (auto* se = dom_manager->getStyleEngine()) {
            DONG_PROFILE_SCOPE_CAT("Style::compute", "style");
            se->computeStylesIncremental(root);
            style_work = true;
        }
        root->clearStyleDirtyRecursive();
    }

    if (layout_engine && root->isLayoutDirty()) {
        DONG_PROFILE_SCOPE_CAT("Layout::calculate", "layout");
        layout_engine->calculateLayout(root, static_cast<float>(width), static_cast<float>(height));
        root->clearLayoutDirtyRecursive();
        layout_work = true;
    }

    if (script_bridge) {
        if (script_bridge->consumePendingDialogScan()) {
            dialog_scan_needed_ = true;
            layout_work = true;
        }
        if (script_bridge->consumePendingLayoutInvalidation()) {
            layout_work = true;
        }
        if (script_bridge->consumePendingPaintInvalidation()) {
            style_work = true;
        }
    }

    if (layout_work || style_work) {
        dialog_scan_needed_ = true;
        smooth_scroll_scan_needed_ = true;
    }

    // P0-6 S4: Distinguish layout vs paint-only invalidation
    if (layout_work) {
        invalidate(InvalidationKind::Layout, nullptr, "dom_mutation");
    } else if (style_work) {
        invalidate(InvalidationKind::Paint, nullptr, "style_flush");
    }
}

bool EngineView::Impl::loadTsfgModule(const char* module_path, const char* aot_path) {
    if (!script_engine) {
        return false;
    }
    const std::string raw_mod = (module_path && module_path[0]) ? module_path : "";
    const std::string raw_aot = (aot_path && aot_path[0]) ? aot_path : "";
    if (raw_mod.empty() && raw_aot.empty()) {
        return false;
    }

    DONG_PROFILE_SCOPE_CAT("Script::loadTsfgModule", "script");
    ensureScriptBridgeInitialized();

    const uint32_t vid = script_bridge ? script_bridge->getViewId() : 0;
    const std::string resolved_mod = resolveScriptPath(raw_mod, resource_root);
    const std::string resolved_aot = resolveScriptPath(raw_aot, resource_root);

#if !defined(__wasm__)
    std::error_code ec;
    const bool mod_exists_on_disk = !resolved_mod.empty() && std::filesystem::exists(resolved_mod, ec);
#else
    const bool mod_exists_on_disk = false;
#endif
    const bool mod_is_native = isNativeScriptLibraryPath(raw_mod);

    bool ok = script_engine->loadModuleFromFile(vid, resolved_mod, resolved_aot);
    if (!ok && !raw_mod.empty() && !mod_exists_on_disk && !mod_is_native) {
        // Fallback to Dong PlatformFS (e.g. .dpkg or Wasm virtual FS) ONLY when the
        // disk file does not exist and the path is not a native shared library (.dll/.so/.dylib).
        std::string raw_bytes;
        if (readTextFileFromPlatformFS(raw_mod, resource_root, raw_bytes) && !raw_bytes.empty()) {
            ok = script_engine->loadModuleFromBytecode(
                vid, raw_mod,
                reinterpret_cast<const uint8_t*>(raw_bytes.data()),
                raw_bytes.size());
        }
    }

    if (ok) {
#if !defined(__wasm__)
        // Record `.tbc` file mtime for DONG_LIVE_RELOAD=1 / DONG_HOT_RELOAD=1 polling.
        if (mod_exists_on_disk && !mod_is_native) {
            std::error_code m_ec;
            auto mtime = std::filesystem::last_write_time(resolved_mod, m_ec);
            bool found = false;
            for (auto& w : watched_tsfg_modules_) {
                if (w.disk_tbc_path == resolved_mod) {
                    if (!m_ec) {
                        w.last_mtime = mtime;
                        w.has_mtime = true;
                    }
                    found = true;
                    break;
                }
            }
            if (!found) {
                WatchedTsfgModule wm;
                wm.disk_tbc_path = resolved_mod;
                if (!m_ec) {
                    wm.last_mtime = mtime;
                    wm.has_mtime = true;
                }
                watched_tsfg_modules_.push_back(std::move(wm));
            }
        }
#endif
        flushStyleLayoutAfterScripts();
    }
    return ok;
}

bool EngineView::Impl::loadTsfgBytecode(const char* module_name,
                                        const uint8_t* bytecode_ptr,
                                        size_t bytecode_len) {
    if (!script_engine || !bytecode_ptr || bytecode_len == 0) {
        return false;
    }
    DONG_PROFILE_SCOPE_CAT("Script::loadTsfgBytecode", "script");
    ensureScriptBridgeInitialized();
    const uint32_t vid = script_bridge ? script_bridge->getViewId() : 0;
    const std::string name = (module_name && module_name[0]) ? module_name : "memory.tbc";
    bool ok = script_engine->loadModuleFromBytecode(vid, name, bytecode_ptr, bytecode_len);
    if (ok) {
        flushStyleLayoutAfterScripts();
    }
    return ok;
}

bool EngineView::Impl::loadTsfgStaticModule(const char* module_slug) {
    if (!script_engine || !module_slug || !module_slug[0]) {
        return false;
    }
    DONG_PROFILE_SCOPE_CAT("Script::loadTsfgStaticModule", "script");
    ensureScriptBridgeInitialized();
    const uint32_t vid = script_bridge ? script_bridge->getViewId() : 0;
    bool ok = callLoadStaticModuleIfAvailable(*script_engine, vid, std::string(module_slug));
    if (ok) {
        flushStyleLayoutAfterScripts();
    }
    return ok;
}

bool EngineView::Impl::hotReloadTsfgBytecode(const char* module_name,
                                             const uint8_t* bytecode_ptr,
                                             size_t bytecode_len) {
    if (!script_engine || !bytecode_ptr || bytecode_len == 0) {
        return false;
    }
    DONG_PROFILE_SCOPE_CAT("Script::hotReloadTsfgBytecode", "script");
    ensureScriptBridgeInitialized();
    const uint32_t vid = script_bridge ? script_bridge->getViewId() : 0;
    const std::string name = (module_name && module_name[0]) ? module_name : "memory.tbc";
    if (script_bridge) {
        script_bridge->clearScriptCallbacksForHotReload();
    }
    bool ok = callHotReloadBytecodeIfAvailable(*script_engine, vid, name, bytecode_ptr, bytecode_len);
    if (ok) {
        flushStyleLayoutAfterScripts();
    }
    return ok;
}

bool EngineView::Impl::callTsfg(const char* export_name,
                                const dong_script_arg_t* args,
                                uint32_t argc,
                                int64_t* out_i64_result) {
    if (!script_engine || !export_name || !export_name[0]) {
        return false;
    }
    DONG_PROFILE_SCOPE_CAT("Script::callTsfg", "script");
    ensureScriptBridgeInitialized();
    const uint32_t vid = script_bridge ? script_bridge->getViewId() : 0;
    bool ok = script_engine->callExport(vid, export_name, args, argc, out_i64_result);
    if (ok) {
        flushStyleLayoutAfterScripts();
    }
    return ok;
}

uint64_t EngineView::Impl::getGcAllocCount() const {
    return script_engine ? script_engine->gcAllocCount() : 0;
}

int32_t EngineView::Impl::getLastTsfgTrap() const {
    return script_engine ? script_engine->lastTrapCode() : 0;
}

bool EngineView::Impl::getLastTsfgTrapInfo(dong_tsfg_trap_info_t& out_info) const {
    if (!script_engine) {
        out_info = {};
        return false;
    }
    return script_engine->getLastTrapInfo(out_info);
}

std::string EngineView::Impl::getLastTsfgError() const {
    return script_engine ? script_engine->lastError() : std::string{};
}

std::string EngineView::Impl::exportTsfgProfileJson() const {
    return script_engine ? script_engine->exportProfileJson() : std::string{};
}

bool EngineView::Impl::setTsfgTpakPublicKey(const uint8_t* pubkey32) {
    return script_engine ? script_engine->setTpakPublicKey(pubkey32) : false;
}

bool EngineView::Impl::setTsfgTpakBaseHash(const uint8_t* base_hash32) {
    return script_engine ? script_engine->setTpakBaseHash(base_hash32) : false;
}

bool EngineView::Impl::mountTsfgTpak(const uint8_t* tpak_ptr, size_t tpak_len, uint64_t* out_epoch) {
    if (!script_engine) {
        if (out_epoch) *out_epoch = 0u;
        return false;
    }
    DONG_PROFILE_SCOPE_CAT("Script::mountTsfgTpak", "script");
    return script_engine->mountTpak(tpak_ptr, tpak_len, out_epoch);
}

bool EngineView::Impl::mountTsfgTpakFile(const char* tpak_path, uint64_t* out_epoch) {
    if (out_epoch) *out_epoch = 0u;
    if (!script_engine || !tpak_path || !tpak_path[0]) {
        return false;
    }
    DONG_PROFILE_SCOPE_CAT("Script::mountTsfgTpakFile", "script");
    const std::string raw_path(tpak_path);
    const std::string resolved = resolveScriptPath(raw_path, resource_root);

#if !defined(__wasm__)
    std::error_code ec;
    if (!resolved.empty() && std::filesystem::exists(resolved, ec)) {
        return script_engine->mountTpakFile(resolved, out_epoch);
    }
#endif

    std::string raw_bytes;
    if (readTextFileFromPlatformFS(raw_path, resource_root, raw_bytes) && !raw_bytes.empty()) {
        return script_engine->mountTpak(
            reinterpret_cast<const uint8_t*>(raw_bytes.data()),
            raw_bytes.size(),
            out_epoch);
    }
    return script_engine->mountTpakFile(resolved.empty() ? raw_path : resolved, out_epoch);
}

bool EngineView::Impl::rollbackTsfgTpak(uint64_t* out_epoch) {
    if (!script_engine) {
        if (out_epoch) *out_epoch = 0u;
        return false;
    }
    DONG_PROFILE_SCOPE_CAT("Script::rollbackTsfgTpak", "script");
    return script_engine->rollbackTpak(out_epoch);
}

bool EngineView::Impl::getTsfgTpakStatus(dong_tsfg_tpak_status_t& out_status) const {
    if (!script_engine) {
        out_status = {};
        return false;
    }
    return script_engine->getTpakStatus(out_status);
}

bool EngineView::Impl::hasPendingTsfgHotReload() const {
    return script_engine ? script_engine->hasPendingHotReload() : false;
}

bool EngineView::Impl::commitPendingTsfgHotReload(dong_tsfg_hot_reload_stats_t* out_stats) {
    if (!script_engine) {
        if (out_stats) *out_stats = {};
        return false;
    }
    DONG_PROFILE_SCOPE_CAT("Script::commitHotReload", "script");
    dong_tsfg_hot_reload_stats_t local_stats{};
    const bool ok = script_engine->commitPendingHotReload(&local_stats);
    if (out_stats) {
        *out_stats = local_stats;
    }
    if (ok && local_stats.batch_id != 0u) {
        flushStyleLayoutAfterScripts();
    }
    return ok;
}

bool EngineView::Impl::discardPendingTsfgHotReload() {
    return script_engine ? script_engine->discardPendingHotReload() : false;
}

bool EngineView::Impl::setTsfgAllocator(const dong_tsfg_allocator_t* allocator) {
    return script_engine ? script_engine->setAllocator(allocator) : false;
}

} // namespace dong
