#pragma once

#include "engine_view.hpp"
#include "context.hpp"
#include "devtools_inspector.hpp"
#include "dong_context.hpp"

#include "../dom/dom_manager.hpp"
#include "../dom/style_engine.hpp"
#include "../dom/event_system.hpp"
#include "../dom/focus_manager.hpp"
#include "../dom/input_element.hpp"
#include "../dom/select_element.hpp"
#include "../dom/selection.hpp"
#include "../dom/drag_manager.hpp"
#include "../animation/animation_controller.hpp"
#include "../layout/layout_engine.hpp"

#include "../render/render_surface.hpp"
#include "../render/painter.hpp"
#include "../render/gpu_ir.hpp"
#include "../render/drawlist_emitter.hpp"
#include "../render/text_shaper.hpp"
#include "../render/overlay_draw.hpp"
#include "../render/scene_graph.hpp"
#include "../script/script_engine.hpp"
#include "../script/script_host_bridge.hpp"
#include "../devtools/devtools_overlay.hpp"
#include "../world/world_text.hpp"
#include "../world/decal.hpp"
#include "../world/world_overlay.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dong {

inline std::string toLowerTrim(std::string s) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

inline std::string toPx(float v) {
    int iv = static_cast<int>(std::round(v));
    if (iv < 1) iv = 1;
    return std::to_string(iv) + "px";
}

