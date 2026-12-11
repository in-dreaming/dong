#pragma once

#include "css_value.hpp"
#include "css_enums.hpp"
#include "css_property_id.hpp"
#include <bitset>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dong::dom {

// Layout modes used by the layout engine
enum class LayoutMode : uint8_t {
    Block,
    Inline,
    Flex,
    None
};

inline LayoutMode deriveLayoutModeFromDisplay(CSSDisplay display) {
    switch (display) {
    case CSSDisplay::None:       return LayoutMode::None;
    case CSSDisplay::Flex:
    case CSSDisplay::InlineFlex: return LayoutMode::Flex;
    case CSSDisplay::Inline:
    case CSSDisplay::InlineBlock: return LayoutMode::Inline;
    default:                      return LayoutMode::Block;
    }
}

// Overload accepting string for backward compatibility at parse boundaries
inline LayoutMode deriveLayoutModeFromDisplay(const std::string& display) {
    return deriveLayoutModeFromDisplay(displayFromString(display));
}

// Nested enum/token types shared between StyleRareData and ComputedStyle
enum class CSSBorderImageRepeat : uint8_t { Stretch = 0, Repeat = 1, Round = 2 };
enum class CSSMaskMode : uint8_t { Alpha = 0, Luminance = 1 };
enum class CSSMaskClip : uint8_t { BorderBox = 0, PaddingBox = 1, ContentBox = 2 };

struct CSSContentToken {
    enum class Type : uint8_t {
        String,
        Counter,
        Counters,
        OpenQuote,
        CloseQuote,
        NoOpenQuote,
        NoCloseQuote,
    } type = Type::String;

    std::string text;      // String literal, or counter name
    std::string separator; // For counters(name, separator)
    std::string style;     // Counter style: decimal, lower-alpha, upper-alpha, lower-roman, upper-roman
};

struct CSSCounterDirective {
    std::string name;
    int value = 0; // reset value or increment amount
    bool has_value = false;
};

// Copy-on-Write cold/rare style storage: allocated lazily on mutation, zero heap allocs on default ComputedStyle.
struct StyleRareData {
    // Background layers (images / gradients; solid background_color stays hot on ComputedStyle)
    std::string background_image;
    std::string background_size = "auto";
    CSSBackgroundRepeat background_repeat = CSSBackgroundRepeat::Repeat;
    std::string background_position = "0% 0%";
    CSSBackgroundAttachment background_attachment = CSSBackgroundAttachment::Scroll;
    CSSBackgroundBox background_clip = CSSBackgroundBox::BorderBox;
    CSSBackgroundBox background_origin = CSSBackgroundBox::PaddingBox;
    std::vector<CSSGradient> background_gradients;

    // Border-image (nine-slice panel)
    std::string border_image_source;
    float border_image_slice_top = 0.0f;
    float border_image_slice_right = 0.0f;
    float border_image_slice_bottom = 0.0f;
    float border_image_slice_left = 0.0f;
    float border_image_width_top = 0.0f;
    float border_image_width_right = 0.0f;
    float border_image_width_bottom = 0.0f;
    float border_image_width_left = 0.0f;
    CSSBorderImageRepeat border_image_repeat_h = CSSBorderImageRepeat::Stretch;
    CSSBorderImageRepeat border_image_repeat_v = CSSBorderImageRepeat::Stretch;
    bool border_image_fill = true;

    // CSS Mask
    std::string mask_image;
    CSSMaskMode mask_mode = CSSMaskMode::Alpha;
    std::string mask_repeat = "no-repeat";
    std::string mask_position = "center";
    std::string mask_size = "contain";
    CSSMaskClip mask_clip = CSSMaskClip::BorderBox;

    // Visual effects (shadows, filters, blend, clip-path, will-change)
    std::vector<BoxShadow> box_shadows;
    float text_shadow_offset_x = 0.0f;
    float text_shadow_offset_y = 0.0f;
    float text_shadow_blur = 0.0f;
    std::string text_shadow_color;
    std::vector<CSSFilter> filters;
    std::vector<CSSFilter> backdrop_filters;
    CSSBlendMode mix_blend_mode = CSSBlendMode::Normal;
    CSSBlendMode background_blend_mode = CSSBlendMode::Normal;
    std::string clip_path;
    std::string will_change = "auto";

