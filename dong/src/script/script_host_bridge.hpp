#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dong.h"
#include "../core/dong_threading.hpp"
#include "../core/resource_loader.hpp"
#include "../dom/dom/dom_node.hpp"
#include "../dom/dom_manager.hpp"
#include "../dom/event_system.hpp"
#include "script_host_overlay.hpp"
#include "script_host_scene.hpp"
#include "tsfg_cmd_protocol.h"

namespace dong::dom {
class FocusManager;
}

namespace dong::layout {
class Engine;
}

namespace dong::render {
class OverlayDraw;
class SceneGraph;
}

namespace dong::script {

class ScriptEngine;

// Structured UI event payload passed from ScriptHostBridge -> ScriptEngine::dispatchEvent.
// Contains only plain C++ values and integer handles (never raw GC pointers).
struct DongUiEventInfo {
    uint64_t target_node_id = 0;
    uint64_t current_target_node_id = 0;
    uint64_t related_node_id = 0;
    std::string type;

    // Mouse / Pointer / Drag coordinates & button
    int32_t x = 0;
    int32_t y = 0;
    int32_t offset_x = 0;
    int32_t offset_y = 0;
    int32_t button = 0;

    // Wheel deltas
    float delta_x = 0.0f;
    float delta_y = 0.0f;

    // Keyboard & modifiers (DONG_EV_MOD_* bitflags)
    uint32_t key_code = 0;
    std::string key;
    std::string code;
    uint32_t modifiers = 0;

    // Input / Composition / Clipboard / DragData / GamepadButtonName / MediaError
    std::string input_type;
    std::string data;

    // Media & Gamepad extras
    double media_time = 0.0;
    double media_duration = 0.0;
    int32_t gamepad_id = 0;
    bool pressed = false;

    // Mutable dispatch control flags updated by script handlers if needed
    bool default_prevented = false;
    bool propagation_stopped = false;
    bool immediate_propagation_stopped = false;
};

// Engine-agnostic C++ host service layer for one EngineView.
// Maps uint64_t node IDs to DOMNodePtr, routes DOM/input/media/timer/rAF/fetch
// events to ScriptEngine by integer listener/timer/raf/fetch IDs, and exposes
// DOM/CSS/Layout/Scene/Overlay/Platform operations.
class ScriptHostBridge {
public:
    ScriptHostBridge(ScriptEngine* engine,
                     dom::Manager* dom_manager,
                     dong::layout::Engine* layout_engine,
                     dom::EventDispatcher* event_dispatcher,
                     dom::FocusManager* focus_manager = nullptr,
                     render::SceneGraph* scene_graph = nullptr);
    ~ScriptHostBridge();

    // Lifecycle
    void initialize();
    void resetForNewDOM();
    void clearScriptCallbacksForHotReload();
    void registerAsNamedView();

    // Coalesced style batching (used by executeTsfgCommandBuffer)
    void beginStyleBatch();
    void endStyleBatch();
    void flushPendingStyles() const;

    // Dirty flags consumed by EngineView::flushStyleLayoutAfterScripts()
    bool consumePendingPaintInvalidation();
    bool consumePendingLayoutInvalidation();
    bool consumePendingDialogScan();

    void setViewName(const std::string& name);
    const std::string& getViewName() const { return view_name_; }

    uint32_t getViewId() const { return view_id_; }
    void setViewId(uint32_t id) { view_id_ = id; }

    ScriptEngine* getEngine() const { return engine_; }

    // Custom host event callback (invoked by tsfg `emitHostEvent` -> `dong_host_emit_event`)
    void setHostEventCallback(dong_host_event_callback_t cb, void* user_data) {
        host_event_cb_ = cb;
        host_event_user_data_ = user_data;
    }
    void emitHostEvent(std::string_view event_name, std::string_view payload) const {
        if (!host_event_cb_) return;
        std::string ename(event_name);
        std::string pl(payload);
        host_event_cb_(ename.c_str(), pl.c_str(), host_event_user_data_);
    }

    // Sub-services
    ScriptHostScene& scene() { return scene_; }
    const ScriptHostScene& scene() const { return scene_; }
    ScriptHostOverlay& overlay();