inline bool hasUriSchemePrefix(const std::string& p) {
    const size_t pos = p.find("://");
    if (pos == std::string::npos || pos == 0) {
        return p.rfind("data:", 0) == 0;
    }
    for (size_t i = 0; i < pos; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        if (!(std::isalnum(c) || c == '+' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

inline bool isAbsolutePath(const std::string& p) {
    if (hasUriSchemePrefix(p)) {
        return true;
    }
    if (p.size() >= 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':') {
        return true;
    }
    if (!p.empty() && (p[0] == '/' || p[0] == '\\')) {
        return true;
    }
    return false;
}

inline std::string joinResourcePath(const std::string& root, const std::string& rel) {
    if (rel.empty() || root.empty() || isAbsolutePath(rel)) {
        return rel;
    }
    // Preserve `<scheme>://` prefix (e.g. Godot `res://` or `user://`) so `std::filesystem::path::lexically_normal()`
    // never collapses `res://ui` into `res:/ui`.
    const size_t scheme_pos = root.find("://");
    if (scheme_pos != std::string::npos && hasUriSchemePrefix(root)) {
        const std::string scheme = root.substr(0, scheme_pos + 3);
        const std::string tail = root.substr(scheme_pos + 3);
        try {
            namespace fs = std::filesystem;
            std::string norm = (fs::path(tail) / fs::path(rel)).lexically_normal().generic_string();
            while (!norm.empty() && norm.front() == '/') norm.erase(norm.begin());
            if (norm == ".") norm.clear();
            return scheme + norm;
        } catch (...) {
            std::string out = root;
            if (!out.empty() && out.back() != '/') out += '/';
            return out + rel;
        }
    }
    try {
        namespace fs = std::filesystem;
        return (fs::path(root) / fs::path(rel)).lexically_normal().string();
    } catch (...) {
        return rel;
    }
}

// --- P0-6 S1: Invalidation tracking ---
enum class InvalidationKind : uint8_t {
    Style,      // color, opacity, visibility change - no layout needed
    Layout,     // width, height, margin, display - needs layout
    Paint,      // background, border-color, box-shadow, scroll, caret - only repaint
    Geometry,   // hit-test rect change
    Full,       // entire view (e.g. resize, initial load)
};

struct Invalidation {
    InvalidationKind kind;
    // Source node - nullptr means entire view
    // Not stored as DOMNodePtr to avoid reference cycle; just for tracking
    const void* source_node = nullptr;
    const char* reason = nullptr;  // debug string literal (not owned)
};

struct EngineView::Impl {
    std::shared_ptr<DongContext> shared_context;
    dong::Context ctx;

    uint32_t width = 960;
    uint32_t height = 540;
    std::string html;
    std::string resource_root;
    std::string cached_cursor;
    std::string view_name;

    std::unique_ptr<dom::Manager> dom_manager;
    std::unique_ptr<layout::Engine> layout_engine;
    std::unique_ptr<render::RenderSurface> render_surface;
    std::unique_ptr<render::Painter> painter;

    std::unique_ptr<dom::EventDispatcher> event_dispatcher;
    std::unique_ptr<dom::FocusManager> focus_manager;
    std::unique_ptr<drag::DragManager> drag_manager;
    std::shared_ptr<script::ScriptEngine> owned_script_engine;  // shared across sharing views
    script::ScriptEngine* script_engine = nullptr;              // always valid
    render::SceneGraph scene_graph_;
    std::unique_ptr<script::ScriptHostBridge> script_bridge;
    render::OverlayDraw overlay_draw;
    animation::AnimationController animation_controller;
    render::DrawListEmitter drawlist_emitter_;
    std::shared_ptr<world::WorldTextManager> world_text_mgr =
        std::make_shared<world::WorldTextManager>();
    std::shared_ptr<world::DecalManager> decal_mgr =
        std::make_shared<world::DecalManager>();
    std::shared_ptr<world::WorldOverlayManager> world_overlay_mgr =
        std::make_shared<world::WorldOverlayManager>();

    // Live-reload tracking for `.tbc` tsfg modules (DONG_LIVE_RELOAD=1 / DONG_HOT_RELOAD=1).
    struct WatchedTsfgModule {
        std::string disk_tbc_path;
        std::filesystem::file_time_type last_mtime{};
        bool has_mtime = false;
    };
    std::vector<WatchedTsfgModule> watched_tsfg_modules_;
    std::chrono::steady_clock::time_point last_live_reload_poll_{};

    // P1-3: DevTools overlay
    devtools::DevToolsOverlay devtools_overlay;
    devtools::FrameTimingSnapshot last_devtools_timing_{};

    const dong_plugin_vtable_t* plugin = nullptr;
    void* plugin_user = nullptr;

    struct VideoState {
        dom::DOMNodePtr node;
        dong_video_player_t* player = nullptr;

        std::string src;
        std::string frame_key;

        dong_video_metadata_t meta{};
        bool meta_ready = false;
        bool loadeddata_sent = false;

        bool preload = true;
        bool autoplay = false;
        bool loop = false;
        bool controls = false;

        bool playing = false;
        bool ended = false;
        bool errored = false;

        double wall_clock_start = 0.0;
        double video_time_start = 0.0;
        double current_pts = 0.0;

        dong_video_pixel_format_t frame_format = DONG_VIDEO_PIXEL_FORMAT_RGBA8;
        const uint8_t* plane_data[3] = {nullptr, nullptr, nullptr};
        uint32_t plane_stride[3] = {0, 0, 0};
        std::vector<uint8_t> owned_frame;

        uint32_t frame_w = 0;
        uint32_t frame_h = 0;
        uint32_t frame_stride = 0;
        bool has_frame = false;
        bool needs_upload = false;

        double last_timeupdate_pts = 0.0;
        double last_resync_wall = 0.0;
        double last_debug_log_pts = 0.0;
        double last_debug_pull_wall = 0.0;
        double last_debug_state_wall = 0.0;
        int debug_frames_logged = 0;
    };
    std::unordered_map<void*, VideoState> video_states;

    std::unique_ptr<render::GPUCommandList> cached_cmd_list;

    void* external_gpu_device = nullptr;
    void* external_window = nullptr;

    bool use_gpu = false;
    bool commands_dirty_ = true;
    std::vector<Invalidation> pending_invalidations_;
    std::vector<dom::DOMNodeWeakPtr> dirty_nodes_;
    bool dirty_nodes_full_ = true;
    bool has_dialog_elements_ = false;
    bool dialog_scan_needed_ = true;
    bool has_smooth_scroll_ = false;
    bool smooth_scroll_scan_needed_ = false;
    uint32_t invalidation_count_this_tick_ = 0;
    uint32_t full_repaint_count_ = 0;
    uint32_t paint_only_tick_count_ = 0;
    uint32_t layout_skip_count_ = 0;
    bool script_bridge_initialized = false;

    // Top-layer: modal dialogs rendered above everything
    std::vector<dom::DOMNodePtr> top_layer;

    // Selection for contenteditable
    std::unique_ptr<dom::Selection> selection;

    // ContentEditable drag selection state
    bool ce_drag_active_ = false;
    dom::DOMNodePtr ce_drag_editable_root_;

    // Input/textarea drag selection state
    bool input_drag_active_ = false;
    dom::DOMNodePtr input_drag_node_;
    size_t input_drag_anchor_ = 0;

    // Caret blink state
    double caret_blink_time_ = 0.0;
    bool caret_visible_ = true;
    static constexpr double CARET_BLINK_INTERVAL = 0.5;

    // Double-click detection
    int click_count_ = 0;
    double last_click_time_ = 0.0;
    int32_t last_click_x_ = 0;
    int32_t last_click_y_ = 0;
    static constexpr double DOUBLE_CLICK_TIME = 0.4;
    static constexpr int32_t DOUBLE_CLICK_DIST = 5;

    // Text shaper for hit testing (independent of painter's shaper)
    render::TextShaper text_shaper_hit_;

    bool video_dom_scanned = false;
    bool video_dom_has_any = false;
    double last_wall_time_sec = 0.0;
    double prev_tick_time_ = 0.0;
    double last_delta_time_sec_ = 0.016;

    // Text renderer mode (Auto / MSDF / Slug)
    render::TextRendererMode text_renderer_mode = render::TextRendererMode::Auto;

    int32_t last_mouse_x = 0;
    int32_t last_mouse_y = 0;

    // Modifier keys
    bool mod_ctrl = false;
    bool mod_shift = false;
    bool mod_alt = false;
    bool mod_meta = false;

    // Track pressed keys for KeyboardEvent.repeat detection
    std::unordered_set<uint32_t> pressed_keys;

    dom::DOMNodePtr hovered_element;
    dom::DOMNodePtr active_element;
    dom::DOMNodePtr drop_target;
    dom::DOMNodePtr open_select_element;

    struct TextareaResizeState {
        bool active = false;
        dom::DOMNodePtr node;
        int32_t start_mouse_x = 0;
        int32_t start_mouse_y = 0;
        float start_width = 0.0f;
        float start_height = 0.0f;
        dom::CSSResize mode = dom::CSSResize::None;
    };
    TextareaResizeState textarea_resize;

    dom::DOMNodePtr native_tooltip_node;
    dom::DOMNodePtr native_tooltip_target;
    std::string current_fragment;

    // Cached DOM display list: reused when only overlay changes (skip-if-clean).
    std::vector<render::DisplayItem> cached_dom_display_items_;
    bool dom_display_list_valid_ = false;
    bool scene_mode_active_ = false;
    bool commands_regenerated_this_tick_ = false;
    bool video_uploaded_this_tick_ = false;
    uint32_t idle_frame_count_ = 0;

    static constexpr float kSelectOptionHeight = dom::kSelectOptionHeight;

    // ---- Core lifecycle, invalidation & tick (engine_view.cpp) ----
    Impl(uint32_t w, uint32_t h,
         std::shared_ptr<script::ScriptEngine> shared_se_owner,
         script::ScriptEngine* shared_se_raw,
         std::shared_ptr<DongContext> ctx_in);
    ~Impl();

    void initCommon();
    void ensureScriptBridgeInitialized();
    void invalidate(InvalidationKind kind, const dom::DOMNodePtr& source = nullptr, const char* reason = nullptr);
    void markNeedsRepaint();
    bool isPaintOnlyInvalidation() const;
    bool isNodeDirty(const void* node_ptr) const;
    void syncPainterEditingState(bool include_caret_visible);
    void prewarmVisibleTextCache();

    bool loadHTML(const char* html_content);
    void resize(uint32_t new_width, uint32_t new_height);
    bool setGPU(void* device, void* window);
    void setCurrentFragment(const std::string& fragment);

    double tickUpdateWallTimeSec();
    void tickAdvanceSmoothScroll(double current_time);
    void tickComputeStylesIfNeeded();
    void tickAdvanceAnimations(double current_time);
    void dispatchAnimationDomEvent(const dom::DOMNodePtr& node, const std::string& event_name);
    void tickComputeLayoutIfNeeded();
    void tickSyncDialogTopLayer();
    void appendSceneAndOverlay(render::OverlayDraw& overlay);
    void tickGenerateCommandsIfNeeded(bool force_headless_emit = false);
    void tickExecuteGPUCommandsIfReady();
    bool tick();

    // ---- DevTools diagnostics & live inspector (engine_view.cpp + devtools_inspector.cpp) ----
    void ensureDomReadyForInspection();
    void getDevtoolsStats(dong_devtools_frame_stats_t& out_stats) const;
    uint64_t hitTestNodeId(int32_t x, int32_t y);
    bool inspectNodeJson(uint64_t node_id, std::string& out_json);
    bool devtoolsSetInlineStyle(uint64_t node_id, const char* prop, const char* value);

    // ---- Media / video controller (media_controller.cpp) ----
    void setPlugin(const dong_plugin_vtable_t* new_plugin, void* new_plugin_user);
    bool videoCapable() const;
    void clearVideoStates();
    void closeVideo(VideoState& vs);
    void dispatchMediaEvent(VideoState& vs, const char* type_name);
    void dispatchMediaError(VideoState& vs, const char* message);
    void toggleVideoPlayPause(VideoState& vs, double wall_time_sec);
    void updateVideoFrameFromDecoded(VideoState& vs, const dong_video_frame_t& f, bool copy_frame);
    void updateVideoPlayback(VideoState& vs, double wall_time_sec);
    bool uploadPendingVideoFrames();
    void syncVideoElements(double wall_time_sec, bool dom_tree_dirty);
    void tickSyncVideos(double current_time);
    void tickUploadVideoFramesIfNeeded();

    // ---- Script loading, tasks & live reloader (live_reloader.cpp) ----
    void loadDocumentTsfgScripts();
    void pollLiveReloadTsfgModules();
    void tickProcessScriptTasks();
    void flushStyleLayoutAfterScripts();
    bool loadTsfgModule(const char* module_path, const char* aot_path = nullptr);
    bool loadTsfgBytecode(const char* module_name, const uint8_t* bytecode_ptr, size_t bytecode_len);
    bool callTsfg(const char* export_name,
                  const dong_script_arg_t* args,
                  uint32_t argc,
                  int64_t* out_i64_result);
    uint64_t getGcAllocCount() const;
    int32_t getLastTsfgTrap() const;
    bool getLastTsfgTrapInfo(dong_tsfg_trap_info_t& out_info) const;
    std::string getLastTsfgError() const;
    std::string exportTsfgProfileJson() const;
    bool setTsfgTpakPublicKey(const uint8_t* pubkey32);
    bool setTsfgTpakBaseHash(const uint8_t* base_hash32);
    bool mountTsfgTpak(const uint8_t* tpak_ptr, size_t tpak_len, uint64_t* out_epoch);
    bool mountTsfgTpakFile(const char* tpak_path, uint64_t* out_epoch);
    bool rollbackTsfgTpak(uint64_t* out_epoch);
    bool getTsfgTpakStatus(dong_tsfg_tpak_status_t& out_status) const;
    bool hasPendingTsfgHotReload() const;
    bool commitPendingTsfgHotReload(dong_tsfg_hot_reload_stats_t* out_stats);
    bool discardPendingTsfgHotReload();
    bool setTsfgAllocator(const dong_tsfg_allocator_t* allocator);

    // ---- Input, hover, select, tooltip, IME & gamepad controller (input_controller.cpp) ----
    void resetCaretBlink();
    void tickUpdateCaretBlink(double current_time);
    void applyDocumentAutofocus();
    const char* getCursorAt(int32_t x, int32_t y);
    float measureTextWidthHit(const std::string& text, const dom::ComputedStyle& style, float font_size);
    float getInputLineHeight(const dom::ComputedStyle& style, float font_size);
    size_t binarySearchCharInLine(const std::string& line, float click_x,
                                  const dom::ComputedStyle& style, float font_size);
    size_t hitTestInputCharOffset(const dom::DOMNodePtr& node, int32_t mouse_x, int32_t mouse_y);

    dom::DOMNodePtr hitElementAt(int32_t x, int32_t y);
    static void setHoverChain(const dom::DOMNodePtr& node, bool v);
    static void setActiveChain(const dom::DOMNodePtr& node, bool v);
    void hideNativeTooltip();
    dom::DOMNodePtr ensureNativeTooltipNode();
    void updateNativeTooltip(const dom::DOMNodePtr& hit, int32_t x, int32_t y);
    bool updateTextareaResizeDrag(int32_t x, int32_t y);
    bool beginTextareaResize(int32_t button);
    bool endTextareaResize(int32_t button, bool pressed);
    void updateHoverState(int32_t x, int32_t y);
    void setActiveElement(const dom::DOMNodePtr& hit);
    void clearActiveElement();

    void dispatchMouseEvent(const char* type, int32_t x, int32_t y, int32_t button);
    void dispatchDragStartEvent(const dom::DOMNodePtr& source, int32_t x, int32_t y);
    void dispatchDragEvent(const dom::DOMNodePtr& source, int32_t x, int32_t y);
    void dispatchDragEndEvent(const dom::DOMNodePtr& source, int32_t x, int32_t y);
    void dispatchDropEvent(const dom::DOMNodePtr& target, int32_t x, int32_t y);
    void dispatchKeyEvent(const char* type, uint32_t key_code);
    void updateModifierState(uint32_t key_code, bool pressed);
    void dispatchClipboardEventIfNeeded(uint32_t key_code);
    uint64_t ensureNodeIdForScript(const dom::DOMNodePtr& node);
    void dispatchSimpleEventForNode(const dom::DOMNodePtr& node, const char* type);

    void sendMouseMove(int32_t x, int32_t y);
    void updateOpenSelectHover(int32_t x, int32_t y);
    bool handleOpenSelectMouseDown(int32_t x, int32_t y, int32_t button);
    void sendMouseButton(int32_t button, bool pressed);
    void sendMouseWheel(float delta_x, float delta_y);
    void sendKey(uint32_t key_code, bool pressed);
    void sendText(const char* text);
    void sendTextEditing(const char* text, int32_t cursor, int32_t selection_length);

    bool focusNav(int dir);
    bool sendGamepadButton(int32_t gamepad_id, int button, bool pressed);

    void collectFocusableCandidates(const dom::DOMNodePtr& node,
                                    std::vector<dom::DOMNodePtr>& out);
    bool dispatchGamepadButtonEvent(int32_t gamepad_id, int button, bool pressed);
    bool clickFocusedElement();
    bool handleGamepadCancel();
    void dispatchCompositionEvent(const dom::DOMNodePtr& node,
                                  const char* type, const char* data);
    void dispatchInputEventForNode(const dom::DOMNodePtr& node,
                                   const char* input_type, const char* data);
    bool dispatchBeforeInputForNode(const dom::DOMNodePtr& node,
                                    const char* input_type, const char* data);
    void beginComposition(const dom::DOMNodePtr& focused,
                          dom::InputElementState* state,
                          const char* text);
    void continueComposition(const dom::DOMNodePtr& focused,
                             dom::InputElementState* state,
                             const char* text);
    void finishComposition(const dom::DOMNodePtr& focused,
                           dom::InputElementState* state);
};

} // namespace dong