    // Transitions & Animations
    std::vector<CSSTransition> transitions;
    std::vector<CSSAnimation> animations;

    // CSS Grid
    std::string grid_template_columns;
    std::string grid_template_rows;
    std::string grid_column;
    std::string grid_row;
    std::string grid_column_start;
    std::string grid_column_end;
    std::string grid_row_start;
    std::string grid_row_end;
    std::string grid_gap;
    std::string grid_auto_flow = "row";
    std::string grid_auto_columns;
    std::string grid_auto_rows;
    std::string grid_template_areas;
    std::string grid_area;

    // Logical margins/paddings/borders (resolved into physical edges during cascade)
    CSSValue margin_inline_start;
    CSSValue margin_inline_end;
    CSSValue margin_block_start;
    CSSValue margin_block_end;
    CSSValue padding_inline_start;
    CSSValue padding_inline_end;
    CSSValue padding_block_start;
    CSSValue padding_block_end;
    float border_inline_start_width = -1.0f;
    float border_inline_end_width = -1.0f;
    float border_block_start_width = -1.0f;
    float border_block_end_width = -1.0f;
    std::string border_inline_start_color;
    std::string border_inline_end_color;
    std::string border_block_start_color;
    std::string border_block_end_color;
    CSSBorderStyle border_inline_start_style = CSSBorderStyleUnset;
    CSSBorderStyle border_inline_end_style = CSSBorderStyleUnset;
    CSSBorderStyle border_block_start_style = CSSBorderStyleUnset;
    CSSBorderStyle border_block_end_style = CSSBorderStyleUnset;

    // 3D transform / perspective
    CSSTransformStyle transform_style = CSSTransformStyle::Flat;
    float perspective = 0.0f;
    float perspective_origin_x = 50.0f;
    float perspective_origin_y = 50.0f;
    CSSBackfaceVisibility backface_visibility = CSSBackfaceVisibility::Visible;

    // Containment, container queries, scroll snap
    std::string contain;
    std::string content_visibility;
    std::string container_type;
    std::string container_name;
    std::string scroll_snap_type;
    std::string scroll_snap_align;
    std::string scroll_snap_stop;

    // Generated content, counters, quotes (quotes stays empty by default; see effectiveQuotes())
    std::string content_raw;
    std::vector<CSSContentToken> content_tokens;
    std::string content;
    std::vector<CSSCounterDirective> counter_resets;
    std::vector<CSSCounterDirective> counter_increments;
    std::vector<std::string> quotes;
    bool has_quotes = false;
    bool quotes_auto = false;
    std::string list_style_image = "none";

    // Global keyword overrides (inherit / initial / unset)
    std::unordered_map<CSSPropertyId, std::string> global_keyword_properties;

    // CSS custom properties (variables)
    std::shared_ptr<CSSVariables> css_variables;
    std::unordered_set<std::string> important_custom_properties;

    static const std::vector<std::string>& defaultQuotes();
};

// Compact, zero-allocation default-constructed ComputedStyle with CoW StyleRareData.
struct ComputedStyle {
    // Nested type aliases preserved for backwards compatibility
    using BorderImageRepeat = CSSBorderImageRepeat;
    using MaskMode = CSSMaskMode;
    using MaskClip = CSSMaskClip;
    using ContentToken = CSSContentToken;
    using CounterDirective = CSSCounterDirective;

    // ── Hot Box Model ──
    CSSValue width = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue height = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue min_width = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue max_width = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue min_height = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue max_height = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue margin_top;
    CSSValue margin_right;
    CSSValue margin_bottom;
    CSSValue margin_left;
    CSSValue padding_top;
    CSSValue padding_right;
    CSSValue padding_bottom;
    CSSValue padding_left;
    CSSValue top = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue right = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue bottom = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue left = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue flex_basis = CSSValue(0.0f, CSSValue::Unit::AUTO);
    CSSValue border_top_left_radius;
    CSSValue border_top_right_radius;
    CSSValue border_bottom_left_radius;
    CSSValue border_bottom_right_radius;

