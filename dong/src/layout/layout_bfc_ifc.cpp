#include "layout_engine_internal.hpp"
#include "../core/log.h"
#include <yoga/Yoga.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace dong::layout {

namespace detail {

using dong::collapseWhitespace;

// Check if node has any inline-level children (text nodes or inline/inline-block elements)
// Used to determine if we need to prevent Yoga's default stretch behavior
bool hasInlineLevelChild(const dom::DOMNodePtr& node) {
    if (!node || node->getType() != dom::DOMNode::NodeType::ELEMENT) {
        return false;
    }
    for (const auto& child : node->getChildren()) {
        if (!child) continue;
        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            std::string text = collapseWhitespace(child->getRawTextContent());
            if (!text.empty()) {
                return true;
            }
            continue;
        }
        if (child->getType() != dom::DOMNode::NodeType::ELEMENT) {
            continue;
        }
        const auto& cs = child->getComputedStyle();
        if (isInlineLevelDisplay(cs.display)) {
            return true;
        }
    }
    return false;
}

bool isInlineFormattingContext(const dom::DOMNodePtr& node) {
    if (!node || node->getType() != dom::DOMNode::NodeType::ELEMENT) {
        return false;
    }

    const auto& style = node->getComputedStyle();

    // 涓嶅湪鏍圭骇澶у鍣ㄤ笂鍚敤鍐呰仈鏍煎紡鍖栵紝閬垮厤涓€娆℃€ч噸鍐欏お澶氬竷灞€
    const std::string tag = node->getTagName();
    if (tag == "html" || tag == "body") {
        return false;
    }

    if (style.display == dom::CSSDisplay::None || style.display == dom::CSSDisplay::Flex) {
        return false;
    }

    bool has_inline_child = false;
    bool has_block_like_child = false;

    for (const auto& child : node->getChildren()) {
        if (!child) {
            continue;
        }
        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            std::string text = collapseWhitespace(child->getRawTextContent());
            if (!text.empty()) {
                has_inline_child = true;
            }
            continue;
        }
        if (child->getType() != dom::DOMNode::NodeType::ELEMENT) {
            continue;
        }
        const auto& cs = child->getComputedStyle();
        
        if (isInlineLevelDisplay(cs.display)) {
            has_inline_child = true;
        } else if (cs.display == dom::CSSDisplay::Block || cs.display == dom::CSSDisplay::Flex || cs.display == dom::CSSDisplay::None) {
            has_block_like_child = true;
        }
    }


    // 浠呭綋瀛樺湪 inline/inline-block 瀛愬厓绱狅紝涓旀病鏈夋贩鍏ュ叾浠?block/flex 瀛愬厓绱犳椂锛?
    // 灏嗚瀹瑰櫒瑙嗕负鍐呰仈鏍煎紡鍖栦笂涓嬫枃銆傝繖鏍峰彲浠ュ畨鍏ㄥ湴瑕嗙洊 align_basic_layout 绛夊満鏅紝
    // 鍙堜笉褰卞搷閫氱敤 block 甯冨眬銆?
    // Only treat as IFC when there are inline children and no block children mixed in.
    // Mixed-content containers are handled separately via anonymous block wrapping.

    return has_inline_child && !has_block_like_child;
}

// Detect block containers that have both block-level and inline-level children.
// Per CSS spec, these need anonymous block box generation to wrap consecutive inline runs.
// Note: whitespace-only text nodes between block elements are ignored (they should not create
// extra anonymous blocks / vertical gaps).
bool hasMixedBlockInlineChildren(const dom::DOMNodePtr& node) {
    if (!node || node->getType() != dom::DOMNode::NodeType::ELEMENT) {
        return false;
    }
    const auto& style = node->getComputedStyle();
    if (style.layout_mode == dom::LayoutMode::Flex || style.display == dom::CSSDisplay::None) {
        return false;
    }

    bool has_inline = false;
    bool has_block = false;

    for (const auto& child : node->getChildren()) {
        if (!child) continue;

        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            std::string text = collapseWhitespace(child->getRawTextContent());
            if (!text.empty() && !isWhitespaceOnlyText(text)) {
                has_inline = true;
            }
            if (has_inline && has_block) return true;
            continue;
        }

        if (child->getType() != dom::DOMNode::NodeType::ELEMENT) continue;

        const auto& cs = child->getComputedStyle();
        if (cs.display == dom::CSSDisplay::None) continue;
        if (cs.position == dom::CSSPosition::Absolute || cs.position == dom::CSSPosition::Fixed) continue;

        if (isInlineLevelDisplay(cs.display)) {
            has_inline = true;
        } else {
            has_block = true;
        }
        if (has_inline && has_block) return true;
    }
    return false;
}

} // namespace detail

