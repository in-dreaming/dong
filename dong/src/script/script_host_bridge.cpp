#include "script_host_bridge.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <sstream>
#if !defined(__wasm__)
#include <thread>
#endif
#include <unordered_set>

#include "../core/log.h"
#include "../dom/css/style_engine.hpp"
#include "../dom/dialog_element.hpp"
#include "../dom/focus_manager.hpp"
#include "../dom/input_element.hpp"
#include "../dom/select_element.hpp"
#include "../layout/layout_engine.hpp"
#include "script_engine.hpp"

namespace dong::script {
namespace {

ScriptHostBridge::AsyncFetchHandler g_async_fetch_handler = nullptr;
void* g_async_fetch_user_data = nullptr;

std::atomic<uint32_t> g_next_async_fetch_view_id{1u};
std::atomic<uint32_t> g_next_global_fetch_req_id{1u};

uint32_t allocateNonZeroU32(std::atomic<uint32_t>& counter) {
    uint32_t v = counter.fetch_add(1u, std::memory_order_relaxed);
    while (v == 0u) {
        v = counter.fetch_add(1u, std::memory_order_relaxed);
    }
    return v;
}

std::string normalizeEventType(std::string_view type) {
    std::string out;
    out.reserve(type.size());
    for (char c : type) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string toDispatcherEventType(const std::string& norm_type) {
    if (norm_type == "domcontentloaded") {
        return "DOMContentLoaded";
    }
    return norm_type;
}

bool eventBubblesByDefault(const std::string& norm_type) {
    if (norm_type == "focus" || norm_type == "blur" ||
        norm_type == "mouseenter" || norm_type == "mouseleave" ||
        norm_type == "pointerenter" || norm_type == "pointerleave" ||
        norm_type == "scroll" || norm_type == "load" || norm_type == "resize" ||
        norm_type == "play" || norm_type == "pause" || norm_type == "ended" ||
        norm_type == "timeupdate" || norm_type == "loadedmetadata" ||
        norm_type == "error") {
        return false;
    }
    return true;
}

std::string camelToCss(std::string_view property) {
    std::string css;
    css.reserve(property.size() * 2);
    for (char c : property) {
        if (std::isupper(static_cast<unsigned char>(c))) {
            css.push_back('-');
            css.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else {
            css.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return css;
}

std::string toCssPropName(std::string_view prop) {
    if (prop.find('-') != std::string_view::npos) {
        return std::string(prop);
    }
    return camelToCss(prop);
}

std::string getComputedStyleValue(const dom::ComputedStyle& style, const std::string& css_prop) {
    if (css_prop == "display") return dong::dom::toString(style.display);
    if (css_prop == "color") return style.color;
    if (css_prop == "background-color") return style.background_color;
    if (css_prop == "font-size") return std::to_string(style.font_size);
    if (css_prop == "font-weight") return dong::dom::toString(style.font_weight);
    if (css_prop == "text-align") return dong::dom::toString(style.text_align);
    if (css_prop == "position") return dong::dom::toString(style.position);
    if (css_prop == "opacity") return std::to_string(style.opacity);
    if (css_prop == "border-radius") return std::to_string(style.border_radius);
    if (css_prop == "border-width") return std::to_string(style.border_width);
    if (css_prop == "border-color") return style.border_color;
    return "";
}

std::string formatCssLengthPx(float value) {
    if (std::fabs(value - std::round(value)) < 0.001f) {
        return std::to_string(static_cast<int>(std::round(value))) + "px";
    }
    std::ostringstream oss;
    oss << value << "px";
    return oss.str();
}

std::string getStyleValueForNode(const dom::DOMNodePtr& node, const std::string& css_prop) {
    if (!node) return "";
    std::string inline_value = node->getInlineStyleProperty(css_prop);
    if (!inline_value.empty()) {
        return inline_value;
    }
    const auto& style = node->getComputedStyle();
    if (css_prop == "padding") {
        return formatCssLengthPx(style.padding_top.resolvePixels(0.0f, 16.0f, 800.0f, 600.0f));
    }
    if (css_prop == "border-width") {
        const float width = style.border_top_width >= 0.0f ? style.border_top_width : style.border_width;
        return formatCssLengthPx(width);
    }
    return getComputedStyleValue(style, css_prop);
}

void collectElementsByTagName(const dom::DOMNodePtr& node,
                              const std::string& tag,
                              std::vector<dom::DOMNodePtr>& out) {
    if (!node) return;
    if (node->getTagName() == tag) {
        out.push_back(node);
    }
    for (const auto& child : node->getChildren()) {
        collectElementsByTagName(child, tag, out);
    }
}

bool subtreeContainsDialog(const dom::DOMNodePtr& node) {
    if (!node) return false;
    if (node->getTagName() == "dialog") return true;
    for (const auto& child : node->getChildren()) {
        if (subtreeContainsDialog(child)) return true;
    }
    return false;
}

std::string normalizeFetchUrl(const std::string& url) {
    if (url.rfind("ui://", 0) == 0) {
        return url.substr(5);
    }
    return url;
}

void recomputeSubtreeStyles(dom::Manager* dom_manager, const dom::DOMNodePtr& node) {
    if (!dom_manager || !node) return;
    dom_manager->recomputeNodeStyle(node);
    for (const auto& child : node->getChildren()) {
        recomputeSubtreeStyles(dom_manager, child);
    }
}

inline uint64_t makeModuleKey(uint32_t module_id, uint32_t local_id) {
    return (static_cast<uint64_t>(module_id) << 32) | static_cast<uint64_t>(local_id);
}

bool isPaintOnlyCssProperty(const std::string& css_prop) {
    return css_prop == "color" ||
           css_prop == "background-color" ||
           css_prop == "background" ||
           css_prop == "opacity" ||
           css_prop == "border-color" ||
           css_prop == "border-top-color" ||
           css_prop == "border-right-color" ||
           css_prop == "border-bottom-color" ||
           css_prop == "border-left-color" ||
           css_prop == "outline-color" ||
           css_prop == "box-shadow" ||
           css_prop == "text-shadow" ||
           css_prop == "text-decoration" ||
           css_prop == "text-decoration-color" ||
           css_prop == "cursor" ||
           css_prop == "pointer-events" ||
           css_prop == "caret-color" ||
           css_prop == "visibility" ||
           css_prop == "z-index" ||
           css_prop == "transform" ||
           css_prop == "transform-origin" ||
           css_prop == "filter" ||
           css_prop == "mix-blend-mode" ||
           css_prop == "border-radius" ||
           css_prop == "border-top-left-radius" ||
           css_prop == "border-top-right-radius" ||
           css_prop == "border-bottom-right-radius" ||
           css_prop == "border-bottom-left-radius" ||
           css_prop == "will-change";
}

} // namespace

ScriptHostBridge::ScriptHostBridge(ScriptEngine* engine,
                                   dom::Manager* dom_manager,
                                   dong::layout::Engine* layout_engine,
                                   dom::EventDispatcher* event_dispatcher,
                                   dom::FocusManager* focus_manager,
                                   render::SceneGraph* scene_graph)
    : engine_(engine),
      dom_manager_(dom_manager),
      layout_engine_(layout_engine),
      event_dispatcher_(event_dispatcher),
      focus_manager_(focus_manager),
      script_start_time_(std::chrono::steady_clock::now()),
      async_fetch_view_id_(allocateNonZeroU32(g_next_async_fetch_view_id)),
      fetch_state_(std::make_shared<FetchSharedState>()),
      scene_(scene_graph) {
    ensureRegistered();
}

ScriptHostBridge::~ScriptHostBridge() {
    if (fetch_state_) {
        dong::LockGuard<dong::Mutex> lock(fetch_state_->mutex);
        fetch_state_->alive = false;
        fetch_state_->pending_by_host_req_id.clear();
        fetch_state_->host_req_id_by_mod_key.clear();
        fetch_state_->completions.clear();
    }
    scene_.reset();
    removeAllEventBridges();
    if (engine_ && view_id_ != 0) {
        engine_->unregisterView(view_id_);
        view_id_ = 0;
    }
}

void ScriptHostBridge::ensureRegistered() {
    if (engine_ && view_id_ == 0) {
        view_id_ = engine_->registerView(this, view_name_);
    }
}

uint32_t ScriptHostBridge::currentModuleId() const {
    return engine_ ? engine_->activeModuleId() : 0u;
}

void ScriptHostBridge::beginStyleBatch() {
    ++style_batch_depth_;
}

void ScriptHostBridge::endStyleBatch() {
    if (style_batch_depth_ == 0) return;
    --style_batch_depth_;
    if (style_batch_depth_ == 0) {
        flushPendingStyles();
    }
}

void ScriptHostBridge::queueStyleUpdate(const dom::DOMNodePtr& node, bool subtree, bool layout_dirty) {
    if (!node) return;
    // markStyleDirty() sets style_dirty_ on `node` (triggering full subtree recomputation in
    // computeStylesIncremental) AND propagates style_subtree_dirty_ up to ancestors.
    node->markStyleDirty();
    node->markPaintDirty();
    pending_paint_invalidation_ = true;
    if (layout_dirty) {
        node->markLayoutDirty();
        pending_layout_invalidation_ = true;
    }

    if (style_batch_depth_ > 0) {
        const dom::DOMNode* raw = node.get();
        auto it = pending_style_index_.find(raw);
        if (it != pending_style_index_.end()) {
            if (subtree) {
                pending_style_nodes_[it->second].subtree = true;
            }
            pending_style_nodes_[it->second].node = node;
        } else {
            pending_style_index_.emplace(raw, pending_style_nodes_.size());
            pending_style_nodes_.push_back(PendingStyleNode{node, subtree});
        }
        return;
    }

    if (dom_manager_) {
        if (subtree) {
            recomputeSubtreeStyles(dom_manager_, node);
        } else {
            dom_manager_->recomputeNodeStyle(node);
        }
    }
}

void ScriptHostBridge::flushPendingStyles() const {
    if (pending_style_nodes_.empty()) {
        return;
    }

    std::vector<PendingStyleNode> queued;
    queued.swap(pending_style_nodes_);
    pending_style_index_.clear();

    if (!dom_manager_) {
        return;
    }

    if (auto root = dom_manager_->getRoot()) {
        if (auto* se = dom_manager_->getStyleEngine()) {
            if (root->isStyleDirty() || root->isStyleSubtreeDirty()) {
                se->computeStylesIncremental(root);
                root->clearStyleDirtyRecursive();
            }
        }
    }

    // Also flush any detached nodes (e.g. newly created elements not yet appended to root).
    for (const auto& entry : queued) {
        auto node = entry.node.lock();
        if (!node) continue;
        if (!node->isStyleDirty() && !node->isStyleSubtreeDirty()) continue;
        if (entry.subtree) {
            recomputeSubtreeStyles(dom_manager_, node);
        } else {
            dom_manager_->recomputeNodeStyle(node);
        }
        node->clearStyleDirtyRecursive();
    }
}

bool ScriptHostBridge::consumePendingPaintInvalidation() {
    const bool v = pending_paint_invalidation_;
    pending_paint_invalidation_ = false;
    return v;
}

bool ScriptHostBridge::consumePendingLayoutInvalidation() {
    const bool v = pending_layout_invalidation_;
    pending_layout_invalidation_ = false;
    return v;
}

bool ScriptHostBridge::consumePendingDialogScan() {
    const bool v = pending_dialog_scan_;
    pending_dialog_scan_ = false;
    return v;
}

void ScriptHostBridge::initialize() {
    ensureRegistered();
    overlay_.setTarget(overlay_draw_);
    DONG_LOG_INFO("[ScriptHostBridge] initialize view_id=%u name=%s",
                  view_id_, view_name_.c_str());
}

void ScriptHostBridge::resetForNewDOM() {
    scene_.reset();
    removeAllEventBridges();
    node_by_id_.clear();
    id_by_node_ptr_.clear();
    pending_style_nodes_.clear();
    pending_style_index_.clear();
    pending_paint_invalidation_ = false;
    pending_layout_invalidation_ = false;
    pending_dialog_scan_ = false;
    listeners_.clear();
    timers_.clear();
    raf_queue_.clear();
    next_node_id_ = 1;
    resetFetches();
}

void ScriptHostBridge::clearScriptCallbacksForHotReload() {
    scene_.reset();
    removeAllEventBridges();
    listeners_.clear();
    timers_.clear();
    raf_queue_.clear();
    resetFetches();
}

void ScriptHostBridge::setViewName(const std::string& name) {
    view_name_ = name;
    ensureRegistered();
    if (engine_ && view_id_ != 0) {
        engine_->setViewName(view_id_, view_name_);
    }
}

void ScriptHostBridge::registerAsNamedView() {
    ensureRegistered();
    if (engine_ && view_id_ != 0 && !view_name_.empty()) {
        engine_->setViewName(view_id_, view_name_);
    }
}

ScriptHostOverlay& ScriptHostBridge::overlay() {
    overlay_.setTarget(overlay_draw_);
    return overlay_;
}

double ScriptHostBridge::elapsedTimeSec() const {
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(now - script_start_time_).count();
}

// ============================================================================
// Node ID Registry & DOM Queries
// ============================================================================

void ScriptHostBridge::registerNodeId(uint64_t id, const dom::DOMNodePtr& node) {
    if (!node || id == 0) return;
    auto old_it = node_by_id_.find(id);
    if (old_it != node_by_id_.end() && old_it->second && old_it->second.get() != node.get()) {
        auto pit = id_by_node_ptr_.find(old_it->second.get());
        if (pit != id_by_node_ptr_.end() && pit->second.id == id) {
            id_by_node_ptr_.erase(pit);
        }
    }
    node_by_id_[id] = node;
    id_by_node_ptr_[node.get()] = NodeIdEntry{id, node};
}

void ScriptHostBridge::registerNodeTree(const dom::DOMNodePtr& node) {
    if (!node) return;
    getNodeIdFor(node);
    for (const auto& child : node->getChildren()) {
        registerNodeTree(child);
    }
}

void ScriptHostBridge::releaseNodeId(uint64_t node_id) {
    const auto it = node_by_id_.find(node_id);
    if (it == node_by_id_.end()) return;

    dom::DOMNodePtr node = it->second;
    if (node) {
        const dom::DOMNode* raw = node.get();
        void* key = node.get();
        auto bit = event_bridges_.find(key);
        if (bit != event_bridges_.end()) {
            if (event_dispatcher_) {
                for (const auto& kv : bit->second) {
                    event_dispatcher_->removeEventListener(node, kv.second.dispatcher_type, kv.second.bridge_id);
                }
            }
            event_bridges_.erase(bit);
        }
        auto pit = id_by_node_ptr_.find(raw);
        if (pit != id_by_node_ptr_.end() &&
            (pit->second.id == node_id || pit->second.weak.expired())) {
            id_by_node_ptr_.erase(pit);
        }
    }

    node_by_id_.erase(it);
    listeners_.erase(node_id);
}

void ScriptHostBridge::releaseNodeTree(const dom::DOMNodePtr& node) {
    if (!node) return;
    // Snapshot children so releasing descendants cannot invalidate iteration.
    const auto children = node->getChildren();
    for (const auto& child : children) {
        releaseNodeTree(child);
    }
    const uint64_t nid = findNodeId(node);
    if (nid != 0) {
        releaseNodeId(nid);
    } else {
        auto pit = id_by_node_ptr_.find(node.get());
        if (pit != id_by_node_ptr_.end()) {
            auto locked = pit->second.weak.lock();
            if (!locked || locked == node) {
                const uint64_t stale_id = pit->second.id;
                id_by_node_ptr_.erase(pit);
                auto nit = node_by_id_.find(stale_id);
                if (nit != node_by_id_.end() && (!nit->second || nit->second == node)) {
                    node_by_id_.erase(nit);
                    listeners_.erase(stale_id);
                }
            }
        }
        void* key = node.get();
        auto bit = event_bridges_.find(key);
        if (bit != event_bridges_.end()) {
            if (event_dispatcher_) {
                for (const auto& kv : bit->second) {
                    event_dispatcher_->removeEventListener(
                        node, kv.second.dispatcher_type, kv.second.bridge_id);
                }
            }
            event_bridges_.erase(bit);
        }
    }
}

uint64_t ScriptHostBridge::getNodeIdFor(const dom::DOMNodePtr& node) {
    if (!node) return 0;
    const auto it = id_by_node_ptr_.find(node.get());
    if (it != id_by_node_ptr_.end()) {
        if (!it->second.weak.expired()) {
            auto locked = it->second.weak.lock();
            if (locked && locked == node) {
                auto nit = node_by_id_.find(it->second.id);
                if (nit != node_by_id_.end() && nit->second == node) {
                    return it->second.id;
                }
            }
        }
        // Prune expired or ABA-collided entry before allocating a fresh ID.
        id_by_node_ptr_.erase(it);
    }
    const uint64_t id = next_node_id_++;
    registerNodeId(id, node);
    return id;
}

uint64_t ScriptHostBridge::findNodeId(const dom::DOMNodePtr& node) const {
    if (!node) return 0;
    const auto it = id_by_node_ptr_.find(node.get());
    if (it == id_by_node_ptr_.end() || it->second.weak.expired()) {
        return 0;
    }
    auto locked = it->second.weak.lock();
    return (locked && locked == node) ? it->second.id : 0;
}

dom::DOMNodePtr ScriptHostBridge::findNodeById(uint64_t node_id) const {
    const auto it = node_by_id_.find(node_id);
    return (it != node_by_id_.end()) ? it->second : nullptr;
}

dom::DOMNodePtr ScriptHostBridge::resolveNode(uint64_t node_id, const char* op) const {
    if (node_id == 0) {
        DONG_LOG_DEBUG("[ScriptHostBridge] %s: invalid nodeId=0 (no-op)", op ? op : "op");
        return nullptr;
    }
    const auto node = findNodeById(node_id);
    if (!node) {
        DONG_LOG_DEBUG("[ScriptHostBridge] %s: stale nodeId=%llu (no-op)",
                       op ? op : "op", static_cast<unsigned long long>(node_id));
    }
    return node;
}

uint64_t ScriptHostBridge::getDocumentNodeId() {
    if (!dom_manager_) return 0;
    return getNodeIdFor(dom_manager_->getRoot());
}

uint64_t ScriptHostBridge::getElementById(const std::string& id) {
    if (!dom_manager_ || id.empty()) return 0;
    auto node = dom_manager_->getElementById(id);
    return node ? getNodeIdFor(node) : 0;
}

uint64_t ScriptHostBridge::querySelector(uint64_t root_id, const std::string& selector) {
    dom::DOMNodePtr root = (root_id != 0) ? findNodeById(root_id) : nullptr;
    if (!root && dom_manager_) {
        root = dom_manager_->getRoot();
    }
    if (!root) return 0;
    auto found = root->querySelector(selector);
    return found ? getNodeIdFor(found) : 0;
}

std::vector<uint64_t> ScriptHostBridge::querySelectorAll(uint64_t root_id, const std::string& selector) {
    std::vector<uint64_t> ids;
    dom::DOMNodePtr root = (root_id != 0) ? findNodeById(root_id) : nullptr;
    if (!root && dom_manager_) {
        root = dom_manager_->getRoot();
    }
    if (!root) return ids;
    auto results = root->querySelectorAll(selector);
    ids.reserve(results.size());
    for (const auto& n : results) {
        if (n) ids.push_back(getNodeIdFor(n));
    }
    return ids;
}

std::vector<uint64_t> ScriptHostBridge::getElementsByTagName(uint64_t root_id, const std::string& tag) {
    std::vector<uint64_t> ids;
    dom::DOMNodePtr root = (root_id != 0) ? findNodeById(root_id) : nullptr;
    if (!root && dom_manager_) {
        root = dom_manager_->getRoot();
    }
    if (!root) return ids;
    std::vector<dom::DOMNodePtr> nodes;
    collectElementsByTagName(root, tag, nodes);
    ids.reserve(nodes.size());
    for (const auto& n : nodes) {
        if (n) ids.push_back(getNodeIdFor(n));
    }
    return ids;
}

uint64_t ScriptHostBridge::createElement(const std::string& tag) {
    auto node = std::make_shared<dom::DOMNode>(dom::DOMNode::NodeType::ELEMENT, tag);
    dom::StyleEngine::applyDefaultStyleForNode(node);
    return getNodeIdFor(node);
}

uint64_t ScriptHostBridge::createElementWithId(uint64_t client_id, std::string_view tag) {
    if (client_id == 0) {
        return createElement(std::string(tag));
    }
    auto node = std::make_shared<dom::DOMNode>(
        dom::DOMNode::NodeType::ELEMENT, std::string(tag.data(), tag.size()));
    dom::StyleEngine::applyDefaultStyleForNode(node);
    auto existing = node_by_id_.find(client_id);
    if (existing != node_by_id_.end()) {
        releaseNodeTree(existing->second);
    }
    registerNodeId(client_id, node);
    return client_id;
}

uint64_t ScriptHostBridge::createTextNode(const std::string& text) {
    auto node = std::make_shared<dom::DOMNode>(dom::DOMNode::NodeType::TEXT, "");
    node->setTextContent(text);
    return getNodeIdFor(node);
}

uint64_t ScriptHostBridge::createTextNodeWithId(uint64_t client_id, std::string_view text) {
    if (client_id == 0) {
        return createTextNode(std::string(text));
    }
    auto node = std::make_shared<dom::DOMNode>(dom::DOMNode::NodeType::TEXT, "");
    node->setTextContent(std::string(text.data(), text.size()));
    auto existing = node_by_id_.find(client_id);
    if (existing != node_by_id_.end()) {
        releaseNodeTree(existing->second);
    }
    registerNodeId(client_id, node);
    return client_id;
}

uint64_t ScriptHostBridge::cloneNodeId(uint64_t node_id, bool deep) {
    const auto node = resolveNode(node_id, "cloneNode");
    if (!node) return 0;
    const auto clone = node->cloneNode(deep);
    if (!clone) return 0;
    if (deep) {
        registerNodeTree(clone);
    }
    return getNodeIdFor(clone);
}

void ScriptHostBridge::appendChild(uint64_t parent_id, uint64_t child_id) {
    const auto parent = resolveNode(parent_id, "appendChild(parent)");
    const auto child = resolveNode(child_id, "appendChild(child)");
    if (!parent || !child) return;
    parent->appendChild(child);
    registerNodeTree(child);
    markNodeTreeDirtyRecursive(child);
    markNodeTreeDirty(parent);
    if (subtreeContainsDialog(child)) {
        pending_dialog_scan_ = true;
    }
    queueStyleUpdate(child, true, true);
}

void ScriptHostBridge::insertBefore(uint64_t parent_id, uint64_t new_id, uint64_t ref_id) {
    const auto parent = resolveNode(parent_id, "insertBefore(parent)");
    const auto new_child = resolveNode(new_id, "insertBefore(new)");
    if (!parent || !new_child) return;
    dom::DOMNodePtr ref_child;
    if (ref_id != 0) {
        ref_child = resolveNode(ref_id, "insertBefore(ref)");
        if (!ref_child) return;
    }
    parent->insertBefore(new_child, ref_child);
    registerNodeTree(new_child);
    markNodeTreeDirtyRecursive(new_child);
    markNodeTreeDirty(parent);
    if (subtreeContainsDialog(new_child)) {
        pending_dialog_scan_ = true;
    }
    queueStyleUpdate(new_child, true, true);
}

void ScriptHostBridge::removeNode(uint64_t node_id) {
    const auto node = resolveNode(node_id, "remove");
    if (!node) return;
    if (subtreeContainsDialog(node)) {
        pending_dialog_scan_ = true;
    }
    if (auto parent = node->getParent()) {
        parent->markStyleDirty();
        parent->markLayoutDirty();
        parent->markPaintDirty();
        pending_layout_invalidation_ = true;
        pending_paint_invalidation_ = true;
    }
    node->remove();
    releaseNodeTree(node);
}

void ScriptHostBridge::replaceChild(uint64_t parent_id, uint64_t new_id, uint64_t old_id) {
    const auto parent = resolveNode(parent_id, "replaceChild(parent)");
    const auto new_child = resolveNode(new_id, "replaceChild(new)");
    const auto old_child = resolveNode(old_id, "replaceChild(old)");
    if (!parent || !new_child || !old_child) return;
    if (subtreeContainsDialog(new_child) || subtreeContainsDialog(old_child)) {
        pending_dialog_scan_ = true;
    }
    parent->replaceChild(new_child, old_child);
    registerNodeTree(new_child);
    markNodeTreeDirtyRecursive(new_child);
    markNodeTreeDirty(parent);
    queueStyleUpdate(new_child, true, true);
    releaseNodeTree(old_child);
}

uint64_t ScriptHostBridge::getParentId(uint64_t node_id) {
    const auto node = resolveNode(node_id, "parent");
    if (!node) return 0;
    const auto parent = node->getParent();
    return parent ? getNodeIdFor(parent) : 0;
}

uint64_t ScriptHostBridge::getFirstChildId(uint64_t node_id) {
    const auto node = resolveNode(node_id, "firstChild");
    if (!node) return 0;
    const auto child = node->getFirstChild();
    return child ? getNodeIdFor(child) : 0;
}

uint64_t ScriptHostBridge::getNextSiblingId(uint64_t node_id) {
    const auto node = resolveNode(node_id, "nextSibling");
    if (!node) return 0;
    const auto sibling = node->getNextSibling();
    return sibling ? getNodeIdFor(sibling) : 0;
}

void ScriptHostBridge::markNodeTreeDirty(const dom::DOMNodePtr& node) {
    if (!node) return;
    node->markStyleDirty();
    node->markLayoutDirty();
    node->markPaintDirty();
    if (auto parent = node->getParent()) {
        parent->markStyleDirty();
        parent->markLayoutDirty();
        parent->markPaintDirty();
    }
}

void ScriptHostBridge::markNodeTreeDirtyRecursive(const dom::DOMNodePtr& node) {
    if (!node) return;
    node->markStyleDirty();
    node->markLayoutDirty();
    node->markPaintDirty();
    for (const auto& child : node->getChildren()) {
        markNodeTreeDirtyRecursive(child);
    }
    if (auto parent = node->getParent()) {
        parent->markStyleDirty();
        parent->markLayoutDirty();
        parent->markPaintDirty();
    }
}

void ScriptHostBridge::ensureLayoutFresh() const {
    flushPendingStyles();
    if (!layout_engine_ || !dom_manager_) return;
    auto root = dom_manager_->getRoot();
    const float vw = layout_engine_->getViewportWidth();
    const float vh = layout_engine_->getViewportHeight();
    if (root && vw > 0.0f && vh > 0.0f && root->isLayoutDirty()) {
        layout_engine_->calculateLayout(root, vw, vh);
        root->clearLayoutDirtyRecursive();
        pending_layout_invalidation_ = true;
        pending_paint_invalidation_ = true;
    }
}

// ============================================================================
// DOM Properties, Attributes, Classes, Styles & Metrics
// ============================================================================

void ScriptHostBridge::setNodeTextContent(uint64_t node_id, std::string_view text) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    if (node->getType() == dom::DOMNode::NodeType::ELEMENT && !node->getChildren().empty()) {
        const auto old_children = node->getChildren();
        for (const auto& child : old_children) {
            releaseNodeTree(child);
        }
    }
    node->setTextContent(std::string(text.data(), text.size()));
    node->markPaintDirty();
    pending_paint_invalidation_ = true;
    if (auto parent = node->getParent()) {
        parent->markLayoutDirty();
        pending_layout_invalidation_ = true;
    }
}

std::string ScriptHostBridge::getNodeTextContent(uint64_t node_id) const {
    const auto node = findNodeById(node_id);
    return node ? node->getTextContent() : std::string{};
}

std::string ScriptHostBridge::getNodeValue(uint64_t node_id) const {
    const auto node = findNodeById(node_id);
    if (!node) return {};
    if (node->getTagName() == "select") {
        if (auto* state = dom::getSelectState(node)) {
            return state->getSelectedValue();
        }
    }
    if (auto* state = dom::getInputState(node)) {
        return state->getValue();
    }
    if (node->getTagName() == "textarea") {
        return node->getTextContent();
    }
    return node->getAttribute("value");
}

void ScriptHostBridge::setNodeValue(uint64_t node_id, std::string_view value_view) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    const std::string value(value_view.data(), value_view.size());
    if (node->getTagName() == "select") {
        if (auto* sel_state = dom::getSelectState(node)) {
            sel_state->syncFromDOM(node);
            const size_t prev = sel_state->getSelectedIndex();
            sel_state->selectByValue(value);
            if (sel_state->getSelectedIndex() != prev) {
                sel_state->applySelectionToDOM(node);
            } else {
                node->setAttribute("value", value);
            }
        } else {
            node->setAttribute("value", value);
        }
        node->markLayoutDirty();
        node->markPaintDirty();
        return;
    }
    if (auto* state = dom::getInputState(node)) {
        state->setValue(value);
    } else if (node->getTagName() == "textarea") {
        node->setTextContent(value);
    }
    node->setAttribute("value", value);
    node->markLayoutDirty();
    node->markPaintDirty();
}

bool ScriptHostBridge::getNodeChecked(uint64_t node_id) const {
    const auto node = findNodeById(node_id);
    return node && node->hasAttribute("checked");
}

void ScriptHostBridge::setNodeChecked(uint64_t node_id, bool checked) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    if (checked) {
        node->setAttribute("checked", "");
    } else {
        node->removeAttribute("checked");
    }
    queueStyleUpdate(node, false, true);
}

bool ScriptHostBridge::getNodeDisabled(uint64_t node_id) const {
    const auto node = findNodeById(node_id);
    return node && node->hasAttribute("disabled");
}

void ScriptHostBridge::setNodeDisabled(uint64_t node_id, bool disabled) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    if (disabled) {
        node->setAttribute("disabled", "");
    } else {
        node->removeAttribute("disabled");
    }
    queueStyleUpdate(node, false, true);
}

std::string ScriptHostBridge::getNodeAttribute(uint64_t node_id, std::string_view name) const {
    const auto node = findNodeById(node_id);
    const std::string key(name.data(), name.size());
    if (!node || !node->hasAttribute(key)) return {};
    return node->getAttribute(key);
}

bool ScriptHostBridge::hasNodeAttribute(uint64_t node_id, std::string_view name) const {
    const auto node = findNodeById(node_id);
    return node && node->hasAttribute(std::string(name.data(), name.size()));
}

void ScriptHostBridge::setNodeAttribute(uint64_t node_id,
                                        std::string_view name,
                                        std::string_view value) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    node->setAttribute(std::string(name.data(), name.size()),
                       std::string(value.data(), value.size()));
    if (node->getTagName() == "dialog" && name == "open") {
        pending_dialog_scan_ = true;
    }
    queueStyleUpdate(node, false, true);
}