    // ── Hot Visual / Colors / Font Family (SSO-sized defaults = 0 heap allocations) ──
    std::string background_color = "transparent";
    std::string color = "#000000";
    std::string border_color = "#000000";
    std::string border_top_color;
    std::string border_right_color;
    std::string border_bottom_color;
    std::string border_left_color;
    std::string outline_color = "#000000";
    std::string font_family = "Arial";
    std::string text_decoration_color;
    std::string object_position = "50% 50%";
    std::string caret_color = "auto";
    std::string accent_color = "auto";

    // Spatial navigation (SSO "auto" = 0 heap allocs; read directly by src/input/spatial_nav.cpp)
    std::string nav_up = "auto";
    std::string nav_down = "auto";
    std::string nav_left = "auto";
    std::string nav_right = "auto";

    // ── Hot Scalars & Enums ──
    float aspect_ratio = 0.0f;
    std::optional<int> z_index; // nullopt = auto (no stacking context)
    float border_radius = 0.0f;
    float border_width = 0.0f;
    float border_top_width = -1.0f;
    float border_right_width = -1.0f;
    float border_bottom_width = -1.0f;
    float border_left_width = -1.0f;
    float outline_width = 0.0f;
    float outline_offset = 0.0f;
    float opacity = 1.0f;

    // Text metrics
    float font_size = 16.0f;
    float text_decoration_thickness = 1.0f;
    float letter_spacing_em = 0.0f;
    float word_spacing_px = 0.0f;
    float line_height = -1.0f;
    float text_indent = 0.0f;
    int webkit_line_clamp = 0;
    int tab_size = 8;

    // Flexbox scalars
    float flex = 0.0f;
    float flex_grow = 0.0f;
    float flex_shrink = 1.0f;
    int order = 0;
    float gap = 0.0f;
    float row_gap = 0.0f;
    float column_gap = 0.0f;

    // 2D Transform scalars
    float transform_translate_x = 0.0f;
    float transform_translate_y = 0.0f;
    float transform_scale_x = 1.0f;
    float transform_scale_y = 1.0f;
    float transform_rotate = 0.0f;
    float transform_skew_x = 0.0f;
    float transform_skew_y = 0.0f;
    float transform_origin_x = 50.0f;
    float transform_origin_y = 50.0f;

    // Table scalars
    float border_spacing_x = 2.0f;
    float border_spacing_y = 2.0f;

