#include "layout_engine_internal.hpp"
#include "../core/log.h"
#include "aspect_ratio_resolver.hpp"
#include "display_contents.hpp"
#include <yoga/YGNode.h>
#include <yoga/YGConfig.h>
#include <yoga/Yoga.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace dong::layout {

namespace detail {

// Collapse vertical margins between two sibling block-like elements so that

// the gap between them is closer to CSS's max(margin-bottom, margin-top)
// instead of a simple sum. This is a simplified approximation that focuses
// on pixel margins and common block layouts.
void collapseVerticalMarginBetweenSiblings(const dom::DOMNodePtr& prev_node,
                                           YGNode* prev_yoga,
                                           const dom::DOMNodePtr& curr_node,
                                           YGNode* curr_yoga) {
    if (!prev_node || !curr_node || !prev_yoga || !curr_yoga) {
        return;
    }

    // BFC blocks margin collapse
    auto parent = curr_node->getParentNode();
    if (parent && parent->getComputedStyle().creates_block_formatting_context) {
        return;
    }

    const auto& prev_style = prev_node->getComputedStyle();
    const auto& curr_style = curr_node->getComputedStyle();

    // Do not attempt to collapse margins for flex items or non-visible blocks here.
    if (prev_style.layout_mode == dom::LayoutMode::Flex ||
        curr_style.layout_mode == dom::LayoutMode::Flex) {
        return;
    }

    float prev_mb = 0.0f;
    if (prev_style.margin_bottom.isPixel()) {
        prev_mb = prev_style.margin_bottom.value;
    } else if (prev_style.margin_bottom.unit == dom::CSSValue::Unit::EM) {
        prev_mb = prev_style.margin_bottom.value * prev_style.font_size;
    } else if (prev_style.margin_bottom.unit == dom::CSSValue::Unit::REM) {
        prev_mb = prev_style.margin_bottom.value * 16.0f; // fallback root font size
    }

    float curr_mt = 0.0f;
    if (curr_style.margin_top.isPixel()) {
        curr_mt = curr_style.margin_top.value;
    } else if (curr_style.margin_top.unit == dom::CSSValue::Unit::EM) {
        curr_mt = curr_style.margin_top.value * curr_style.font_size;
    } else if (curr_style.margin_top.unit == dom::CSSValue::Unit::REM) {
        curr_mt = curr_style.margin_top.value * 16.0f; // fallback root font size
    }

    if (prev_mb <= 0.0f || curr_mt <= 0.0f) {
        return;
    }

    // We want gap = prev_mb + adjusted_top ~= max(prev_mb, curr_mt).
    // Setting adjusted_top = max(curr_mt - prev_mb, 0) achieves that:
    // - If curr_mt >= prev_mb: gap = prev_mb + (curr_mt - prev_mb) = curr_mt
    // - If curr_mt <  prev_mb: gap = prev_mb
    float adjusted_top = curr_mt - prev_mb;
    if (adjusted_top < 0.0f) {
        adjusted_top = 0.0f;
    }

    YGNodeStyleSetMargin(curr_yoga, YGEdgeTop, adjusted_top);
}

} // namespace detail

using namespace detail;