    // Public manager pointers (direct access for EngineView & callbacks)
    ScriptEngine* engine_ = nullptr;
    dom::Manager* dom_manager_ = nullptr;
    dong::layout::Engine* layout_engine_ = nullptr;
    dom::EventDispatcher* event_dispatcher_ = nullptr;
    dom::FocusManager* focus_manager_ = nullptr;
    dong::render::OverlayDraw* overlay_draw_ = nullptr;

    std::chrono::steady_clock::time_point script_start_time_;

    // ========================================================================
    // Node ID Registry & DOM Queries
    // ========================================================================

    uint64_t getNodeIdFor(const dom::DOMNodePtr& node);
    uint64_t findNodeId(const dom::DOMNodePtr& node) const;
    dom::DOMNodePtr findNodeById(uint64_t node_id) const;
    uint64_t getDocumentNodeId();

    uint64_t getElementById(const std::string& id);
    uint64_t querySelector(uint64_t root_id, const std::string& selector);
    std::vector<uint64_t> querySelectorAll(uint64_t root_id, const std::string& selector);
    std::vector<uint64_t> getElementsByTagName(uint64_t root_id, const std::string& tag);

    uint64_t createElement(const std::string& tag);
    uint64_t createElementWithId(uint64_t client_id, std::string_view tag);
    uint64_t createTextNode(const std::string& text);
    uint64_t createTextNodeWithId(uint64_t client_id, std::string_view text);
    uint64_t cloneNodeId(uint64_t node_id, bool deep);
    void appendChild(uint64_t parent_id, uint64_t child_id);
    void insertBefore(uint64_t parent_id, uint64_t new_id, uint64_t ref_id);
    void removeNode(uint64_t node_id);
    void replaceChild(uint64_t parent_id, uint64_t new_id, uint64_t old_id);
    uint64_t getParentId(uint64_t node_id);
    uint64_t getFirstChildId(uint64_t node_id);
    uint64_t getNextSiblingId(uint64_t node_id);
    size_t liveNodeCount() const { return node_by_id_.size(); }

    // ========================================================================
    // DOM Properties, Attributes, Classes, Styles & Metrics
    // ========================================================================

    void setNodeTextContent(uint64_t node_id, std::string_view text);
    std::string getNodeTextContent(uint64_t node_id) const;

    std::string getNodeValue(uint64_t node_id) const;
    void setNodeValue(uint64_t node_id, std::string_view value);
    bool getNodeChecked(uint64_t node_id) const;
    void setNodeChecked(uint64_t node_id, bool checked);
    bool getNodeDisabled(uint64_t node_id) const;
    void setNodeDisabled(uint64_t node_id, bool disabled);

    std::string getNodeAttribute(uint64_t node_id, std::string_view name) const;
    bool hasNodeAttribute(uint64_t node_id, std::string_view name) const;
    void setNodeAttribute(uint64_t node_id, std::string_view name, std::string_view value);
    void removeNodeAttribute(uint64_t node_id, std::string_view name);
    void setNodeInnerHTML(uint64_t node_id, std::string_view html);

    void classAdd(uint64_t node_id, std::string_view cls);
    void classRemove(uint64_t node_id, std::string_view cls);
    bool classToggle(uint64_t node_id, std::string_view cls);
    bool classContains(uint64_t node_id, std::string_view cls) const;

    void styleSet(uint64_t node_id, std::string_view prop, std::string_view value);
    std::string styleGet(uint64_t node_id, std::string_view prop) const;
    std::string computedStyleGet(uint64_t node_id, std::string_view prop) const;

    // Unified getters for tsfg Channel-1 host callbacks (tsfg_cmd_protocol.h enums).
    std::string getStringProp(uint64_t node_id, uint32_t prop_kind, std::string_view key) const;
    bool getBoolProp(uint64_t node_id, uint32_t prop_kind, std::string_view key) const;
    double getMetric(uint64_t node_id, uint32_t metric_id) const;

    double getScrollTop(uint64_t node_id) const;
    void setScrollTop(uint64_t node_id, double value);
    double getScrollLeft(uint64_t node_id) const;
    void setScrollLeft(uint64_t node_id, double value);

    void focusNode(uint64_t node_id);
    void blurNode(uint64_t node_id);
    void clickNode(uint64_t node_id);
    bool matchesSelector(uint64_t node_id, const std::string& selector) const;
    uint64_t closestSelector(uint64_t node_id, const std::string& selector);

