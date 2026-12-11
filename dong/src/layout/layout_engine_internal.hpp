#pragma once

#include "layout_engine.hpp"
#include "sticky_positioning.hpp"
#include "../core/string_utils.h"
#include <yoga/Yoga.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>

namespace dong::layout::detail {

// Named upper bound to reject Yoga overflow/FLT_MAX artifacts while allowing
// arbitrarily tall real-world scrollable documents.
constexpr float kMaxSaneLayoutExtentPx = 1.0e7f;

inline bool isSaneLayoutCoord(float v) noexcept {
    return std::isfinite(v) && std::fabs(v) < kMaxSaneLayoutExtentPx;
}

inline bool isSanePositiveLength(float v) noexcept {
    return std::isfinite(v) && v > 0.0f && v < kMaxSaneLayoutExtentPx;
}

inline bool isTableLikeDisplay(dom::CSSDisplay display) noexcept {
    return display == dom::CSSDisplay::Table || display == dom::CSSDisplay::InlineTable ||
           display == dom::CSSDisplay::TableRow || display == dom::CSSDisplay::TableCell ||
           display == dom::CSSDisplay::TableRowGroup || display == dom::CSSDisplay::TableHeaderGroup ||
           display == dom::CSSDisplay::TableFooterGroup ||
           display == dom::CSSDisplay::TableColumnGroup || display == dom::CSSDisplay::TableColumn ||
           display == dom::CSSDisplay::TableCaption;
}

inline bool isInlineLevelDisplay(dom::CSSDisplay display) noexcept {
    return display == dom::CSSDisplay::Inline || display == dom::CSSDisplay::InlineBlock;
}

inline bool isWhitespaceOnlyText(const std::string& s) noexcept {
    for (unsigned char c : s) {
        if (!std::isspace(c)) {
            return false;
        }
    }
    return true;
}

inline dom::DOMNodePtr firstElementChild(const dom::DOMNodePtr& node) {
    if (!node) {
        return nullptr;
    }
    for (const auto& child : node->getChildren()) {
        if (child && child->getType() == dom::DOMNode::NodeType::ELEMENT) {
            return child;
        }
    }
    return nullptr;
}

inline float effectiveBorderWidthPx(const dom::ComputedStyle& style,
                                    float side_width,
                                    dom::CSSBorderStyle side_style) noexcept {
    dom::CSSBorderStyle st = (side_style != dom::CSSBorderStyleUnset) ? side_style : style.border_style;
    if (st == dom::CSSBorderStyle::None || st == dom::CSSBorderStyle::Hidden) {
        return 0.0f;
    }
    return (side_width >= 0.0f) ? side_width : std::max(0.0f, style.border_width);
}

inline float expectedBorderBoxHeightPx(const dom::ComputedStyle& style) noexcept {
    if (!style.height.isPixel()) {
        return -1.0f;
    }

    float h = style.height.value;
    if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
        if (style.padding_top.isPixel()) h += style.padding_top.value;
        if (style.padding_bottom.isPixel()) h += style.padding_bottom.value;

        h += effectiveBorderWidthPx(style, style.border_top_width, style.border_top_style);
        h += effectiveBorderWidthPx(style, style.border_bottom_width, style.border_bottom_style);
    }

    if (!std::isfinite(h) || h < 0.0f) {
        return -1.0f;
    }
    return h;
}

inline float effective_border_side_width(float side_width,
                                         dom::CSSBorderStyle side_style,
                                         float fallback_width,
                                         dom::CSSBorderStyle fallback_style) noexcept {
    float w = (side_width >= 0.0f) ? side_width : fallback_width;
    if (w < 0.0f) w = 0.0f;
    dom::CSSBorderStyle st = (side_style != dom::CSSBorderStyleUnset) ? side_style : fallback_style;
    if (st == dom::CSSBorderStyle::None || st == dom::CSSBorderStyle::Hidden) return 0.0f;
    return w;
}

inline float effective_border_vertical_px(const dom::ComputedStyle& style) noexcept {
    const float bt = effective_border_side_width(style.border_top_width, style.border_top_style,
                                                 style.border_width, style.border_style);
    const float bb = effective_border_side_width(style.border_bottom_width, style.border_bottom_style,
                                                 style.border_width, style.border_style);
    return bt + bb;
}

inline std::optional<float> max_height_border_box_px(const dom::ComputedStyle& style) noexcept {
    if (!style.max_height.isPixel()) {
        return std::nullopt;
    }
    float max_h = style.max_height.value;
    if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
        const float pad_t = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
        const float pad_b = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
        max_h += pad_t + pad_b + effective_border_vertical_px(style);
    }
    return max_h;
}

struct InlineMetrics {
    float content_width_px = 0.0f;
    float line_height_px = 0.0f;
    float baseline_from_content_top_px = 0.0f;
    float padding_left_px = 0.0f;
    float padding_right_px = 0.0f;
    float total_width_px = 0.0f;
};

struct WrappedTextMetrics {
    float max_line_width_px = 0.0f;
    float total_height_px = 0.0f;
    float line_height_px = 0.0f;
    int line_count = 0;
    bool valid = false;
};

// Defined in layout_text_measure.cpp
float computeIntrinsicTextWidth(const dom::DOMNodePtr& node, render::TextShaper& shaper);
float computeIntrinsicTextHeight(const dom::DOMNodePtr& node, render::TextShaper& shaper);
float computeIntrinsicTextHeight(const dom::DOMNodePtr& node, float parent_content_width_px, render::TextShaper& shaper);
float computeAverageCharWidth(const dom::ComputedStyle& style);
bool shouldUseTextMeasureFunc(const dom::DOMNodePtr& node);
WrappedTextMetrics measureWrappedTextPx(const dom::DOMNode* node,
                                        float wrap_width_px,
                                        render::TextShaper& shaper,
                                        CachedShapedParagraph* cache_slot = nullptr);
YGSize yogaTextMeasureCallback(YGNodeConstRef yoga_node,
                               float width,
                               YGMeasureMode width_mode,
                               float height,
                               YGMeasureMode height_mode);
bool computeInlineMetricsForNode(const dom::DOMNodePtr& node,
                                 InlineMetrics& out_metrics,
                                 float fallback_font_size_px,
                                 render::TextShaper& shaper);
bool computeInlineMetricsForTextNode(const dom::DOMNodePtr& node,
                                     InlineMetrics& out_metrics,
                                     float fallback_font_size_px,
                                     render::TextShaper& shaper);
float estimateShrinkToFitWidthFromText(const dom::DOMNodePtr& node, render::TextShaper& shaper);

// Defined in layout_bfc_ifc.cpp
bool hasInlineLevelChild(const dom::DOMNodePtr& node);
bool isInlineFormattingContext(const dom::DOMNodePtr& node);
bool hasMixedBlockInlineChildren(const dom::DOMNodePtr& node);

// Defined in layout_yoga_sync.cpp
void collapseVerticalMarginBetweenSiblings(const dom::DOMNodePtr& prev_node,
                                           YGNode* prev_yoga,
                                           const dom::DOMNodePtr& curr_node,
                                           YGNode* curr_yoga);

} // namespace dong::layout::detail