void ScriptHostBridge::removeNodeAttribute(uint64_t node_id, std::string_view name) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    node->removeAttribute(std::string(name.data(), name.size()));
    if (node->getTagName() == "dialog" && name == "open") {
        pending_dialog_scan_ = true;
    }
    queueStyleUpdate(node, false, true);
}

void ScriptHostBridge::setNodeInnerHTML(uint64_t node_id, std::string_view html) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    std::string clean_html(html.data(), html.size());
    if (clean_html.find('\0') != std::string::npos) {
        clean_html.erase(std::remove(clean_html.begin(), clean_html.end(), '\0'), clean_html.end());
    }
    // Release old descendant subtree registrations & listeners before replacing innerHTML.
    const auto old_children = node->getChildren();
    for (const auto& child : old_children) {
        if (subtreeContainsDialog(child)) {
            pending_dialog_scan_ = true;
        }
        releaseNodeTree(child);
    }
    node->setInnerHTML(clean_html);
    registerNodeTree(node);
    markNodeTreeDirtyRecursive(node);
    if (subtreeContainsDialog(node)) {
        pending_dialog_scan_ = true;
    }
    queueStyleUpdate(node, true, true);
}

void ScriptHostBridge::classAdd(uint64_t node_id, std::string_view cls) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    node->getClassList().add(std::string(cls.data(), cls.size()));
    queueStyleUpdate(node, false, true);
}

