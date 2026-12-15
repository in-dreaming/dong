#include "layout_engine_internal.hpp"
#include "../core/log.h"
#include "../core/profiler.h"
#include "grid_layout.hpp"
#include "sticky_positioning.hpp"
#include <yoga/YGNode.h>
#include <yoga/YGConfig.h>
#include <yoga/Yoga.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <unordered_set>

namespace dong::layout {

using namespace detail;

// DirtyRect implementation
void DirtyRect::expand(float px, float py, float pw, float ph) {
    if (pw <= 0 || ph <= 0) return;
    
    if (is_empty) {
        x = px;
        y = py;
        width = pw;
        height = ph;
        is_empty = false;
    } else {
        float new_x = std::min(x, px);
        float new_y = std::min(y, py);
        float new_right = std::max(x + width, px + pw);
        float new_bottom = std::max(y + height, py + ph);
        x = new_x;
        y = new_y;
        width = new_right - new_x;
        height = new_bottom - new_y;
    }
}

bool DirtyRect::intersects(float px, float py, float pw, float ph) const {
    if (is_empty || pw <= 0 || ph <= 0) return false;
    return !(px + pw <= x || px >= x + width ||
             py + ph <= y || py >= y + height);
}

LayoutNode::~LayoutNode() {
    // Yoga node lifetime is managed by Engine::calculateLayout() via YGNodeFreeRecursive.
    yoga_node = nullptr;
}



Engine::Engine() {
    yoga_config = YGConfigNew();
    if (!yoga_config) {
        DONG_LOG_ERROR("LayoutEngine: failed to create Yoga config");
    } else {
        YGConfigSetContext(yoga_config, this);
        default_style_node_ = YGNodeNewWithConfig(yoga_config);
        scratch_style_node_ = YGNodeNewWithConfig(yoga_config);
    }
}

bool Engine::layoutEntryMatchesOwner(const LayoutNode* ln, const dom::DOMNodePtr& dom_node) noexcept {
    if (!ln || !dom_node || ln->is_anon_wrapper) {
        return false;
    }
    auto locked = ln->owner.lock();
    return locked && locked == dom_node;
}

void Engine::releaseLayoutNodeResources(LayoutNode* ln) {
    if (!ln) {
        return;
    }
    if (ln->has_prev_rect) {
        dirty_rect_.expand(ln->prev_x, ln->prev_y, ln->prev_width, ln->prev_height);
    }
    if (YGNode* yg = ln->yoga_node) {
        if (YGNode* ow = YGNodeGetOwner(yg)) {
            YGNodeRemoveChild(ow, yg);
        }
        YGNodeRemoveAllChildren(yg);
        YGNodeFree(yg);
        ln->yoga_node = nullptr;
    }
}

LayoutNode* Engine::ensureLayoutEntry(const dom::DOMNodePtr& dom_node) {
    if (!dom_node) {
        return nullptr;
    }
    auto it = layout_cache.find(dom_node.get());
    if (it != layout_cache.end()) {
        if (layoutEntryMatchesOwner(it->second.get(), dom_node)) {
            return it->second.get();
        }
        // Stale or ABA-colliding entry: detach and free old YGNode* before replacing.
        releaseLayoutNodeResources(it->second.get());
        shaped_paragraphs_.erase(dom_node.get());
        layout_cache.erase(it);
    }
    auto entry = std::make_unique<LayoutNode>();
    entry->owner = dom_node;
    LayoutNode* raw = entry.get();
    layout_cache.emplace(dom_node.get(), std::move(entry));
    return raw;
}

void Engine::evictStaleLayoutEntry(const dom::DOMNodePtr& dom_node) {
    if (!dom_node) {
        return;
    }
    auto it = layout_cache.find(dom_node.get());
    if (it != layout_cache.end() && !layoutEntryMatchesOwner(it->second.get(), dom_node)) {
        releaseLayoutNodeResources(it->second.get());
        shaped_paragraphs_.erase(dom_node.get());
        layout_cache.erase(it);
    }
}

Engine::~Engine() {
    // Collect every unique Yoga node we own, disconnect all parent/child links first,
    // then free each node once so reparented/shared hierarchies can never double-free.
    std::unordered_set<YGNode*> all_nodes;
    all_nodes.reserve(layout_cache.size() + anon_blocks_.size() + pseudo_before_phantom_owners_.size());

    for (auto& kv : layout_cache) {
        if (kv.second && kv.second->yoga_node) {
            all_nodes.insert(kv.second->yoga_node);
            kv.second->yoga_node = nullptr;
        }
    }
    for (auto& ab : anon_blocks_) {
        if (ab.yoga_node) {
            all_nodes.insert(ab.yoga_node);
            ab.yoga_node = nullptr;
        }
    }
    for (auto& kv : pseudo_before_phantom_owners_) {
        if (kv.first) {
            all_nodes.insert(kv.first);
        }
    }

    for (YGNode* n : all_nodes) {
        YGNodeRemoveAllChildren(n);
    }
    for (YGNode* n : all_nodes) {
        YGNodeFree(n);
    }

    anon_blocks_.clear();
    pseudo_before_phantom_owners_.clear();
    layout_cache.clear();
    shaped_paragraphs_.clear();

    if (scratch_style_node_) {
        YGNodeFree(scratch_style_node_);
        scratch_style_node_ = nullptr;
    }
    if (default_style_node_) {
        YGNodeFree(default_style_node_);
        default_style_node_ = nullptr;
    }
    if (yoga_config) {
        YGConfigFree(yoga_config);
        yoga_config = nullptr;
    }
}

void Engine::freeOwnedAuxYogaNodes(void* owner_dom_ptr) {
    if (!owner_dom_ptr) return;

    // Remove anonymous block wrappers owned by this parent (detaching live child Yoga nodes first).
    auto ab_it = anon_blocks_.begin();
    while (ab_it != anon_blocks_.end()) {
        if (ab_it->parent.get() == owner_dom_ptr) {
            if (YGNode* ayg = ab_it->yoga_node) {
                if (YGNode* ow = YGNodeGetOwner(ayg)) {
                    YGNodeRemoveChild(ow, ayg);
                }
                YGNodeRemoveAllChildren(ayg);
                layout_cache.erase(static_cast<void*>(ayg));
                YGNodeFree(ayg);
                ab_it->yoga_node = nullptr;
            }
            ab_it = anon_blocks_.erase(ab_it);
        } else {
            ++ab_it;
        }
    }

    // Remove phantom ::before Yoga nodes owned by this parent.
    auto ph_it = pseudo_before_phantom_owners_.begin();
    while (ph_it != pseudo_before_phantom_owners_.end()) {
        if (ph_it->second == owner_dom_ptr) {
            if (YGNode* py = ph_it->first) {
                if (YGNode* ow = YGNodeGetOwner(py)) {
                    YGNodeRemoveChild(ow, py);
                }
                YGNodeRemoveAllChildren(py);
                YGNodeFree(py);
            }
            ph_it = pseudo_before_phantom_owners_.erase(ph_it);
        } else {
            ++ph_it;
        }
    }
}

void Engine::markSubtreeLive(const dom::DOMNodePtr& dom_node,
                             std::unordered_map<void*, dom::DOMNodePtr>& live_nodes,
                             std::unordered_set<void*>& live_cache_keys) const {
    if (!dom_node) return;
    live_nodes[dom_node.get()] = dom_node;
    live_cache_keys.insert(dom_node.get());

    for (const auto& child : dom_node->getChildren()) {
        if (!child) continue;
        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            live_cache_keys.insert(child.get());
            continue;
        }
        if (child->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
        const auto& cs = child->getComputedStyle();
        if (cs.display == dom::CSSDisplay::None) continue;
        markSubtreeLive(child, live_nodes, live_cache_keys);
    }
}

void Engine::calculateLayout(dom::DOMNodePtr root, float width, float height) {
    DONG_PROFILE_FUNCTION();

    DONG_LOG_DEBUG("[Layout] calculateLayout begin root=%p size=%.0fx%.0f", (void*)root.get(), width, height);

    if (!root || !yoga_config) return;

    // Prefer the first real element (e.g., <html>) as the Yoga root instead of the #document node
    dom::DOMNodePtr layout_root_dom = root;
    if (root->getType() != dom::DOMNode::NodeType::ELEMENT) {
        auto element_child = firstElementChild(root);
        if (element_child) {
            layout_root_dom = element_child;
        }
    }
    if (!layout_root_dom) return;

    float new_root_font_size = 16.0f;
    {
        const auto& cs = layout_root_dom->getComputedStyle();
        if (cs.font_size > 0.0f && std::isfinite(cs.font_size)) {
            new_root_font_size = cs.font_size;
        }
    }

    const bool viewport_changed = (width != last_layout_width_ ||
                                   height != last_layout_height_ ||
                                   new_root_font_size != last_root_font_size_);
    const bool root_changed = (last_root_dom_.lock() != layout_root_dom);

    viewport_width_ = width;
    viewport_height_ = height;
    root_font_size_ = new_root_font_size;

    // Reset dirty rect for this layout pass
    dirty_rect_ = DirtyRect();

    // Check if any node is dirty; if viewport/root unchanged and tree clean, skip layout entirely
    std::function<bool(const dom::DOMNodePtr&)> hasAnyDirtyNode =
        [&hasAnyDirtyNode](const dom::DOMNodePtr& node) -> bool {
            if (!node) return false;
            if (node->isLayoutDirty()) return true;
            for (const auto& child : node->getChildren()) {
                if (hasAnyDirtyNode(child)) return true;
            }
            return false;
        };

    if (!viewport_changed && !root_changed && !force_full_sync_ && !hasAnyDirtyNode(root)) {
        return;
    }

    const bool full_sync = viewport_changed || root_changed || force_full_sync_;
    force_full_sync_ = false;

    // Synchronize the persistent incremental Yoga tree: only dirty/new subtrees are synced,
    // preserving Yoga's internal measurement cache across all clean subtrees.
    std::unordered_map<void*, dom::DOMNodePtr> live_nodes;
    std::unordered_set<void*> live_cache_keys;
    live_nodes.reserve(layout_cache.size() + 32);
    live_cache_keys.reserve(layout_cache.size() + 32);

    if (layout_root_dom.get() != root.get()) {
        live_cache_keys.insert(root.get());
    }

    YGNode* yoga_root = syncYogaSubtree(layout_root_dom, layout_root_dom, width, height,
                                        full_sync, live_nodes, live_cache_keys);
    if (!yoga_root) return;

    // Prune anonymous wrappers whose owning parent is no longer live; keep live wrappers in live_cache_keys.
    for (auto it = anon_blocks_.begin(); it != anon_blocks_.end(); ) {
        if (it->parent && live_nodes.count(it->parent.get()) > 0 && it->yoga_node) {
            live_cache_keys.insert(static_cast<void*>(it->yoga_node));
            ++it;
        } else {
            if (YGNode* ayg = it->yoga_node) {
                if (YGNode* ow = YGNodeGetOwner(ayg)) {
                    YGNodeRemoveChild(ow, ayg);
                }
                YGNodeRemoveAllChildren(ayg);
                YGNodeFree(ayg);
            }
            it = anon_blocks_.erase(it);
        }
    }

    // Prune phantom ::before nodes whose owning parent is no longer live.
    for (auto it = pseudo_before_phantom_owners_.begin(); it != pseudo_before_phantom_owners_.end(); ) {
        if (it->second && live_nodes.count(it->second) > 0) {
            ++it;
        } else {
            if (YGNode* py = it->first) {
                if (YGNode* ow = YGNodeGetOwner(py)) {
                    YGNodeRemoveChild(ow, py);
                }
                YGNodeRemoveAllChildren(py);
                YGNodeFree(py);
            }
            it = pseudo_before_phantom_owners_.erase(it);
        }
    }

    // Safely detach and free Yoga nodes for removed / display:none / display:contents / ABA-replaced DOM nodes.
    for (auto it = layout_cache.begin(); it != layout_cache.end(); ) {
        bool should_evict = (live_cache_keys.count(it->first) == 0);
        if (!should_evict && it->second && !it->second->is_anon_wrapper) {
            auto locked_owner = it->second->owner.lock();
            if (!locked_owner) {
                should_evict = true;
            } else {
                auto live_it = live_nodes.find(it->first);
                if (live_it != live_nodes.end() && live_it->second != locked_owner) {
                    should_evict = true;
                }
            }
        }
        if (should_evict) {
            releaseLayoutNodeResources(it->second.get());
            shaped_paragraphs_.erase(it->first);
            it = layout_cache.erase(it);
        } else {
            ++it;
        }
    }

    YGNodeCalculateLayout(yoga_root, width, height, YGDirectionLTR);


    // Extract layout info back to cache (recursively). Convert Yoga's relative
    // positions into absolute coordinates so the painter can use them directly.
    // Child matching uses YGNodeGetContext(child_yoga) directly (never a blind DOM iterator),
    // preventing sibling offset desynchronization for display:contents / display:none / inline nodes.
    std::function<void(dom::DOMNodePtr, YGNode*, float, float, float)> extractLayoutRecursive =
        [this, &extractLayoutRecursive, &live_nodes](dom::DOMNodePtr dom_node, YGNode* yoga_node,
                                                     float parent_x, float parent_y,
                                                     float cumulative_sibling_height) {
            if (!dom_node || !yoga_node) return;

            LayoutNode* node_layout = ensureLayoutEntry(dom_node);
            if (!node_layout) return;
            node_layout->yoga_node = yoga_node;

            const bool had_new_layout = YGNodeGetHasNewLayout(yoga_node);
            YGNodeSetHasNewLayout(yoga_node, false);

            const float left = YGNodeLayoutGetLeft(yoga_node);
            const float top = YGNodeLayoutGetTop(yoga_node);
            const float yg_width = YGNodeLayoutGetWidth(yoga_node);
            const float yg_height = YGNodeLayoutGetHeight(yoga_node);

            float new_x = parent_x + left;
            float new_y = parent_y + top;
            float new_width = yg_width;
            float new_height = yg_height;

            const bool height_insane_raw = (!isSaneLayoutCoord(yg_height) || yg_height < 0.0f);

            const auto& style = dom_node->getComputedStyle();
            const std::string node_tag = dom_node->getTagName();

            // If CSS provides an explicit pixel height, enforce it as the expected border-box height.
            if (style.height.isPixel()) {
                const float expected_h = expectedBorderBoxHeightPx(style);
                if (expected_h > 0.0f) {
                    new_height = expected_h;
                }
            }

            // Guard against Yoga returning huge/non-finite heights on scroll container siblings.
            if (!isSaneLayoutCoord(new_height) || new_height < 0.0f) {
                float derived_h = 0.0f;
                const uint32_t dbg_cc = YGNodeGetChildCount(yoga_node);
                for (uint32_t i = 0; i < dbg_cc; ++i) {
                    YGNode* ch = YGNodeGetChild(yoga_node, i);
                    if (!ch) continue;
                    const float ct = YGNodeLayoutGetTop(ch);
                    const float ch_h = YGNodeLayoutGetHeight(ch);
                    if (std::isfinite(ct) && std::isfinite(ch_h)) {
                        derived_h = std::max(derived_h, ct + ch_h);
                    }
                }

                if (isSanePositiveLength(derived_h)) {
                    const float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
                    const float bb = effectiveBorderWidthPx(style, style.border_bottom_width, style.border_bottom_style);
                    new_height = derived_h + pad_bottom + bb;
                } else if (style.height.isPixel()) {
                    const float expected_h = expectedBorderBoxHeightPx(style);
                    if (expected_h > 0.0f) {
                        new_height = expected_h;
                    }
                } else if (node_tag == "input") {
                    float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
                    float pad_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
                    float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
                    new_height = font_size * 1.2f + pad_top + pad_bottom;
                } else {
                    for (const auto& child : dom_node->getChildren()) {
                        if (child && child->getType() == dom::DOMNode::NodeType::TEXT) {
                            float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
                            new_height = font_size * 1.2f;
                            break;
                        }
                    }
                }
            }

            if (!isSaneLayoutCoord(top)) {
                new_y = parent_y + cumulative_sibling_height;
            }

            node_layout->x = new_x;
            node_layout->y = new_y;
            node_layout->width = new_width;
            node_layout->height = new_height;
            node_layout->layout_recalculated = had_new_layout;

            static const char* kDbgClass = []() -> const char* {
                const char* v = std::getenv("DONG_DEBUG_LAYOUT_CLASS");
                return (v && v[0]) ? v : nullptr;
            }();

            if (kDbgClass) {
                const std::string debug_class = dom_node->getAttribute("class");
                if (std::strcmp(kDbgClass, "*") == 0 ||
                    debug_class.find(kDbgClass) != std::string::npos) {
                    const auto& cs = dom_node->getComputedStyle();
                    DONG_LOG_INFO(
                        "[LayoutDump] tag=%s id=%s class=%s css_h_unit=%d css_h=%.1f yoga_h=%.1f extracted_h=%.1f y=%.1f",
                        node_tag.c_str(),
                        dom_node->getAttribute("id").c_str(),
                        debug_class.c_str(),
                        static_cast<int>(cs.height.unit),
                        cs.height.value,
                        yg_height,
                        new_height,
                        new_y);
                }
            }

            // Keep legacy fields and new layout struct in sync (absolute coords)
            node_layout->layout.position[0] = node_layout->x;
            node_layout->layout.position[1] = node_layout->y;
            node_layout->layout.dimensions[0] = node_layout->width;
            node_layout->layout.dimensions[1] = node_layout->height;

            // Debug: dump extracted layout for a specific node id (env cached once).
            // Usage: DONG_DEBUG_LAYOUT_ID=autoContainer (or '*')
            static const char* kDbgId = []() -> const char* {
                const char* v = std::getenv("DONG_DEBUG_LAYOUT_ID");
                return (v && v[0]) ? v : nullptr;
            }();
            if (kDbgId) {
                const std::string id = dom_node->getAttribute("id");
                if ((kDbgId[0] == '*' && kDbgId[1] == '\0') || id == kDbgId) {
                    const auto& cs = dom_node->getComputedStyle();
                    DONG_LOG_INFO(
                        "[LayoutId] tag=%s id=%s display=%s css_w_unit=%d css_w=%.1f yoga_w=%.1f extracted_w=%.1f css_h_unit=%d css_h=%.1f yoga_h=%.1f extracted_h=%.1f top=%.1f y=%.1f",
                        node_tag.c_str(),
                        id.c_str(),
                        toString(cs.display),
                        static_cast<int>(cs.width.unit),
                        cs.width.value,
                        yg_width,
                        new_width,
                        static_cast<int>(cs.height.unit),
                        cs.height.value,
                        yg_height,
                        new_height,
                        top,
                        new_y);
                }
            }

            const uint32_t child_count = YGNodeGetChildCount(yoga_node);
            float child_cumulative_height = 0.0f;
            const float parent_padding_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;

            auto findAnonBlock = [this](YGNode* yg) -> const AnonBlockInfo* {
                for (const auto& ab : anon_blocks_) {
                    if (ab.yoga_node == yg) return &ab;
                }
                return nullptr;
            };

            for (uint32_t yoga_child_index = 0; yoga_child_index < child_count; ++yoga_child_index) {
                YGNode* child_yoga = YGNodeGetChild(yoga_node, yoga_child_index);
                if (!child_yoga) continue;

                const AnonBlockInfo* anon = findAnonBlock(child_yoga);
                if (anon) {
                    YGNodeSetHasNewLayout(child_yoga, false);
                    const float anon_left = YGNodeLayoutGetLeft(child_yoga);
                    const float anon_top = YGNodeLayoutGetTop(child_yoga);
                    const float anon_w = YGNodeLayoutGetWidth(child_yoga);
                    const float anon_h = YGNodeLayoutGetHeight(child_yoga);
                    const float anon_x = node_layout->x + anon_left;
                    const float anon_y = node_layout->y + anon_top;

                    auto& anon_layout = layout_cache[static_cast<void*>(child_yoga)];
                    if (!anon_layout) {
                        anon_layout = std::make_unique<LayoutNode>();
                    }
                    anon_layout->is_anon_wrapper = true;
                    anon_layout->owner.reset();
                    anon_layout->yoga_node = nullptr;
                    anon_layout->x = anon_x;
                    anon_layout->y = anon_y;
                    anon_layout->width = anon_w;
                    anon_layout->height = anon_h;
                    anon_layout->layout.position[0] = anon_x;
                    anon_layout->layout.position[1] = anon_y;
                    anon_layout->layout.dimensions[0] = anon_w;
                    anon_layout->layout.dimensions[1] = anon_h;

                    // Keep lightweight placeholders for non-element (text) children in the anon run.
                    for (const auto& anon_child_dom : anon->children) {
                        if (!anon_child_dom || anon_child_dom->getType() == dom::DOMNode::NodeType::ELEMENT) {
                            continue;
                        }
                        LayoutNode* text_layout = ensureLayoutEntry(anon_child_dom);
                        if (!text_layout) continue;
                        text_layout->x = anon_x;
                        text_layout->y = anon_y;
                        text_layout->width = 0.0f;
                        text_layout->height = 0.0f;
                        text_layout->layout.position[0] = anon_x;
                        text_layout->layout.position[1] = anon_y;
                        text_layout->layout.dimensions[0] = 0.0f;
                        text_layout->layout.dimensions[1] = 0.0f;
                    }

                    // Extract every element child of the anonymous wrapper directly via YGNodeGetContext.
                    const uint32_t anon_child_count = YGNodeGetChildCount(child_yoga);
                    for (uint32_t k = 0; k < anon_child_count; ++k) {
                        YGNode* anon_child_yoga = YGNodeGetChild(child_yoga, k);
                        if (!anon_child_yoga) continue;
                        void* ctx = YGNodeGetContext(anon_child_yoga);
                        auto dom_it = ctx ? live_nodes.find(ctx) : live_nodes.end();
                        if (dom_it != live_nodes.end() && dom_it->second) {
                            extractLayoutRecursive(dom_it->second, anon_child_yoga, anon_x, anon_y, 0.0f);
                        }
                    }

                    child_cumulative_height += anon_h;
                } else if (pseudo_before_phantom_owners_.count(child_yoga) > 0) {
                    YGNodeSetHasNewLayout(child_yoga, false);
                    continue;
                } else {
                    // Resolve the exact owning DOM node directly from Yoga node context.
                    void* ctx = YGNodeGetContext(child_yoga);
                    auto dom_it = ctx ? live_nodes.find(ctx) : live_nodes.end();
                    if (dom_it != live_nodes.end() && dom_it->second) {
                        const dom::DOMNodePtr& child_dom = dom_it->second;
                        extractLayoutRecursive(child_dom, child_yoga,
                                               node_layout->x, node_layout->y,
                                               parent_padding_top + child_cumulative_height);
                        auto child_it = layout_cache.find(child_dom.get());
                        if (child_it != layout_cache.end() && child_it->second) {
                            const float child_h = child_it->second->height;
                            const auto& child_style = child_dom->getComputedStyle();
                            const float mb = child_style.margin_bottom.isPixel() ? child_style.margin_bottom.value : 0.0f;
                            child_cumulative_height += child_h + mb;
                        }
                    }
                }
            }

            if (height_insane_raw && !style.height.isPixel()) {
                float max_rel_bottom = 0.0f;
                for (const auto& ch : dom_node->getChildren()) {
                    if (!ch || ch->getType() != dom::DOMNode::NodeType::ELEMENT) {
                        continue;
                    }
                    auto it = layout_cache.find(ch.get());
                    if (it == layout_cache.end() || !it->second) {
                        continue;
                    }
                    const float rel_bottom = (it->second->y + it->second->height) - new_y;
                    if (std::isfinite(rel_bottom)) {
                        max_rel_bottom = std::max(max_rel_bottom, rel_bottom);
                    }
                }

                if (isSanePositiveLength(max_rel_bottom)) {
                    const float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
                    const float bb = effectiveBorderWidthPx(style, style.border_bottom_width, style.border_bottom_style);
                    const float corrected_h = max_rel_bottom + pad_bottom + bb;
                    if (isSanePositiveLength(corrected_h)) {
                        if (node_layout->height != corrected_h) {
                            node_layout->height = corrected_h;
                            node_layout->layout.dimensions[1] = corrected_h;
                        }
                    }
                }
            }
        };

    extractLayoutRecursive(layout_root_dom, yoga_root, 0.0f, 0.0f, 0.0f);

    layoutBlockFormattingContext(layout_root_dom);
    layoutTableElements(layout_root_dom);
    layoutGridElements(layout_root_dom);
    layoutInlineFormattingContexts(layout_root_dom);
    layoutPositionedElements(layout_root_dom);
    layoutStickyElements(layout_root_dom);

    // Finalize DirtyRect by comparing post-pass final rects against previous frame rects,
    // and expose final absolute offset rects to DOM APIs.
    for (const auto& [dom_ptr, dom_node] : live_nodes) {
        auto it_l = layout_cache.find(dom_ptr);
        if (it_l == layout_cache.end() || !it_l->second) continue;
        LayoutNode* ln = it_l->second.get();
        const bool changed = !ln->has_prev_rect ||
                             std::abs(ln->x - ln->prev_x) > 0.01f ||
                             std::abs(ln->y - ln->prev_y) > 0.01f ||
                             std::abs(ln->width - ln->prev_width) > 0.01f ||
                             std::abs(ln->height - ln->prev_height) > 0.01f;
        if (changed) {
            if (ln->has_prev_rect) {
                dirty_rect_.expand(ln->prev_x, ln->prev_y, ln->prev_width, ln->prev_height);
            }
            dirty_rect_.expand(ln->x, ln->y, ln->width, ln->height);
        }
        ln->prev_x = ln->x;
        ln->prev_y = ln->y;
        ln->prev_width = ln->width;
        ln->prev_height = ln->height;
        ln->has_prev_rect = true;
        if (dom_node) {
            dom_node->setOffsetRect(ln->y, ln->x, ln->width, ln->height);
        }
    }

    if (layout_root_dom.get() != root.get()) {
        if (LayoutNode* doc_layout = ensureLayoutEntry(root)) {
            doc_layout->x = 0.0f;
            doc_layout->y = 0.0f;
            doc_layout->width = width;
            doc_layout->height = height;
            doc_layout->layout.position[0] = 0.0f;
            doc_layout->layout.position[1] = 0.0f;
            doc_layout->layout.dimensions[0] = width;
            doc_layout->layout.dimensions[1] = height;
            doc_layout->prev_x = 0.0f;
            doc_layout->prev_y = 0.0f;
            doc_layout->prev_width = width;
            doc_layout->prev_height = height;
            doc_layout->has_prev_rect = true;
            doc_layout->yoga_node = nullptr;
        }
    }

    last_layout_width_ = width;
    last_layout_height_ = height;
    last_root_font_size_ = root_font_size_;
    last_root_dom_ = layout_root_dom;
}

const LayoutNode* Engine::getLayout(dom::DOMNodePtr node) const {
    if (!node) return nullptr;

    auto it = layout_cache.find(node.get());
    if (it != layout_cache.end() && layoutEntryMatchesOwner(it->second.get(), node)) {
        return it->second.get();
    }
    return nullptr;
}

LayoutNode* Engine::getLayoutMutable(dom::DOMNodePtr node) {
    if (!node) return nullptr;

    auto it = layout_cache.find(node.get());
    if (it != layout_cache.end() && layoutEntryMatchesOwner(it->second.get(), node)) {
        return it->second.get();
    }
    return nullptr;
}

void Engine::markDirty(dom::DOMNodePtr node) {
    if (!node) return;
    node->markLayoutDirty();
    shaped_paragraphs_.erase(node.get());

    // Only call YGNodeMarkDirty on leaf nodes with a custom measure function (Yoga precondition).
    const LayoutNode* layout = getLayout(node);
    if (layout && layout->yoga_node && YGNodeHasMeasureFunc(layout->yoga_node)) {
        YGNodeMarkDirty(layout->yoga_node);
    }
}

void Engine::invalidateTextLayoutForFontChange() {
    shaped_paragraphs_.clear();
    force_full_sync_ = true;
    for (auto& kv : layout_cache) {
        if (!kv.second) continue;
        if (kv.second->yoga_node && YGNodeHasMeasureFunc(kv.second->yoga_node)) {
            YGNodeMarkDirty(kv.second->yoga_node);
        }
        if (auto owner = kv.second->owner.lock()) {
            owner->markLayoutDirty();
        }
    }
}

float Engine::parsePixelValue(const dom::CSSValue& value, float parent_size) {
    switch (value.unit) {
        case dom::CSSValue::Unit::PIXEL:
            return value.value;
        case dom::CSSValue::Unit::PERCENT:
            // If given as percent but we need pixels, use 0 as fallback
            // (caller should use parsePercentValue for percentages)
            return 0.0f;
        case dom::CSSValue::Unit::AUTO:
        case dom::CSSValue::Unit::INHERIT:
            return 0.0f;
        default:
            return 0.0f;
    }
}

float Engine::parsePercentValue(const dom::CSSValue& value, float parent_size) {
    if (value.unit == dom::CSSValue::Unit::PERCENT && parent_size > 0) {
        return (value.value / 100.0f) * parent_size;
    }
    return 0.0f;
}

void Engine::destroyYogaNode(YGNode* node) {
    if (node) {
        YGNodeFree(node);
    }
}

} // namespace dong::layout