    // Compact enums & flags
    CSSDisplay display = CSSDisplay::Block;
    LayoutMode layout_mode = LayoutMode::Block;
    CSSBoxSizing box_sizing = CSSBoxSizing::ContentBox;
    CSSPosition position = CSSPosition::Static;
    CSSObjectFit object_fit = CSSObjectFit::Fill;
    CSSImageRendering image_rendering = CSSImageRendering::Auto;
    CSSColorScheme color_scheme = CSSColorScheme::Normal;
    CSSBorderStyle border_style = CSSBorderStyle::None;
    CSSBorderStyle border_top_style = CSSBorderStyleUnset;
    CSSBorderStyle border_right_style = CSSBorderStyleUnset;
    CSSBorderStyle border_bottom_style = CSSBorderStyleUnset;
    CSSBorderStyle border_left_style = CSSBorderStyleUnset;
    CSSBorderStyle outline_style = CSSBorderStyle::None;
    CSSOverflow overflow = CSSOverflow::Visible;
    CSSOverflow overflow_x = CSSOverflow::Visible;
    CSSOverflow overflow_y = CSSOverflow::Visible;
    CSSOverscrollBehavior overscroll_behavior = CSSOverscrollBehavior::Auto;
    CSSOverscrollBehavior overscroll_behavior_x = CSSOverscrollBehavior::Auto;
    CSSOverscrollBehavior overscroll_behavior_y = CSSOverscrollBehavior::Auto;
    CSSScrollBehavior scroll_behavior = CSSScrollBehavior::Auto;
    CSSVisibility visibility = CSSVisibility::Visible;
    CSSCursor cursor = CSSCursor::Auto;
    CSSFontWeight font_weight = CSSFontWeight::Normal;
    CSSFontStyle font_style = CSSFontStyle::Normal;
    CSSFontVariant font_variant = CSSFontVariant::Normal;
    CSSTextAlign text_align = CSSTextAlign::Left;
    CSSTextAlignLast text_align_last = CSSTextAlignLast::Auto;
    CSSTextDecoration text_decoration = CSSTextDecoration::None;
    CSSTextDecorationStyle text_decoration_style = CSSTextDecorationStyle::Solid;
    CSSTextTransform text_transform = CSSTextTransform::None;
    CSSTextOverflow text_overflow = CSSTextOverflow::Clip;
    CSSWhiteSpace white_space = CSSWhiteSpace::Normal;
    CSSWordBreak word_break = CSSWordBreak::Normal;
    CSSOverflowWrap overflow_wrap = CSSOverflowWrap::Normal;
    CSSHyphens hyphens = CSSHyphens::Manual;
    CSSVerticalAlign vertical_align = CSSVerticalAlign::Baseline;
    CSSDirection direction = CSSDirection::Ltr;
    CSSUnicodeBidi unicode_bidi = CSSUnicodeBidi::Normal;
    CSSFlexDirection flex_direction = CSSFlexDirection::Row;
    CSSFlexWrap flex_wrap = CSSFlexWrap::Nowrap;
    CSSJustifyContent justify_content = CSSJustifyContent::FlexStart;
    CSSAlignItems justify_items = CSSAlignItems::Stretch;
    CSSAlignSelf justify_self = CSSAlignSelf::Auto;
    CSSAlignItems align_items = CSSAlignItems::Stretch;
    CSSAlignContent align_content = CSSAlignContent::Stretch;
    CSSAlignSelf align_self = CSSAlignSelf::Auto;
    CSSPointerEvents pointer_events = CSSPointerEvents::Auto;
    CSSUserSelect user_select = CSSUserSelect::Auto;
    CSSTouchAction touch_action = CSSTouchAction::Auto;
    CSSFloat float_value = CSSFloat::None;
    CSSClear clear = CSSClear::None;
    CSSPseudoType pseudo_type = CSSPseudoType::None;
    CSSListStyleType list_style_type = CSSListStyleType::None;
    CSSListStylePosition list_style_position = CSSListStylePosition::Outside;
    CSSAppearance appearance = CSSAppearance::Auto;
    CSSResize resize = CSSResize::None;
    CSSBorderCollapse border_collapse = CSSBorderCollapse::Separate;
    CSSTableLayout table_layout = CSSTableLayout::Auto;
    CSSCaptionSide caption_side = CSSCaptionSide::Top;

    bool creates_block_formatting_context = false;
    bool isolation_isolate = false;
    bool has_line_height = false;
    bool line_height_is_unitless = true;
    bool transform_translate_x_is_percent = false;
    bool transform_translate_y_is_percent = false;
    bool is_pseudo_element = false;

    // ── O(1) Bitset Property Tracking (zero heap allocations) ──
    std::bitset<kCSSPropertyBitsetSize> explicitly_set_bits_;
    std::bitset<kCSSPropertyBitsetSize> important_bits_;

    // ── Copy-on-Write Cold/Rare Data (null until first rare property mutation) ──
    std::shared_ptr<const StyleRareData> rare_;

    static const StyleRareData& defaultRare();
    bool hasRare() const { return rare_ != nullptr; }
    const StyleRareData& rare() const { return rare_ ? *rare_ : defaultRare(); }
    StyleRareData& mutRare();

    // Returns explicit quotes if set, or static default English curly quotes with zero heap alloc.
    const std::vector<std::string>& effectiveQuotes() const {
        if (rare_ && (rare_->has_quotes || rare_->quotes_auto)) {
            return rare_->quotes;
        }
        return StyleRareData::defaultQuotes();
    }