void ScriptHostBridge::classRemove(uint64_t node_id, std::string_view cls) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    node->getClassList().remove(std::string(cls.data(), cls.size()));
    queueStyleUpdate(node, false, true);
}

bool ScriptHostBridge::classToggle(uint64_t node_id, std::string_view cls) {
    const auto node = findNodeById(node_id);
    if (!node) return false;
    const std::string cls_str(cls.data(), cls.size());
    const bool had = node->getClassList().contains(cls_str);
    node->getClassList().toggle(cls_str);
    queueStyleUpdate(node, false, true);
    return !had;
}

bool ScriptHostBridge::classContains(uint64_t node_id, std::string_view cls) const {
    const auto node = findNodeById(node_id);
    return node && node->getClassList().contains(std::string(cls.data(), cls.size()));
}

void ScriptHostBridge::styleSet(uint64_t node_id, std::string_view prop, std::string_view value) {
    const auto node = findNodeById(node_id);
    if (!node) return;
    const std::string css_prop = toCssPropName(prop);
    node->setInlineStyleProperty(css_prop, std::string(value.data(), value.size()));
    const bool layout_dirty = !isPaintOnlyCssProperty(css_prop);
    queueStyleUpdate(node, false, layout_dirty);
}

std::string ScriptHostBridge::styleGet(uint64_t node_id, std::string_view prop) const {
    const auto node = findNodeById(node_id);
    if (!node) return {};
    const std::string css_prop = toCssPropName(prop);
    std::string inline_val = node->getInlineStyleProperty(css_prop);
    if (!inline_val.empty()) {
        return inline_val;
    }
    flushPendingStyles();
    return getStyleValueForNode(node, css_prop);
}

