#pragma once

#include "../../include/dong_script_v2.h"
#include "../core/dong_runtime_v2.hpp"
#include "tsfg_host_bindings_gen.hpp"
#include "tsfg_module_slot.hpp"
#include "tsfg_runtime.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dong::script {

class TsfgScriptEngineV2 {
public:
    TsfgScriptEngineV2(DongScriptEngineV2* public_handle,
                       DongView* primary_view,
                       std::string primary_view_name);
    ~TsfgScriptEngineV2();

    TsfgScriptEngineV2(const TsfgScriptEngineV2&) = delete;
    TsfgScriptEngineV2& operator=(const TsfgScriptEngineV2&) = delete;

    static void setDefaultHeapQuota(size_t heap_bytes, size_t arena_bytes) noexcept;

    bool isValid() const noexcept { return engine_ != nullptr; }
    TsfgEngineHandle rawEngine() const noexcept { return engine_; }

    // Multi-view registration
    DongResult attachView(DongView* view, std::string_view view_name, uint32_t* out_view_id);
    DongResult detachView(DongView* view);
    uint32_t findViewId(const DongView* view) const noexcept;

    // Allocator & host callbacks
    DongResult setAllocator(const DongTsfgAllocatorV2* allocator);
    void setHostEventCallback(DongHostEventCallbackV2 cb, void* user_data) noexcept;
    void setFetchCallback(DongFetchCallbackV2 cb, void* user_data) noexcept;
    DongResult completeFetch(uint32_t req_id,
                             int32_t status,
                             const uint8_t* body_ptr,
                             size_t body_len,
                             std::string_view err_utf8);

    // Module lifecycle
    DongResult loadScriptsFromView(DongView* view);
    DongResult loadModule(const std::string& module_path);
    DongResult loadBytecode(const std::string& module_name, const uint8_t* ptr, size_t len);
    DongResult loadStaticModule(const std::string& module_slug);
    DongResult hotReloadBytecode(const std::string& module_name, const uint8_t* ptr, size_t len);
    uint32_t getModuleCount() const noexcept { return static_cast<uint32_t>(modules_.size()); }
    DongScriptTierV2 getLoadedTier(uint32_t module_index) const noexcept;
    DongResult callExport(const char* export_name,
                          const DongScriptArgV2* args,
                          uint32_t argc,
                          int64_t* out_i64_result);

    // Frame tick & event routing
    DongResult tick(float dt_ms);
    DongResult tickView(DongView* view, float dt_ms);

    // Signed .tpak & quiescent hot-reload
    DongResult setTpakPublicKey(const uint8_t pubkey32[32]);
    DongResult setTpakBaseHash(const uint8_t base_hash32[32]);
    DongResult mountTpak(const uint8_t* tpak_ptr, size_t tpak_len, uint64_t* out_epoch);
    DongResult mountTpakFile(const char* tpak_path, uint64_t* out_epoch);
    DongResult rollbackTpak(uint64_t* out_epoch);
    DongResult getTpakStatus(DongTsfgTpakStatusV2* out_status) const;

    bool hasPendingHotReload() const noexcept { return !pending_hot_reloads_.empty(); }
    DongResult commitPendingHotReload(DongTsfgHotReloadStatsV2* out_stats);
    DongResult discardPendingHotReload();

    // Diagnostics
    uint64_t getGcAllocCount() const noexcept;
    int32_t getLastTrap() const noexcept { return last_trap_code_; }
    bool getLastTrapInfo(DongTsfgTrapInfoV2* out_info) const noexcept;
    const std::string& getLastError() const noexcept { return last_error_; }
    void clearLastDiagnostics() noexcept;
    DongResult exportProfileJson(char* out_buf, size_t out_cap, size_t* out_len) const;

    // ------------------------------------------------------------------------
    // CRTP Host callbacks invoked by `gen::DongHostBindings<TsfgScriptEngineV2>`
    // (exact 35 imports generated from packages/dong-ui/src/dong_host_abi.d.ts)
    // ------------------------------------------------------------------------
    uint32_t dong_host_get_view(std::string_view name);
    uint32_t dong_host_intern_atom(uint32_t view_id, std::string_view text);

    uint64_t dong_host_get_by_id(uint32_t view_id, std::string_view id);
    uint64_t dong_host_query_selector(uint32_t view_id, uint64_t root_id, std::string_view sel);
    uint32_t dong_host_query_selector_all(uint32_t view_id,
                                          uint64_t root_id,
                                          std::string_view sel,
                                          void* out_array_obj);
    uint64_t dong_host_create_element(uint32_t view_id, std::string_view tag);
    uint64_t dong_host_create_text(uint32_t view_id, std::string_view text);
    uint64_t dong_host_clone_node(uint32_t view_id, uint64_t node_id, bool deep);
    uint64_t dong_host_get_parent(uint32_t view_id, uint64_t node_id);
    uint64_t dong_host_get_first_child(uint32_t view_id, uint64_t node_id);
    uint64_t dong_host_get_next_sibling(uint32_t view_id, uint64_t node_id);

