#include "layout_engine_internal.hpp"
#include "../core/log.h"
#include "sticky_positioning.hpp"
#include <yoga/Yoga.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace dong::layout {

using namespace detail;

// ---------------------------------------------------------------------------
// shiftSubtreeY: Shift a DOM subtree (element or text node) by dy pixels
// vertically, updating all layout_cache entries recursively.
// ---------------------------------------------------------------------------
void Engine::shiftSubtreeY(const dom::DOMNodePtr& n, float dy) {
    if (!n) return;
    if (n->getType() == dom::DOMNode::NodeType::TEXT) {
        auto itn = layout_cache.find(n.get());
        if (itn != layout_cache.end() && itn->second) {
            LayoutNode* ln = itn->second.get();
            ln->y += dy;
            ln->layout.position[1] = ln->y;
        }
        return;
    }
    if (n->getType() != dom::DOMNode::NodeType::ELEMENT) return;
    auto itn = layout_cache.find(n.get());
    if (itn != layout_cache.end() && itn->second) {
        LayoutNode* ln = itn->second.get();
        ln->y += dy;
        ln->layout.position[1] = ln->y;
        dirty_rect_.expand(ln->x, ln->y, ln->width, ln->height);
    }
    for (const auto& ch : n->getChildren()) {
        if (!ch) continue;
        if (ch->getType() == dom::DOMNode::NodeType::TEXT) {
            auto it_text = layout_cache.find(ch.get());
            if (it_text != layout_cache.end() && it_text->second) {
                LayoutNode* tln = it_text->second.get();
                tln->y += dy;
                tln->layout.position[1] = tln->y;
            }
            continue;
        }
        if (ch->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
        const auto& cs = ch->getComputedStyle();
        if (cs.display == dom::CSSDisplay::None) continue;
        if (cs.position == dom::CSSPosition::Absolute || cs.position == dom::CSSPosition::Fixed) continue;
        shiftSubtreeY(ch, dy);
    }
}

void Engine::shiftSubtreeXY(const dom::DOMNodePtr& n, float dx, float dy, bool skip_fixed_descendants) {
    if (!n) return;
    if (dx == 0.0f && dy == 0.0f) return;

    auto apply_shift = [&](const dom::DOMNodePtr& node) {
        auto it = layout_cache.find(node.get());
        if (it != layout_cache.end() && it->second) {
            LayoutNode* ln = it->second.get();
            ln->x += dx;
            ln->y += dy;
            ln->layout.position[0] = ln->x;
            ln->layout.position[1] = ln->y;
            dirty_rect_.expand(ln->x, ln->y, ln->width, ln->height);
        }
    };

    std::vector<dom::DOMNodePtr> stack;
    stack.reserve(32);
    stack.push_back(n);

    while (!stack.empty()) {
        dom::DOMNodePtr cur = stack.back();
        stack.pop_back();
        if (!cur) continue;

        if (cur->getType() == dom::DOMNode::NodeType::TEXT) {
            apply_shift(cur);
            continue;
        }
        if (cur->getType() != dom::DOMNode::NodeType::ELEMENT) {
            continue;
        }

        const auto& cs = cur->getComputedStyle();
        if (cs.display == dom::CSSDisplay::None) {
            continue;
        }
        if (skip_fixed_descendants && cur.get() != n.get() && cs.position == dom::CSSPosition::Fixed) {
            continue;
        }

        apply_shift(cur);

        for (const auto& ch : cur->getChildren()) {
            if (ch) {
                stack.push_back(ch);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// shiftAnonWrapperY: Shift an anonymous wrapper and all its children by dy.
// ---------------------------------------------------------------------------
void Engine::shiftAnonWrapperY(const AnonBlockInfo& ab, float dy) {
    // Shift the wrapper's own layout entry (keyed by YGNode*)
    auto it_wrap = layout_cache.find(static_cast<void*>(ab.yoga_node));
    if (it_wrap != layout_cache.end() && it_wrap->second) {
        LayoutNode* wln = it_wrap->second.get();
        wln->y += dy;
        wln->layout.position[1] = wln->y;
        dirty_rect_.expand(wln->x, wln->y, wln->width, wln->height);
    }
    // Shift each DOM child inside the wrapper
    for (const auto& child : ab.children) {
        shiftSubtreeY(child, dy);
    }
}

// ---------------------------------------------------------------------------
// adjustSiblingYPositions: For a given parent node, adjust Y positions of
// its normal-flow children (including anonymous wrappers) so that siblings
// don't overlap after IFC height expansion.
//
// This builds an ordered "flow item" list that interleaves block-level DOM
// children with anonymous wrappers, then ensures each item's Y >= prev bottom.
// ---------------------------------------------------------------------------
void Engine::adjustSiblingYPositions(const dom::DOMNodePtr& node,
                                     LayoutNode* layout,
                                     const dom::ComputedStyle& style) {
    // A flow item is either a block-level DOM child or an anonymous wrapper.
    struct FlowItem {
        dom::DOMNodePtr dom_child;         // non-null for block DOM child
        const AnonBlockInfo* anon = nullptr; // non-null for anonymous wrapper
    };

    // Collect anonymous wrappers for this parent
    std::vector<const AnonBlockInfo*> parent_anon_blocks;
    for (const auto& ab : anon_blocks_) {
        if (ab.parent.get() == node.get()) {
            parent_anon_blocks.push_back(&ab);
        }
    }

    // Build the ordered flow item list by iterating DOM children.
    // Block children are added directly. When we encounter an inline/inline-block
    // child that is the first child of an anonymous wrapper, we add the wrapper
    // as a single flow item and skip the rest of its children.
    std::vector<FlowItem> flow_items;
    std::unordered_set<const AnonBlockInfo*> visited_anons;

    for (const auto& child : node->getChildren()) {
        if (!child) {
            continue;
        }

        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            std::string text = collapseWhitespace(child->getRawTextContent());
            if (text.empty()) {
                continue;
            }

            // Text counts as inline-level content: it can be the start of an anonymous wrapper.
            for (const auto* ab : parent_anon_blocks) {
                if (visited_anons.count(ab)) continue;
                if (!ab->children.empty() && ab->children[0].get() == child.get()) {
                    flow_items.push_back({nullptr, ab});
                    visited_anons.insert(ab);
                    break;
                }
            }
            continue;
        }

        if (child->getType() != dom::DOMNode::NodeType::ELEMENT) {
            continue;
        }

        const auto& child_style = child->getComputedStyle();
        if (child_style.display == dom::CSSDisplay::None ||
            child_style.position == dom::CSSPosition::Absolute ||
            child_style.position == dom::CSSPosition::Fixed) {
            continue;
        }

        bool is_inline = (child_style.display == dom::CSSDisplay::Inline ||
                          child_style.display == dom::CSSDisplay::InlineBlock);
        if (is_inline) {
            // Check if this child is the first node of an anonymous wrapper
            for (const auto* ab : parent_anon_blocks) {
                if (visited_anons.count(ab)) continue;
                if (!ab->children.empty() && ab->children[0].get() == child.get()) {
                    flow_items.push_back({nullptr, ab});
                    visited_anons.insert(ab);
                    break;
                }
            }
            // If it's an inline child belonging to an already-visited wrapper, skip it.
            continue;
        }

        // Block-level DOM child
        auto child_it = layout_cache.find(child.get());
        if (child_it == layout_cache.end() || !child_it->second) {
            continue;
        }
        flow_items.push_back({child, nullptr});
    }

    // Now iterate the flow items and adjust Y positions.
    // For each item, compute expected_y from the (already-shifted) previous sibling.
    // Shift the current item by exactly (expected_y - current_y) when positive.
    // Because shiftSubtreeY modifies item_layout->y in place, prev_layout->y
    // already reflects corrections when we process the next item.
    bool any_shifted = false;
    LayoutNode* prev_layout = nullptr;
    float prev_margin_bottom = 0.0f;

    for (auto& item : flow_items) {
        LayoutNode* item_layout = nullptr;
        float item_margin_top = 0.0f;

        if (item.dom_child) {
            auto it = layout_cache.find(item.dom_child.get());
            if (it != layout_cache.end() && it->second) {
                item_layout = it->second.get();
            }
            const auto& cs = item.dom_child->getComputedStyle();
            item_margin_top = cs.margin_top.isPixel() ? cs.margin_top.value : 0.0f;
        } else if (item.anon) {
            auto it = layout_cache.find(static_cast<void*>(item.anon->yoga_node));
            if (it != layout_cache.end() && it->second) {
                item_layout = it->second.get();
            }
        }

        if (!item_layout) continue;

        if (prev_layout) {
            float expected_y = prev_layout->y + prev_layout->height
                             + prev_margin_bottom + item_margin_top;
            float shift = expected_y - item_layout->y;
            if (shift > 0.1f) {
                if (item.dom_child) {
                    shiftSubtreeY(item.dom_child, shift);
                } else if (item.anon) {
                    shiftAnonWrapperY(*item.anon, shift);
                }
                any_shifted = true;
            }
        }

        prev_layout = item_layout;
        if (item.dom_child) {
            const auto& cs = item.dom_child->getComputedStyle();
            prev_margin_bottom = cs.margin_bottom.isPixel() ? cs.margin_bottom.value : 0.0f;
        } else {
            prev_margin_bottom = 0.0f;
        }
    }

    // Update container height if children were shifted
    if (any_shifted && !style.height.isPixel()) {
        float pad_bottom = style.padding_bottom.isPixel()
                          ? style.padding_bottom.value : 0.0f;
        float max_bottom = layout->y;

        // Check block DOM children
        for (const auto& child : node->getChildren()) {
            if (!child || child->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
            const auto& cs = child->getComputedStyle();
            if (cs.display == dom::CSSDisplay::None || cs.position == dom::CSSPosition::Absolute || cs.position == dom::CSSPosition::Fixed) continue;
            auto it = layout_cache.find(child.get());
            if (it != layout_cache.end() && it->second) {
                float mb = cs.margin_bottom.isPixel() ? cs.margin_bottom.value : 0.0f;
                float bottom = it->second->y + it->second->height + mb;
                if (bottom > max_bottom) max_bottom = bottom;
            }
        }
        // Also check anonymous wrappers
        for (const auto* ab : parent_anon_blocks) {
            auto it = layout_cache.find(static_cast<void*>(ab->yoga_node));
            if (it != layout_cache.end() && it->second) {
                float bottom = it->second->y + it->second->height;
                if (bottom > max_bottom) max_bottom = bottom;
            }
        }

        float new_height = max_bottom - layout->y + pad_bottom;

        if (auto max_h = max_height_border_box_px(style)) {
            if (new_height > *max_h) {
                new_height = *max_h;
            }
            if (layout->height > *max_h) {
                layout->height = *max_h;
                layout->layout.dimensions[1] = *max_h;
                dirty_rect_.expand(layout->x, layout->y, layout->width, layout->height);
            }
        }

        if (new_height > layout->height) {
            layout->height = new_height;
            layout->layout.dimensions[1] = new_height;
            dirty_rect_.expand(layout->x, layout->y, layout->width, layout->height);
        }
    }
}

void Engine::layoutPositionedElements(dom::DOMNodePtr root) {
    if (!root) {
        return;
    }
    if (std::getenv("DONG_DEBUG_FIXED")) {
        std::fprintf(stderr, "[FixedDebug] layoutPositionedElements called\n");
        std::fflush(stderr);
    }

    std::function<void(const dom::DOMNodePtr&)> walk;
    walk = [this, root, &walk](const dom::DOMNodePtr& node) {
        if (!node) {
            return;
        }

        const auto& style = node->getComputedStyle();

        // Handle position: relative
        // Relative positioning: element stays in normal flow but is visually offset
        // by top/right/bottom/left values. This offset does NOT affect sibling layout.
        if (style.position == dom::CSSPosition::Relative) {
            auto it_layout = layout_cache.find(node.get());
            if (it_layout != layout_cache.end() && it_layout->second) {
                LayoutNode* layout = it_layout->second.get();

                // Compute offset values
                auto computeOffsetPx = [this](const dom::CSSValue& v, float reference_size) -> float {
                    if (v.isPixel()) {
                        return v.value;
                    }
                    if (v.isPercent()) {
                        return parsePercentValue(v, reference_size);
                    }
                    return 0.0f;
                };

                // For relative positioning, percentages are relative to the containing block
                // (parent's content box). We use the layout dimensions as approximation.
                float ref_w = layout->width;
                float ref_h = layout->height;
                if (auto parent = node->getParent()) {
                    auto it_parent = layout_cache.find(parent.get());
                    if (it_parent != layout_cache.end() && it_parent->second) {
                        ref_w = it_parent->second->width;
                        ref_h = it_parent->second->height;
                    }
                }

                bool has_left = style.left.isSet() && !style.left.isAuto();
                bool has_right = style.right.isSet() && !style.right.isAuto();
                bool has_top = style.top.isSet() && !style.top.isAuto();
                bool has_bottom = style.bottom.isSet() && !style.bottom.isAuto();

                float offset_x = 0.0f;
                float offset_y = 0.0f;

                // Horizontal: left takes precedence over right
                if (has_left) {
                    offset_x = computeOffsetPx(style.left, ref_w);
                } else if (has_right) {
                    offset_x = -computeOffsetPx(style.right, ref_w);
                }

                // Vertical: top takes precedence over bottom
                if (has_top) {
                    offset_y = computeOffsetPx(style.top, ref_h);
                } else if (has_bottom) {
                    offset_y = -computeOffsetPx(style.bottom, ref_h);
                }

                // Apply offset to the layout position
                if (offset_x != 0.0f || offset_y != 0.0f) {
                    float new_x = layout->x + offset_x;
                    float new_y = layout->y + offset_y;

                    bool layout_changed = (layout->x != new_x) || (layout->y != new_y);

                    layout->x = new_x;
                    layout->y = new_y;
                    layout->layout.position[0] = new_x;
                    layout->layout.position[1] = new_y;

                    if (layout_changed) {
                        dirty_rect_.expand(new_x, new_y, layout->width, layout->height);
                    }
                }
            }
        }

        // Handle position: absolute / fixed
        // - absolute: containing block is nearest ancestor with position != static
        // - fixed: containing block is the viewport (layout root)
        if (style.position == dom::CSSPosition::Absolute || style.position == dom::CSSPosition::Fixed) {
            dom::DOMNodePtr containing_block = nullptr;

            if (style.position == dom::CSSPosition::Absolute) {
                // Find containing block: nearest ancestor with position != static.
                dom::DOMNodePtr current = node->getParent();
                while (current) {
                    const auto& cs = current->getComputedStyle();
                    if (cs.position != dom::CSSPosition::Static) {
                        containing_block = current;
                        break;
                    }
                    current = current->getParent();
                }
            } else {
                // fixed: viewport
                containing_block = root;
            }

            if (!containing_block) {
                // Fallback to the layout root if no positioned ancestor is found.
                containing_block = root;
            }

            auto it_layout = layout_cache.find(node.get());
            auto it_cb_layout = layout_cache.find(containing_block.get());
            if (it_layout != layout_cache.end() && it_layout->second &&
                it_cb_layout != layout_cache.end() && it_cb_layout->second) {
                LayoutNode* layout = it_layout->second.get();
                LayoutNode* cb_layout = it_cb_layout->second.get();

                const auto& abs_style = node->getComputedStyle();

                if (std::getenv("DONG_DEBUG_FIXED")) {
                    const std::string cls = node->getAttribute("class");
                    const std::string id = node->getAttribute("id");
                    if (abs_style.position == dom::CSSPosition::Fixed) {
                        std::fprintf(stderr,
                                     "[FixedDebug] tag=%s id=%s class=%s top=(%d,%.1f) right=(%d,%.1f) bottom=(%d,%.1f) left=(%d,%.1f) cb=(%.1f,%.1f,%.1f,%.1f) layout=(%.1f,%.1f,%.1f,%.1f)\n",
                                     node->getTagName().c_str(), id.c_str(), cls.c_str(),
                                     (int)abs_style.top.unit, abs_style.top.value,
                                     (int)abs_style.right.unit, abs_style.right.value,
                                     (int)abs_style.bottom.unit, abs_style.bottom.value,
                                     (int)abs_style.left.unit, abs_style.left.value,
                                     cb_layout->x, cb_layout->y, cb_layout->width, cb_layout->height,
                                     layout->x, layout->y, layout->width, layout->height);

                        if (cls.find("nav-links") != std::string::npos) {
                            int shown = 0;
                            for (const auto& ch : node->getChildren()) {
                                if (!ch) continue;
                                if (++shown > 8) break;
                                const int ty = (int)ch->getType();
                                if (ch->getType() == dom::DOMNode::NodeType::ELEMENT) {
                                    std::fprintf(stderr, "  child[%d] ELEMENT tag=%s class=%s\n",
                                                 shown, ch->getTagName().c_str(), ch->getAttribute("class").c_str());

                                    int sub_shown = 0;
                                    for (const auto& sub : ch->getChildren()) {
                                        if (!sub) continue;
                                        if (++sub_shown > 4) break;
                                        const int sub_ty = (int)sub->getType();
                                        if (sub->getType() == dom::DOMNode::NodeType::TEXT) {
                                            std::fprintf(stderr, "    -> sub[%d] TEXT raw=\"%s\"\n",
                                                         sub_shown, sub->getRawTextContent().c_str());
                                        } else if (sub->getType() == dom::DOMNode::NodeType::ELEMENT) {
                                            std::fprintf(stderr, "    -> sub[%d] ELEMENT tag=%s\n",
                                                         sub_shown, sub->getTagName().c_str());
                                        } else {
                                            std::fprintf(stderr, "    -> sub[%d] type=%d\n", sub_shown, sub_ty);
                                        }
                                    }
                                } else if (ch->getType() == dom::DOMNode::NodeType::TEXT) {
                                    std::fprintf(stderr, "  child[%d] TEXT raw=\"%s\"\n",
                                                 shown, ch->getRawTextContent().c_str());
                                } else {
                                    std::fprintf(stderr, "  child[%d] type=%d\n", shown, ty);
                                }
                            }
                        }

                        std::fflush(stderr);
                    }
                }

                float cb_x = cb_layout->x;
                float cb_y = cb_layout->y;
                float cb_w = cb_layout->width;
                float cb_h = cb_layout->height;

                if (cb_w <= 0.0f || cb_h <= 0.0f) {
                    // Degenerate containing block, keep existing layout.
                } else {
                    const bool abs_width_auto = abs_style.width.isAuto();
                    const bool abs_height_auto = abs_style.height.isAuto();

                    // Shrink-to-fit width for positioned boxes when width is auto and not stretched by left+right.
                    // Avoid using children layout extents here: it is circular (depends on chosen width) and can
                    // incorrectly expand to the full containing-block width for block children.
                    const bool has_left_spec = style.left.isSet() && !style.left.isAuto();
                    const bool has_right_spec = style.right.isSet() && !style.right.isAuto();
                    if (abs_width_auto && !(has_left_spec && has_right_spec)) {
                        const float w = estimateShrinkToFitWidthFromText(node, text_shaper_);
                        if (w > 0.0f) {
                            layout->width = w;
                            layout->layout.dimensions[0] = layout->width;
                        }
                    }

                    // If Yoga produced a degenerate size, apply a minimal fallback.
                    if ((layout->width <= 0.0f || layout->height <= 0.0f) && (abs_width_auto || abs_height_auto)) {
                        if (layout->width <= 0.0f) layout->width = 1.0f;
                        if (layout->height <= 0.0f) layout->height = 1.0f;
                        layout->layout.dimensions[0] = layout->width;
                        layout->layout.dimensions[1] = layout->height;
                    }

                    // In CSS锛屽寘鍚潡閫氬父鏄?padding box銆傝繖閲屽厛鍩轰簬 border box锛屽悗缁彲瑙嗛渶瑕佸姞涓?padding銆?
                    // Resolve any length value (px, %, env, calc, em, rem, vw/vh, etc.) to pixels.
                    auto computeOffsetPx = [this](const auto& self, const dom::CSSValue& v, float parent_size) -> float {
                        using Unit = dom::CSSValue::Unit;
                        if (v.isPixel()) {
                            return v.value;
                        }
                        if (v.isPercent()) {
                            return parsePercentValue(v, parent_size);
                        }
                        if (v.unit == Unit::EM || v.unit == Unit::REM ||
                            v.unit == Unit::VW || v.unit == Unit::VH ||
                            v.unit == Unit::VMIN || v.unit == Unit::VMAX) {
                            return v.resolvePixels(parent_size, root_font_size_, viewport_width_, viewport_height_);
                        }
                        if (v.isEnv()) {
                            if (const dom::CSSValue* fb_ptr = v.envFallback()) {
                                return self(self, *fb_ptr, parent_size);
                            }
                            return 0.0f;
                        }
                        if (v.isCalc()) {
                            return v.resolvePixels(parent_size, root_font_size_, viewport_width_, viewport_height_);
                        }
                        return 0.0f;
                    };

                    // A side is "specified" if it has an explicit, non-auto value.
                    bool has_left = style.left.isSet() && !style.left.isAuto();
                    bool has_right = style.right.isSet() && !style.right.isAuto();
                    bool has_top = style.top.isSet() && !style.top.isAuto();
                    bool has_bottom = style.bottom.isSet() && !style.bottom.isAuto();

                    float left_px = has_left ? computeOffsetPx(computeOffsetPx, style.left, cb_w) : 0.0f;
                    float right_px = has_right ? computeOffsetPx(computeOffsetPx, style.right, cb_w) : 0.0f;
                    float top_px = has_top ? computeOffsetPx(computeOffsetPx, style.top, cb_h) : 0.0f;
                    float bottom_px = has_bottom ? computeOffsetPx(computeOffsetPx, style.bottom, cb_h) : 0.0f;


                    float box_w = layout->width;
                    float box_h = layout->height;

                    // CSS absolute positioning: when both opposing sides are specified and
                    // the size is auto, the element stretches to fill the containing block.
                    // Exception: when both margins on the axis are auto, keep content size
                    // and center via margin:auto (CSS2 §10.3.7 / §10.6.4).
                    const bool ml_auto_chk = abs_style.margin_left.isAuto();
                    const bool mr_auto_chk = abs_style.margin_right.isAuto();
                    const bool mt_auto_chk = abs_style.margin_top.isAuto();
                    const bool mb_auto_chk = abs_style.margin_bottom.isAuto();
                    if (abs_width_auto && has_left && has_right && !(ml_auto_chk && mr_auto_chk)) {
                        box_w = cb_w - left_px - right_px;
                        if (box_w < 0.0f) box_w = 0.0f;
                        layout->width = box_w;
                        layout->layout.dimensions[0] = box_w;
                    }
                    if (abs_height_auto && has_top && has_bottom && !(mt_auto_chk && mb_auto_chk)) {
                        box_h = cb_h - top_px - bottom_px;
                        if (box_h < 0.0f) box_h = 0.0f;
                        layout->height = box_h;
                        layout->layout.dimensions[1] = box_h;
                    }

                    float offset_x_local = 0.0f;
                    float offset_y_local = 0.0f;

                    // Horizontal: prefer left if specified; otherwise use right.
                    if (has_left) {
                        offset_x_local = left_px;
                    } else if (has_right) {
                        offset_x_local = cb_w - right_px - box_w;
                    } else {
                        // No explicit offset: keep the original relative offset within containing block.
                        offset_x_local = layout->x - cb_x;
                    }

                    // Vertical: prefer top if specified; otherwise use bottom.
                    if (has_top) {
                        offset_y_local = top_px;
                    } else if (has_bottom) {
                        offset_y_local = cb_h - bottom_px - box_h;
                    } else {
                        offset_y_local = layout->y - cb_y;
                    }

                    // CSS margin:auto centering for absolutely/fixed positioned elements.
                    // When both margins on an axis are auto, center the element within the CB.
                    const bool ml_auto = abs_style.margin_left.isAuto();
                    const bool mr_auto = abs_style.margin_right.isAuto();
                    const bool mt_auto = abs_style.margin_top.isAuto();
                    const bool mb_auto = abs_style.margin_bottom.isAuto();

                    if (ml_auto && mr_auto) {
                        offset_x_local = (cb_w - box_w) / 2.0f;
                        if (offset_x_local < 0.0f) offset_x_local = 0.0f;
                    }
                    if (mt_auto && mb_auto && has_top && has_bottom) {
                        offset_y_local = (cb_h - box_h) / 2.0f;
                        if (offset_y_local < 0.0f) offset_y_local = 0.0f;
                    }

                    float new_x = cb_x + offset_x_local;
                    float new_y = cb_y + offset_y_local;

                    const float dx = new_x - layout->x;
                    const float dy = new_y - layout->y;
                    if (dx != 0.0f || dy != 0.0f) {
                        shiftSubtreeXY(node, dx, dy, /*skip_fixed_descendants*/ true);
                    }
                }
            }
        }

        for (const auto& child : node->getChildren()) {
            if (child && child->getType() == dom::DOMNode::NodeType::ELEMENT) {
                walk(child);
            }
        }
    };

    walk(root);
}

void Engine::layoutStickyElements(dom::DOMNodePtr root) {
    if (!root) {
        return;
    }

    std::function<void(const dom::DOMNodePtr&)> walk;
    walk = [this, &walk](const dom::DOMNodePtr& node) {
        if (!node) {
            return;
        }

        const auto& style = node->getComputedStyle();

        if (style.position == dom::CSSPosition::Sticky) {
            auto it_layout = layout_cache.find(node.get());
            if (it_layout != layout_cache.end() && it_layout->second) {
                LayoutNode* layout = it_layout->second.get();
                computeStickyMetadata(node, layout);
            }
        }

        for (const auto& child : node->getChildren()) {
            if (child && child->getType() == dom::DOMNode::NodeType::ELEMENT) {
                walk(child);
            }
        }
    };

    walk(root);
}

} // namespace dong::layout