std::string ScriptHostBridge::computedStyleGet(uint64_t node_id, std::string_view prop) const {
    const auto node = findNodeById(node_id);
    if (!node) return {};
    flushPendingStyles();
    ensureLayoutFresh();
    return getComputedStyleValue(node->getComputedStyle(), toCssPropName(prop));
}

std::string ScriptHostBridge::getStringProp(uint64_t node_id,
                                            uint32_t prop_kind,
                                            std::string_view key) const {
    const auto node = findNodeById(node_id);
    if (!node) return {};
    switch (prop_kind) {
        case DONG_STR_PROP_TEXT_CONTENT: return node->getTextContent();
        case DONG_STR_PROP_VALUE: return getNodeValue(node_id);
        case DONG_STR_PROP_ATTR: return getNodeAttribute(node_id, key);
        case DONG_STR_PROP_STYLE: return styleGet(node_id, key);
        case DONG_STR_PROP_COMPUTED_STYLE: return computedStyleGet(node_id, key);
        case DONG_STR_PROP_TAG_NAME: return node->getTagName();
        case DONG_STR_PROP_ID: return node->getId();
        case DONG_STR_PROP_CLASS_NAME: return node->getClassName();
        case DONG_STR_PROP_DIALOG_RETURN_VALUE: return dialogReturnValue(node_id);
        default: return {};
    }
}