    void dialogShow(uint64_t node_id);
    void dialogShowModal(uint64_t node_id);
    void dialogClose(uint64_t node_id, const std::string& return_value = "");
    std::string dialogReturnValue(uint64_t node_id) const;
    bool dialogOpen(uint64_t node_id) const;

    // ========================================================================
    // Event Listener Registry & Dispatch (EngineView -> ScriptEngine)
    // ========================================================================

    void addEventListener(uint64_t node_id, const std::string& type, uint32_t listener_id);
    void removeEventListener(uint64_t node_id, const std::string& type, uint32_t listener_id);
    bool hasEventListeners(uint64_t node_id, const char* type) const;

    // Dispatch structured event info (optionally bubbling up DOM parent chain).
    void dispatchEvent(uint64_t target_node_id, DongUiEventInfo& info, bool bubbles = true);

    // EngineView event dispatch entrypoints
    void dispatchMouseEvent(uint64_t node_id, const char* type, int32_t x, int32_t y,
                            int32_t button, bool is_trusted, uint64_t related_node_id = 0);
    void dispatchKeyEvent(uint64_t node_id, const char* type, uint32_t key_code,
                          bool is_trusted, bool repeat = false,
                          bool alt_key = false, bool ctrl_key = false,
                          bool shift_key = false, bool meta_key = false,
                          const char* key = nullptr, const char* code = nullptr);
    void dispatchSimpleEvent(uint64_t node_id, const char* type);
    void dispatchMediaEvent(uint64_t node_id, const char* type,
                            double current_time, double duration,
                            const char* message = nullptr);
    bool dispatchBeforeInputEvent(uint64_t node_id, const char* input_type,
                                  const char* data = nullptr);
    void dispatchInputEvent(uint64_t node_id, const char* input_type,
                            const char* data = nullptr);
    void dispatchCompositionEvent(uint64_t node_id, const char* type, const char* data);
    void dispatchClipboardEvent(uint64_t node_id, const char* type, const char* data = nullptr);
    void dispatchFocusEvent(uint64_t node_id, const char* type, uint64_t related_node_id);
    void dispatchDragDropEvent(uint64_t node_id, const char* type, int32_t x, int32_t y,
                               const std::string& data_transfer, bool is_trusted);
    bool dispatchGamepadButtonEvent(uint64_t node_id, int32_t gamepad_id,
                                    int32_t button, bool pressed,
                                    const char* button_name);
    bool dispatchGamepadCancelEvent(uint64_t node_id);

    // ========================================================================
    // Timers, Animation Frames & Async Fetch
    // ========================================================================

    void setTimer(uint32_t timer_id, double delay_ms, bool repeat);
    void clearTimer(uint32_t timer_id);
    void tickTimers(double current_time_sec);

    void requestAnimationFrame(uint32_t raf_id);
    void cancelAnimationFrame(uint32_t raf_id);
    void tickAnimationFrames(double timestamp_ms);

    using AsyncFetchHandler = bool (*)(uint32_t view_id,
                                       uint32_t req_id,
                                       const char* url,
                                       size_t url_len,
                                       void* user_data);
    static void setGlobalAsyncFetchHandler(AsyncFetchHandler handler, void* user_data);

    void startFetch(uint32_t req_id, const std::string& url);
    void abortFetch(uint32_t req_id);
    bool completeAsyncFetch(uint32_t req_id,
                            int32_t status_code,
                            const char* body,
                            size_t body_len,
                            const char* error_msg = nullptr);
    void processFetches();
    void resetFetches();

    // ========================================================================
    // Scene & Overlay Convenience Wrappers
    // ========================================================================

    uint32_t sceneAddNode(uint32_t kind, uint32_t parent_id, std::string_view name);
    void sceneRemove(uint32_t id);
    void sceneSet(uint32_t id, const std::string& prop, const std::string& value);
    int32_t sceneFind(std::string_view name) const;
    void sceneOn(uint32_t id, const std::string& type, uint32_t listener_id);
    void sceneClear();
    uint32_t sceneCount() const;

    void clearOverlay();

private:
    struct NodeIdEntry {
        uint64_t id = 0;
        dom::DOMNodeWeakPtr weak;
    };

    struct ListenerEntry {
        uint32_t listener_id = 0;
        uint32_t module_id = 0;
    };

    struct PendingStyleNode {
        dom::DOMNodeWeakPtr node;
        bool subtree = false;
    };