    std::string dong_host_get_str_prop(uint32_t view_id,
                                       uint64_t node_id,
                                       uint32_t prop_kind,
                                       std::string_view key);
    bool dong_host_get_bool_prop(uint32_t view_id,
                                 uint64_t node_id,
                                 uint32_t prop_kind,
                                 std::string_view key);
    double dong_host_get_metric(uint32_t view_id, uint64_t node_id, uint32_t metric_id);
    TsfgVec2f dong_host_measure_text(uint32_t view_id,
                                     std::string_view text,
                                     float font_size,
                                     float max_width);

    uint32_t dong_host_apply_mutations(uint32_t view_id,
                                       gen::ByteSlice mut_bytes,
                                       uint32_t mut_count,
                                       gen::ByteSlice str_bytes,
                                       uint32_t str_len,
                                       gen::ByteSlice atom_bytes,
                                       uint32_t atom_count);

    uint32_t dong_host_scene_add(uint32_t view_id,
                                 uint32_t kind,
                                 uint32_t parent_id,
                                 std::string_view name);
    void dong_host_scene_remove(uint32_t view_id, uint32_t scene_id);
    void dong_host_scene_clear(uint32_t view_id);
    uint32_t dong_host_scene_find(uint32_t view_id, std::string_view name);
    void dong_host_scene_set_f32(uint32_t view_id, uint32_t scene_id, uint32_t prop_id, float value);
    void dong_host_scene_set_color(uint32_t view_id, uint32_t scene_id, uint32_t prop_id, uint32_t rgba);
    void dong_host_scene_set_text(uint32_t view_id, uint32_t scene_id, uint32_t prop_id, std::string_view text);
    void dong_host_scene_set_bool(uint32_t view_id, uint32_t scene_id, uint32_t prop_id, bool value);

    void dong_host_direct_draw_clear(uint32_t view_id);
    uint32_t dong_host_direct_draw_quads_layered(uint32_t view_id,
                                                 int32_t layer_z,
                                                 uint32_t clip_id,
                                                 gen::ByteSlice quad_bytes,
                                                 uint32_t quad_count);
    uint32_t dong_host_flush_scratch(uint32_t view_id, gen::ByteSlice slice, uint32_t byte_len);

    void dong_host_fetch_start(uint32_t view_id, uint32_t req_id, std::string_view url);
    void dong_host_listen(uint32_t view_id,
                          uint64_t node_id,
                          std::string_view event_type,
                          uint32_t listener_id,
                          uint32_t phase_mask);
    void dong_host_unlisten(uint32_t view_id,
                            uint64_t node_id,
                            std::string_view event_type,
                            uint32_t listener_id);
    void dong_host_timer_set(uint32_t view_id, uint32_t timer_id, double delay_ms, bool repeat);
    void dong_host_timer_clear(uint32_t view_id, uint32_t timer_id);
    void dong_host_raf_request(uint32_t view_id, uint32_t raf_id);
    void dong_host_raf_cancel(uint32_t view_id, uint32_t raf_id);
    void dong_host_emit_event(uint32_t view_id, std::string_view event_name, std::string_view payload);

    static uint64_t packNodeHandle(DongNodeHandle h) noexcept {
        if (h.generation == 0u || h.index == 0u) return 0u;
        return (static_cast<uint64_t>(h.generation) << 32u) | static_cast<uint64_t>(h.index);
    }

    static DongNodeHandle unpackNodeHandle(uint64_t id) noexcept {
        if (id == 0u) return DONG_NODE_HANDLE_INVALID;
        DongNodeHandle h{};
        h.index = static_cast<uint32_t>(id & 0xFFFFFFFFu);
        h.generation = static_cast<uint32_t>(id >> 32u);
        return h;
    }

    static uint64_t packSceneHandle(DongSceneNodeHandle h) noexcept {
        if (h.generation == 0u || h.index == 0u) return 0u;
        return (static_cast<uint64_t>(h.generation) << 32u) | static_cast<uint64_t>(h.index);
    }

private:
    struct TextMeasureState;

    struct ViewEntry {
        uint32_t id = 0;
        std::string name;
        DongView* view = nullptr;
        std::unordered_map<uint32_t, DongSceneNodeHandle> scene_id_to_handle;
        std::unordered_map<uint64_t, uint32_t> handle_to_scene_id;
        std::unordered_map<uint32_t, float> scene_rotations;
        uint32_t next_scene_id = 1u;
    };

    struct ListenerEntry {
        uint64_t module_id = 0u;
        uint32_t view_id = 0;
        uint64_t node_id = 0;
        std::string event_type;
        uint32_t listener_id = 0;
        uint64_t core_listener_id = 0;
        uint8_t phase_mask = static_cast<uint8_t>(DONG_EVT_MASK_TARGET | DONG_EVT_MASK_BUBBLE);
    };

    struct TimerEntry {
        uint64_t module_id = 0u;
        uint32_t view_id = 0;
        uint32_t timer_id = 0;
        double interval_ms = 0.0;
        double fire_at_ms = 0.0;
        bool repeat = false;
        bool canceled = false;
    };