bool ScriptHostBridge::getBoolProp(uint64_t node_id,
                                   uint32_t prop_kind,
                                   std::string_view key) const {
    switch (prop_kind) {
        case DONG_BOOL_PROP_CHECKED: return getNodeChecked(node_id);
        case DONG_BOOL_PROP_DISABLED: return getNodeDisabled(node_id);
        case DONG_BOOL_PROP_CLASS_CONTAINS: return classContains(node_id, key);
        case DONG_BOOL_PROP_MATCHES: return matchesSelector(node_id, std::string(key.data(), key.size()));
        case DONG_BOOL_PROP_DIALOG_OPEN: return dialogOpen(node_id);
        case DONG_BOOL_PROP_HAS_ATTR: return hasNodeAttribute(node_id, key);
        default: return false;
    }
}

double ScriptHostBridge::getMetric(uint64_t node_id, uint32_t metric_id) const {
    const auto node = findNodeById(node_id);
    if (!node) return 0.0;
    ensureLayoutFresh();
    switch (metric_id) {
        case DONG_METRIC_OFFSET_WIDTH: return static_cast<double>(node->getOffsetWidth());
        case DONG_METRIC_OFFSET_HEIGHT: return static_cast<double>(node->getOffsetHeight());
        case DONG_METRIC_OFFSET_TOP: return static_cast<double>(node->getOffsetTop());
        case DONG_METRIC_OFFSET_LEFT: return static_cast<double>(node->getOffsetLeft());
        case DONG_METRIC_CLIENT_WIDTH: return static_cast<double>(node->getClientWidth());
        case DONG_METRIC_CLIENT_HEIGHT: return static_cast<double>(node->getClientHeight());
        case DONG_METRIC_SCROLL_WIDTH: return static_cast<double>(node->getScrollWidth());
        case DONG_METRIC_SCROLL_HEIGHT: return static_cast<double>(node->getScrollHeight());
        case DONG_METRIC_SCROLL_TOP: return static_cast<double>(node->getScrollTop());
        case DONG_METRIC_SCROLL_LEFT: return static_cast<double>(node->getScrollLeft());
        case DONG_METRIC_RECT_X: return static_cast<double>(node->getBoundingClientRect().x);
        case DONG_METRIC_RECT_Y: return static_cast<double>(node->getBoundingClientRect().y);
        case DONG_METRIC_RECT_W: return static_cast<double>(node->getBoundingClientRect().width);
        case DONG_METRIC_RECT_H: return static_cast<double>(node->getBoundingClientRect().height);
        default: return 0.0;
    }
}

double ScriptHostBridge::getScrollTop(uint64_t node_id) const {
    const auto node = findNodeById(node_id);
    return node ? static_cast<double>(node->getScrollTop()) : 0.0;
}

void ScriptHostBridge::setScrollTop(uint64_t node_id, double value) {
    const auto node = findNodeById(node_id);
    if (node) {
        node->setScrollTop(static_cast<float>(value));
        node->markPaintDirty();
        pending_paint_invalidation_ = true;
    }
}

double ScriptHostBridge::getScrollLeft(uint64_t node_id) const {
    const auto node = findNodeById(node_id);
    return node ? static_cast<double>(node->getScrollLeft()) : 0.0;
}

void ScriptHostBridge::setScrollLeft(uint64_t node_id, double value) {
    const auto node = findNodeById(node_id);
    if (node) {
        node->setScrollLeft(static_cast<float>(value));
        node->markPaintDirty();
        pending_paint_invalidation_ = true;
    }
}

void ScriptHostBridge::focusNode(uint64_t node_id) {
    const auto node = findNodeById(node_id);
    if (node) node->focus();
}

void ScriptHostBridge::blurNode(uint64_t node_id) {
    const auto node = findNodeById(node_id);
    if (node) node->blur();
}

void ScriptHostBridge::clickNode(uint64_t node_id) {
    const auto node = findNodeById(node_id);
    if (node) node->click();
}

bool ScriptHostBridge::matchesSelector(uint64_t node_id, const std::string& selector) const {
    const auto node = findNodeById(node_id);
    return node && node->matches(selector);
}

uint64_t ScriptHostBridge::closestSelector(uint64_t node_id, const std::string& selector) {
    const auto node = findNodeById(node_id);
    if (!node) return 0;
    auto found = node->closest(selector);
    return found ? getNodeIdFor(found) : 0;
}

void ScriptHostBridge::dialogShow(uint64_t node_id) {
    const auto node = resolveNode(node_id, "dialog.show");
    if (!node) return;
    auto* state = dom::getDialogState(node);
    if (state && !state->isOpen()) {
        state->show();
        node->setAttribute("open", "");
        node->markStyleDirty();
        node->markLayoutDirty();
        node->markPaintDirty();
        if (dom_manager_) {
            if (auto root = dom_manager_->getRoot()) {
                root->markStyleDirty();
                root->markLayoutDirty();
            }
        }
        pending_dialog_scan_ = true;
        pending_layout_invalidation_ = true;
        pending_paint_invalidation_ = true;
        queueStyleUpdate(node, true, true);
    }
}

void ScriptHostBridge::dialogShowModal(uint64_t node_id) {
    const auto node = resolveNode(node_id, "dialog.showModal");
    if (!node) return;
    auto* state = dom::getDialogState(node);
    if (state && !state->isOpen()) {
        state->showModal();
        node->setAttribute("open", "");
        node->markStyleDirty();
        node->markLayoutDirty();
        node->markPaintDirty();
        if (dom_manager_) {
            if (auto root = dom_manager_->getRoot()) {
                root->markStyleDirty();
                root->markLayoutDirty();
            }
        }
        pending_dialog_scan_ = true;
        pending_layout_invalidation_ = true;
        pending_paint_invalidation_ = true;
        queueStyleUpdate(node, true, true);
    }
}

void ScriptHostBridge::dialogClose(uint64_t node_id, const std::string& return_value) {
    const auto node = resolveNode(node_id, "dialog.close");
    if (!node) return;
    auto* state = dom::getDialogState(node);
    if (state && state->isOpen()) {
        state->close(return_value);
        node->removeAttribute("open");
        node->markStyleDirty();
        node->markLayoutDirty();
        node->markPaintDirty();
        if (dom_manager_) {
            if (auto root = dom_manager_->getRoot()) {
                root->markStyleDirty();
                root->markLayoutDirty();
            }
        }
        pending_dialog_scan_ = true;
        pending_layout_invalidation_ = true;
        pending_paint_invalidation_ = true;
        queueStyleUpdate(node, true, true);
    }
}

std::string ScriptHostBridge::dialogReturnValue(uint64_t node_id) const {
    const auto node = findNodeById(node_id);
    if (!node) return {};
    auto* state = dom::getDialogState(node);
    return state ? state->getReturnValue() : std::string{};
}

bool ScriptHostBridge::dialogOpen(uint64_t node_id) const {
    const auto node = findNodeById(node_id);
    if (!node) return false;
    auto* state = dom::getDialogState(node);
    return state && state->isOpen();
}

// ============================================================================
// Event Listener Registry & Dispatch
// ============================================================================

void ScriptHostBridge::addEventListener(uint64_t node_id,
                                        const std::string& type,
                                        uint32_t listener_id) {
    if (node_id == 0 || type.empty() || listener_id == 0) return;

    const uint32_t mod_id = currentModuleId();
    const std::string norm = normalizeEventType(type);
    auto& entries = listeners_[node_id][norm];
    const auto dup = std::find_if(entries.begin(), entries.end(),
                                  [listener_id, mod_id](const ListenerEntry& e) {
                                      return e.listener_id == listener_id && e.module_id == mod_id;
                                  });
    if (dup == entries.end()) {
        entries.push_back(ListenerEntry{listener_id, mod_id});
    }

    const auto node = findNodeById(node_id);
    if (node) {
        ensureEventBridgeForNode(node, norm, node_id);
    }
}

