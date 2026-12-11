#include "layout_engine_internal.hpp"
#include "../core/log.h"
#include "aspect_ratio_resolver.hpp"
#include "display_contents.hpp"
#include <yoga/YGNode.h>
#include <yoga/Yoga.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace dong::layout {

using namespace detail;
using dong::render::TextShapeRequest;
using dong::render::ShapedText;
using dong::collapseWhitespace;

void Engine::applyDOMStylesToYoga(dom::DOMNodePtr dom_node, YGNode* yoga_node, bool uses_text_measure) {
    if (!dom_node || !yoga_node) return;

    const auto& style = dom_node->getComputedStyle();
    const std::string& tag = dom_node->getTagName();

    float parent_content_w = 0.0f;
    float parent_content_h = 0.0f;
    if (auto parent = dom_node->getParent()) {
        if (parent->getType() == dom::DOMNode::NodeType::ELEMENT) {
            const auto& ps = parent->getComputedStyle();

            auto resolve_padding_border_content_w = [&](const dom::ComputedStyle& s) -> float {
                // Percent widths for children resolve against the parent's content box.
                // If the parent has an explicit width, derive its content width from box-sizing.
                float pad_h = 0.0f;
                if (s.padding_left.isPixel()) pad_h += s.padding_left.value;
                if (s.padding_right.isPixel()) pad_h += s.padding_right.value;
                const float border_h = (s.border_width > 0.0f ? s.border_width : 0.0f) * 2.0f;

                if (s.width.isPixel()) {
                    float content_w = s.width.value;
                    if (s.box_sizing == dom::CSSBoxSizing::BorderBox) {
                        content_w -= (pad_h + border_h);
                    }
                    return std::max(content_w, 0.0f);
                }

                // Best-effort: resolve viewport units to pixels. Percent/calc with percent is unknown here.
                auto is_viewport_unit = [](dom::CSSValue::Unit u) {
                    using Unit = dom::CSSValue::Unit;
                    return u == Unit::VW || u == Unit::VH || u == Unit::VMIN || u == Unit::VMAX;
                };
                if (is_viewport_unit(s.width.unit)) {
                    float border_box_w = s.width.resolvePixels(0.0f, root_font_size_, viewport_width_, viewport_height_);
                    float content_w = border_box_w;
                    if (s.box_sizing == dom::CSSBoxSizing::BorderBox) {
                        content_w -= (pad_h + border_h);
                    }
                    return std::max(content_w, 0.0f);
                }

                return 0.0f;
            };

            auto resolve_padding_border_content_h = [&](const dom::ComputedStyle& s) -> float {
                float pad_v = 0.0f;
                if (s.padding_top.isPixel()) pad_v += s.padding_top.value;
                if (s.padding_bottom.isPixel()) pad_v += s.padding_bottom.value;
                const float border_v = (s.border_width > 0.0f ? s.border_width : 0.0f) * 2.0f;

                if (s.height.isPixel()) {
                    float content_h = s.height.value;
                    if (s.box_sizing == dom::CSSBoxSizing::BorderBox) {
                        content_h -= (pad_v + border_v);
                    }
                    return std::max(content_h, 0.0f);
                }

                auto is_viewport_unit = [](dom::CSSValue::Unit u) {
                    using Unit = dom::CSSValue::Unit;
                    return u == Unit::VW || u == Unit::VH || u == Unit::VMIN || u == Unit::VMAX;
                };
                if (is_viewport_unit(s.height.unit)) {
                    float border_box_h = s.height.resolvePixels(0.0f, root_font_size_, viewport_width_, viewport_height_);
                    float content_h = border_box_h;
                    if (s.box_sizing == dom::CSSBoxSizing::BorderBox) {
                        content_h -= (pad_v + border_v);
                    }
                    return std::max(content_h, 0.0f);
                }

                return 0.0f;
            };

            parent_content_w = resolve_padding_border_content_w(ps);
            parent_content_h = resolve_padding_border_content_h(ps);
        }
    }

    // Best-effort shrink-to-fit for positioned boxes (absolute/fixed) with width:auto.
    // This helps patterns like `position: fixed; top:20px; right:20px;` to size to content.
    if ((style.position == dom::CSSPosition::Absolute || style.position == dom::CSSPosition::Fixed) && style.width.isAuto()) {
        const bool has_left = style.left.isSet() && !style.left.isAuto();
        const bool has_right = style.right.isSet() && !style.right.isAuto();
        if (!(has_left && has_right)) {
            const float w = estimateShrinkToFitWidthFromText(dom_node, text_shaper_);
            if (w > 0.0f) {
                YGNodeStyleSetWidth(yoga_node, w);
            }
        }
    }

    mapComputedStylesToYoga(style, yoga_node, parent_content_w, parent_content_h);

    // flex-basis: content — override with computed intrinsic width now that dom_node is available
    if (style.flex_basis.isContent()) {
        float content_w = computeIntrinsicTextWidth(dom_node, text_shaper_);
        float pad_h = style.padding_left.value + style.padding_right.value;
        float intrinsic = content_w + pad_h;
        if (intrinsic > 0.0f && std::isfinite(intrinsic)) {
            YGNodeStyleSetFlexBasis(yoga_node, intrinsic);
        }
    }

    // align-self: apply from own style (mapComputedStylesToYoga has no align-self support)
    {
        const auto as = style.align_self;
        if (as == dom::CSSAlignSelf::FlexStart || as == dom::CSSAlignSelf::Start) {
            YGNodeStyleSetAlignSelf(yoga_node, YGAlignFlexStart);
        } else if (as == dom::CSSAlignSelf::FlexEnd || as == dom::CSSAlignSelf::End) {
            YGNodeStyleSetAlignSelf(yoga_node, YGAlignFlexEnd);
        } else if (as == dom::CSSAlignSelf::Center) {
            YGNodeStyleSetAlignSelf(yoga_node, YGAlignCenter);
        } else if (as == dom::CSSAlignSelf::Stretch) {
            YGNodeStyleSetAlignSelf(yoga_node, YGAlignStretch);
        } else if (as == dom::CSSAlignSelf::Baseline) {
            YGNodeStyleSetAlignSelf(yoga_node, YGAlignBaseline);
        }
        // "auto" (default): do nothing, inherits from parent align-items
    }

    // justify-items: when parent specifies justify-items != stretch, shrink child to intrinsic width.
    // In flex-row (grid approximation), justify-items controls inline-axis sizing of grid items.
    // We simulate this by setting the child width to its intrinsic content size.
    if (auto parent = dom_node->getParent()) {
        if (parent->getType() == dom::DOMNode::NodeType::ELEMENT) {
            const auto& ps = parent->getComputedStyle();
            const bool parent_is_flex = (ps.layout_mode == dom::LayoutMode::Flex);
            const bool parent_justify_non_stretch =
                ps.justify_items != dom::CSSAlignItems::Stretch &&
                ps.justify_items != dom::CSSAlignItems::Normal;
            if (parent_is_flex && parent_justify_non_stretch && style.width.isAuto()) {
                float intrinsic_w = computeIntrinsicTextWidth(dom_node, text_shaper_);
                float pad_h = style.padding_left.value + style.padding_right.value;
                float w = intrinsic_w + pad_h;
                if (w > 0.0f && std::isfinite(w)) {
                    YGNodeStyleSetWidth(yoga_node, w);
                    if (ps.justify_items == dom::CSSAlignItems::Center) {
                        YGNodeStyleSetMarginAuto(yoga_node, YGEdgeLeft);
                        YGNodeStyleSetMarginAuto(yoga_node, YGEdgeRight);
                    }
                }
            }
        }
    }

    // Block-flow inside overflow containers should be allowed to exceed the scrollport.
    // Because we approximate block layout using Yoga's flex column model, the default
    // `flex-shrink: 1` would otherwise force the content child to shrink to the
    // scrollport height (making scrollHeight too small).
    if (auto parent = dom_node->getParent()) {
        if (parent->getType() == dom::DOMNode::NodeType::ELEMENT) {
            const auto& ps = parent->getComputedStyle();
            const bool parent_overflow =
                (ps.overflow == dom::CSSOverflow::Auto || ps.overflow == dom::CSSOverflow::Scroll || ps.overflow == dom::CSSOverflow::Hidden || ps.overflow == dom::CSSOverflow::Clip ||
                 ps.overflow_x == dom::CSSOverflow::Auto || ps.overflow_x == dom::CSSOverflow::Scroll || ps.overflow_x == dom::CSSOverflow::Hidden || ps.overflow_x == dom::CSSOverflow::Clip ||
                 ps.overflow_y == dom::CSSOverflow::Auto || ps.overflow_y == dom::CSSOverflow::Scroll || ps.overflow_y == dom::CSSOverflow::Hidden || ps.overflow_y == dom::CSSOverflow::Clip);

            if (parent_overflow && ps.layout_mode != dom::LayoutMode::Flex &&
                style.layout_mode == dom::LayoutMode::Block &&
                (style.height.isAuto() || style.height.isUnset())) {
                YGNodeStyleSetFlexGrow(yoga_node, 0.0f);
                YGNodeStyleSetFlexShrink(yoga_node, 0.0f);
            }
        }
    }

    // Debug: validate that style->Yoga mapping is applied as expected.
    // Usage: DONG_DEBUG_LAYOUT_CLASS=block|sticky|*
    static const char* kDbgClass = []() -> const char* {
        const char* v = std::getenv("DONG_DEBUG_LAYOUT_CLASS");
        return (v && v[0]) ? v : nullptr;
    }();
    if (kDbgClass) {
        const std::string cls = dom_node->getAttribute("class");
        if (std::strcmp(kDbgClass, "*") == 0 || cls.find(kDbgClass) != std::string::npos) {
            YGValue yh = YGNodeStyleGetHeight(yoga_node);
            DONG_LOG_INFO(
                "[YogaStyle] tag=%s id=%s class=%s css_h_unit=%d css_h=%.1f yoga_style_h=(unit=%d,val=%.1f)",
                tag.c_str(),
                dom_node->getAttribute("id").c_str(),
                cls.c_str(),
                static_cast<int>(style.height.unit),
                style.height.value,
                static_cast<int>(yh.unit),
                yh.value);
        }
    }

    // 濡傛灉褰撳墠鑺傜偣鏄唴鑱旀牸寮忓寲涓婁笅鏂囷紙鍖呭惈 inline/inline-block 瀛愬厓绱狅級锛?
    // 璁剧疆涓?flex-direction: row锛岃 Yoga 鑳芥纭绠楀鍣ㄩ珮搴?
    if (isInlineFormattingContext(dom_node)) {
        YGNodeStyleSetFlexDirection(yoga_node, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(yoga_node, YGWrapWrap);
    }

    // ==========================================================================
    // Fix A: Prevent Yoga from stretching inline-level children in block containers
    // ==========================================================================
    // Problem: Yoga treats all containers as flex by default with align-items: stretch.
    // This causes inline-block elements (buttons, inputs) to stretch to full width.
    // Solution: For non-flex block containers with inline children, set align-items: flex-start.
    if (style.layout_mode != dom::LayoutMode::Flex) {
        const bool align_is_default = style.align_items == dom::CSSAlignItems::Stretch ||
            style.align_items == dom::CSSAlignItems::Stretch ||
            style.align_items == dom::CSSAlignItems::Normal;
        if (align_is_default && hasInlineLevelChild(dom_node)) {
            YGNodeStyleSetAlignItems(yoga_node, YGAlignFlexStart);
        }
    }

    // ==========================================================================
    // Fix B: Prevent inline-block elements from being stretched by parent
    // ==========================================================================
    // Also set align-self: flex-start on inline-block elements themselves,
    // and compute intrinsic width for width: auto elements.
    {
        auto parent_node = dom_node->getParent();
        if (parent_node && parent_node->getType() == dom::DOMNode::NodeType::ELEMENT) {
            const auto& parent_style = parent_node->getComputedStyle();
            const bool parent_is_flex = (parent_style.layout_mode == dom::LayoutMode::Flex);
            const bool is_inline_block = (style.display == dom::CSSDisplay::InlineBlock);

            if (!parent_is_flex && is_inline_block) {
                // Prevent Yoga's default stretch from widening inline-block elements
                YGNodeStyleSetAlignSelf(yoga_node, YGAlignFlexStart);

                // For inline-block with width: auto, set intrinsic width based on text content
                if (style.width.isAuto() && !uses_text_measure) {
                    float intrinsic_w = computeIntrinsicTextWidth(dom_node, text_shaper_);
                    if (intrinsic_w > 0.0f && intrinsic_w < 10000.0f && std::isfinite(intrinsic_w)) {
                        YGNodeStyleSetWidth(yoga_node, intrinsic_w);
                    }
                }
            }
        }
    }

    bool width_converted_to_max = false;
    float converted_width_value = 0.0f;
    if (style.width.isPercent() && style.width.value >= 100.0f &&
        style.max_width.isPixel() && style.max_width.value > 0.0f) {
        width_converted_to_max = true;
        converted_width_value = style.max_width.value;
        YGNodeStyleSetWidth(yoga_node, converted_width_value);
    }

    // If parent is a row-direction flex container and this node has an explicit width
    // but no custom flex-basis, propagate that width as the flex-basis so Yoga treats it
    // as the main-axis base size. Otherwise, percent widths on flex items shrink to content.
    bool parent_row_flex = false;
    if (auto parent = dom_node->getParent()) {
        if (parent->getType() == dom::DOMNode::NodeType::ELEMENT) {
            const auto& parent_style = parent->getComputedStyle();
            if (parent_style.layout_mode == dom::LayoutMode::Flex) {
                if (parent_style.flex_direction == dom::CSSFlexDirection::Row || parent_style.flex_direction == dom::CSSFlexDirection::RowReverse) {
                    parent_row_flex = true;
                }
            }
        }
    }

    bool has_explicit_width = style.width.isPixel() || style.width.isPercent() || width_converted_to_max;
    bool has_custom_flex_basis = style.flex_basis.unit != dom::CSSValue::Unit::AUTO;
    // mapComputedStylesToYoga() applies a generic block fallback width:100% for width:auto.
    // For block children inside row-flex containers, CSS wants content-based main-size instead.
    // Reset to auto here so each flex item doesn't consume the whole row.
    if (parent_row_flex && !has_explicit_width &&
        style.layout_mode == dom::LayoutMode::Block &&
        style.position != dom::CSSPosition::Absolute &&
        style.position != dom::CSSPosition::Fixed &&
        style.display != dom::CSSDisplay::InlineBlock) {
        YGNodeStyleSetWidthAuto(yoga_node);
    }
    if (parent_row_flex && has_explicit_width && !has_custom_flex_basis) {
        if (width_converted_to_max) {
            YGNodeStyleSetFlexBasis(yoga_node, converted_width_value);
        } else if (style.width.isPixel()) {
            YGNodeStyleSetFlexBasis(yoga_node, style.width.value);
        } else if (style.width.isPercent()) {
            YGNodeStyleSetFlexBasisPercent(yoga_node, style.width.value);
        }
    }

    // For non-leaf block containers that mix direct text with child Yoga nodes,
    // Yoga cannot attach a leaf YGMeasureFunc, so provide a text min-height fallback.
    // Text-bearing leaf Yoga nodes use YGNodeSetMeasureFunc instead so Yoga measures
    // wrapped multiline text at the exact resolved width (including flex/percent/auto widths).
    if (!uses_text_measure && style.layout_mode == dom::LayoutMode::Block && style.height.isAuto()) {
        float intrinsic_h = computeIntrinsicTextHeight(dom_node, parent_content_w, text_shaper_);
        if (intrinsic_h > 0.0f && intrinsic_h < 10000.0f) {
            float merged = intrinsic_h;
            const YGValue existing_min = YGNodeStyleGetMinHeight(yoga_node);
            if (existing_min.unit == YGUnitPoint) {
                merged = std::max(intrinsic_h, existing_min.value);
            }
            YGNodeStyleSetMinHeight(yoga_node, merged);
        }
    }
    
    // input 鍏冪礌鏄?replaced element锛岄渶瑕佽缃粯璁ょ殑鍐呭湪灏哄
    // CSS 鏍囧噯锛歩nput 鍏冪礌鏈夐粯璁ょ殑瀹藉害鍜岄珮搴?
    if (tag == "input") {
        // \u68c0\u67e5 input \u7c7b\u578b\uff0ccheckbox/radio \u6709\u56fa\u5b9a\u7684 UA \u6837\u5f0f\u5c3a\u5bf8
        bool is_checkbox_or_radio = false;
        if (dom_node->hasAttribute("type")) {
            std::string input_type = dom_node->getAttribute("type");
            std::transform(input_type.begin(), input_type.end(), input_type.begin(),
                          [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            is_checkbox_or_radio = (input_type == "checkbox" || input_type == "radio");
        }
        
        if (is_checkbox_or_radio) {
            // checkbox/radio \u663e\u5f0f\u8bbe\u7f6e\u4e3a UA CSS \u5c3a\u5bf8 (13x13px)\uff0c\u786e\u4fdd Yoga \u6b63\u786e\u5e03\u5c40
            YGNodeStyleSetWidth(yoga_node, 13.0f);
            YGNodeStyleSetHeight(yoga_node, 13.0f);
        } else {
            // \u8ba1\u7b97 input \u7684\u9ad8\u5ea6\uff1afont-size + padding
            float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
            float pad_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
            float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
            float input_height = font_size * 1.2f + pad_top + pad_bottom;
            
            // \u5f3a\u5236\u8bbe\u7f6e input \u9ad8\u5ea6\uff0c\u4e0d\u7ba1 style.height \u662f\u4ec0\u4e48
            YGNodeStyleSetHeight(yoga_node, input_height);
            
            // input \u9ed8\u8ba4\u662f block \u7ea7\u522b\uff0c\u5bbd\u5ea6 100%\uff08\u7531 CSS \u8bbe\u7f6e\uff09
            // \u4f46\u5982\u679c\u6ca1\u6709\u663e\u793a\u5bbd\u5ea6\uff0c\u7ed9\u4e00\u4e2a\u9ed8\u8ba4\u6700\u5c0f\u5bbd\u5ea6
            if (style.width.isAuto()) {
                YGNodeStyleSetMinWidth(yoga_node, 150.0f);  // \u9ed8\u8ba4\u6700\u5c0f\u5bbd\u5ea6
            }
        }
    }

    // select 也是 replaced control：关闭态只展示选中项（由 painter_select 绘制），
    // 布局上给一个类似 input 的合理默认高度，避免在无子节点时 Yoga 高度塌缩。
    if (tag == "select") {
        float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
        float pad_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
        float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
        float select_height = font_size * 1.2f + pad_top + pad_bottom;
        YGNodeStyleSetHeight(yoga_node, select_height);

        if (style.width.isAuto()) {
            YGNodeStyleSetMinWidth(yoga_node, 150.0f);
        }
    }
    
    // button 默认是 inline-block，尺寸应由内容 + padding 决定。
    // Yoga 树不包含 TEXT 子节点，容易导致按钮高度塌缩为 0；这里给一个合理的最小高度。
    if (tag == "button") {
        if (style.width.isAuto() && !uses_text_measure) {
            float intrinsic_w = computeIntrinsicTextWidth(dom_node, text_shaper_);
            if (intrinsic_w > 0.0f && intrinsic_w < 10000.0f) {
                YGNodeStyleSetMinWidth(yoga_node, intrinsic_w);
            }
            static const bool kDbgButtonWrap = (std::getenv("DONG_DEBUG_BUTTON_WRAP") != nullptr);
            if (kDbgButtonWrap) {
                std::string text = collapseWhitespace(dom_node->getTextContent());
                DONG_LOG_INFO("[LayoutEngine] button intrinsic_w=%.2f text='%s' display=%s layout_mode=%d width_auto=%d",
                              intrinsic_w,
                              text.c_str(),
                              toString(style.display),
                              static_cast<int>(style.layout_mode),
                              style.width.isAuto() ? 1 : 0);
            }
        }

        if (style.height.isAuto()) {
            float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
            float pad_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
            float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;

            float border_v = 0.0f;
            if (style.border_width > 0.0f) {
                border_v = style.border_width * 2.0f;
            }

            float min_h = font_size * 1.2f + pad_top + pad_bottom + border_v;
            if (min_h > 0.0f && std::isfinite(min_h)) {
                YGNodeStyleSetMinHeight(yoga_node, min_h);
            }
        }
    }

    // textarea 是 multiline text input，使用 rows/cols 属性设置默认尺寸
    // rows: 控制默认高度（行数 × 行高），默认值为 2
    // cols: 控制默认宽度（列数 × 平均字符宽度），默认值为 20
    // 只在没有显式设置 CSS width/height 时使用 rows/cols 计算
    if (tag == "textarea") {
        float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
        float line_height = computeIntrinsicTextHeight(dom_node, text_shaper_);
        float avg_char_width = computeAverageCharWidth(style);

        // 解析 rows 属性（默认值 2）
        int rows = 2;
        if (dom_node->hasAttribute("rows")) {
            try {
                rows = std::stoi(dom_node->getAttribute("rows"));
            } catch (...) {
                // Invalid value, use default
            }
        }
        rows = std::max(1, rows); // Minimum 1 row

        // 解析 cols 属性（默认值 20）
        int cols = 20;
        if (dom_node->hasAttribute("cols")) {
            try {
                cols = std::stoi(dom_node->getAttribute("cols"));
            } catch (...) {
                // Invalid value, use default
            }
        }
        cols = std::max(1, cols); // Minimum 1 col

        // padding 和 border 需要加入计算（textarea 默认 box-sizing: border-box）
        float pad_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
        float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
        float pad_left = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
        float pad_right = style.padding_right.isPixel() ? style.padding_right.value : 0.0f;

        float border_w = style.border_width > 0.0f ? style.border_width : 0.0f;

        // 只在没有显式 CSS width 时使用 cols 计算
        if (style.width.isAuto() && !style.isExplicitlySet("width") && !style.isExplicitlySet("min-width")) {
            float content_width = static_cast<float>(cols) * avg_char_width;
            float total_width = content_width + pad_left + pad_right + border_w * 2.0f;
            YGNodeStyleSetWidth(yoga_node, total_width);
        }

        // 只在没有显式 CSS height 时使用 rows 计算
        if (style.height.isAuto() && !style.isExplicitlySet("height") && !style.isExplicitlySet("min-height")) {
            float content_height = static_cast<float>(rows) * line_height;
            float total_height = content_height + pad_top + pad_bottom + border_w * 2.0f;
            YGNodeStyleSetHeight(yoga_node, total_height);
        }
    }


    // Flex items that are inline/inline-block often contain text, but Yoga tree excludes TEXT nodes.
    // Without a best-effort intrinsic min-size, these items collapse to padding/border only, and
    // their painted text will overlap siblings.
    bool parent_is_flex = false;
    if (auto parent = dom_node->getParent()) {
        if (parent->getType() == dom::DOMNode::NodeType::ELEMENT) {
            parent_is_flex = (parent->getComputedStyle().layout_mode == dom::LayoutMode::Flex);
        }
    }

    const bool is_inline_level = (style.display == dom::CSSDisplay::Inline || style.display == dom::CSSDisplay::InlineBlock);
    // Block-level children of a flex container are still flex items and must get
    // content-based auto-sizing just like inline/inline-block ones - otherwise a
    // plain `<div>` (default display:block) tab/button with no explicit width
    // collapses to padding-only width and its text overlaps neighboring siblings
    // (e.g. a `.tab-header { display:flex }` of unstyled `.tab-btn` divs).
    // Exclude nodes that are themselves a flex container: getTextContent() below
    // aggregates ALL descendant text (like DOM textContent), so a flex item that
    // is also a `display:flex` parent (e.g. `.tab-header` itself, one level up)
    // must size from its children via normal flex layout, not from the
    // concatenated text of every descendant treated as a single text run.
    const bool is_own_flex_container = (style.layout_mode == dom::LayoutMode::Flex);
    const bool needs_text_intrinsic_size = (is_inline_level || parent_is_flex) && !is_own_flex_container;
    // When a leaf text node uses YGNodeSetMeasureFunc, Yoga already queries natural width
    // (YGMeasureModeUndefined) and wrapped multiline height (YGMeasureModeExactly/AtMost).
    // Only apply static single-line min-size constraints here when NOT handled by YGMeasureFunc,
    // or for pure inline / flex-shrink:0 items that must not shrink below their text width.
    const bool can_shrink_leaf_in_flex = uses_text_measure && parent_is_flex &&
                                         (style.flex_shrink != 0.0f) &&
                                         (style.display != dom::CSSDisplay::Inline);
    if (needs_text_intrinsic_size && !can_shrink_leaf_in_flex && (style.width.isAuto() || style.height.isAuto())) {
        std::string text = collapseWhitespace(dom_node->getTextContent());
        if (!text.empty()) {
            float font_size_px = style.font_size > 0.0f ? style.font_size : 16.0f;
            if (!std::isfinite(font_size_px) || font_size_px <= 0.0f) {
                font_size_px = 16.0f;
            }

            TextShapeRequest req{};
            req.text = text;
            req.font_family = style.font_family;
            req.font_weight = toString(style.font_weight);
            req.font_style = toString(style.font_style);
            req.font_size = font_size_px;

            ShapedText shaped{};
            if (text_shaper_.shape(req, shaped) && !shaped.glyphs.empty() &&
                std::isfinite(shaped.scale_to_pixels) && shaped.scale_to_pixels > 0.0f) {

                const float scale = shaped.scale_to_pixels;

                float min_x_units = shaped.glyphs.front().pen_x_units;
                float max_x_units = shaped.glyphs.front().pen_x_units + shaped.glyphs.front().advance_x_units;
                for (const auto& g : shaped.glyphs) {
                    min_x_units = std::min(min_x_units, g.pen_x_units);
                    max_x_units = std::max(max_x_units, g.pen_x_units + g.advance_x_units);
                }

                const float extent_width_px = (max_x_units - min_x_units) * scale;
                const float advance_width_px = shaped.width_units * scale;
                float content_width_px = std::max(extent_width_px, advance_width_px);
                if (content_width_px < 0.0f || !std::isfinite(content_width_px)) {
                    content_width_px = 0.0f;
                }
                content_width_px = std::ceil(content_width_px);

                if (style.letter_spacing_em != 0.0f) {
                    const float letter_spacing_px = style.letter_spacing_em * font_size_px;
                    const int glyph_count = static_cast<int>(shaped.glyphs.size());
                    if (glyph_count > 1) {
                        content_width_px += letter_spacing_px * static_cast<float>(glyph_count - 1);
                    }
                }

                if (style.word_spacing_px != 0.0f) {
                    int space_count = 0;
                    for (const auto& g : shaped.glyphs) {
                        if (g.cluster < text.size() && text[g.cluster] == ' ') {
                            ++space_count;
                        }
                    }
                    int effective_spaces = space_count;
                    if (!shaped.glyphs.empty()) {
                        const auto& g_last = shaped.glyphs.back();
                        if (g_last.cluster < text.size() && text[g_last.cluster] == ' ') {
                            effective_spaces = std::max(0, effective_spaces - 1);
                        }
                    }
                    if (effective_spaces > 0) {
                        content_width_px += style.word_spacing_px * static_cast<float>(effective_spaces);
                    }
                }

                const float pad_l = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
                const float pad_r = style.padding_right.isPixel() ? style.padding_right.value : 0.0f;
                const float pad_t = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
                const float pad_b = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
                const float border_w = style.border_width > 0.0f ? style.border_width : 0.0f;

                const bool can_shrink = parent_is_flex && (style.flex_shrink != 0.0f);
                const bool is_flex_no_shrink = parent_is_flex && (style.flex_shrink == 0.0f);
                if (style.width.isAuto()) {
                    const float nat_w = content_width_px + pad_l + pad_r + border_w * 2.0f;
                    if (isSanePositiveLength(nat_w)) {
                        if (!can_shrink) {
                            YGNodeStyleSetMinWidth(yoga_node, nat_w);
                            if (is_flex_no_shrink) {
                                YGNodeStyleSetWidth(yoga_node, nat_w + 2.0f);
                            }
                        } else {
                            const bool is_inline_block_elem = (style.display == dom::CSSDisplay::InlineBlock);

                            if (is_inline_block_elem) {
                                float longest_word_width_px = 0.0f;
                                float word_start_x = shaped.glyphs.front().pen_x_units;
                                float word_end_x = word_start_x;
                                for (size_t gi = 0; gi < shaped.glyphs.size(); ++gi) {
                                    const auto& g = shaped.glyphs[gi];
                                    bool is_space = (g.cluster < text.size() && text[g.cluster] == ' ');
                                    if (is_space) {
                                        float w = (word_end_x - word_start_x) * scale;
                                        if (w > longest_word_width_px) longest_word_width_px = w;
                                        if (gi + 1 < shaped.glyphs.size()) {
                                            word_start_x = shaped.glyphs[gi + 1].pen_x_units;
                                            word_end_x = word_start_x;
                                        }
                                    } else {
                                        float x_end = g.pen_x_units + g.advance_x_units;
                                        if (x_end > word_end_x) word_end_x = x_end;
                                    }
                                }
                                float w = (word_end_x - word_start_x) * scale;
                                if (w > longest_word_width_px) longest_word_width_px = w;

                                const float min_w = longest_word_width_px + pad_l + pad_r + border_w * 2.0f;
                                if (isSanePositiveLength(min_w)) {
                                    YGNodeStyleSetMinWidth(yoga_node, min_w);
                                }
                            } else {
                                YGNodeStyleSetMinWidth(yoga_node, nat_w);
                                YGNodeStyleSetFlexShrink(yoga_node, 0.0f);
                            }
                            if (style.flex == 0.0f && style.flex_basis.isAuto()) {
                                YGNodeStyleSetFlexBasis(yoga_node, nat_w);
                            }
                        }
                    }
                }

                if (style.height.isAuto() && !uses_text_measure) {
                    float line_height_units = shaped.line_height_units;
                    if (style.line_height > 0.0f) {
                        if (style.line_height_is_unitless) {
                            float css_line_height_px = style.line_height * font_size_px;
                            line_height_units = css_line_height_px / std::max(scale, 1e-3f);
                        } else {
                            line_height_units = style.line_height / std::max(scale, 1e-3f);
                        }
                    }
                    if (line_height_units <= 0.0f || !std::isfinite(line_height_units)) {
                        line_height_units = font_size_px / std::max(scale, 1e-3f);
                    }
                    const float min_line_height_px = font_size_px * 1.2f;
                    float line_height_px = line_height_units * scale;
                    if (line_height_px < min_line_height_px) {
                        line_height_px = min_line_height_px;
                    }

                    const float min_h = line_height_px + pad_t + pad_b + border_w * 2.0f;
                    if (isSanePositiveLength(min_h)) {
                        YGNodeStyleSetMinHeight(yoga_node, min_h);
                    }
                }
            }
        }
    }
}

void Engine::mapComputedStylesToYoga(const dom::ComputedStyle& style, YGNode* yoga_node,
                                     float parent_content_width_px, float parent_content_height_px) {
    if (!yoga_node) return;


    // Set display based on layout mode
    switch (style.layout_mode) {
        case dom::LayoutMode::None:
            YGNodeStyleSetDisplay(yoga_node, YGDisplayNone);
            break;
        case dom::LayoutMode::Block:
        case dom::LayoutMode::Inline:
        case dom::LayoutMode::Flex:
        default:
            YGNodeStyleSetDisplay(yoga_node, YGDisplayFlex);
            break;
    }

    // Set flex direction
    // For flex layout, respect flex_direction; for block/inline, approximate as vertical stack
    if (style.layout_mode == dom::LayoutMode::Flex) {
        if (style.flex_direction == dom::CSSFlexDirection::Column) {
            YGNodeStyleSetFlexDirection(yoga_node, YGFlexDirectionColumn);
        } else if (style.flex_direction == dom::CSSFlexDirection::ColumnReverse) {
            YGNodeStyleSetFlexDirection(yoga_node, YGFlexDirectionColumnReverse);
        } else if (style.flex_direction == dom::CSSFlexDirection::RowReverse) {
            YGNodeStyleSetFlexDirection(yoga_node, YGFlexDirectionRowReverse);
        } else {
            YGNodeStyleSetFlexDirection(yoga_node, YGFlexDirectionRow);
        }

        // Flex wrap
        if (style.flex_wrap == dom::CSSFlexWrap::Wrap) {
            YGNodeStyleSetFlexWrap(yoga_node, YGWrapWrap);
        } else if (style.flex_wrap == dom::CSSFlexWrap::WrapReverse) {
            YGNodeStyleSetFlexWrap(yoga_node, YGWrapWrapReverse);
        } else {
            YGNodeStyleSetFlexWrap(yoga_node, YGWrapNoWrap);
        }
    } else {

        // Approximate block/inline layout as a vertical stack
        YGNodeStyleSetFlexDirection(yoga_node, YGFlexDirectionColumn);
        
        // 浣嗗鏋滄槸 inline-block 鍏冪礌锛岃缃负 row 鏂瑰悜锛岃 Yoga 鑳芥纭绠楀叾灏哄
        if (style.display == dom::CSSDisplay::InlineBlock) {
            YGNodeStyleSetFlexDirection(yoga_node, YGFlexDirectionRow);
        }
    }

    // Set justify content
    if (style.justify_content == dom::CSSJustifyContent::FlexEnd) {
        YGNodeStyleSetJustifyContent(yoga_node, YGJustifyFlexEnd);
    } else if (style.justify_content == dom::CSSJustifyContent::Center) {
        YGNodeStyleSetJustifyContent(yoga_node, YGJustifyCenter);
    } else if (style.justify_content == dom::CSSJustifyContent::SpaceBetween) {
        YGNodeStyleSetJustifyContent(yoga_node, YGJustifySpaceBetween);
    } else if (style.justify_content == dom::CSSJustifyContent::SpaceAround) {
        YGNodeStyleSetJustifyContent(yoga_node, YGJustifySpaceAround);
    } else {
        YGNodeStyleSetJustifyContent(yoga_node, YGJustifyFlexStart);
    }

    // Set align items
    // CSS initial value is `stretch`.
    // Use `stretch` as fallback for empty/unknown values so block layout (column) also fills width.
    if (style.align_items == dom::CSSAlignItems::FlexStart || style.align_items == dom::CSSAlignItems::Start) {
        YGNodeStyleSetAlignItems(yoga_node, YGAlignFlexStart);
    } else if (style.align_items == dom::CSSAlignItems::FlexEnd || style.align_items == dom::CSSAlignItems::End) {
        YGNodeStyleSetAlignItems(yoga_node, YGAlignFlexEnd);
    } else if (style.align_items == dom::CSSAlignItems::Center) {
        YGNodeStyleSetAlignItems(yoga_node, YGAlignCenter);
    } else if (style.align_items == dom::CSSAlignItems::Baseline) {
        YGNodeStyleSetAlignItems(yoga_node, YGAlignBaseline);
    } else {
        // stretch / normal / empty / unknown
        YGNodeStyleSetAlignItems(yoga_node, YGAlignStretch);
    }

    // Set align-content (controls flex-line distribution when flex-wrap is used)
    if (style.align_content != dom::CSSAlignContent::Normal && style.align_content != dom::CSSAlignContent::Stretch) {
        const auto ac = style.align_content;
        if (ac == dom::CSSAlignContent::FlexStart || ac == dom::CSSAlignContent::Start) {
            YGNodeStyleSetAlignContent(yoga_node, YGAlignFlexStart);
        } else if (ac == dom::CSSAlignContent::FlexEnd || ac == dom::CSSAlignContent::End) {
            YGNodeStyleSetAlignContent(yoga_node, YGAlignFlexEnd);
        } else if (ac == dom::CSSAlignContent::Center) {
            YGNodeStyleSetAlignContent(yoga_node, YGAlignCenter);
        } else if (ac == dom::CSSAlignContent::SpaceBetween) {
            YGNodeStyleSetAlignContent(yoga_node, YGAlignSpaceBetween);
        } else if (ac == dom::CSSAlignContent::SpaceAround) {
            YGNodeStyleSetAlignContent(yoga_node, YGAlignSpaceAround);
        }
    }

    // Set gap for flex containers
    if (style.gap > 0.0f) {
        YGNodeStyleSetGap(yoga_node, YGGutterAll, style.gap);
    }
    
    // Set overflow for scroll containers
    // When overflow is hidden/scroll/auto/clip, Yoga should not expand to fit content
    // clip is similar to hidden but disables all scrolling mechanisms
    if (style.overflow == dom::CSSOverflow::Scroll) {
        YGNodeStyleSetOverflow(yoga_node, YGOverflowScroll);
    } else if (style.overflow == dom::CSSOverflow::Hidden || style.overflow == dom::CSSOverflow::Auto || style.overflow == dom::CSSOverflow::Clip) {
        YGNodeStyleSetOverflow(yoga_node, YGOverflowHidden);
    } else {
        YGNodeStyleSetOverflow(yoga_node, YGOverflowVisible);
    }

    // Set position type and offsets (relative/absolute/fixed)
    // - absolute/fixed: out of normal flow => Yoga absolute
    // - static/relative: in flow => Yoga relative (offsets handled via top/right/bottom/left)
    if (style.position == dom::CSSPosition::Absolute || style.position == dom::CSSPosition::Fixed) {
        YGNodeStyleSetPositionType(yoga_node, YGPositionTypeAbsolute);
    } else {
        YGNodeStyleSetPositionType(yoga_node, YGPositionTypeRelative);
    }

    // Position offsets are applied later after resolve_length_px_for_layout is defined.


    // Set dimensions
    // Note: Yoga uses border-box model internally. When CSS box-sizing is content-box,
    // we need to add padding and border to the specified width/height.
    bool has_explicit_width = false;
    bool has_explicit_height = false;

    // Calculate padding and border for content-box adjustment
    float pad_h = 0.0f; // horizontal padding (left + right)
    float pad_v = 0.0f; // vertical padding (top + bottom)
    float border_h = 0.0f; // horizontal border (left + right)
    float border_v = 0.0f; // vertical border (top + bottom)
    
    auto effective_border_width = [&](float side_width, dom::CSSBorderStyle side_style) -> float {
        float w = (side_width >= 0.0f) ? side_width : style.border_width;
        if (w < 0.0f) w = 0.0f;
        dom::CSSBorderStyle st = (side_style != dom::CSSBorderStyleUnset) ? side_style : style.border_style;
        if (st == dom::CSSBorderStyle::None || st == dom::CSSBorderStyle::Hidden) return 0.0f;
        return w;
    };

    if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
        if (style.padding_left.isPixel()) pad_h += style.padding_left.value;
        if (style.padding_right.isPixel()) pad_h += style.padding_right.value;
        if (style.padding_top.isPixel()) pad_v += style.padding_top.value;
        if (style.padding_bottom.isPixel()) pad_v += style.padding_bottom.value;

        const float bl = effective_border_width(style.border_left_width, style.border_left_style);
        const float br = effective_border_width(style.border_right_width, style.border_right_style);
        const float bt = effective_border_width(style.border_top_width, style.border_top_style);
        const float bb = effective_border_width(style.border_bottom_width, style.border_bottom_style);
        border_h = bl + br;
        border_v = bt + bb;
    }


    auto is_viewport_unit = [](dom::CSSValue::Unit u) {
        using Unit = dom::CSSValue::Unit;
        return u == Unit::VW || u == Unit::VH || u == Unit::VMIN || u == Unit::VMAX;
    };

    auto resolve_viewport_px = [this](const dom::CSSValue& v) {
        // Best-effort: resolve only viewport-related units here.
        return v.resolvePixels(0.0f, root_font_size_, viewport_width_, viewport_height_);
    };

    auto resolve_length_px_for_layout = [&](const dom::CSSValue& v, float percent_base_px) -> float {
        using Unit = dom::CSSValue::Unit;
        if (v.unit == Unit::PIXEL) return v.value;
        if (v.unit == Unit::PERCENT) return percent_base_px * v.value / 100.0f;
        if (v.unit == Unit::EM) return v.value * style.font_size;
        if (v.unit == Unit::REM) return v.value * root_font_size_;
        if (is_viewport_unit(v.unit)) return resolve_viewport_px(v);
        if (v.unit == Unit::ENV) {
            // safe-area-inset-* vars are typically 0 on desktop; resolve via fallback
            if (const dom::CSSValue* fb_ptr = v.envFallback()) {
                const dom::CSSValue& fb = *fb_ptr;
                if (fb.unit == Unit::PIXEL) return fb.value;
                if (fb.unit == Unit::EM) return fb.value * style.font_size;
                if (fb.unit == Unit::REM) return fb.value * root_font_size_;
                if (fb.unit == Unit::PERCENT) return percent_base_px * fb.value / 100.0f;
                if (is_viewport_unit(fb.unit)) return resolve_viewport_px(fb);
            }
            return 0.0f;
        }
        if (v.unit == Unit::CALC) {
            // Best-effort: treat parent_size as the percent base (works for calc(% +/- px)).
            return v.resolvePixels(percent_base_px, root_font_size_, viewport_width_, viewport_height_);
        }
        return 0.0f;
    };

    // Apply position offsets (top/right/bottom/left).
    // Skip YGNodeStyleSetPosition for position: relative: Engine::layoutPositionedElements()
    // applies relative offsets once via shiftSubtreeXY(..., /*skip_fixed_descendants=*/true)
    // so relative boxes are never double-shifted and position: fixed descendants stay anchored.
    if (style.position != dom::CSSPosition::Relative) {
        auto setPositionIfNeeded = [&](YGEdge edge, const dom::CSSValue& v) {
            using Unit = dom::CSSValue::Unit;
            if (v.unit == Unit::PIXEL) {
                YGNodeStyleSetPosition(yoga_node, edge, v.value);
            } else if (v.unit == Unit::PERCENT) {
                YGNodeStyleSetPositionPercent(yoga_node, edge, v.value);
            } else if (v.unit == Unit::ENV || v.unit == Unit::EM || v.unit == Unit::REM ||
                       is_viewport_unit(v.unit) || v.unit == Unit::CALC) {
                float px = resolve_length_px_for_layout(v, 0.0f);
                YGNodeStyleSetPosition(yoga_node, edge, px);
            }
        };
        setPositionIfNeeded(YGEdgeTop, style.top);
        setPositionIfNeeded(YGEdgeRight, style.right);
        setPositionIfNeeded(YGEdgeBottom, style.bottom);
        setPositionIfNeeded(YGEdgeLeft, style.left);
    }

    if (style.width.isPixel()) {
        float width_for_yoga = style.width.value;
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            // content-box: CSS width is content width, add padding and border for Yoga
            width_for_yoga += pad_h + border_h;
        }
        YGNodeStyleSetWidth(yoga_node, width_for_yoga);
        has_explicit_width = true;
    } else if (style.width.isPercent()) {
        YGNodeStyleSetWidthPercent(yoga_node, style.width.value);
        has_explicit_width = true;
    } else if (is_viewport_unit(style.width.unit)) {
        float width_for_yoga = resolve_viewport_px(style.width);
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            width_for_yoga += pad_h + border_h;
        }
        if (width_for_yoga > 0.0f && std::isfinite(width_for_yoga)) {
            YGNodeStyleSetWidth(yoga_node, width_for_yoga);
            has_explicit_width = true;
        }
    } else if (style.width.isCalc()) {
        float width_px = resolve_length_px_for_layout(style.width, parent_content_width_px);
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            width_px += pad_h + border_h;
        }
        if (width_px < 0.0f) width_px = 0.0f;
        if (width_px > 0.0f && std::isfinite(width_px)) {
            YGNodeStyleSetWidth(yoga_node, width_px);
            has_explicit_width = true;
        }
    }


    if (style.height.isPixel()) {
        float height_for_yoga = style.height.value;
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            // content-box: CSS height is content height, add padding and border for Yoga
            height_for_yoga += pad_v + border_v;
        }
        YGNodeStyleSetHeight(yoga_node, height_for_yoga);
        has_explicit_height = true;
        
        // 绗﹀悎 CSS 鏍囧噯锛氱Щ闄?overflow 瀹瑰櫒鐨?max-height 闄愬埗
        // 璁╁唴瀹规牴鎹?CSS height 灞炴€ц嚜鐒跺竷灞€锛岄伩鍏嶉潪鏍囧噯鍘嬬缉
        // if (style.overflow == "scroll" || style.overflow == "hidden" || style.overflow == "auto") {
        //     YGNodeStyleSetMaxHeight(yoga_node, height_for_yoga);
        // }
    } else if (style.height.isPercent()) {
        YGNodeStyleSetHeightPercent(yoga_node, style.height.value);
        has_explicit_height = true;
    } else if (is_viewport_unit(style.height.unit)) {
        float height_for_yoga = resolve_viewport_px(style.height);
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            height_for_yoga += pad_v + border_v;
        }
        if (height_for_yoga > 0.0f && std::isfinite(height_for_yoga)) {
            YGNodeStyleSetHeight(yoga_node, height_for_yoga);
            has_explicit_height = true;
        }
    } else if (style.height.isCalc()) {
        float height_px = resolve_length_px_for_layout(style.height, parent_content_height_px);
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            height_px += pad_v + border_v;
        }
        if (height_px < 0.0f) height_px = 0.0f;
        if (height_px > 0.0f && std::isfinite(height_px)) {
            YGNodeStyleSetHeight(yoga_node, height_px);
            has_explicit_height = true;
        }
    }


    // Fallback: for block-level elements without an explicit width,
    // stretch to full available width. This approximates HTML block layout
    // when we don't have intrinsic content measurement.
    //
    // IMPORTANT: Do not apply this fallback to:
    // - position:absolute / position:fixed elements (should use intrinsic/shrink-to-fit sizing)
    // - inline-block elements (should size to content, not stretch to 100%)
    // Otherwise Yoga will give them a 100% width box, which breaks the
    // expected CSS semantics.
    const bool is_inline_block = (style.display == dom::CSSDisplay::InlineBlock);
    const bool aspect_ratio_drives_width = has_explicit_height && style.aspect_ratio > 0.0f;
    if (!has_explicit_width &&
        !aspect_ratio_drives_width &&
        style.layout_mode == dom::LayoutMode::Block &&
        style.position != dom::CSSPosition::Absolute &&
        style.position != dom::CSSPosition::Fixed &&
        !is_inline_block) {
        YGNodeStyleSetWidthPercent(yoga_node, 100.0f);
    }

    // Set margins
    // Note: margin: auto is handled differently depending on context:
    // - In flex containers: Yoga's YGNodeStyleSetMarginAuto handles it correctly
    // - In block formatting context: layoutBlockFormattingContext() handles it after Yoga layout
    auto set_margin_edge = [&](YGEdge edge, const dom::CSSValue& v) {
        if (v.isPixel() || v.unit == dom::CSSValue::Unit::EM || v.unit == dom::CSSValue::Unit::REM ||
            is_viewport_unit(v.unit) || v.unit == dom::CSSValue::Unit::CALC ||
            v.unit == dom::CSSValue::Unit::ENV) {
            float px = resolve_length_px_for_layout(v, 0.0f);
            YGNodeStyleSetMargin(yoga_node, edge, px);
        } else if (v.isPercent()) {
            YGNodeStyleSetMarginPercent(yoga_node, edge, v.value);
        } else if (v.isAuto()) {
            YGNodeStyleSetMarginAuto(yoga_node, edge);
        }
    };
    set_margin_edge(YGEdgeTop, style.margin_top);
    set_margin_edge(YGEdgeRight, style.margin_right);
    set_margin_edge(YGEdgeBottom, style.margin_bottom);
    set_margin_edge(YGEdgeLeft, style.margin_left);

    // Set padding
    auto set_padding_edge = [&](YGEdge edge, const dom::CSSValue& v) {
        if (v.isPixel() || v.unit == dom::CSSValue::Unit::EM || v.unit == dom::CSSValue::Unit::REM ||
            is_viewport_unit(v.unit) || v.unit == dom::CSSValue::Unit::CALC ||
            v.unit == dom::CSSValue::Unit::ENV) {
            float px = resolve_length_px_for_layout(v, 0.0f);
            YGNodeStyleSetPadding(yoga_node, edge, px);
        } else if (v.isPercent()) {
            YGNodeStyleSetPaddingPercent(yoga_node, edge, v.value);
        }
    };
    set_padding_edge(YGEdgeTop, style.padding_top);
    set_padding_edge(YGEdgeRight, style.padding_right);
    set_padding_edge(YGEdgeBottom, style.padding_bottom);
    set_padding_edge(YGEdgeLeft, style.padding_left);

    // Set flex grow/shrink
    float flex_grow = style.flex_grow;
    float flex_shrink = style.flex_shrink;
    dom::CSSValue flex_basis = style.flex_basis;

    // Support `flex: <number>` shorthand as flex-grow with a 0 basis
    if (style.flex != 0.0f) {
        if (flex_grow == 0.0f) {
            flex_grow = style.flex;
        }
        // Keep existing shrink unless explicitly overridden
        if (flex_shrink == 1.0f) {
            flex_shrink = 1.0f;
        }
        // When flex shorthand is used and flex-basis is auto, default to 0
        if (flex_basis.unit == dom::CSSValue::Unit::AUTO) {
            flex_basis = dom::CSSValue(0.0f, dom::CSSValue::Unit::PIXEL);
        }
    }

    YGNodeStyleSetFlexGrow(yoga_node, flex_grow);
    YGNodeStyleSetFlexShrink(yoga_node, flex_shrink);
    
    // For flex containers without explicit height, prevent shrinking to 0
    // by setting flex-shrink to 0 when they are children of column flex containers
    if (style.layout_mode == dom::LayoutMode::Flex && style.height.isAuto()) {
        YGNodeStyleSetFlexShrink(yoga_node, 0.0f);
    }
    
    // 绗﹀悎 CSS Flexbox 鏍囧噯锛?
    // 褰撳厓绱犳湁鏄惧紡 height 鏃讹紝鍦?column 鏂瑰悜鐨?flex 瀹瑰櫒涓簲璇ュ皧閲嶈楂樺害
    // 閫氳繃璁剧疆 flex-basis 涓烘樉寮忛珮搴﹀€硷紝骞剁姝㈡敹缂╂潵瀹炵幇
    if (style.height.isPixel()) {
        // 鏈夋樉寮忓儚绱犻珮搴︾殑鍏冪礌锛岃缃?flex-shrink: 0 闃叉琚帇缂?
        // 杩欑鍚?CSS 鏍囧噯锛氭樉寮忓昂瀵稿簲璇ヨ灏婇噸
        YGNodeStyleSetFlexShrink(yoga_node, 0.0f);
    }
    
    if (flex_basis.isPixel()) {
        YGNodeStyleSetFlexBasis(yoga_node, flex_basis.value);
    } else if (flex_basis.isPercent()) {
        YGNodeStyleSetFlexBasisPercent(yoga_node, flex_basis.value);
    } else if (flex_basis.isContent()) {
        // flex-basis: content: handled by the caller which has access to dom_node
        // Leave flex-basis as auto here; the caller will override with intrinsic width
        YGNodeStyleSetFlexBasisAuto(yoga_node);
    } else {
        // flex-basis: auto: Yoga will use the width/height property as the base size.
        YGNodeStyleSetFlexBasisAuto(yoga_node);
    }

    // Map border width into Yoga so that border participates in box model sizing
    {
        const float bl = effective_border_width(style.border_left_width, style.border_left_style);
        const float br = effective_border_width(style.border_right_width, style.border_right_style);
        const float bt = effective_border_width(style.border_top_width, style.border_top_style);
        const float bb = effective_border_width(style.border_bottom_width, style.border_bottom_style);

        if (bl > 0.0f) YGNodeStyleSetBorder(yoga_node, YGEdgeLeft, bl);
        if (bt > 0.0f) YGNodeStyleSetBorder(yoga_node, YGEdgeTop, bt);
        if (br > 0.0f) YGNodeStyleSetBorder(yoga_node, YGEdgeRight, br);
        if (bb > 0.0f) YGNodeStyleSetBorder(yoga_node, YGEdgeBottom, bb);
    }


    // Set min/max width and height
    // Note: min/max constraints also need box-sizing adjustment for content-box
    if (style.min_width.isPixel()) {
        float min_w = style.min_width.value;
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            min_w += pad_h + border_h;
        }
        YGNodeStyleSetMinWidth(yoga_node, min_w);
    } else if (style.min_width.isPercent()) {
        YGNodeStyleSetMinWidthPercent(yoga_node, style.min_width.value);
    }
    if (style.max_width.isPixel()) {
        float max_w = style.max_width.value;
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            max_w += pad_h + border_h;
        }
        YGNodeStyleSetMaxWidth(yoga_node, max_w);
    } else if (style.max_width.isPercent()) {
        YGNodeStyleSetMaxWidthPercent(yoga_node, style.max_width.value);
    }
    if (style.min_height.isPixel()) {
        float min_h = style.min_height.value;
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            min_h += pad_v + border_v;
        }
        YGNodeStyleSetMinHeight(yoga_node, min_h);
    } else if (style.min_height.isPercent()) {
        YGNodeStyleSetMinHeightPercent(yoga_node, style.min_height.value);
    }
    if (style.max_height.isPixel()) {
        float max_h = style.max_height.value;
        if (style.box_sizing == dom::CSSBoxSizing::ContentBox) {
            max_h += pad_v + border_v;
        }
        YGNodeStyleSetMaxHeight(yoga_node, max_h);
    } else if (style.max_height.isPercent()) {
        YGNodeStyleSetMaxHeightPercent(yoga_node, style.max_height.value);
    }
}

} // namespace dong::layout