    struct RafEntry {
        uint64_t module_id = 0u;
        uint32_t view_id = 0;
        uint32_t raf_id = 0;
        bool canceled = false;
    };

    struct ActiveFetchEntry {
        uint64_t module_id = 0u;
        uint32_t local_req_id = 0u;
        uint32_t view_id = 0u;
    };

    struct PendingHotReload {
        std::string module_name;
        std::vector<uint8_t> bytes;
    };

    struct PendingFetchResult {
        uint32_t req_id = 0;
        int32_t status = 0;
        std::string body;
        std::string err;
    };

    struct ScopedActiveModule {
        std::vector<uint64_t>& stack;
        explicit ScopedActiveModule(std::vector<uint64_t>& s, uint64_t module_id) : stack(s) {
            stack.push_back(module_id);
        }
        ~ScopedActiveModule() {
            if (!stack.empty()) stack.pop_back();
        }
    };

    bool initRawEngine();
    uint64_t currentModuleId() const noexcept;
    TsfgModuleSlot* findModuleById(uint64_t module_id) noexcept;
    void ensureModuleRedirectBound(TsfgModuleSlot& slot);
    bool callLifecycleExport(TsfgModuleSlot& slot,
                             const char* export_name,
                             const TsfgVal* args,
                             uint32_t argc,
                             TsfgVal* out_val,
                             bool is_top_level);
    void initializeLoadedModule(TsfgModuleSlot& slot);
    ViewEntry* resolveView(uint32_t view_id) noexcept;
    const ViewEntry* resolveView(uint32_t view_id) const noexcept;
    DongView* resolveDongView(uint32_t view_id) noexcept;
    void recordModuleDiagnostics(const TsfgModuleSlot& slot, bool allow_clear = false);
    void flushAllModuleCmds();
    uint32_t flushDirectDrawScratch(uint32_t default_view_id, const uint8_t* data, size_t len);
    void ensureTextMeasureInitialized();
    void syncViewFontFacesForMeasure(DongView* view);
    uint8_t dispatchViewUiEvent(uint32_t view_id, const DongUiEvent& ev);
    void collectScriptTagsRecursive(DongView* view,
                                    DongNodeHandle node,
                                    std::vector<std::pair<std::string, std::string>>& out_scripts);
    std::string resolveScriptPath(const DongView* view, std::string_view rel) const;

    static uint8_t onDongViewUiEvent(void* user_data, DongView* view, const DongUiEvent* event);

    TsfgEngineHandle engine_ = nullptr;
    DongScriptEngineV2* public_handle_ = nullptr;

    std::vector<ViewEntry> views_;
    uint32_t next_view_id_ = 1u;
    std::vector<std::unique_ptr<TsfgModuleSlot>> modules_;
    uint64_t next_module_id_ = 1u;
    std::vector<uint64_t> call_module_stack_;
    TsfgModuleSlot* active_redirect_owner_ = nullptr;

    std::vector<ListenerEntry> listeners_;
    std::vector<TimerEntry> timers_;
    std::vector<RafEntry> rafs_;
    std::unordered_map<uint32_t, ActiveFetchEntry> active_fetches_;
    uint32_t next_host_fetch_id_ = 1u;
    std::vector<PendingFetchResult> completed_fetches_;
    double clock_ms_ = 0.0;

    std::vector<PendingHotReload> pending_hot_reloads_;
    uint64_t hot_reload_epoch_ = 0;

    // .tpak tracking
    bool has_tpak_pubkey_ = false;
    bool has_tpak_base_hash_ = false;
    bool tpak_mounted_ = false;
    uint8_t tpak_pubkey_[32]{};
    uint8_t tpak_base_hash_[32]{};
    uint64_t tpak_epoch_ = 0;
    uint32_t tpak_patched_count_ = 0;
    uint32_t tpak_vm_fallback_count_ = 0;

    // Allocator & callbacks
    bool has_allocator_ = false;
    DongTsfgAllocatorV2 allocator_{};
    DongHostEventCallbackV2 host_event_cb_ = nullptr;
    void* host_event_ud_ = nullptr;
    DongFetchCallbackV2 fetch_cb_ = nullptr;
    void* fetch_ud_ = nullptr;

    // Lazy HarfBuzz font/text measurement state (headless-safe, zero Vulkan)
    std::unique_ptr<TextMeasureState> text_measure_;

    // Diagnostics (sticky across flushAllModuleCmds until next top-level call or explicit clear)
    int32_t last_trap_code_ = TSFG_TRAP_NONE;
    bool has_last_trap_info_ = false;
    DongTsfgTrapInfoV2 last_trap_info_{};
    std::string last_error_;

    bool in_script_call_ = false;
};

} // namespace dong::script

struct DongScriptEngineV2 {
    dong::script::TsfgScriptEngineV2 impl;
    DongScriptEngineV2(DongView* primary_view, std::string primary_view_name)
        : impl(this, primary_view, std::move(primary_view_name)) {}
};