    struct TimerEntry {
        uint32_t id = 0;
        uint32_t module_id = 0;
        double fire_at_sec = 0.0;
        double interval_sec = -1.0; // < 0 means one-shot
        bool cancelled = false;
    };

    struct RafEntry {
        uint32_t raf_id = 0;
        uint32_t module_id = 0;
    };

    struct PendingFetchRecord {
        uint32_t local_req_id = 0;
        uint32_t module_id = 0;
        uint32_t host_req_id = 0;
    };

    struct FetchCompletion {
        uint32_t req_id = 0;
        uint32_t module_id = 0;
        dong::ResourceLoadResult result;
    };

    struct FetchSharedState {
        dong::Mutex mutex;
        bool alive = true;
        std::unordered_map<uint32_t, PendingFetchRecord> pending_by_host_req_id;
        std::unordered_map<uint64_t, uint32_t> host_req_id_by_mod_key;
        std::vector<FetchCompletion> completions;
    };

    void ensureRegistered();
    uint32_t currentModuleId() const;
    double elapsedTimeSec() const;
    void registerNodeId(uint64_t id, const dom::DOMNodePtr& node);
    void registerNodeTree(const dom::DOMNodePtr& node);
    void releaseNodeId(uint64_t node_id);
    void releaseNodeTree(const dom::DOMNodePtr& node);
    dom::DOMNodePtr resolveNode(uint64_t node_id, const char* op) const;
    void markNodeTreeDirty(const dom::DOMNodePtr& node);
    void markNodeTreeDirtyRecursive(const dom::DOMNodePtr& node);
    void queueStyleUpdate(const dom::DOMNodePtr& node, bool subtree, bool layout_dirty);
    void ensureLayoutFresh() const;

    void ensureEventBridgeForNode(const dom::DOMNodePtr& node,
                                  const std::string& norm_type,
                                  uint64_t node_id);
    void removeAllEventBridges();
    void dispatchToNodeListeners(uint64_t current_node_id,
                                 const std::string& norm_type,
                                 DongUiEventInfo& info);
    void handleDomBridgeEvent(uint64_t bridge_node_id,
                              const std::string& norm_type,
                              dom::Event& dom_event);

    uint32_t view_id_ = 0;
    uint32_t async_fetch_view_id_ = 0;
    std::string view_name_;

    // Node ID bidirectional maps (weak_ptr guards against ABA address reuse)
    std::unordered_map<uint64_t, dom::DOMNodePtr> node_by_id_;
    std::unordered_map<const dom::DOMNode*, NodeIdEntry> id_by_node_ptr_;
    uint64_t next_node_id_ = 1;

    // Style coalescing batch state
    uint32_t style_batch_depth_ = 0;
    mutable std::vector<PendingStyleNode> pending_style_nodes_;
    mutable std::unordered_map<const dom::DOMNode*, size_t> pending_style_index_;
    mutable bool pending_paint_invalidation_ = false;
    mutable bool pending_layout_invalidation_ = false;
    mutable bool pending_dialog_scan_ = false;

    // Listener registry: node_id -> (normalized_event_type -> ordered ListenerEntry)
    std::unordered_map<uint64_t, std::unordered_map<std::string, std::vector<ListenerEntry>>> listeners_;

    // Track C++ EventDispatcher bridge IDs: raw DOMNode* -> (norm_type -> bridge_id)
    struct BridgeRecord {
        dom::DOMNodeWeakPtr node;
        std::string dispatcher_type;
        uint64_t bridge_id = 0;
    };
    std::unordered_map<void*, std::unordered_map<std::string, BridgeRecord>> event_bridges_;

    // Timers & rAF (keyed by (module_id, local_id) to prevent multi-module ID collisions)
    std::map<uint64_t, TimerEntry> timers_;
    double last_tick_time_sec_ = 0.0;
    std::vector<RafEntry> raf_queue_;

    // Thread-safe async fetch queue (shared_ptr protects detached HTTP worker threads)
    std::shared_ptr<FetchSharedState> fetch_state_;

    // Sub-services
    ScriptHostScene scene_;
    ScriptHostOverlay overlay_;

    // Host custom event callback
    dong_host_event_callback_t host_event_cb_ = nullptr;
    void* host_event_user_data_ = nullptr;
};

using ScriptHostBridgePtr = std::unique_ptr<ScriptHostBridge>;

} // namespace dong::script
