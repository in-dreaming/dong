#include "style_engine.hpp"
#include "style_engine_internal.hpp"
#include "../dom/dom_node.hpp"

namespace dong::dom {

namespace {

bool isRTL(const ComputedStyle& style) {
    return style.direction == CSSDirection::Rtl;
}

void applyLogicalMarginsAndPaddingsInternal(ComputedStyle& style) {
    if (!style.hasRare()) return;
    const auto& r = style.rare();
    const bool rtl = isRTL(style);

    if (r.margin_inline_start.isSet()) {
        (rtl ? style.margin_right : style.margin_left) = r.margin_inline_start;
    }
    if (r.margin_inline_end.isSet()) {
        (rtl ? style.margin_left : style.margin_right) = r.margin_inline_end;
    }
    if (r.padding_inline_start.isSet()) {
        (rtl ? style.padding_right : style.padding_left) = r.padding_inline_start;
    }
    if (r.padding_inline_end.isSet()) {
        (rtl ? style.padding_left : style.padding_right) = r.padding_inline_end;
    }

    if (r.margin_block_start.isSet()) style.margin_top = r.margin_block_start;
    if (r.margin_block_end.isSet()) style.margin_bottom = r.margin_block_end;
    if (r.padding_block_start.isSet()) style.padding_top = r.padding_block_start;
    if (r.padding_block_end.isSet()) style.padding_bottom = r.padding_block_end;
}

void applyLogicalBordersInternal(ComputedStyle& style) {
    if (!style.hasRare()) return;
    const auto& r = style.rare();
    const bool rtl = isRTL(style);

    auto apply_side = [&](bool to_right,
                          float width, const std::string& color, CSSBorderStyle st) {
        if (width >= 0.0f) {
            if (to_right) style.border_right_width = width;
            else style.border_left_width = width;
        }
        if (!color.empty()) {
            if (to_right) style.border_right_color = color;
            else style.border_left_color = color;
        }
        if (st != CSSBorderStyleUnset) {
            if (to_right) style.border_right_style = st;
            else style.border_left_style = st;
        }
    };

    if (r.border_inline_start_width >= 0.0f || !r.border_inline_start_color.empty() ||
        r.border_inline_start_style != CSSBorderStyleUnset) {
        apply_side(rtl, r.border_inline_start_width, r.border_inline_start_color, r.border_inline_start_style);
    }
    if (r.border_inline_end_width >= 0.0f || !r.border_inline_end_color.empty() ||
        r.border_inline_end_style != CSSBorderStyleUnset) {
        apply_side(!rtl, r.border_inline_end_width, r.border_inline_end_color, r.border_inline_end_style);
    }

    if (r.border_block_start_width >= 0.0f) style.border_top_width = r.border_block_start_width;
    if (!r.border_block_start_color.empty()) style.border_top_color = r.border_block_start_color;
    if (r.border_block_start_style != CSSBorderStyleUnset) style.border_top_style = r.border_block_start_style;

    if (r.border_block_end_width >= 0.0f) style.border_bottom_width = r.border_block_end_width;
    if (!r.border_block_end_color.empty()) style.border_bottom_color = r.border_block_end_color;
    if (r.border_block_end_style != CSSBorderStyleUnset) style.border_bottom_style = r.border_block_end_style;
}

bool isInheritableProperty(CSSPropertyId prop) {
    switch (prop) {
        case CSSPropertyId::Color:
        case CSSPropertyId::FontFamily:
        case CSSPropertyId::FontSize:
        case CSSPropertyId::FontWeight:
        case CSSPropertyId::FontStyle:
        case CSSPropertyId::TextAlign:
        case CSSPropertyId::LineHeight:
        case CSSPropertyId::LetterSpacing:
        case CSSPropertyId::WordSpacing:
        case CSSPropertyId::WhiteSpace:
        case CSSPropertyId::Direction:
        case CSSPropertyId::Cursor:
        case CSSPropertyId::Visibility:
        case CSSPropertyId::TextIndent:
        case CSSPropertyId::TextTransform:
        case CSSPropertyId::WordBreak:
        case CSSPropertyId::OverflowWrap:
        case CSSPropertyId::WordWrap:
        case CSSPropertyId::Hyphens:
        case CSSPropertyId::TabSize:
        case CSSPropertyId::ListStyleType:
        case CSSPropertyId::ListStylePosition:
        case CSSPropertyId::BorderCollapse:
        case CSSPropertyId::BorderSpacing:
        case CSSPropertyId::Quotes:
        case CSSPropertyId::ColorScheme:
            return true;
        default:
            return false;
    }
}

} // anonymous namespace

namespace style_engine_internal {

void applyLogicalProperties(ComputedStyle& style) {
    if (!style.hasRare()) return;
    applyLogicalMarginsAndPaddingsInternal(style);
    applyLogicalBordersInternal(style);
}

void resolveTextAlignForDirection(ComputedStyle& style) {
    const bool rtl = (style.direction == CSSDirection::Rtl);
    if (style.text_align == CSSTextAlign::Start) {
        style.text_align = rtl ? CSSTextAlign::Right : CSSTextAlign::Left;
    } else if (style.text_align == CSSTextAlign::End) {
        style.text_align = rtl ? CSSTextAlign::Left : CSSTextAlign::Right;
    } else if (!style.isExplicitlySet(CSSPropertyId::TextAlign) && rtl) {
        style.text_align = CSSTextAlign::Right;
    }
}

} // namespace style_engine_internal

void StyleEngine::processGlobalKeywords(DOMNodePtr node, DOMNodePtr parent) {
    if (!node) return;

    auto& computed = node->getComputedStyle();
    if (!computed.hasRare() || computed.rare().global_keyword_properties.empty()) {
        return;
    }

    static const ComputedStyle kInitial;
    const ComputedStyle& parent_style = parent ? parent->getComputedStyle() : kInitial;

    // Copy keyword map before mutating computed (since mutRare() may CoW-copy StyleRareData).
    const auto keywords = computed.rare().global_keyword_properties;

    auto resetToInitial = [&](CSSPropertyId prop) {
        switch (prop) {
            case CSSPropertyId::Color: computed.color = kInitial.color; break;
            case CSSPropertyId::FontFamily: computed.font_family = kInitial.font_family; break;
            case CSSPropertyId::FontSize: computed.font_size = kInitial.font_size; break;
            case CSSPropertyId::FontWeight: computed.font_weight = kInitial.font_weight; break;
            case CSSPropertyId::FontStyle: computed.font_style = kInitial.font_style; break;
            case CSSPropertyId::TextAlign: computed.text_align = kInitial.text_align; break;
            case CSSPropertyId::LineHeight:
                computed.has_line_height = kInitial.has_line_height;
                computed.line_height = kInitial.line_height;
                computed.line_height_is_unitless = kInitial.line_height_is_unitless;
                break;
            case CSSPropertyId::LetterSpacing: computed.letter_spacing_em = kInitial.letter_spacing_em; break;
            case CSSPropertyId::WordSpacing: computed.word_spacing_px = kInitial.word_spacing_px; break;
            case CSSPropertyId::WhiteSpace: computed.white_space = kInitial.white_space; break;
            case CSSPropertyId::Direction: computed.direction = kInitial.direction; break;
            case CSSPropertyId::Cursor: computed.cursor = kInitial.cursor; break;
            case CSSPropertyId::Visibility: computed.visibility = kInitial.visibility; break;
            case CSSPropertyId::TextIndent: computed.text_indent = kInitial.text_indent; break;
            case CSSPropertyId::TextTransform: computed.text_transform = kInitial.text_transform; break;
            case CSSPropertyId::WordBreak: computed.word_break = kInitial.word_break; break;
            case CSSPropertyId::OverflowWrap:
            case CSSPropertyId::WordWrap: computed.overflow_wrap = kInitial.overflow_wrap; break;
            case CSSPropertyId::Hyphens: computed.hyphens = kInitial.hyphens; break;
            case CSSPropertyId::TabSize: computed.tab_size = kInitial.tab_size; break;
            case CSSPropertyId::ListStyleType: computed.list_style_type = kInitial.list_style_type; break;
            case CSSPropertyId::ListStylePosition: computed.list_style_position = kInitial.list_style_position; break;
            case CSSPropertyId::BorderCollapse: computed.border_collapse = kInitial.border_collapse; break;
            case CSSPropertyId::BorderSpacing:
                computed.border_spacing_x = kInitial.border_spacing_x;
                computed.border_spacing_y = kInitial.border_spacing_y;
                break;
            case CSSPropertyId::ColorScheme: computed.color_scheme = kInitial.color_scheme; break;
            case CSSPropertyId::Quotes:
                if (computed.hasRare()) {
                    auto& r = computed.mutRare();
                    r.quotes.clear();
                    r.has_quotes = false;
                    r.quotes_auto = false;
                }
                break;
            case CSSPropertyId::Border:
                computed.border_color = kInitial.border_color;
                computed.border_width = kInitial.border_width;
                computed.border_style = kInitial.border_style;
                computed.border_top_width = kInitial.border_top_width;
                computed.border_right_width = kInitial.border_right_width;
                computed.border_bottom_width = kInitial.border_bottom_width;
                computed.border_left_width = kInitial.border_left_width;
                computed.border_top_color = kInitial.border_top_color;
                computed.border_right_color = kInitial.border_right_color;
                computed.border_bottom_color = kInitial.border_bottom_color;
                computed.border_left_color = kInitial.border_left_color;
                computed.border_top_style = kInitial.border_top_style;
                computed.border_right_style = kInitial.border_right_style;
                computed.border_bottom_style = kInitial.border_bottom_style;
                computed.border_left_style = kInitial.border_left_style;
                break;
            case CSSPropertyId::Padding:
                computed.padding_top = kInitial.padding_top;
                computed.padding_right = kInitial.padding_right;
                computed.padding_bottom = kInitial.padding_bottom;
                computed.padding_left = kInitial.padding_left;
                break;
            case CSSPropertyId::Margin:
                computed.margin_top = kInitial.margin_top;
                computed.margin_right = kInitial.margin_right;
                computed.margin_bottom = kInitial.margin_bottom;
                computed.margin_left = kInitial.margin_left;
                break;
            case CSSPropertyId::BackgroundColor:
                computed.background_color = kInitial.background_color;
                break;
            case CSSPropertyId::Width: computed.width = kInitial.width; break;
            case CSSPropertyId::Height: computed.height = kInitial.height; break;
            case CSSPropertyId::Opacity: computed.opacity = kInitial.opacity; break;
            case CSSPropertyId::ZIndex: computed.z_index = kInitial.z_index; break;
            case CSSPropertyId::Position: computed.position = kInitial.position; break;
            case CSSPropertyId::Display:
                computed.display = kInitial.display;
                computed.layout_mode = kInitial.layout_mode;
                break;
            default:
                break;
        }
    };

    for (const auto& [prop, keyword] : keywords) {
        if (keyword == "inherit") {
            copyPropertyFromParent(prop, computed, parent_style);
        } else if (keyword == "initial") {
            resetToInitial(prop);
        } else if (keyword == "unset") {
            if (isInheritableProperty(prop)) {
                copyPropertyFromParent(prop, computed, parent_style);
            } else {
                resetToInitial(prop);
            }
        }
    }
}

void StyleEngine::copyPropertyFromParent(CSSPropertyId prop,
                                         ComputedStyle& child_style,
                                         const ComputedStyle& parent_style) {
    switch (prop) {
        case CSSPropertyId::Color: child_style.color = parent_style.color; break;
        case CSSPropertyId::FontFamily: child_style.font_family = parent_style.font_family; break;
        case CSSPropertyId::FontSize: child_style.font_size = parent_style.font_size; break;
        case CSSPropertyId::FontWeight: child_style.font_weight = parent_style.font_weight; break;
        case CSSPropertyId::FontStyle: child_style.font_style = parent_style.font_style; break;
        case CSSPropertyId::TextAlign: child_style.text_align = parent_style.text_align; break;
        case CSSPropertyId::LineHeight:
            child_style.has_line_height = parent_style.has_line_height;
            child_style.line_height = parent_style.line_height;
            child_style.line_height_is_unitless = parent_style.line_height_is_unitless;
            break;
        case CSSPropertyId::LetterSpacing: child_style.letter_spacing_em = parent_style.letter_spacing_em; break;
        case CSSPropertyId::WordSpacing: child_style.word_spacing_px = parent_style.word_spacing_px; break;
        case CSSPropertyId::WhiteSpace: child_style.white_space = parent_style.white_space; break;
        case CSSPropertyId::Direction: child_style.direction = parent_style.direction; break;
        case CSSPropertyId::Cursor: child_style.cursor = parent_style.cursor; break;
        case CSSPropertyId::Visibility: child_style.visibility = parent_style.visibility; break;
        case CSSPropertyId::TextIndent: child_style.text_indent = parent_style.text_indent; break;
        case CSSPropertyId::TextTransform: child_style.text_transform = parent_style.text_transform; break;
        case CSSPropertyId::WordBreak: child_style.word_break = parent_style.word_break; break;
        case CSSPropertyId::OverflowWrap:
        case CSSPropertyId::WordWrap: child_style.overflow_wrap = parent_style.overflow_wrap; break;
        case CSSPropertyId::Hyphens: child_style.hyphens = parent_style.hyphens; break;
        case CSSPropertyId::TabSize: child_style.tab_size = parent_style.tab_size; break;
        case CSSPropertyId::ListStyleType: child_style.list_style_type = parent_style.list_style_type; break;
        case CSSPropertyId::ListStylePosition: child_style.list_style_position = parent_style.list_style_position; break;
        case CSSPropertyId::Quotes:
            if (parent_style.hasRare() && (parent_style.rare().has_quotes || parent_style.rare().quotes_auto)) {
                auto& r = child_style.mutRare();
                const auto& pr = parent_style.rare();
                r.quotes = pr.quotes;
                r.has_quotes = pr.has_quotes;
                r.quotes_auto = pr.quotes_auto;
            } else if (child_style.hasRare()) {
                auto& r = child_style.mutRare();
                r.quotes.clear();
                r.has_quotes = false;
                r.quotes_auto = false;
            }
            break;
        case CSSPropertyId::BorderCollapse: child_style.border_collapse = parent_style.border_collapse; break;
        case CSSPropertyId::BorderSpacing:
            child_style.border_spacing_x = parent_style.border_spacing_x;
            child_style.border_spacing_y = parent_style.border_spacing_y;
            break;
        case CSSPropertyId::Border:
            child_style.border_color = parent_style.border_color;
            child_style.border_width = parent_style.border_width;
            child_style.border_style = parent_style.border_style;
            child_style.border_top_width = parent_style.border_top_width;
            child_style.border_right_width = parent_style.border_right_width;
            child_style.border_bottom_width = parent_style.border_bottom_width;
            child_style.border_left_width = parent_style.border_left_width;
            child_style.border_top_color = parent_style.border_top_color;
            child_style.border_right_color = parent_style.border_right_color;
            child_style.border_bottom_color = parent_style.border_bottom_color;
            child_style.border_left_color = parent_style.border_left_color;
            child_style.border_top_style = parent_style.border_top_style;
            child_style.border_right_style = parent_style.border_right_style;
            child_style.border_bottom_style = parent_style.border_bottom_style;
            child_style.border_left_style = parent_style.border_left_style;
            break;
        case CSSPropertyId::Margin:
            child_style.margin_top = parent_style.margin_top;
            child_style.margin_right = parent_style.margin_right;
            child_style.margin_bottom = parent_style.margin_bottom;
            child_style.margin_left = parent_style.margin_left;
            break;
        case CSSPropertyId::Padding:
            child_style.padding_top = parent_style.padding_top;
            child_style.padding_right = parent_style.padding_right;
            child_style.padding_bottom = parent_style.padding_bottom;
            child_style.padding_left = parent_style.padding_left;
            break;
        case CSSPropertyId::BackgroundColor: child_style.background_color = parent_style.background_color; break;
        case CSSPropertyId::AccentColor: child_style.accent_color = parent_style.accent_color; break;
        case CSSPropertyId::ColorScheme: child_style.color_scheme = parent_style.color_scheme; break;
        case CSSPropertyId::CaptionSide: child_style.caption_side = parent_style.caption_side; break;
        case CSSPropertyId::Width: child_style.width = parent_style.width; break;
        case CSSPropertyId::Height: child_style.height = parent_style.height; break;
        case CSSPropertyId::Opacity: child_style.opacity = parent_style.opacity; break;
        case CSSPropertyId::ZIndex: child_style.z_index = parent_style.z_index; break;
        case CSSPropertyId::Position: child_style.position = parent_style.position; break;
        case CSSPropertyId::Display:
            child_style.display = parent_style.display;
            child_style.layout_mode = parent_style.layout_mode;
            break;
        default:
            break;
    }
}

void StyleEngine::inheritFromParent(DOMNodePtr node) {
    if (!node) return;
    auto parent = node->getParent();

    // Always resolve global keywords (initial/unset work even on root element without parent)
    processGlobalKeywords(node, parent);

    if (!parent) return;

    auto& computed = node->getComputedStyle();
    const auto& parent_style = parent->getComputedStyle();

    // Inherit text properties (only if not explicitly set, O(1) bitset tests)
    if (!computed.isExplicitlySet(CSSPropertyId::Color)) computed.color = parent_style.color;
    if (!computed.isExplicitlySet(CSSPropertyId::FontFamily)) computed.font_family = parent_style.font_family;
    if (!computed.isExplicitlySet(CSSPropertyId::FontSize)) computed.font_size = parent_style.font_size;
    if (!computed.isExplicitlySet(CSSPropertyId::FontWeight)) {
        computed.font_weight = parent_style.font_weight;
    } else if (computed.font_weight == CSSFontWeight::Bolder || computed.font_weight == CSSFontWeight::Lighter) {
        // Resolve bolder/lighter relative to parent weight (CSS Fonts spec)
        int parent_w = 400;
        switch (parent_style.font_weight) {
            case CSSFontWeight::W100: parent_w = 100; break;
            case CSSFontWeight::W200: parent_w = 200; break;
            case CSSFontWeight::W300: parent_w = 300; break;
            case CSSFontWeight::Normal: case CSSFontWeight::W400: parent_w = 400; break;
            case CSSFontWeight::W500: parent_w = 500; break;
            case CSSFontWeight::W600: parent_w = 600; break;
            case CSSFontWeight::Bold: case CSSFontWeight::W700: parent_w = 700; break;
            case CSSFontWeight::W800: parent_w = 800; break;
            case CSSFontWeight::W900: parent_w = 900; break;
            default: parent_w = 400; break;
        }
        int resolved_w = 400;
        if (computed.font_weight == CSSFontWeight::Bolder) {
            if (parent_w < 350) resolved_w = 400;
            else if (parent_w < 550) resolved_w = 700;
            else resolved_w = 900;
        } else {
            if (parent_w < 550) resolved_w = 100;
            else if (parent_w < 750) resolved_w = 400;
            else resolved_w = 700;
        }
        computed.font_weight = fontWeightFromString(std::to_string(resolved_w));
    }
    if (!computed.isExplicitlySet(CSSPropertyId::FontStyle)) computed.font_style = parent_style.font_style;
    if (!computed.isExplicitlySet(CSSPropertyId::TextAlign)) computed.text_align = parent_style.text_align;
    if (!computed.has_line_height && !computed.isExplicitlySet(CSSPropertyId::LineHeight)) {
        computed.line_height = parent_style.line_height;
        computed.line_height_is_unitless = parent_style.line_height_is_unitless;
    }

    if (!computed.isExplicitlySet(CSSPropertyId::LetterSpacing)) computed.letter_spacing_em = parent_style.letter_spacing_em;
    if (!computed.isExplicitlySet(CSSPropertyId::WordSpacing)) computed.word_spacing_px = parent_style.word_spacing_px;
    if (!computed.isExplicitlySet(CSSPropertyId::WhiteSpace)) computed.white_space = parent_style.white_space;
    if (!computed.isExplicitlySet(CSSPropertyId::Direction)) computed.direction = parent_style.direction;
    if (!computed.isExplicitlySet(CSSPropertyId::Cursor)) computed.cursor = parent_style.cursor;
    if (!computed.isExplicitlySet(CSSPropertyId::Visibility)) computed.visibility = parent_style.visibility;
    if (!computed.isExplicitlySet(CSSPropertyId::TextIndent)) computed.text_indent = parent_style.text_indent;
    if (!computed.isExplicitlySet(CSSPropertyId::TextTransform)) computed.text_transform = parent_style.text_transform;
    if (!computed.isExplicitlySet(CSSPropertyId::WordBreak)) computed.word_break = parent_style.word_break;
    if (!computed.isExplicitlySet(CSSPropertyId::OverflowWrap)) computed.overflow_wrap = parent_style.overflow_wrap;
    if (!computed.isExplicitlySet(CSSPropertyId::Hyphens)) computed.hyphens = parent_style.hyphens;
    if (!computed.isExplicitlySet(CSSPropertyId::TabSize)) computed.tab_size = parent_style.tab_size;

    // List styling properties (inherited per CSS spec)
    if (!computed.isExplicitlySet(CSSPropertyId::ListStyleType)) computed.list_style_type = parent_style.list_style_type;
    if (!computed.isExplicitlySet(CSSPropertyId::ListStylePosition)) computed.list_style_position = parent_style.list_style_position;

    // Table properties (inherited per CSS spec)
    if (!computed.isExplicitlySet(CSSPropertyId::BorderCollapse)) computed.border_collapse = parent_style.border_collapse;
    if (!computed.isExplicitlySet(CSSPropertyId::BorderSpacing)) {
        computed.border_spacing_x = parent_style.border_spacing_x;
        computed.border_spacing_y = parent_style.border_spacing_y;
    }

    // Color-scheme inherited so container schemes apply to descendant controls
    if (!computed.isExplicitlySet(CSSPropertyId::ColorScheme)) computed.color_scheme = parent_style.color_scheme;

    // Generated content `quotes` is inheritable; avoid allocating StyleRareData unless parent set custom/auto quotes.
    if (!computed.isExplicitlySet(CSSPropertyId::Quotes) &&
        parent_style.hasRare() &&
        (parent_style.rare().has_quotes || parent_style.rare().quotes_auto)) {
        auto& r = computed.mutRare();
        const auto& pr = parent_style.rare();
        r.quotes = pr.quotes;
        r.has_quotes = pr.has_quotes;
        r.quotes_auto = pr.quotes_auto;
    }
}

} // namespace dong::dom