using namespace detail;

// ============================================================================
// Block Formatting Context: margin: auto handling
// ============================================================================
//
// CSS 2.1 搂10.3.3: Block-level, non-replaced elements in normal flow
//
// The constraint equation for horizontal layout:
//   margin-left + border-left + padding-left + width + padding-right + border-right + margin-right = containing block width
//
// When margin-left and margin-right are both 'auto':
//   - If width is not 'auto': margins are equal, centering the element
//   - If width is 'auto': margins compute to 0
//
// When only margin-left is 'auto':
//   - Element is right-aligned within containing block
//
// When only margin-right is 'auto':
//   - Element is left-aligned (default behavior, no adjustment needed)
//
// Note: margin-top: auto and margin-bottom: auto compute to 0 in block formatting context
// (they only have special meaning in flex/grid contexts)
//
void Engine::layoutBlockFormattingContext(dom::DOMNodePtr root) {
    if (!root) {
        return;
    }

    std::function<void(const dom::DOMNodePtr&, const dom::DOMNodePtr&)> walk;
    walk = [this, &walk](const dom::DOMNodePtr& node, const dom::DOMNodePtr& parent) {
        if (!node) {
            return;
        }

        const auto& style = node->getComputedStyle();

        // Only process block-level elements in normal flow
        // Skip: display:none, position:absolute/fixed, inline/inline-block, flex items
        const bool is_block_in_flow =
            style.layout_mode == dom::LayoutMode::Block &&
            style.position != dom::CSSPosition::Absolute &&
            style.position != dom::CSSPosition::Fixed &&
            style.display != dom::CSSDisplay::Inline &&
            style.display != dom::CSSDisplay::InlineBlock;

        if (is_block_in_flow && parent) {
            const bool margin_left_auto = style.margin_left.isAuto();
            const bool margin_right_auto = style.margin_right.isAuto();

            // Check if parent is a flex container - margin:auto has different semantics in flex
            const auto& parent_style = parent->getComputedStyle();
            const bool parent_is_flex = (parent_style.layout_mode == dom::LayoutMode::Flex);

            // Only apply block formatting context margin:auto if parent is NOT flex
            // (Yoga handles margin:auto correctly for flex items)
            if (!parent_is_flex && (margin_left_auto || margin_right_auto)) {
                auto it_layout = layout_cache.find(node.get());
                auto it_parent_layout = layout_cache.find(parent.get());

                if (it_layout != layout_cache.end() && it_layout->second &&
                    it_parent_layout != layout_cache.end() && it_parent_layout->second) {
                    
                    LayoutNode* layout = it_layout->second.get();
                    LayoutNode* parent_layout = it_parent_layout->second.get();

                    // Get containing block's content width (parent width minus its padding)
                    float parent_pad_left = parent_style.padding_left.isPixel() ? parent_style.padding_left.value : 0.0f;
                    float parent_pad_right = parent_style.padding_right.isPixel() ? parent_style.padding_right.value : 0.0f;
                    float containing_block_width = parent_layout->width - parent_pad_left - parent_pad_right;

                    // Element's box width (already computed by Yoga, includes border/padding if box-sizing: border-box)
                    float element_width = layout->width;

                    // Get explicit margin values (non-auto margins)
                    float margin_left_px = 0.0f;
                    float margin_right_px = 0.0f;
                    if (!margin_left_auto && style.margin_left.isPixel()) {
                        margin_left_px = style.margin_left.value;
                    } else if (!margin_left_auto && style.margin_left.isPercent()) {
                        margin_left_px = parsePercentValue(style.margin_left, containing_block_width);
                    }
                    if (!margin_right_auto && style.margin_right.isPixel()) {
                        margin_right_px = style.margin_right.value;
                    } else if (!margin_right_auto && style.margin_right.isPercent()) {
                        margin_right_px = parsePercentValue(style.margin_right, containing_block_width);
                    }

                    // Calculate remaining space
                    float remaining_space = containing_block_width - element_width - margin_left_px - margin_right_px;
                    if (remaining_space < 0.0f) {
                        remaining_space = 0.0f;
                    }

                    // Calculate new X position based on margin:auto rules
                    float new_x = layout->x;
                    float content_start_x = parent_layout->x + parent_pad_left;

                    if (margin_left_auto && margin_right_auto) {
                        // Both auto: center the element
                        // margin-left = margin-right = remaining_space / 2
                        float auto_margin = remaining_space / 2.0f;
                        new_x = content_start_x + auto_margin;
                    } else if (margin_left_auto && !margin_right_auto) {
                        // Only margin-left is auto: right-align
                        // margin-left = remaining_space
                        new_x = content_start_x + remaining_space;
                    } else if (!margin_left_auto && margin_right_auto) {
                        // Only margin-right is auto: left-align (default)
                        // margin-right absorbs remaining space, element stays at left
                        new_x = content_start_x + margin_left_px;
                    }

                    // Apply the new position if changed
                    if (layout->x != new_x) {
                        float old_x = layout->x;
                        layout->x = new_x;
                        layout->layout.position[0] = new_x;

                        // Mark dirty region
                        dirty_rect_.expand(old_x, layout->y, layout->width, layout->height);
                        dirty_rect_.expand(new_x, layout->y, layout->width, layout->height);

                        // Recursively update all descendant positions
                        // Since we changed this node's X, all children need their absolute X updated
                        float delta_x = new_x - old_x;
                        std::function<void(const dom::DOMNodePtr&)> updateChildPositions;
                        updateChildPositions = [this, delta_x, &updateChildPositions](const dom::DOMNodePtr& child_node) {
                            if (!child_node) return;
                            for (const auto& grandchild : child_node->getChildren()) {
                                if (!grandchild || grandchild->getType() != dom::DOMNode::NodeType::ELEMENT) {
                                    continue;
                                }
                                auto it = layout_cache.find(grandchild.get());
                                if (it != layout_cache.end() && it->second) {
                                    LayoutNode* child_layout = it->second.get();
                                    child_layout->x += delta_x;
                                    child_layout->layout.position[0] = child_layout->x;
                                    dirty_rect_.expand(child_layout->x, child_layout->y,
                                                       child_layout->width, child_layout->height);
                                }
                                updateChildPositions(grandchild);
                            }
                        };
                        updateChildPositions(node);
                    }
                }
            }
        }

        // Recursively process children
        for (const auto& child : node->getChildren()) {
            if (child && child->getType() == dom::DOMNode::NodeType::ELEMENT) {
                walk(child, node);
            }
        }
    };

    // Start from root with no parent
    walk(root, nullptr);
}