void ScriptHostBridge::removeEventListener(uint64_t node_id,
                                           const std::string& type,
                                           uint32_t listener_id) {
    if (node_id == 0 || type.empty()) return;
    const uint32_t mod_id = currentModuleId();
    const std::string norm = normalizeEventType(type);

    auto nit = listeners_.find(node_id);
    if (nit == listeners_.end()) return;
    auto tit = nit->second.find(norm);
    if (tit == nit->second.end()) return;

    auto& entries = tit->second;
    entries.erase(
        std::remove_if(entries.begin(), entries.end(),
                       [listener_id, mod_id](const ListenerEntry& e) {
                           return e.listener_id == listener_id &&
                                  (mod_id == 0u || e.module_id == mod_id || e.module_id == 0u);
                       }),
        entries.end());
    if (entries.empty()) {
        nit->second.erase(tit);
        if (auto node = findNodeById(node_id)) {
            auto bit = event_bridges_.find(node.get());
            if (bit != event_bridges_.end()) {
                auto btit = bit->second.find(norm);
                if (btit != bit->second.end()) {
                    if (event_dispatcher_) {
                        event_dispatcher_->removeEventListener(
                            node, btit->second.dispatcher_type, btit->second.bridge_id);
                    }
                    bit->second.erase(btit);
                }
                if (bit->second.empty()) {
                    event_bridges_.erase(bit);
                }
            }
        }
    }
    if (nit->second.empty()) {
        listeners_.erase(nit);
    }
}

bool ScriptHostBridge::hasEventListeners(uint64_t node_id, const char* type) const {
    if (node_id == 0 || !type || !type[0]) return false;
    const std::string norm = normalizeEventType(type);
    const auto nit = listeners_.find(node_id);
    if (nit == listeners_.end()) return false;
    const auto tit = nit->second.find(norm);
    return tit != nit->second.end() && !tit->second.empty();
}

void ScriptHostBridge::ensureEventBridgeForNode(const dom::DOMNodePtr& node,
                                                const std::string& norm_type,
                                                uint64_t node_id) {
    if (!event_dispatcher_ || !node || node_id == 0) return;

    void* key = node.get();
    auto& per_node = event_bridges_[key];
    if (per_node.find(norm_type) != per_node.end()) {
        return;
    }

    const std::string dispatcher_type = toDispatcherEventType(norm_type);
    dom::EventListener callback = [this, node_id, norm_type](dom::Event& ev) {
        handleDomBridgeEvent(node_id, norm_type, ev);
    };

    const uint64_t bridge_id = event_dispatcher_->addEventListener(node, dispatcher_type, callback);
    if (bridge_id != 0) {
        BridgeRecord rec;
        rec.node = node;
        rec.dispatcher_type = dispatcher_type;
        rec.bridge_id = bridge_id;
        per_node.emplace(norm_type, std::move(rec));
    }
}

void ScriptHostBridge::removeAllEventBridges() {
    if (event_dispatcher_) {
        for (auto& node_entry : event_bridges_) {
            for (auto& type_entry : node_entry.second) {
                if (auto node = type_entry.second.node.lock()) {
                    event_dispatcher_->removeEventListener(
                        node, type_entry.second.dispatcher_type, type_entry.second.bridge_id);
                }
            }
        }
    }
    event_bridges_.clear();
}

void ScriptHostBridge::dispatchToNodeListeners(uint64_t current_node_id,
                                               const std::string& norm_type,
                                               DongUiEventInfo& info) {
    if (!engine_ || current_node_id == 0) return;
    ensureRegistered();

    // Snapshot listener entries so script handlers can safely add/remove listeners mid-dispatch.
    std::vector<ListenerEntry> snapshot;
    {
        const auto nit = listeners_.find(current_node_id);
        if (nit == listeners_.end()) return;
        const auto tit = nit->second.find(norm_type);
        if (tit == nit->second.end() || tit->second.empty()) return;
        snapshot = tit->second;
    }

    info.current_target_node_id = current_node_id;
    for (const ListenerEntry& entry : snapshot) {
        if (info.immediate_propagation_stopped) {
            break;
        }
        engine_->dispatchEvent(view_id_, entry.listener_id, info, entry.module_id);
    }
}

void ScriptHostBridge::handleDomBridgeEvent(uint64_t bridge_node_id,
                                            const std::string& norm_type,
                                            dom::Event& ev) {
    if (!engine_) return;

    DongUiEventInfo info;
    info.target_node_id = ev.target ? getNodeIdFor(ev.target) : bridge_node_id;
    info.current_target_node_id = bridge_node_id;
    info.related_node_id = ev.related_target ? getNodeIdFor(ev.related_target) : 0;
    info.type = ev.type_name.empty() ? norm_type : ev.type_name;

    info.x = ev.mouse_x;
    info.y = ev.mouse_y;
    info.offset_x = ev.offset_x;
    info.offset_y = ev.offset_y;
    info.button = ev.mouse_button;

    info.delta_x = ev.delta_x;
    info.delta_y = ev.delta_y;

    info.key_code = ev.key_code;
    info.key = !ev.key_string.empty() ? ev.key_string : ev.key_name;
    info.code = ev.code_string;

    uint32_t mods = 0;
    if (ev.shift_key) mods |= DONG_EV_MOD_SHIFT;
    if (ev.ctrl_key) mods |= DONG_EV_MOD_CTRL;
    if (ev.alt_key) mods |= DONG_EV_MOD_ALT;
    if (ev.meta_key) mods |= DONG_EV_MOD_META;
    if (ev.repeat) mods |= DONG_EV_MOD_REPEAT;
    if (ev.is_trusted) mods |= DONG_EV_MOD_TRUSTED;
    info.modifiers = mods;

    info.input_type = ev.input_type;
    info.data = !ev.input_data.empty() ? ev.input_data : ev.data_transfer;

    // EventDispatcher::dispatch already walks the DOM ancestor chain,
    // so only dispatch listeners attached directly to bridge_node_id here.
    dispatchToNodeListeners(bridge_node_id, norm_type, info);

    // Propagate script event-control flags back onto EventDispatcher's live mutable Event.
    if (info.default_prevented) {
        ev.preventDefault();
    }
    if (info.immediate_propagation_stopped) {
        ev.stopImmediatePropagation();
    } else if (info.propagation_stopped) {
        ev.stopPropagation();
    }
}

void ScriptHostBridge::dispatchEvent(uint64_t target_node_id,
                                     DongUiEventInfo& info,
                                     bool bubbles) {
    if (!engine_ || target_node_id == 0 || info.type.empty()) return;
    ensureRegistered();

    const std::string norm = normalizeEventType(info.type);
    info.target_node_id = target_node_id;

    // Build propagation path upfront so DOM mutations during handlers don't corrupt traversal.
    std::vector<uint64_t> path;
    path.push_back(target_node_id);
    if (bubbles) {
        if (auto node = findNodeById(target_node_id)) {
            auto parent = node->getParent();
            while (parent) {
                const uint64_t pid = findNodeId(parent);
                if (pid != 0) {
                    path.push_back(pid);
                }
                parent = parent->getParent();
            }
        }
    }

    for (uint64_t cur_id : path) {
        dispatchToNodeListeners(cur_id, norm, info);
        if (info.propagation_stopped || info.immediate_propagation_stopped) {
            break;
        }
    }
}

void ScriptHostBridge::dispatchMouseEvent(uint64_t node_id,
                                          const char* type,
                                          int32_t x,
                                          int32_t y,
                                          int32_t button,
                                          bool is_trusted,
                                          uint64_t related_node_id) {
    if (!type || !type[0]) return;
    const std::string norm = normalizeEventType(type);
    DongUiEventInfo info;
    info.type = type;
    info.x = x;
    info.y = y;
    info.offset_x = x;
    info.offset_y = y;
    info.button = button;
    info.related_node_id = related_node_id;
    info.modifiers = is_trusted ? DONG_EV_MOD_TRUSTED : 0u;

    if (layout_engine_) {
        if (auto node = findNodeById(node_id)) {
            if (auto* layout = layout_engine_->getLayout(node)) {
                info.offset_x = static_cast<int32_t>(x - layout->x);
                info.offset_y = static_cast<int32_t>(y - layout->y);
            }
        }
    }

    dispatchEvent(node_id, info, eventBubblesByDefault(norm));
}