    // Typed bitset accessors
    bool isExplicitlySet(CSSPropertyId id) const {
        const size_t idx = static_cast<size_t>(id);
        return idx < kCSSPropertyBitsetSize && explicitly_set_bits_.test(idx);
    }
    void markExplicitlySet(CSSPropertyId id) {
        const size_t idx = static_cast<size_t>(id);
        if (idx < kCSSPropertyBitsetSize) explicitly_set_bits_.set(idx);
    }
    bool isImportant(CSSPropertyId id) const {
        const size_t idx = static_cast<size_t>(id);
        return idx < kCSSPropertyBitsetSize && important_bits_.test(idx);
    }
    void markImportant(CSSPropertyId id) {
        const size_t idx = static_cast<size_t>(id);
        if (idx < kCSSPropertyBitsetSize) important_bits_.set(idx);
    }

    // String-key wrappers (preserved for backwards compatibility)
    bool isExplicitlySet(std::string_view prop) const {
        const CSSPropertyId id = cssPropertyIdFromName(prop);
        if (id == CSSPropertyId::Invalid) return false;
        if (id == CSSPropertyId::Custom) {
            return rare_ && rare_->css_variables && rare_->css_variables->has(std::string(prop));
        }
        return isExplicitlySet(id);
    }
    void markExplicitlySet(std::string_view prop) {
        const CSSPropertyId id = cssPropertyIdFromName(prop);
        if (id != CSSPropertyId::Invalid && id != CSSPropertyId::Custom) {
            markExplicitlySet(id);
        }
    }
    void clearExplicitlySet() {
        explicitly_set_bits_.reset();
    }

    bool isImportant(std::string_view prop) const {
        const CSSPropertyId id = cssPropertyIdFromName(prop);
        if (id == CSSPropertyId::Invalid) return false;
        if (id == CSSPropertyId::Custom) {
            return rare_ && rare_->important_custom_properties.count(std::string(prop)) > 0;
        }
        return isImportant(id);
    }
    void markImportant(std::string_view prop) {
        const CSSPropertyId id = cssPropertyIdFromName(prop);
        if (id == CSSPropertyId::Custom) {
            mutRare().important_custom_properties.insert(std::string(prop));
        } else if (id != CSSPropertyId::Invalid) {
            markImportant(id);
        }
    }

    // Global keyword helpers (inherit / initial / unset)
    bool hasGlobalKeyword(CSSPropertyId id) const {
        return rare_ && rare_->global_keyword_properties.count(id) > 0;
    }
    bool hasGlobalKeyword(std::string_view prop) const {
        return hasGlobalKeyword(cssPropertyIdFromName(prop));
    }
    const std::string* getGlobalKeyword(CSSPropertyId id) const {
        if (!rare_) return nullptr;
        auto it = rare_->global_keyword_properties.find(id);
        return it != rare_->global_keyword_properties.end() ? &it->second : nullptr;
    }
    const std::string* getGlobalKeyword(std::string_view prop) const {
        return getGlobalKeyword(cssPropertyIdFromName(prop));
    }
    void setGlobalKeyword(CSSPropertyId id, std::string keyword) {
        if (id != CSSPropertyId::Invalid && id != CSSPropertyId::Custom) {
            mutRare().global_keyword_properties[id] = std::move(keyword);
        }
    }
    void clearGlobalKeyword(CSSPropertyId id) {
        if (rare_ && rare_->global_keyword_properties.count(id) > 0) {
            mutRare().global_keyword_properties.erase(id);
        }
    }

    // CSS custom properties (variables)
    const CSSVariables* getVariablesIfAny() const {
        return (rare_ && rare_->css_variables) ? rare_->css_variables.get() : nullptr;
    }
    CSSVariables& getVariables() {
        auto& r = mutRare();
        if (!r.css_variables) {
            r.css_variables = std::make_shared<CSSVariables>();
        } else if (r.css_variables.use_count() > 1) {
            r.css_variables = std::make_shared<CSSVariables>(*r.css_variables);
        }
        return *r.css_variables;
    }

    // Helper method to set display and automatically update layout_mode
    void setDisplay(CSSDisplay value) {
        display = value;
        layout_mode = deriveLayoutModeFromDisplay(value);
    }

    // Convenience overload accepting string (for parse boundaries)
    void setDisplay(const std::string& value) {
        setDisplay(displayFromString(value));
    }

    // Update BFC flag based on style properties
    void updateBFCFlag();
};

} // namespace dong::dom
