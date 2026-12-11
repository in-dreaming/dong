#include "hit_tester.hpp"

#include "../dom/dom_manager.hpp"
#include "../dom/details_element.hpp"
#include "../dom/select_element.hpp"
#include "../layout/layout_engine.hpp"
#include "../layout/sticky_positioning.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <vector>

namespace dong {

namespace {

using dom::DOMNodePtr;

bool shouldClipOverflowHit(dom::CSSOverflow v) {
    return v == dom::CSSOverflow::Hidden ||
           v == dom::CSSOverflow::Scroll ||
           v == dom::CSSOverflow::Auto;
}

bool isScrollOverflowHit(dom::CSSOverflow v) {
    return v == dom::CSSOverflow::Scroll ||
           v == dom::CSSOverflow::Auto;
}

DOMNodePtr hitTestRecursive(const DOMNodePtr& node, layout::Engine* layout_engine,
                            float x, float y, float viewport_x, float viewport_y,
                            bool clipped);

DOMNodePtr hitTestChildrenInReversePaintOrder(const DOMNodePtr& parent,
                                              layout::Engine* layout_engine,
                                              float child_x, float child_y,
                                              float viewport_x, float viewport_y,
                                              bool child_clipped,
                                              bool only_summary) {
    const auto& children = parent->getChildren();
    if (children.empty()) return nullptr;

    // Match painter_children.cpp exact paint order:
    //   1. Non-sticky elements sorted ascending by (z_index.value_or(0), original_order)
    //   2. Sticky elements sorted ascending by (z_index.value_or(0), original_order)
    // Hit testing traverses the exact reverse (topmost first):
    //   1. Sticky elements in reverse (z_index, original_order)
    //   2. Non-sticky elements in reverse (z_index, original_order)
    struct ChildEntry {
        DOMNodePtr node;
        int z_index;
        size_t order;
        bool is_sticky;
    };

    bool need_sort = false;
    bool has_sticky = false;
    for (const auto& ch : children) {
        if (!ch || ch->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
        if (only_summary && ch->getTagName() != "summary") continue;
        const auto& cs = ch->getComputedStyle();
        if (cs.z_index.has_value()) need_sort = true;
        if (cs.position == dom::CSSPosition::Sticky) has_sticky = true;
    }

    if (!need_sort && !has_sticky) {
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            const auto& ch = *it;
            if (!ch || ch->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
            if (only_summary && ch->getTagName() != "summary") continue;
            if (auto hit = hitTestRecursive(ch, layout_engine, child_x, child_y,
                                            viewport_x, viewport_y, child_clipped)) {
                return hit;
            }
        }
        return nullptr;
    }

    std::vector<ChildEntry> sticky_children;
    std::vector<ChildEntry> normal_children;
    normal_children.reserve(children.size());

    size_t order = 0;
    for (const auto& ch : children) {
        if (!ch || ch->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
        if (only_summary && ch->getTagName() != "summary") continue;
        const auto& cs = ch->getComputedStyle();
        ChildEntry entry{ch, cs.z_index.value_or(0), order++,
                         cs.position == dom::CSSPosition::Sticky};
        if (entry.is_sticky) {
            sticky_children.push_back(std::move(entry));
        } else {
            normal_children.push_back(std::move(entry));
        }
    }

    auto desc_cmp = [](const ChildEntry& a, const ChildEntry& b) {
        if (a.z_index != b.z_index) return a.z_index > b.z_index;
        return a.order > b.order;
    };

    if (sticky_children.size() > 1) {
        std::sort(sticky_children.begin(), sticky_children.end(), desc_cmp);
    }
    for (const auto& item : sticky_children) {
        if (auto hit = hitTestRecursive(item.node, layout_engine, child_x, child_y,
                                        viewport_x, viewport_y, child_clipped)) {
            return hit;
        }
    }

    if (normal_children.size() > 1) {
        if (need_sort) {
            std::sort(normal_children.begin(), normal_children.end(), desc_cmp);
        } else {
            std::reverse(normal_children.begin(), normal_children.end());
        }
    }
    for (const auto& item : normal_children) {
        if (auto hit = hitTestRecursive(item.node, layout_engine, child_x, child_y,
                                        viewport_x, viewport_y, child_clipped)) {
            return hit;
        }
    }

    return nullptr;
}

DOMNodePtr hitTestRecursive(const DOMNodePtr& node, layout::Engine* layout_engine,
                            float x, float y, float viewport_x, float viewport_y,
                            bool clipped) {
    if (!node || !layout_engine) return nullptr;

    // Skip explicitly inert subtrees and internal native tooltip overlays.
    if (node->hasAttribute("inert")) return nullptr;
    if (node->getAttribute("data-dong-native-tooltip") == "1") return nullptr;

    // Text nodes do not generate independent hit targets (hit testing returns owning element).
    if (node->getType() == dom::DOMNode::NodeType::TEXT) return nullptr;

    const auto& style = node->getComputedStyle();
    if (style.display == dom::CSSDisplay::None) return nullptr;

    // position: fixed cancels ancestor scroll translates and escapes ancestor overflow clips.
    if (style.position == dom::CSSPosition::Fixed) {
        x = viewport_x;
        y = viewport_y;
        clipped = false;
    }

    // display: contents generates no layout box (getLayout(node) == nullptr),
    // but its children participate directly in hit testing.
    if (style.display == dom::CSSDisplay::Contents) {
        return hitTestChildrenInReversePaintOrder(
            node, layout_engine, x, y, viewport_x, viewport_y, clipped, false);
    }

    const auto* layout = layout_engine->getLayout(node);
    if (!layout) {
        if (node->getType() == dom::DOMNode::NodeType::DOCUMENT) {
            return hitTestChildrenInReversePaintOrder(
                node, layout_engine, x, y, viewport_x, viewport_y, clipped, false);
        }
        return nullptr;
    }

    float lx = layout->x;
    float ly = layout->y;
    float w = layout->width;
    float h = layout->height;

    // Apply sticky visual offset matching Painter::buildDisplayListNode.
    if (style.position == dom::CSSPosition::Sticky && layout->sticky_metadata) {
        float sticky_sx = 0.0f;
        float sticky_sy = 0.0f;
        if (layout->sticky_metadata->scroll_container) {
            sticky_sx = layout->sticky_metadata->scroll_container->getScrollLeft();
            sticky_sy = layout->sticky_metadata->scroll_container->getScrollTop();
        }
        layout::applyStickyOffset(
            node, const_cast<layout::LayoutNode*>(layout), sticky_sx, sticky_sy);
        if (layout->sticky_metadata->is_stuck) {
            lx = layout->sticky_metadata->visual_x;
            ly = layout->sticky_metadata->visual_y;
        }
    }

    // Invert CSS 2D transform so pointer coordinates match visual rendered positions.
    mapPointThroughInverseTransform(style, lx, ly, w, h, x, y);

    const bool in_bounds = (x >= lx && x <= lx + w && y >= ly && y <= ly + h);

    // Overflow clipping against the padding box (CSS border-box minus borders).
    const std::string& tag = node->getTagName();
    const bool is_root_box = (tag == "html" || tag == "body");
    const bool clips_overflow = !is_root_box && (w > 0.0f && h > 0.0f) &&
        (shouldClipOverflowHit(style.overflow) ||
         shouldClipOverflowHit(style.overflow_x) ||
         shouldClipOverflowHit(style.overflow_y));

    bool in_padding_box = true;
    if (clips_overflow) {
        const float bl = effectiveBorderWidth(style, style.border_left_width, style.border_left_style);
        const float br = effectiveBorderWidth(style, style.border_right_width, style.border_right_style);
        const float bt = effectiveBorderWidth(style, style.border_top_width, style.border_top_style);
        const float bb = effectiveBorderWidth(style, style.border_bottom_width, style.border_bottom_style);
        const float pad_x = lx + bl;
        const float pad_y = ly + bt;
        const float pad_w = std::max(0.0f, w - bl - br);
        const float pad_h = std::max(0.0f, h - bt - bb);
        in_padding_box = (x >= pad_x && x <= pad_x + pad_w && y >= pad_y && y <= pad_y + pad_h);
    }

    const bool child_clipped = clipped || (clips_overflow && !in_padding_box);

    // Scroll containers paint children with translate(-scroll_x, -scroll_y), so convert the
    // query point into scrolled content coordinates by adding (+scroll_x, +scroll_y).
    float child_x = x;
    float child_y = y;
    const bool is_scroll_container =
        isScrollOverflowHit(style.overflow) ||
        isScrollOverflowHit(style.overflow_x) ||
        isScrollOverflowHit(style.overflow_y) ||
        node->isScrollContainer();
    if (is_scroll_container) {
        child_x += node->getScrollX();
        child_y += node->getScrollY();
    }

    // <select> is a replaced control: its <option>/<optgroup> children render in the popup
    // dropdown (handled by handleOpenSelectMouseDown), not inside the control box.
    if (tag != "select") {
        bool only_summary = false;
        if (tag == "details") {
            auto* details_state = dom::getDetailsState(node);
            if (details_state && !details_state->isOpen()) {
                only_summary = true;
            }
        }

        // Always traverse children when unclipped (even if !in_bounds) so children shifted
        // outside parent bounds via CSS transform, negative margin, or overflow remain hit-testable.
        // When clipped, still descend to allow position: fixed descendants to escape the clip.
        if (auto child_hit = hitTestChildrenInReversePaintOrder(
                node, layout_engine, child_x, child_y, viewport_x, viewport_y,
                child_clipped, only_summary)) {
            return child_hit;
        }
    }

    // Self hit test: skip clipped, hidden/collapsed visibility, or pointer-events: none boxes
    // (descendants with visibility: visible / pointer-events: auto were already tested above).
    if (!clipped && in_bounds &&
        style.visibility == dom::CSSVisibility::Visible &&
        style.pointer_events != dom::CSSPointerEvents::None) {
        return node;
    }

    return nullptr;
}

} // namespace

void mapPointThroughInverseTransform(const dom::ComputedStyle& style,
                                     float lx, float ly, float w, float h,
                                     float& x, float& y) {
    const bool has_transform =
        (style.transform_translate_x != 0.0f || style.transform_translate_y != 0.0f ||
         style.transform_scale_x != 1.0f || style.transform_scale_y != 1.0f ||
         style.transform_rotate != 0.0f || style.transform_skew_x != 0.0f ||
         style.transform_skew_y != 0.0f);
    if (!has_transform) return;

    const float sx = style.transform_scale_x;
    const float sy = style.transform_scale_y;
    const float tx = style.transform_translate_x_is_percent
                         ? w * style.transform_translate_x / 100.0f
                         : style.transform_translate_x;
    const float ty = style.transform_translate_y_is_percent
                         ? h * style.transform_translate_y / 100.0f
                         : style.transform_translate_y;
    const float angle_rad = style.transform_rotate * 3.14159265358979f / 180.0f;
    const float skew_x_rad = style.transform_skew_x * 3.14159265358979f / 180.0f;
    const float skew_y_rad = style.transform_skew_y * 3.14159265358979f / 180.0f;

    const float origin_x = lx + w * style.transform_origin_x / 100.0f;
    const float origin_y = ly + h * style.transform_origin_y / 100.0f;

    const float cos_r = cosf(angle_rad);
    const float sin_r = sinf(angle_rad);
    const float tan_kx = tanf(skew_x_rad);
    const float tan_ky = tanf(skew_y_rad);

    const float a00 = sx * (cos_r - sin_r * tan_ky);
    const float a01 = sy * (cos_r * tan_kx - sin_r);
    const float a10 = sx * (sin_r + cos_r * tan_ky);
    const float a11 = sy * (sin_r * tan_kx + cos_r);

    const float m02 = origin_x + tx - (a00 * origin_x + a01 * origin_y);
    const float m12 = origin_y + ty - (a10 * origin_x + a11 * origin_y);

    const float det = a00 * a11 - a01 * a10;
    if (fabsf(det) < 1e-6f) return;

    const float dx = x - m02;
    const float dy = y - m12;
    const float inv_x = (a11 * dx - a01 * dy) / det;
    const float inv_y = (-a10 * dx + a00 * dy) / det;
    x = inv_x;
    y = inv_y;
}

float effectiveBorderWidth(const dom::ComputedStyle& style,
                           float side_width,
                           dom::CSSBorderStyle side_style) {
    float w = side_width >= 0.0f ? side_width : style.border_width;
    if (w < 0.0f) w = 0.0f;
    auto st = (side_style == dom::CSSBorderStyleUnset) ? style.border_style : side_style;
    if (st == dom::CSSBorderStyle::None || st == dom::CSSBorderStyle::Hidden) {
        return 0.0f;
    }
    return w;
}

bool computeTextareaResizeHandleRect(layout::Engine* layout_engine,
                                     const dom::DOMNodePtr& textarea,
                                     float& out_x, float& out_y,
                                     float& out_w, float& out_h) {
    if (!layout_engine || !textarea || textarea->getTagName() != "textarea") return false;
    const auto* layout = layout_engine->getLayout(textarea);
    if (!layout) return false;

    const auto& style = textarea->getComputedStyle();
    const auto mode = style.resize;
    if (mode == dom::CSSResize::None) return false;

    out_x = layout->x;
    out_y = layout->y;
    out_w = layout->width;
    out_h = layout->height;
    if (out_w <= 0.0f || out_h <= 0.0f) return false;

    const float bw_l = effectiveBorderWidth(style, style.border_left_width, style.border_left_style);
    const float bw_r = effectiveBorderWidth(style, style.border_right_width, style.border_right_style);
    const float bw_t = effectiveBorderWidth(style, style.border_top_width, style.border_top_style);
    const float bw_b = effectiveBorderWidth(style, style.border_bottom_width, style.border_bottom_style);

    const float inner_x = out_x + bw_l;
    const float inner_y = out_y + bw_t;
    const float inner_w = std::max(0.0f, out_w - bw_l - bw_r);
    const float inner_h = std::max(0.0f, out_h - bw_t - bw_b);
    if (inner_w <= 0.0f || inner_h <= 0.0f) return false;

    const float size = std::min(16.0f, std::min(inner_w, inner_h));
    if (size < 8.0f) return false;

    out_x = inner_x + inner_w - size;
    out_y = inner_y + inner_h - size;
    out_w = size;
    out_h = size;
    return true;
}

bool computeSelectGeometry(layout::Engine* layout_engine,
                           const dom::DOMNodePtr& select,
                           float& select_x, float& select_y,
                           float& select_w, float& select_h,
                           float& dropdown_x, float& dropdown_y,
                           float& dropdown_w, float& dropdown_h) {
    if (!layout_engine || !select) return false;
    auto layout_node = layout_engine->getLayout(select);
    if (!layout_node) return false;

    select_x = layout_node->x;
    select_y = layout_node->y;
    select_w = layout_node->width;
    select_h = layout_node->height;

    auto* state = dom::getSelectState(select);

    dropdown_x = select_x;
    dropdown_y = select_y + select_h;
    dropdown_w = select_w;
    dropdown_h = state ? state->computeDropdownHeight() : 0.0f;
    return true;
}

dom::DOMNodePtr normalizeSelectHit(const dom::DOMNodePtr& hit) {
    if (!hit) return nullptr;
    if (dom::isSelectElement(hit)) return hit;
    if (hit->getTagName() == "option" || hit->getTagName() == "optgroup") {
        auto cur = hit->getParent();
        while (cur) {
            if (dom::isSelectElement(cur)) return cur;
            cur = cur->getParent();
        }
    }
    return nullptr;
}

bool isPointInside(float px, float py, float rx, float ry, float rw, float rh) {
    return px >= rx && px <= rx + rw && py >= ry && py <= ry + rh;
}

std::string toLowerTrim(std::string s) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string toPx(float v) {
    int iv = static_cast<int>(std::round(v));
    if (iv < 1) iv = 1;
    return std::to_string(iv) + "px";
}

bool isAbsolutePath(const std::string& p) {
    if (p.size() >= 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':') {
        return true;
    }
    if (!p.empty() && (p[0] == '/' || p[0] == '\\')) {
        return true;
    }
    return false;
}

dom::DOMNodePtr hitTestElementAt(dom::Manager* dom_mgr,
                                 layout::Engine* layout_engine,
                                 int32_t x, int32_t y) {
    if (!dom_mgr || !layout_engine) return nullptr;
    auto root = dom_mgr->getRoot();
    if (!root) return nullptr;
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    return hitTestRecursive(root, layout_engine, fx, fy, fx, fy, false);
}

dom::DOMNodePtr findScrollContainerAt(dom::Manager* dom_mgr,
                                      layout::Engine* layout_engine,
                                      int32_t x, int32_t y) {
    if (!dom_mgr || !layout_engine) return nullptr;

    auto element = hitTestElementAt(dom_mgr, layout_engine, x, y);
    if (!element) return nullptr;

    auto current = element;
    while (current) {
        if (current->isScrollContainer()) {
            return current;
        }
        current = current->getParent();
    }

    return nullptr;
}

} // namespace dong