void ScriptHostBridge::dispatchKeyEvent(uint64_t node_id,
                                        const char* type,
                                        uint32_t key_code,
                                        bool is_trusted,
                                        bool repeat,
                                        bool alt_key,
                                        bool ctrl_key,
                                        bool shift_key,
                                        bool meta_key,
                                        const char* key,
                                        const char* code) {
    if (!type || !type[0]) return;
    DongUiEventInfo info;
    info.type = type;
    info.key_code = key_code;
    if (key) info.key = key;
    if (code) info.code = code;

    uint32_t mods = 0;
    if (shift_key) mods |= DONG_EV_MOD_SHIFT;
    if (ctrl_key) mods |= DONG_EV_MOD_CTRL;
    if (alt_key) mods |= DONG_EV_MOD_ALT;
    if (meta_key) mods |= DONG_EV_MOD_META;
    if (repeat) mods |= DONG_EV_MOD_REPEAT;
    if (is_trusted) mods |= DONG_EV_MOD_TRUSTED;
    info.modifiers = mods;

    dispatchEvent(node_id, info, true);
}

void ScriptHostBridge::dispatchSimpleEvent(uint64_t node_id, const char* type) {
    if (!type || !type[0]) return;
    const std::string norm = normalizeEventType(type);
    DongUiEventInfo info;
    info.type = type;
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, eventBubblesByDefault(norm));
}

void ScriptHostBridge::dispatchMediaEvent(uint64_t node_id,
                                          const char* type,
                                          double current_time,
                                          double duration,
                                          const char* message) {
    if (!type || !type[0]) return;
    DongUiEventInfo info;
    info.type = type;
    info.media_time = current_time;
    info.media_duration = duration;
    if (message) info.data = message;
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, false);
}

bool ScriptHostBridge::dispatchBeforeInputEvent(uint64_t node_id,
                                                const char* input_type,
                                                const char* data) {
    if (!input_type || !input_type[0]) return false;
    DongUiEventInfo info;
    info.type = "beforeinput";
    info.input_type = input_type;
    if (data) info.data = data;
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, true);
    return info.default_prevented;
}

void ScriptHostBridge::dispatchInputEvent(uint64_t node_id,
                                          const char* input_type,
                                          const char* data) {
    DongUiEventInfo info;
    info.type = "input";
    if (input_type) info.input_type = input_type;
    if (data) info.data = data;
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, true);
}

void ScriptHostBridge::dispatchCompositionEvent(uint64_t node_id,
                                                const char* type,
                                                const char* data) {
    if (!type || !type[0]) return;
    DongUiEventInfo info;
    info.type = type;
    if (data) info.data = data;
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, true);
}

void ScriptHostBridge::dispatchClipboardEvent(uint64_t node_id,
                                              const char* type,
                                              const char* data) {
    if (!type || !type[0]) return;
    DongUiEventInfo info;
    info.type = type;
    if (data) info.data = data;
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, true);
}

void ScriptHostBridge::dispatchFocusEvent(uint64_t node_id,
                                          const char* type,
                                          uint64_t related_node_id) {
    if (!type || !type[0]) return;
    const std::string norm = normalizeEventType(type);
    DongUiEventInfo info;
    info.type = type;
    info.related_node_id = related_node_id;
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, eventBubblesByDefault(norm));
}

void ScriptHostBridge::dispatchDragDropEvent(uint64_t node_id,
                                             const char* type,
                                             int32_t x,
                                             int32_t y,
                                             const std::string& data_transfer,
                                             bool is_trusted) {
    if (!type || !type[0]) return;
    DongUiEventInfo info;
    info.type = type;
    info.x = x;
    info.y = y;
    info.offset_x = x;
    info.offset_y = y;
    info.data = data_transfer;
    info.modifiers = is_trusted ? DONG_EV_MOD_TRUSTED : 0u;
    dispatchEvent(node_id, info, true);
}

bool ScriptHostBridge::dispatchGamepadButtonEvent(uint64_t node_id,
                                                  int32_t gamepad_id,
                                                  int32_t button,
                                                  bool pressed,
                                                  const char* button_name) {
    DongUiEventInfo info;
    info.type = "gamepadbutton";
    info.gamepad_id = gamepad_id;
    info.button = button;
    info.pressed = pressed;
    if (button_name) info.data = button_name;
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, true);
    return info.default_prevented;
}

bool ScriptHostBridge::dispatchGamepadCancelEvent(uint64_t node_id) {
    DongUiEventInfo info;
    info.type = "gamepadcancel";
    info.modifiers = DONG_EV_MOD_TRUSTED;
    dispatchEvent(node_id, info, true);
    return info.default_prevented;
}

// ============================================================================
// Timers, Animation Frames & Async Fetch
// ============================================================================

void ScriptHostBridge::setTimer(uint32_t timer_id, double delay_ms, bool repeat) {
    if (timer_id == 0) return;
    const uint32_t mod_id = currentModuleId();
    const double clamped_delay_ms = delay_ms < 0.0 ? 0.0 : delay_ms;
    const double base_sec = std::max(elapsedTimeSec(), last_tick_time_sec_);

    TimerEntry entry;
    entry.id = timer_id;
    entry.module_id = mod_id;
    entry.fire_at_sec = base_sec + (clamped_delay_ms / 1000.0);
    if (repeat) {
        const double interval_ms = clamped_delay_ms < 4.0 ? 4.0 : clamped_delay_ms;
        entry.interval_sec = interval_ms / 1000.0;
    } else {
        entry.interval_sec = -1.0;
    }
    entry.cancelled = false;
    timers_[makeModuleKey(mod_id, timer_id)] = entry;
}

void ScriptHostBridge::clearTimer(uint32_t timer_id) {
    const uint32_t mod_id = currentModuleId();
    const uint64_t key = makeModuleKey(mod_id, timer_id);
    auto it = timers_.find(key);
    if (it != timers_.end()) {
        it->second.cancelled = true;
        timers_.erase(it);
        return;
    }
    if (mod_id == 0u) {
        for (auto tit = timers_.begin(); tit != timers_.end(); ++tit) {
            if (tit->second.id == timer_id) {
                tit->second.cancelled = true;
                timers_.erase(tit);
                return;
            }
        }
    }
}

void ScriptHostBridge::tickTimers(double current_time_sec) {
    last_tick_time_sec_ = std::max(last_tick_time_sec_, current_time_sec);
    processFetches();

    if (!engine_ || timers_.empty()) return;
    ensureRegistered();

    std::vector<std::pair<uint32_t, uint32_t>> ready_entries;
    for (auto it = timers_.begin(); it != timers_.end();) {
        if (it->second.cancelled) {
            it = timers_.erase(it);
            continue;
        }
        if (it->second.fire_at_sec <= current_time_sec) {
            ready_entries.emplace_back(it->second.id, it->second.module_id);
            if (it->second.interval_sec >= 0.0) {
                it->second.fire_at_sec = current_time_sec + it->second.interval_sec;
                ++it;
            } else {
                it = timers_.erase(it);
            }
        } else {
            ++it;
        }
    }

    for (const auto& [tid, mod_id] : ready_entries) {
        engine_->dispatchTimer(view_id_, tid, mod_id);
    }
}

void ScriptHostBridge::requestAnimationFrame(uint32_t raf_id) {
    if (raf_id == 0) return;
    const uint32_t mod_id = currentModuleId();
    const auto dup = std::find_if(raf_queue_.begin(), raf_queue_.end(),
                                  [raf_id, mod_id](const RafEntry& e) {
                                      return e.raf_id == raf_id && e.module_id == mod_id;
                                  });
    if (dup == raf_queue_.end()) {
        raf_queue_.push_back(RafEntry{raf_id, mod_id});
    }
}

void ScriptHostBridge::cancelAnimationFrame(uint32_t raf_id) {
    const uint32_t mod_id = currentModuleId();
    raf_queue_.erase(
        std::remove_if(raf_queue_.begin(), raf_queue_.end(),
                       [raf_id, mod_id](const RafEntry& e) {
                           return e.raf_id == raf_id &&
                                  (mod_id == 0u || e.module_id == mod_id || e.module_id == 0u);
                       }),
        raf_queue_.end());
}

void ScriptHostBridge::tickAnimationFrames(double timestamp_ms) {
    if (!engine_ || raf_queue_.empty()) return;
    ensureRegistered();

    std::vector<RafEntry> current_frame;
    current_frame.swap(raf_queue_);

    for (const RafEntry& entry : current_frame) {
        engine_->dispatchAnimationFrame(view_id_, entry.raf_id, timestamp_ms, entry.module_id);
    }
}