YGNode* Engine::syncYogaSubtree(const dom::DOMNodePtr& dom_node,
                                const dom::DOMNodePtr& layout_root_dom,
                                float root_width, float root_height,
                                bool full_sync,
                                std::unordered_map<void*, dom::DOMNodePtr>& live_nodes,
                                std::unordered_set<void*>& live_cache_keys) {
    if (!dom_node || !yoga_config) return nullptr;

    live_nodes[dom_node.get()] = dom_node;
    live_cache_keys.insert(dom_node.get());

    LayoutNode* node_layout = ensureLayoutEntry(dom_node);
    if (!node_layout) return nullptr;

    YGNode* yoga_node = node_layout->yoga_node;
    const bool is_new = (yoga_node == nullptr);
    const bool needs_sync = is_new || full_sync || dom_node->isLayoutDirty();

    // Clean subtree with an existing persistent Yoga node: preserve Yoga's layout cache untouched.
    if (!needs_sync) {
        markSubtreeLive(dom_node, live_nodes, live_cache_keys);
        return yoga_node;
    }

    if (is_new) {
        yoga_node = YGNodeNewWithConfig(yoga_config);
        if (!yoga_node) return nullptr;
        node_layout->yoga_node = yoga_node;
    }
    YGNodeSetContext(yoga_node, dom_node.get());

    // 1. Sync children first so we know whether this Yoga node is a leaf (0 Yoga children).
    syncChildYogaNodes(dom_node, yoga_node, layout_root_dom, root_width, root_height,
                       full_sync, live_nodes, live_cache_keys);

    const bool use_measure_func = (YGNodeGetChildCount(yoga_node) == 0) && shouldUseTextMeasureFunc(dom_node);

    // 2. Map styles onto scratch_style_node_ and copy via YGNodeCopyStyle so unchanged styles
    //    do not unnecessarily invalidate Yoga's measurement cache, while removed properties reset cleanly.
    YGNodeCopyStyle(scratch_style_node_, default_style_node_);
    applyDOMStylesToYoga(dom_node, scratch_style_node_, use_measure_func);
    if (dom_node->getComputedStyle().aspect_ratio > 0.0f) {
        resolveAspectRatio(dom_node, scratch_style_node_);
    }
    if (dom_node.get() == layout_root_dom.get()) {
        YGNodeStyleSetWidth(scratch_style_node_, root_width);
        YGNodeStyleSetHeight(scratch_style_node_, root_height);
    }
    YGNodeCopyStyle(yoga_node, scratch_style_node_);

    // 3. Attach/update/clear custom text measure function on leaf Yoga nodes.
    if (use_measure_func) {
        if (!YGNodeHasMeasureFunc(yoga_node)) {
            YGNodeSetMeasureFunc(yoga_node, &yogaTextMeasureCallback);
        }
        YGNodeMarkDirty(yoga_node);
    } else if (YGNodeHasMeasureFunc(yoga_node)) {
        YGNodeSetMeasureFunc(yoga_node, nullptr);
    }

    return yoga_node;
}