void Engine::layoutInlineFormattingContexts(dom::DOMNodePtr root) {
    if (!root) {
        return;
    }

    std::function<void(const dom::DOMNodePtr&)> walk;
    walk = [this, &walk](const dom::DOMNodePtr& node) {
        if (!node) {
            return;
        }

        if (isInlineFormattingContext(node)) {
            auto it_container = layout_cache.find(node.get());
            if (it_container != layout_cache.end() && it_container->second) {
                LayoutNode* container_layout = it_container->second.get();
                const auto& container_style = node->getComputedStyle();

                // Debug: dump IFC state for contenteditable containers
                bool is_ce = node->isContentEditable();
                if (is_ce) {
                    DONG_LOG_WARN("[IFC-CE] tag=%s children=%zu yoga_h=%.1f yoga_w=%.1f",
                                  node->getTagName().c_str(), node->getChildren().size(),
                                  container_layout->height, container_layout->width);
                    for (size_t ci = 0; ci < node->getChildren().size(); ++ci) {
                        const auto& ch = node->getChildren()[ci];
                        if (!ch) continue;
                        if (ch->getType() == dom::DOMNode::NodeType::TEXT) {
                            std::string raw = ch->getRawTextContent();
                            std::string collapsed = collapseWhitespace(raw);
                            DONG_LOG_WARN("[IFC-CE]   [%zu] TEXT raw_len=%zu collapsed=\"%s\"",
                                          ci, raw.size(), collapsed.c_str());
                        } else if (ch->getType() == dom::DOMNode::NodeType::ELEMENT) {
                            const auto& cs = ch->getComputedStyle();
                            DONG_LOG_WARN("[IFC-CE]   [%zu] <%s> display=%s layout_mode=%d",
                                          ci, ch->getTagName().c_str(), toString(cs.display), (int)cs.layout_mode);
                        }
                    }
                }

                float container_x = container_layout->x;
                float container_y = container_layout->y;
                float container_w = container_layout->width;

                float pad_left = container_style.padding_left.isPixel() ? container_style.padding_left.value : 0.0f;
                float pad_right = container_style.padding_right.isPixel() ? container_style.padding_right.value : 0.0f;
                float pad_top = container_style.padding_top.isPixel() ? container_style.padding_top.value : 0.0f;

                float content_x = container_x + pad_left;
                float content_y = container_y + pad_top;
                float content_w = container_w - pad_left - pad_right;
                if (content_w <= 0.0f) {
                    content_w = container_w;
                }

                InlineMetrics container_metrics{};
                bool has_container_text_metrics = computeInlineMetricsForNode(node, container_metrics, container_style.font_size, text_shaper_);
                float container_baseline_from_border_top = 0.0f;
                float container_line_height_px = 0.0f;
                if (has_container_text_metrics) {
                    float border_w_container = container_style.border_width;
                    if (border_w_container < 0.0f) {
                        border_w_container = 0.0f;
                    }
                    container_line_height_px = container_metrics.line_height_px;
                    container_baseline_from_border_top =
                        border_w_container +
                        (container_style.padding_top.isPixel() ? container_style.padding_top.value : 0.0f) +
                        container_metrics.baseline_from_content_top_px;
                }

                struct InlineItem {
                    dom::DOMNodePtr node;

                    // Margins: horizontal affects line breaking; vertical affects line height/placement.
                    float margin_left = 0.0f;
                    float margin_right = 0.0f;
                    float margin_top = 0.0f;
                    float margin_bottom = 0.0f;

                    // Preferred border-box size.
                    float preferred_width = 0.0f;
                    float preferred_height = 0.0f;

                    // Baseline measured from border-box top.
                    float baseline_from_border_top = 0.0f;

                    // Contribution to line box height (margin-box height).
                    float line_height_px = 0.0f;

                    float offset_x_in_content = 0.0f;
                    std::string vertical_align = "baseline"; // baseline, top, middle, bottom
                    bool is_line_break = false; // true for <br> elements
                };

                std::vector<InlineItem> items;
                items.reserve(node->getChildren().size());

                for (const auto& child : node->getChildren()) {
                    if (!child) {
                        continue;
                    }
                    if (child->getType() == dom::DOMNode::NodeType::TEXT) {
                        InlineMetrics metrics{};
                        if (!computeInlineMetricsForTextNode(child, metrics, container_style.font_size, text_shaper_)) {
                            continue;
                        }

                        InlineItem item{};
                        item.node = child;
                        item.margin_left = 0.0f;
                        item.margin_right = 0.0f;
                        item.preferred_width = metrics.total_width_px > 0.0f ? metrics.total_width_px : metrics.content_width_px;
                        if (item.preferred_width <= 0.0f) {
                            item.preferred_width = 1.0f;
                        }
                        item.preferred_height = metrics.line_height_px > 0.0f ? metrics.line_height_px : (container_style.font_size > 0.0f ? container_style.font_size * 1.2f : 16.0f);
                        item.line_height_px = item.preferred_height;
                        item.baseline_from_border_top = metrics.baseline_from_content_top_px;
                        item.vertical_align = "baseline";
                        items.push_back(item);
                        continue;
                    }
                    if (child->getType() != dom::DOMNode::NodeType::ELEMENT) {
                        continue;
                    }

                    const auto& child_style = child->getComputedStyle();
                    const std::string child_tag = child->getTagName();
                    
                    if (child_style.position == dom::CSSPosition::Absolute) {

                        // 缁濆瀹氫綅鍏冪礌涓嶅弬涓庡唴鑱旀牸寮忓寲涓婁笅鏂囷紝鐢变笓闂ㄧ殑瀹氫綅甯冨眬闃舵澶勭悊
                        continue;
                    }
                    if (!isInlineLevelDisplay(child_style.display)) {
                        continue;
                    }

                    // Handle <br> tag as a forced line break
                    if (child_tag == "br") {
                        InlineItem line_break_item{};
                        line_break_item.node = child;
                        line_break_item.is_line_break = true;
                        items.push_back(line_break_item);
                        continue;
                    }

                    InlineMetrics metrics{};
                    bool has_text_metrics = computeInlineMetricsForNode(child, metrics, container_style.font_size, text_shaper_);

                    // 鍗充娇娌℃湁鏂囨湰搴﹂噺锛屽彧瑕佹湁鏄惧紡 width/height锛屼篃搴旇鍙備笌甯冨眬
                    bool has_explicit_width = child_style.width.isPixel() || child_style.width.isPercent();
                    bool has_explicit_height = child_style.height.isPixel() || child_style.height.isPercent();
                    bool has_min_width = child_style.min_width.isPixel() || child_style.min_width.isPercent();
                    bool has_min_height = child_style.min_height.isPixel() || child_style.min_height.isPercent();
                    
                    if (!has_text_metrics && !has_explicit_width && !has_explicit_height && !has_min_width && !has_min_height) {
                        // 鏃㈡病鏈夋枃鏈唴瀹癸紝涔熸病鏈夋樉寮忓昂瀵革紝璺宠繃
                        continue;
                    }

                    InlineItem item{};
                    item.node = child;

                    item.margin_left = parsePixelValue(child_style.margin_left, content_w);
                    item.margin_right = parsePixelValue(child_style.margin_right, content_w);
                    item.margin_top = parsePixelValue(child_style.margin_top, content_w);
                    item.margin_bottom = parsePixelValue(child_style.margin_bottom, content_w);

                    float pad_l = child_style.padding_left.isPixel() ? child_style.padding_left.value : 0.0f;
                    float pad_r = child_style.padding_right.isPixel() ? child_style.padding_right.value : 0.0f;
                    float pad_t = child_style.padding_top.isPixel() ? child_style.padding_top.value : 0.0f;
                    float pad_b = child_style.padding_bottom.isPixel() ? child_style.padding_bottom.value : 0.0f;
                    float border_w = child_style.border_width;
                    if (border_w < 0.0f) {
                        border_w = 0.0f;
                    }

                    // 璁＄畻瀹藉害锛氫紭鍏堜娇鐢?CSS 鏄惧紡鎸囧畾鐨勫搴?
                    float width_px = 0.0f;
                    if (child_style.width.isPixel()) {
                        width_px = child_style.width.value;
                    } else if (child_style.width.isPercent()) {
                        width_px = parsePercentValue(child_style.width, content_w);
                    } else if (has_text_metrics) {
                        // 绗﹀悎 CSS 鏍囧噯锛氫娇鐢ㄥ寘鍚?padding 鐨勫畬鏁村搴?+ border
                        width_px = metrics.total_width_px + border_w * 2.0f;
                    }
                    if (width_px <= 0.0f && has_text_metrics) {
                        width_px = metrics.line_height_px;
                    }
                    if (width_px <= 0.0f) {
                        width_px = 16.0f; // fallback
                    }
                    // 应用 min-width
                    if (child_style.min_width.isPixel() && child_style.min_width.value > width_px) {
                        width_px = child_style.min_width.value;
                    } else if (child_style.min_width.isPercent()) {
                        float min_w = parsePercentValue(child_style.min_width, content_w);
                        if (min_w > width_px) {
                            width_px = min_w;
                        }
                    }

                    // 璁＄畻楂樺害锛氫紭鍏堜娇鐢?CSS 鎸囧畾鐨勯珮搴︼紝鍚﹀垯浣跨敤鏂囨湰琛岄珮 + padding + border
                    float height_px = 0.0f;
                    if (child_style.height.isPixel()) {
                        height_px = child_style.height.value;
                    } else if (child_style.height.isPercent()) {
                        // 鐧惧垎姣旈珮搴︽殏涓嶆敮鎸侊紝浣跨敤鍐呭楂樺害
                        if (has_text_metrics) {
                            height_px = metrics.line_height_px + pad_t + pad_b + border_w * 2.0f;
                        }
                    } else if (has_text_metrics) {
                        height_px = metrics.line_height_px + pad_t + pad_b + border_w * 2.0f;
                    }
                    if (height_px <= 0.0f && has_text_metrics) {
                        height_px = metrics.line_height_px;
                    }
                    if (height_px <= 0.0f) {
                        height_px = 16.0f; // fallback
                    }
                    // 应用 min-height
                    if (child_style.min_height.isPixel() && child_style.min_height.value > height_px) {
                        height_px = child_style.min_height.value;
                    } else if (child_style.min_height.isPercent()) {
                        // 百分比 min-height 暂不支持
                    }

                    item.preferred_width = width_px;
                    item.preferred_height = height_px;
                    // Inline-block contributes its margin-box height to the line box height.
                    item.line_height_px = height_px + item.margin_top + item.margin_bottom;
                    
                    // baseline 璁＄畻锛氭湁鏂囨湰鏃朵娇鐢ㄦ枃鏈?baseline锛屽惁鍒欎娇鐢ㄥ簳閮ㄥ榻愯繎浼?
                    if (has_text_metrics) {
                        item.baseline_from_border_top = border_w + pad_t + metrics.baseline_from_content_top_px;
                    } else {
                        // 鏃犳枃鏈唴瀹规椂锛宐aseline 杩戜技涓哄厓绱犲簳閮紙绗﹀悎 CSS inline-block 鐨勯粯璁よ涓猴級
                        item.baseline_from_border_top = height_px;
                    }
                    item.vertical_align = toString(child_style.vertical_align);

                    items.push_back(item);
                }

                if (!items.empty() && content_w > 0.0f) {
                    struct LineInfo {
                        std::vector<size_t> item_indices;
                        float max_baseline_from_border_top = 0.0f;
                        float max_line_height_px = 0.0f;
                    };

                    std::vector<LineInfo> lines;
                    LineInfo current_line{};
                    if (has_container_text_metrics) {
                        current_line.max_baseline_from_border_top = container_baseline_from_border_top;
                        current_line.max_line_height_px = container_line_height_px;
                    }
                    float current_line_used_w = 0.0f;

                    for (size_t i = 0; i < items.size(); ++i) {
                        InlineItem& item = items[i];

                        // Handle <br> tag: force line break
                        if (item.is_line_break) {
                            if (!current_line.item_indices.empty()) {
                                lines.push_back(current_line);
                                current_line = LineInfo{};
                                if (has_container_text_metrics) {
                                    current_line.max_baseline_from_border_top = container_baseline_from_border_top;
                                    current_line.max_line_height_px = container_line_height_px;
                                }
                                current_line_used_w = 0.0f;
                            }
                            // <br> itself doesn't take up space, just forces a new line
                            continue;
                        }

                        float total_w = item.margin_left + item.preferred_width + item.margin_right;

                        if (!current_line.item_indices.empty() && current_line_used_w + total_w > content_w + 0.1f) {
                            lines.push_back(current_line);
                            current_line = LineInfo{};
                            if (has_container_text_metrics) {
                                current_line.max_baseline_from_border_top = container_baseline_from_border_top;
                                current_line.max_line_height_px = container_line_height_px;
                            }
                            current_line_used_w = 0.0f;
                        }

                        item.offset_x_in_content = current_line_used_w + item.margin_left;
                        current_line.item_indices.push_back(i);
                        current_line_used_w += total_w;

                        // Baseline offset is measured from line-top to baseline.
                        // For inline/inline-block, margin-top contributes to this offset.
                        const float baseline_contrib = item.margin_top + item.baseline_from_border_top;
                        if (baseline_contrib > current_line.max_baseline_from_border_top) {
                            current_line.max_baseline_from_border_top = baseline_contrib;
                        }
                        if (item.line_height_px > current_line.max_line_height_px) {
                            current_line.max_line_height_px = item.line_height_px;
                        }
                    }

                    if (!current_line.item_indices.empty()) {
                        lines.push_back(current_line);
                    }

                    if (is_ce) {
                        DONG_LOG_WARN("[IFC-CE] items=%zu lines=%zu content_w=%.1f",
                                      items.size(), lines.size(), content_w);
                        for (size_t li = 0; li < lines.size(); ++li) {
                            const auto& ln = lines[li];
                            DONG_LOG_WARN("[IFC-CE]   line[%zu] items=%zu max_lh=%.1f",
                                          li, ln.item_indices.size(), ln.max_line_height_px);
                        }
                    }

                    float current_line_top = content_y;
                    for (const LineInfo& line : lines) {
                        float baseline_y = current_line_top + line.max_baseline_from_border_top;

                        for (size_t idx : line.item_indices) {
                            InlineItem& item = items[idx];
                            auto it_child_layout = layout_cache.find(item.node.get());
                            if (it_child_layout == layout_cache.end() || !it_child_layout->second) {
                                // Create synthetic layout entries for nodes without existing
                                // layout (text nodes, dynamically created inline elements).
                                if (item.node) {
                                    auto& new_layout = layout_cache[item.node.get()];
                                    new_layout = std::make_unique<LayoutNode>();
                                    it_child_layout = layout_cache.find(item.node.get());
                                } else {
                                    continue;
                                }
                            }
                            LayoutNode* child_layout = it_child_layout->second.get();

                            float new_x = content_x + item.offset_x_in_content;
                            float new_y = 0.0f;

                            // Calculate Y based on vertical-align.
                            const std::string& va = item.vertical_align;
                            if (va == "top") {
                                // Align margin-box top to line top.
                                new_y = current_line_top + item.margin_top;
                            } else if (va == "bottom") {
                                // Align margin-box bottom to line bottom.
                                new_y = current_line_top + line.max_line_height_px - item.margin_bottom - item.preferred_height;
                            } else if (va == "middle") {
                                // Center the margin-box within the line box.
                                const float margin_box_h = item.line_height_px;
                                const float margin_box_top = current_line_top + (line.max_line_height_px - margin_box_h) * 0.5f;
                                new_y = margin_box_top + item.margin_top;
                            } else {
                                // baseline (default): line.max_baseline_from_border_top already includes margin-top.
                                new_y = baseline_y - item.baseline_from_border_top;
                            }

                            bool layout_changed = (child_layout->x != new_x) || (child_layout->y != new_y) ||
                                                  (child_layout->width != item.preferred_width) ||
                                                  (child_layout->height != item.preferred_height);

                            // Track the Y delta before updating so we can shift the subtree.
                            const float old_y = child_layout->y;
                            child_layout->x = new_x;
                            child_layout->y = new_y;
                            child_layout->width = item.preferred_width;
                            // 浣跨敤璁＄畻鍑虹殑 preferred_height锛屽畠宸茬粡鑰冭檻浜?CSS 鎸囧畾鐨勯珮搴?
                            child_layout->height = item.preferred_height;

                            child_layout->layout.position[0] = child_layout->x;
                            child_layout->layout.position[1] = child_layout->y;
                            child_layout->layout.dimensions[0] = child_layout->width;
                            child_layout->layout.dimensions[1] = child_layout->height;

                            if (layout_changed) {
                                dirty_rect_.expand(child_layout->x,
                                                   child_layout->y,
                                                   child_layout->width,
                                                   child_layout->height);
                                // Shift the inline-block item's subtree by the Y delta so
                                // children (e.g. a block child inside an inline-block) keep
                                // their position relative to the item after IFC repositioning.
                                const float dy = new_y - old_y;
                                if (dy != 0.0f && item.node) {
                                    for (const auto& child_node : item.node->getChildren()) {
                                        if (child_node) {
                                            shiftSubtreeY(child_node, dy);
                                        }
                                    }
                                }
                            }
                        }

                        current_line_top += line.max_line_height_px;
                    }
                    
                    // 更新容器高度：IFC 容器的高度应该包含所有行的高度
                    // 计算内容区域的总高度
                    float total_content_height = current_line_top - content_y;
                    if (is_ce) {
                        DONG_LOG_WARN("[IFC-CE] total_content_h=%.1f pad_top=%.1f pad_bot=%.1f yoga_h=%.1f",
                                      total_content_height, pad_top,
                                      container_style.padding_bottom.isPixel() ? container_style.padding_bottom.value : 0.0f,
                                      container_layout->height);
                    }
                    if (total_content_height > 0.0f) {
                        float pad_bottom = container_style.padding_bottom.isPixel() ? container_style.padding_bottom.value : 0.0f;
                        float new_container_height = pad_top + total_content_height + pad_bottom;
                        
                        // 只有当计算出的高度大于 Yoga 计算的高度时才更新
                        // （如果 CSS 指定了固定高度，应该尊重它）
                        if (!container_style.height.isPixel() && new_container_height > container_layout->height) {
                            float target_h = new_container_height;

                            // Respect max-height: do not grow scroll/overflow containers beyond their max constraint.
                            // Otherwise a log list (appendChild) will keep pushing layout height and appears "unscrollable".
                            if (auto max_h = max_height_border_box_px(container_style)) {
                                target_h = std::min(target_h, *max_h);
                            }

                            if (target_h > container_layout->height) {
                                container_layout->height = target_h;
                                container_layout->layout.dimensions[1] = target_h;
                                dirty_rect_.expand(container_layout->x, container_layout->y,
                                                 container_layout->width, container_layout->height);
                            }
                        }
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




    // 第二遍：自底向上传播高度变化
    // 当 IFC 容器的高度被更新后，其父容器（block 容器）的高度也需要更新
    std::function<float(const dom::DOMNodePtr&)> propagateHeights;
    propagateHeights = [this, &propagateHeights](const dom::DOMNodePtr& node) -> float {
        if (!node || node->getType() != dom::DOMNode::NodeType::ELEMENT) {
            return 0.0f;
        }
        
        const auto& style = node->getComputedStyle();
        if (style.display == dom::CSSDisplay::None) {
            return 0.0f;
        }
        
        auto it = layout_cache.find(node.get());
        if (it == layout_cache.end() || !it->second) {
            return 0.0f;
        }
        LayoutNode* layout = it->second.get();
        
        // 如果是绝对定位元素，不参与高度计算
        if (style.position == dom::CSSPosition::Absolute || style.position == dom::CSSPosition::Fixed) {
            return 0.0f;
        }
        
        // 递归计算子元素的最大底部位置
        float max_child_bottom = 0.0f;
        for (const auto& child : node->getChildren()) {
            if (!child || child->getType() != dom::DOMNode::NodeType::ELEMENT) {
                continue;
            }
            const auto& child_style = child->getComputedStyle();
            if (child_style.display == dom::CSSDisplay::None || 
                child_style.position == dom::CSSPosition::Absolute || 
                child_style.position == dom::CSSPosition::Fixed) {
                continue;
            }
            
            float child_bottom = propagateHeights(child);
            if (child_bottom > max_child_bottom) {
                max_child_bottom = child_bottom;
            }
        }
        
        // 如果子元素的底部超出了当前容器的高度，更新容器高度
        if (max_child_bottom > 0.0f && !style.height.isPixel()) {
            float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
            float border_bottom = style.border_width > 0.0f ? style.border_width : 0.0f;
            float required_height = max_child_bottom - layout->y + pad_bottom + border_bottom;

            // Respect max-height (pixel) during post-pass height propagation.
            // Yoga already applies max-height, but our post pass can accidentally override it.
            if (auto max_h = max_height_border_box_px(style)) {
                required_height = std::min(required_height, *max_h);

                if (layout->height > *max_h) {
                    layout->height = *max_h;
                    layout->layout.dimensions[1] = *max_h;
                    dirty_rect_.expand(layout->x, layout->y, layout->width, layout->height);
                }
            }
            
            if (required_height > layout->height) {
                layout->height = required_height;
                layout->layout.dimensions[1] = required_height;
                dirty_rect_.expand(layout->x, layout->y, layout->width, layout->height);
            }
        }
        
        // 返回当前元素的底部位置
        return layout->y + layout->height;
    };
    
    propagateHeights(root);
    
    // 第三遍：修正因 IFC 高度变化导致的兄弟元素 Y 坐标偏移
    // 只处理那些包含 IFC 容器的父元素，并且只调整后续兄弟的 Y 坐标
    std::function<void(const dom::DOMNodePtr&, float)> adjustSiblingPositions;
    adjustSiblingPositions = [this, &adjustSiblingPositions](const dom::DOMNodePtr& node, float parent_delta_y) {
        if (!node || node->getType() != dom::DOMNode::NodeType::ELEMENT) {
            return;
        }
        
        const auto& style = node->getComputedStyle();
        if (style.display == dom::CSSDisplay::None) {
            return;
        }
        
        auto it = layout_cache.find(node.get());
        if (it == layout_cache.end() || !it->second) {
            return;
        }
        LayoutNode* layout = it->second.get();
        
        // 如果父元素移动了，先移动当前元素
        if (std::abs(parent_delta_y) > 0.1f) {
            layout->y += parent_delta_y;
            layout->layout.position[1] = layout->y;
            dirty_rect_.expand(layout->x, layout->y, layout->width, layout->height);
        }
        
        // 递归处理子元素（先修正子树内部的 IFC 高度/行布局，再回到本层做兄弟 Y 修正）
        for (const auto& child : node->getChildren()) {
            if (child && child->getType() == dom::DOMNode::NodeType::ELEMENT) {
                const auto& child_style = child->getComputedStyle();
                if (child_style.display != dom::CSSDisplay::None &&
                    child_style.position != dom::CSSPosition::Absolute &&
                    child_style.position != dom::CSSPosition::Fixed) {
                    adjustSiblingPositions(child, 0.0f);
                }
            }
        }

        if (style.display != dom::CSSDisplay::Flex && style.display != dom::CSSDisplay::InlineFlex &&
            !isTableLikeDisplay(style.display)) {
        // 检查是否需要调整子元素的 Y 坐标

        // 背景：我们在第二遍/第三遍里可能会"补齐"某些容器（尤其是含 IFC 后代）的高度，
        // 但 Yoga 已经给出了兄弟元素的 Y。如果不把后续兄弟整体下移，会出现
        // "后一个 block 覆盖前一个（因为绘制顺序在后）"的现象。
        //
        // 策略：对当前容器的**正常流子元素**（包括匿名包装器）做一次"最小下移修正"，确保：
        // child.y >= prev.y + prev.height + margin-bottom(prev) + margin-top(child)
        // 仅当 child 被放得过高时才下移（不做上移），减少对 Yoga/flex 结果的干扰。
        {
            adjustSiblingYPositions(node, layout, style);
        }
        }
    };
    
    adjustSiblingPositions(root, 0.0f);
}

} // namespace dong::layout