void ScriptHostBridge::setGlobalAsyncFetchHandler(AsyncFetchHandler handler, void* user_data) {
    g_async_fetch_handler = handler;
    g_async_fetch_user_data = user_data;
}

void ScriptHostBridge::startFetch(uint32_t req_id, const std::string& url) {
    if (req_id == 0 || url.empty() || !fetch_state_) return;

    const uint32_t mod_id = currentModuleId();
    const uint64_t fetch_key = makeModuleKey(mod_id, req_id);
    const uint32_t host_req_id = allocateNonZeroU32(g_next_global_fetch_req_id);
    {
        dong::LockGuard<dong::Mutex> lock(fetch_state_->mutex);
        auto prev_it = fetch_state_->host_req_id_by_mod_key.find(fetch_key);
        if (prev_it != fetch_state_->host_req_id_by_mod_key.end()) {
            fetch_state_->pending_by_host_req_id.erase(prev_it->second);
        }
        fetch_state_->host_req_id_by_mod_key[fetch_key] = host_req_id;
        fetch_state_->pending_by_host_req_id[host_req_id] =
            PendingFetchRecord{req_id, mod_id, host_req_id};
    }

    std::string resource_root;
    if (dom_manager_) {
        resource_root = dom_manager_->getResourceRoot();
    }
    const std::string norm_url = normalizeFetchUrl(url);
    auto shared = fetch_state_;

    auto worker = [shared, req_id, mod_id, fetch_key, host_req_id, norm_url, resource_root]() {
        dong::ResourceLoadResult res = dong::loadTextResource(norm_url, resource_root);
        dong::LockGuard<dong::Mutex> lock(shared->mutex);
        if (!shared->alive) return;
        auto pit = shared->pending_by_host_req_id.find(host_req_id);
        if (pit == shared->pending_by_host_req_id.end()) {
            return; // Aborted or reset while in flight
        }
        shared->pending_by_host_req_id.erase(pit);
        auto mit = shared->host_req_id_by_mod_key.find(fetch_key);
        if (mit != shared->host_req_id_by_mod_key.end() && mit->second == host_req_id) {
            shared->host_req_id_by_mod_key.erase(mit);
        }
        shared->completions.push_back(FetchCompletion{req_id, mod_id, std::move(res)});
    };

    const bool is_http = dong::isHttpUrl(norm_url);
#if defined(__wasm__)
    // On Web/Minigames, route both http(s) and relative/app URLs (e.g. "/api/...") through
    // the injected async host fetch handler, which checks VFS first then falls back to fetch().
    const bool try_async_host =
        g_async_fetch_handler != nullptr &&
        norm_url.rfind("data:", 0) != 0 &&
        norm_url.rfind("file://", 0) != 0;
#else
    const bool try_async_host = is_http && g_async_fetch_handler != nullptr;
#endif

    if (try_async_host &&
        g_async_fetch_handler(async_fetch_view_id_, host_req_id, norm_url.data(), norm_url.size(),
                              g_async_fetch_user_data)) {
        return;
    }

    if (is_http) {
#if !defined(__wasm__)
        std::thread(std::move(worker)).detach();
#else
        worker();
#endif
    } else {
        worker();
    }
}

void ScriptHostBridge::abortFetch(uint32_t req_id) {
    if (req_id == 0 || !fetch_state_) return;
    const uint32_t mod_id = currentModuleId();
    const uint64_t fetch_key = makeModuleKey(mod_id, req_id);
    dong::LockGuard<dong::Mutex> lock(fetch_state_->mutex);
    auto mit = fetch_state_->host_req_id_by_mod_key.find(fetch_key);
    if (mit != fetch_state_->host_req_id_by_mod_key.end()) {
        fetch_state_->pending_by_host_req_id.erase(mit->second);
        fetch_state_->host_req_id_by_mod_key.erase(mit);
        return;
    }
    if (mod_id == 0u) {
        for (auto it = fetch_state_->pending_by_host_req_id.begin();
             it != fetch_state_->pending_by_host_req_id.end(); ) {
            if (it->first == req_id || it->second.local_req_id == req_id) {
                const uint64_t k = makeModuleKey(it->second.module_id, it->second.local_req_id);
                fetch_state_->host_req_id_by_mod_key.erase(k);
                it = fetch_state_->pending_by_host_req_id.erase(it);
            } else {
                ++it;
            }
        }
    }
}

bool ScriptHostBridge::completeAsyncFetch(uint32_t req_id,
                                          int32_t status_code,
                                          const char* body,
                                          size_t body_len,
                                          const char* error_msg) {
    if (req_id == 0 || !fetch_state_) return false;
    dong::LockGuard<dong::Mutex> lock(fetch_state_->mutex);
    if (!fetch_state_->alive) return false;

    PendingFetchRecord rec{};
    auto pit = fetch_state_->pending_by_host_req_id.find(req_id);
    if (pit != fetch_state_->pending_by_host_req_id.end()) {
        rec = pit->second;
        fetch_state_->pending_by_host_req_id.erase(pit);
    } else {
        // Fallback for callers that pass local_req_id directly (single-module native tests).
        bool found = false;
        for (auto it = fetch_state_->pending_by_host_req_id.begin();
             it != fetch_state_->pending_by_host_req_id.end(); ++it) {
            if (it->second.local_req_id == req_id) {
                rec = it->second;
                fetch_state_->pending_by_host_req_id.erase(it);
                found = true;
                break;
            }
        }
        if (!found) {
            return false; // Unknown or aborted request
        }
    }

    const uint64_t fetch_key = makeModuleKey(rec.module_id, rec.local_req_id);
    auto mit = fetch_state_->host_req_id_by_mod_key.find(fetch_key);
    if (mit != fetch_state_->host_req_id_by_mod_key.end() && mit->second == rec.host_req_id) {
        fetch_state_->host_req_id_by_mod_key.erase(mit);
    }

    dong::ResourceLoadResult res;
    res.status_code = static_cast<int>(status_code);
    res.success = (status_code >= 200 && status_code < 300);
    if (body && body_len > 0) {
        res.content.assign(body, body_len);
    }
    if (error_msg && error_msg[0]) {
        res.error_msg = error_msg;
    } else if (!res.success) {
        res.error_msg = (status_code > 0)
            ? ("HTTP " + std::to_string(status_code))
            : "Network error";
    }
    fetch_state_->completions.push_back(FetchCompletion{rec.local_req_id, rec.module_id, std::move(res)});
    return true;
}

void ScriptHostBridge::processFetches() {
    if (!engine_ || !fetch_state_) return;

    std::vector<FetchCompletion> ready;
    {
        dong::LockGuard<dong::Mutex> lock(fetch_state_->mutex);
        if (fetch_state_->completions.empty()) return;
        ready.swap(fetch_state_->completions);
    }

    ensureRegistered();
    for (const auto& item : ready) {
        const int32_t status = item.result.status_code != 0
            ? static_cast<int32_t>(item.result.status_code)
            : (item.result.success ? 200 : 0);
        const bool ok = item.result.success && status >= 200 && status < 300;
        engine_->dispatchFetchComplete(
            view_id_, item.req_id, status, ok, item.result.content, item.result.error_msg,
            item.module_id);
    }
}

void ScriptHostBridge::resetFetches() {
    if (!fetch_state_) return;
    dong::LockGuard<dong::Mutex> lock(fetch_state_->mutex);
    fetch_state_->pending_by_host_req_id.clear();
    fetch_state_->host_req_id_by_mod_key.clear();
    fetch_state_->completions.clear();
}

// ============================================================================
// Scene & Overlay Convenience Wrappers
// ============================================================================

uint32_t ScriptHostBridge::sceneAddNode(uint32_t kind, uint32_t parent_id, std::string_view name) {
    return scene_.addNode(kind, parent_id, name);
}

void ScriptHostBridge::sceneRemove(uint32_t id) {
    scene_.removeNode(id);
}

void ScriptHostBridge::sceneSet(uint32_t id, const std::string& prop, const std::string& value) {
    scene_.setProperty(id, prop, value);
}

int32_t ScriptHostBridge::sceneFind(std::string_view name) const {
    return scene_.findNode(name);
}

void ScriptHostBridge::sceneOn(uint32_t id, const std::string& type, uint32_t listener_id) {
    ensureRegistered();
    scene_.addEventListener(id, type, listener_id, engine_, view_id_, currentModuleId());
}

void ScriptHostBridge::sceneClear() {
    scene_.clear();
}

uint32_t ScriptHostBridge::sceneCount() const {
    return scene_.count();
}

void ScriptHostBridge::clearOverlay() {
    overlay().clearOverlay();
}

} // namespace dong::script