void Engine::collectDesiredChildYogaNodes(const dom::DOMNodePtr& dom_node,
                                          const dom::DOMNodePtr& aux_owner_dom,
                                          const dom::DOMNodePtr& layout_root_dom,
                                          float root_width, float root_height,
                                          bool full_sync,
                                          std::unordered_map<void*, dom::DOMNodePtr>& live_nodes,
                                          std::unordered_set<void*>& live_cache_keys,
                                          std::vector<YGNode*>& desired_children) {
    if (!dom_node) return;
    const auto& parent_style = dom_node->getComputedStyle();

    if (dom_node->getTagName() == "select") {
        return;
    }

    const bool parent_is_block_like = (parent_style.layout_mode == dom::LayoutMode::Block);
    bool has_inline_element_child = false;
    for (const auto& ch : dom_node->getChildren()) {
        if (!ch || ch->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
        const auto& cs = ch->getComputedStyle();
        if (cs.display == dom::CSSDisplay::None) continue;
        if (cs.position == dom::CSSPosition::Absolute || cs.position == dom::CSSPosition::Fixed) continue;
        if (isInlineLevelDisplay(cs.display)) {
            has_inline_element_child = true;
            break;
        }
    }
    // Only synthesize anonymous block wrappers when a block container actually has
    // mixed block+inline children or inline-level ELEMENT children. Pure text-only
    // leaf blocks must stay childless in Yoga so YGNodeSetMeasureFunc can attach
    // and compute exact wrapped multiline text dimensions.
    const bool needs_anon_wrapping =
        parent_is_block_like &&
        (hasMixedBlockInlineChildren(dom_node) || has_inline_element_child);

    auto restoreBaseTopMarginIfClean = [this](const dom::DOMNodePtr& ch, YGNode* ch_yoga) {
        if (!ch || !ch_yoga || ch->isLayoutDirty()) return;
        const auto& cs = ch->getComputedStyle();
        const auto& mt = cs.margin_top;
        if (mt.isPixel()) {
            YGNodeStyleSetMargin(ch_yoga, YGEdgeTop, mt.value);
        } else if (mt.isPercent()) {
            YGNodeStyleSetMarginPercent(ch_yoga, YGEdgeTop, mt.value);
        } else if (mt.isAuto()) {
            YGNodeStyleSetMarginAuto(ch_yoga, YGEdgeTop);
        } else if (mt.unit == dom::CSSValue::Unit::EM) {
            YGNodeStyleSetMargin(ch_yoga, YGEdgeTop, mt.value * cs.font_size);
        } else if (mt.unit == dom::CSSValue::Unit::REM) {
            YGNodeStyleSetMargin(ch_yoga, YGEdgeTop, mt.value * root_font_size_);
        }
    };

    dom::DOMNodePtr prev_element_child;
    YGNode* prev_child_yoga = nullptr;

    auto flushAnonWrapper = [&](std::vector<dom::DOMNodePtr>& inline_run) {
        if (inline_run.empty()) return;

        YGNode* anon_yoga = YGNodeNewWithConfig(yoga_config);
        if (!anon_yoga) { inline_run.clear(); return; }
        YGNodeSetContext(anon_yoga, nullptr);

        YGNodeStyleSetDisplay(anon_yoga, YGDisplayFlex);
        YGNodeStyleSetFlexDirection(anon_yoga, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(anon_yoga, YGWrapWrap);
        YGNodeStyleSetAlignItems(anon_yoga, YGAlignFlexStart);

        bool has_text_child = false;

        for (const auto& inline_child : inline_run) {
            if (!inline_child) continue;
            if (inline_child->getType() == dom::DOMNode::NodeType::TEXT) {
                evictStaleLayoutEntry(inline_child);
                live_cache_keys.insert(inline_child.get());
                std::string text = collapseWhitespace(inline_child->getRawTextContent());
                if (!text.empty() && !isWhitespaceOnlyText(text)) {
                    has_text_child = true;
                }
                continue;
            }

            YGNode* child_yoga = syncYogaSubtree(inline_child, layout_root_dom, root_width, root_height,
                                                 full_sync, live_nodes, live_cache_keys);
            if (child_yoga) {
                if (YGNode* cur_owner = YGNodeGetOwner(child_yoga)) {
                    YGNodeRemoveChild(cur_owner, child_yoga);
                }
                YGNodeInsertChild(anon_yoga, child_yoga, YGNodeGetChildCount(anon_yoga));
            }
        }

        if (has_text_child) {
            InlineMetrics metrics{};
            if (computeInlineMetricsForNode(dom_node, metrics, parent_style.font_size, text_shaper_) && metrics.line_height_px > 0.0f) {
                YGNodeStyleSetMinHeight(anon_yoga, metrics.line_height_px);
            } else {
                float fs = parent_style.font_size > 0.0f ? parent_style.font_size : 16.0f;
                YGNodeStyleSetMinHeight(anon_yoga, fs * 1.2f);
            }
        }

        if (parent_is_block_like && prev_child_yoga && !inline_run.empty()) {
            collapseVerticalMarginBetweenSiblings(prev_element_child, prev_child_yoga,
                                                  inline_run.front(), anon_yoga);
        }

        desired_children.push_back(anon_yoga);
        live_cache_keys.insert(static_cast<void*>(anon_yoga));

        AnonBlockInfo info;
        info.yoga_node = anon_yoga;
        info.parent = aux_owner_dom;
        info.children = inline_run;
        anon_blocks_.push_back(std::move(info));

        prev_element_child = inline_run.back();
        prev_child_yoga = anon_yoga;
        inline_run.clear();
    };

    // Inject phantom Yoga node for inline ::before in block-only containers
    if (parent_is_block_like && !needs_anon_wrapping) {
        auto pseudo_before = dom_node->getPseudoBefore();
        if (pseudo_before) {
            const auto& ps = pseudo_before->getComputedStyle();
            const bool is_inline_pseudo = (ps.display == dom::CSSDisplay::Inline || ps.display == dom::CSSDisplay::InlineBlock);
            const bool has_content = !ps.rare().content_raw.empty() || !ps.rare().content_tokens.empty();
            if (is_inline_pseudo && has_content) {
                bool has_block_children = false;
                for (const auto& child : dom_node->getChildren()) {
                    if (child && child->getType() == dom::DOMNode::NodeType::ELEMENT) {
                        const auto& cs = child->getComputedStyle();
                        if (cs.display != dom::CSSDisplay::None && !isInlineLevelDisplay(cs.display) &&
                            cs.position != dom::CSSPosition::Absolute && cs.position != dom::CSSPosition::Fixed) {
                            has_block_children = true;
                            break;
                        }
                    }
                }
                if (has_block_children) {
                    float before_fs = ps.font_size > 0.0f ? ps.font_size : parent_style.font_size;
                    if (before_fs <= 0.0f) before_fs = 16.0f;
                    float phantom_height = before_fs * 1.4f;

                    InlineMetrics metrics{};
                    if (computeInlineMetricsForNode(dom_node, metrics, before_fs, text_shaper_) && metrics.line_height_px > 0.0f) {
                        phantom_height = metrics.line_height_px;
                    }

                    YGNode* phantom = YGNodeNewWithConfig(yoga_config);
                    if (phantom) {
                        YGNodeSetContext(phantom, nullptr);
                        YGNodeStyleSetHeight(phantom, phantom_height);
                        desired_children.push_back(phantom);
                        pseudo_before_phantom_owners_[phantom] = aux_owner_dom.get();
                    }
                }
            }
        }
    }

    if (needs_anon_wrapping) {
        std::vector<dom::DOMNodePtr> current_inline_run;

        for (const auto& child : dom_node->getChildren()) {
            if (!child) continue;

            if (child->getType() == dom::DOMNode::NodeType::TEXT) {
                std::string text = collapseWhitespace(child->getRawTextContent());
                if (!text.empty() && !isWhitespaceOnlyText(text)) {
                    current_inline_run.push_back(child);
                }
                continue;
            }

            if (child->getType() != dom::DOMNode::NodeType::ELEMENT) continue;

            const auto& cs = child->getComputedStyle();
            if (cs.display == dom::CSSDisplay::None) continue;

            if (shouldSkipLayoutNode(cs)) {
                flushAnonWrapper(current_inline_run);
                collectDesiredChildYogaNodes(child, aux_owner_dom, layout_root_dom, root_width, root_height,
                                             full_sync, live_nodes, live_cache_keys, desired_children);
                continue;
            }

            const bool is_inline = isInlineLevelDisplay(cs.display);
            const bool is_out_of_flow = (cs.position == dom::CSSPosition::Absolute || cs.position == dom::CSSPosition::Fixed);

            if (is_inline && !is_out_of_flow) {
                current_inline_run.push_back(child);
            } else {
                flushAnonWrapper(current_inline_run);

                YGNode* child_yoga = syncYogaSubtree(child, layout_root_dom, root_width, root_height,
                                                     full_sync, live_nodes, live_cache_keys);
                if (child_yoga) {
                    if (parent_is_block_like) {
                        restoreBaseTopMarginIfClean(child, child_yoga);
                        if (prev_child_yoga) {
                            collapseVerticalMarginBetweenSiblings(prev_element_child, prev_child_yoga,
                                                                  child, child_yoga);
                        }
                    }
                    desired_children.push_back(child_yoga);
                    prev_element_child = child;
                    prev_child_yoga = child_yoga;
                }
            }
        }
        flushAnonWrapper(current_inline_run);
    } else {
        const bool parent_is_flex_container = (parent_style.layout_mode == dom::LayoutMode::Flex);
        for (const auto& child : dom_node->getChildren()) {
            if (!child) continue;
            if (child->getType() == dom::DOMNode::NodeType::TEXT) {
                evictStaleLayoutEntry(child);
                live_cache_keys.insert(child.get());
                continue;
            }
            if (child->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
            const auto& cs = child->getComputedStyle();

            if (cs.display == dom::CSSDisplay::None) continue;

            const bool is_out_of_flow =
                (cs.position == dom::CSSPosition::Absolute || cs.position == dom::CSSPosition::Fixed);

            // CSS blockifies out-of-flow (position: absolute/fixed) inline/inline-block
            // elements, so only skip in-flow inline elements in non-flex containers.
            if (!parent_is_flex_container && !is_out_of_flow && isInlineLevelDisplay(cs.display)) {
                continue;
            }

            if (shouldSkipLayoutNode(cs)) {
                collectDesiredChildYogaNodes(child, aux_owner_dom, layout_root_dom, root_width, root_height,
                                             full_sync, live_nodes, live_cache_keys, desired_children);
                continue;
            }

            YGNode* child_yoga = syncYogaSubtree(child, layout_root_dom, root_width, root_height,
                                                 full_sync, live_nodes, live_cache_keys);
            if (child_yoga) {
                if (parent_is_block_like && !is_out_of_flow) {
                    restoreBaseTopMarginIfClean(child, child_yoga);
                    if (prev_child_yoga) {
                        collapseVerticalMarginBetweenSiblings(prev_element_child, prev_child_yoga,
                                                              child, child_yoga);
                    }
                    prev_element_child = child;
                    prev_child_yoga = child_yoga;
                }
                desired_children.push_back(child_yoga);
            }
        }
    }
}

void Engine::syncChildYogaNodes(const dom::DOMNodePtr& dom_node,
                                YGNode* yoga_node,
                                const dom::DOMNodePtr& layout_root_dom,
                                float root_width, float root_height,
                                bool full_sync,
                                std::unordered_map<void*, dom::DOMNodePtr>& live_nodes,
                                std::unordered_set<void*>& live_cache_keys) {
    if (!dom_node || !yoga_node) return;

    // Release previously owned anonymous wrappers and phantom ::before nodes for this dirty parent.
    freeOwnedAuxYogaNodes(dom_node.get());

    std::vector<YGNode*> desired_children;
    desired_children.reserve(dom_node->getChildren().size());
    collectDesiredChildYogaNodes(dom_node, dom_node, layout_root_dom, root_width, root_height,
                                 full_sync, live_nodes, live_cache_keys, desired_children);

    // Check if the child pointer sequence is already identical to avoid invalidating Yoga's cache.
    const uint32_t current_count = YGNodeGetChildCount(yoga_node);
    bool children_match = (current_count == desired_children.size());
    if (children_match) {
        for (uint32_t i = 0; i < current_count; ++i) {
            if (YGNodeGetChild(yoga_node, i) != desired_children[i]) {
                children_match = false;
                break;
            }
        }
    }

    if (!children_match) {
        // Yoga forbids adding children to a node that has a custom measure function.
        if (!desired_children.empty() && YGNodeHasMeasureFunc(yoga_node)) {
            YGNodeSetMeasureFunc(yoga_node, nullptr);
        }
        YGNodeRemoveAllChildren(yoga_node);
        for (size_t i = 0; i < desired_children.size(); ++i) {
            YGNode* ch = desired_children[i];
            if (!ch) continue;
            if (YGNode* cur_owner = YGNodeGetOwner(ch)) {
                YGNodeRemoveChild(cur_owner, ch);
            }
            YGNodeInsertChild(yoga_node, ch, YGNodeGetChildCount(yoga_node));
        }
    }
}

} // namespace dong::layout
