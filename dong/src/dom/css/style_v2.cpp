#include "style_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dong::dom {

// ============================================================================
// StyleRareData & ComputedStyleCore CoW lifecycle
// ============================================================================

const StyleRareData& StyleRareData::defaultInstance() noexcept {
    static const StyleRareData kDefault = []() {
        StyleRareData d;
        d.ref_count.store(1u, std::memory_order_relaxed);
        d.is_static_default = true;
        return d;
    }();
    return kDefault;
}

StyleRareData::StyleRareData(const StyleRareData& o)
    : ref_count(1u),
      is_static_default(false),
      min_width(o.min_width),
      max_width(o.max_width),
      min_height(o.min_height),
      max_height(o.max_height),
      aspect_ratio(o.aspect_ratio),
      order(o.order),
      justify_items(o.justify_items),
      justify_self(o.justify_self),
      has_justify_items(o.has_justify_items),
      has_justify_self(o.has_justify_self),
      css_float(o.css_float),
      css_clear(o.css_clear),
      overscroll_behavior_x(o.overscroll_behavior_x),
      overscroll_behavior_y(o.overscroll_behavior_y),
      scroll_behavior(o.scroll_behavior),
      touch_action(o.touch_action),
      resize(o.resize),
      appearance(o.appearance),
      color_scheme(o.color_scheme),
      has_border_side_color(o.has_border_side_color),
      outline_width(o.outline_width),
      outline_offset(o.outline_offset),
      outline_color(o.outline_color),
      outline_style(o.outline_style),
      caret_color(o.caret_color),
      accent_color(o.accent_color),
      has_caret_color(o.has_caret_color),
      has_accent_color(o.has_accent_color),
      background_image(o.background_image),
      background_size(o.background_size),
      background_pos_x(o.background_pos_x),
      background_pos_y(o.background_pos_y),
      background_repeat(o.background_repeat),
      background_attachment(o.background_attachment),
      background_clip(o.background_clip),
      background_origin(o.background_origin),
      object_fit(o.object_fit),
      image_rendering(o.image_rendering),
      object_pos_x(o.object_pos_x),
      object_pos_y(o.object_pos_y),
      object_pos_x_pct(o.object_pos_x_pct),
      object_pos_y_pct(o.object_pos_y_pct),
      border_image_source(o.border_image_source),
      border_image_repeat_h(o.border_image_repeat_h),
      border_image_repeat_v(o.border_image_repeat_v),
      border_image_fill(o.border_image_fill),
      mask_image(o.mask_image),
      mask_size(o.mask_size),
      mask_position(o.mask_position),
      clip_path(o.clip_path),
      mask_mode(o.mask_mode),
      mask_clip(o.mask_clip),
      mask_repeat(o.mask_repeat),
      box_shadows(o.box_shadows),
      text_shadow(o.text_shadow),
      text_shadows(o.text_shadows),
      filters(o.filters),
      backdrop_filters(o.backdrop_filters),
      gradient_stops(o.gradient_stops),
      extra_bg_gradients(o.extra_bg_gradients),
      gradient_kind(o.gradient_kind),
      gradient_repeating(o.gradient_repeating),
      gradient_angle_deg(o.gradient_angle_deg),
      gradient_cx(o.gradient_cx),
      gradient_cy(o.gradient_cy),
      gradient_rx(o.gradient_rx),
      gradient_ry(o.gradient_ry),
      mix_blend_mode(o.mix_blend_mode),
      background_blend_mode(o.background_blend_mode),
      letter_spacing(o.letter_spacing),
      word_spacing(o.word_spacing),
      text_indent(o.text_indent),
      tab_size(o.tab_size),
      line_clamp(o.line_clamp),
      text_decoration_color(o.text_decoration_color),
      text_decoration_thickness(o.text_decoration_thickness),
      has_text_decoration_color(o.has_text_decoration_color),
      text_decoration_style(o.text_decoration_style),
      tab_size_is_px(o.tab_size_is_px),
      text_transform(o.text_transform),
      overflow_wrap(o.overflow_wrap),
      vertical_align(o.vertical_align),
      text_align_last(o.text_align_last),
      font_variant(o.font_variant),
      hyphens(o.hyphens),
      unicode_bidi(o.unicode_bidi),
      has_transform_matrix(o.has_transform_matrix),
      transform_tx(o.transform_tx),
      transform_ty(o.transform_ty),
      transform_tx_pct(o.transform_tx_pct),
      transform_ty_pct(o.transform_ty_pct),
      transform_sx(o.transform_sx),
      transform_sy(o.transform_sy),
      transform_rotate(o.transform_rotate),
      transform_skew_x(o.transform_skew_x),
      transform_skew_y(o.transform_skew_y),
      transform_origin_x(o.transform_origin_x),
      transform_origin_y(o.transform_origin_y),
      transform_origin_x_pct(o.transform_origin_x_pct),
      transform_origin_y_pct(o.transform_origin_y_pct),
      perspective(o.perspective),
      perspective_origin_x(o.perspective_origin_x),
      perspective_origin_y(o.perspective_origin_y),
      transform_style(o.transform_style),
      backface_visibility(o.backface_visibility),
      transition_spec(o.transition_spec),
      animation_spec(o.animation_spec),
      transitions(o.transitions),
      animations(o.animations),
      border_collapse(o.border_collapse),
      table_layout(o.table_layout),
      caption_side(o.caption_side),
      border_spacing_x(o.border_spacing_x),
      border_spacing_y(o.border_spacing_y),
      list_style_type(o.list_style_type),
      list_style_position(o.list_style_position),
      counter_reset(o.counter_reset),
      counter_increment(o.counter_increment),
      quotes_atom(o.quotes_atom),
      content_atom(o.content_atom),
      will_change(o.will_change),
      contain(o.contain),
      content_visibility(o.content_visibility),
      container_type(o.container_type),
      container_name(o.container_name),
      scroll_snap_type(o.scroll_snap_type),
      scroll_snap_align(o.scroll_snap_align),
      scroll_snap_stop(o.scroll_snap_stop) {
    for (int i = 0; i < 4; ++i) {
        inset[i] = o.inset[i];
        border_radius_px[i] = o.border_radius_px[i];
        border_side_color[i] = o.border_side_color[i];
        border_image_slice[i] = o.border_image_slice[i];
        border_image_slice_pct[i] = o.border_image_slice_pct[i];
        border_image_width[i] = o.border_image_width[i];
        border_image_width_unit[i] = o.border_image_width_unit[i];
        nav_target[i] = o.nav_target[i];
    }
    for (int i = 0; i < 6; ++i) {
        transform_matrix[i] = o.transform_matrix[i];
    }
    transform_e_pct[0] = o.transform_e_pct[0];
    transform_e_pct[1] = o.transform_e_pct[1];
    transform_f_pct[0] = o.transform_f_pct[0];
    transform_f_pct[1] = o.transform_f_pct[1];
}

void StyleRareData::evalTransformMatrix(float box_w, float box_h, float out_m[6]) const noexcept {
    if (!has_transform_matrix) {
        if (std::fabs(transform_tx) < 1e-5f && std::fabs(transform_ty) < 1e-5f &&
            std::fabs(transform_sx - 1.0f) < 1e-5f && std::fabs(transform_sy - 1.0f) < 1e-5f &&
            std::fabs(transform_rotate) < 1e-5f && std::fabs(transform_skew_x) < 1e-5f &&
            std::fabs(transform_skew_y) < 1e-5f) {
            out_m[0] = 1.0f; out_m[1] = 0.0f;
            out_m[2] = 0.0f; out_m[3] = 1.0f;
            out_m[4] = 0.0f; out_m[5] = 0.0f;
            return;
        }
        StyleRareData tmp(*this);
        css_detail::syncTransformMatrixFromScalars(tmp);
        tmp.evalTransformMatrix(box_w, box_h, out_m);
        return;
    }
    out_m[0] = transform_matrix[0];
    out_m[1] = transform_matrix[1];
    out_m[2] = transform_matrix[2];
    out_m[3] = transform_matrix[3];
    out_m[4] = transform_matrix[4] + transform_e_pct[0] * box_w + transform_e_pct[1] * box_h;
    out_m[5] = transform_matrix[5] + transform_f_pct[0] * box_w + transform_f_pct[1] * box_h;
}

static inline void retainRare(const StyleRareData* p) noexcept {
    if (p && !p->is_static_default) {
        p->ref_count.fetch_add(1u, std::memory_order_relaxed);
    }
}

static inline void releaseRare(const StyleRareData* p) noexcept {
    if (p && !p->is_static_default) {
        if (p->ref_count.fetch_sub(1u, std::memory_order_acq_rel) == 1u) {
            delete p;
        }
    }
}

static inline void copyCoreValueFields(ComputedStyleCore& dst,
                                       const ComputedStyleCore& src) noexcept {
    dst.width = src.width;
    dst.height = src.height;
    for (int i = 0; i < 4; ++i) {
        dst.margin[i] = src.margin[i];
        dst.padding[i] = src.padding[i];
        dst.border_width_16[i] = src.border_width_16[i];
        dst.border_radius_16[i] = src.border_radius_16[i];
    }
    dst.flex_basis = src.flex_basis;
    dst.row_gap = src.row_gap;
    dst.column_gap = src.column_gap;
    dst.line_height = src.line_height;
    dst.flex_grow = src.flex_grow;
    dst.flex_shrink = src.flex_shrink;
    dst.font_size = src.font_size;
    dst.z_index = src.z_index;
    dst.font_family_atom = src.font_family_atom;
    dst.color = src.color;
    dst.background_color = src.background_color;
    dst.border_color = src.border_color;
    dst.border_style_packed = src.border_style_packed;
    dst.flags = src.flags;
    dst.opacity = src.opacity;
    dst.display = src.display;
    dst.position = src.position;
    dst.box_sizing = src.box_sizing;
    dst.flex_direction = src.flex_direction;
    dst.flex_wrap = src.flex_wrap;
    dst.justify_content = src.justify_content;
    dst.align_items = src.align_items;
    dst.align_content = src.align_content;
    dst.align_self = src.align_self;
    dst.overflow_x = src.overflow_x;
    dst.overflow_y = src.overflow_y;
    dst.visibility = src.visibility;
    dst.pointer_events = src.pointer_events;
    dst.cursor = src.cursor;
    dst.font_weight = src.font_weight;
    dst.font_style = src.font_style;
    dst.text_align = src.text_align;
    dst.white_space = src.white_space;
    dst.text_decoration = src.text_decoration;
    dst.text_overflow = src.text_overflow;
    dst.word_break = src.word_break;
    dst.user_select = src.user_select;
    dst.direction = src.direction;
}

ComputedStyleCore::ComputedStyleCore(const ComputedStyleCore& other) noexcept
    : rare_(other.rare_) {
    copyCoreValueFields(*this, other);
    retainRare(rare_);
}

ComputedStyleCore& ComputedStyleCore::operator=(const ComputedStyleCore& other) noexcept {
    if (this != &other) {
        const StyleRareData* old = rare_;
        retainRare(other.rare_);
        rare_ = other.rare_;
        copyCoreValueFields(*this, other);
        releaseRare(old);
    }
    return *this;
}

ComputedStyleCore::ComputedStyleCore(ComputedStyleCore&& other) noexcept
    : rare_(other.rare_) {
    copyCoreValueFields(*this, other);
    other.rare_ = &StyleRareData::defaultInstance();
}

ComputedStyleCore& ComputedStyleCore::operator=(ComputedStyleCore&& other) noexcept {
    if (this != &other) {
        const StyleRareData* old = rare_;
        rare_ = other.rare_;
        copyCoreValueFields(*this, other);
        other.rare_ = &StyleRareData::defaultInstance();
        releaseRare(old);
    }
    return *this;
}

ComputedStyleCore::~ComputedStyleCore() noexcept {
    releaseRare(rare_);
}

StyleRareData& ComputedStyleCore::rareMut() {
    if (rare_->is_static_default || rare_->ref_count.load(std::memory_order_acquire) > 1u) {
        StyleRareData* copy = new StyleRareData(*rare_);
        releaseRare(rare_);
        rare_ = copy;
        return *copy;
    }
    return *const_cast<StyleRareData*>(rare_);
}

void ComputedStyleCore::setBorderWidthPx(int side, float px) noexcept {
    if (side >= 0 && side < 4) border_width_16[side] = css_detail::packPx16(px);
}

float ComputedStyleCore::borderWidthPx(int side) const noexcept {
    return (side >= 0 && side < 4) ? static_cast<float>(border_width_16[side]) / 16.0f : 0.0f;
}

static constexpr uint16_t kBorderRadiusPctMask[4] = {
    kStyleFlagRadiusTlPct,
    kStyleFlagRadiusTrPct,
    kStyleFlagRadiusBrPct,
    kStyleFlagRadiusBlPct,
};

void ComputedStyleCore::setBorderRadiusPx(int corner, float px) noexcept {
    if (corner < 0 || corner >= 4) return;
    if (!(px > 0.0f)) px = 0.0f;
    border_radius_16[corner] = css_detail::packPx16(px);
    flags = static_cast<uint16_t>(flags & ~kBorderRadiusPctMask[corner]);

    if (px > 4000.0f) {
        StyleRareData& r = rareMut();
        for (int c = 0; c < 4; ++c) {
            if (c != corner && (flags & kStyleFlagLargeRadius) == 0u &&
                (flags & kBorderRadiusPctMask[c]) == 0u) {
                r.border_radius_px[c] = static_cast<float>(border_radius_16[c]) / 16.0f;
            }
        }
        r.border_radius_px[corner] = px;
        flags = static_cast<uint16_t>(flags | kStyleFlagLargeRadius);
    } else if ((flags & kStyleFlagLargeRadius) != 0u && !hasDefaultRare()) {
        StyleRareData& r = rareMut();
        r.border_radius_px[corner] = px;
        bool any_large = false;
        for (int c = 0; c < 4; ++c) {
            if ((flags & kBorderRadiusPctMask[c]) == 0u && r.border_radius_px[c] > 4000.0f) {
                any_large = true;
                break;
            }
        }
        if (!any_large) {
            flags = static_cast<uint16_t>(flags & ~kStyleFlagLargeRadius);
        }
    }
}

float ComputedStyleCore::borderRadiusPx(int corner) const noexcept {
    if (corner < 0 || corner >= 4) return 0.0f;
    if ((flags & kStyleFlagLargeRadius) != 0u && !hasDefaultRare() &&
        (flags & kBorderRadiusPctMask[corner]) == 0u &&
        rare_->border_radius_px[corner] > 0.0f) {
        return rare_->border_radius_px[corner];
    }
    return static_cast<float>(border_radius_16[corner]) / 16.0f;
}

void ComputedStyleCore::setBorderRadiusPercent(int corner, float pct) noexcept {
    if (corner >= 0 && corner < 4) {
        if (!(pct > 0.0f)) pct = 0.0f;
        border_radius_16[corner] = css_detail::packPx16(pct);
        flags = static_cast<uint16_t>(flags | kBorderRadiusPctMask[corner]);
        if ((flags & kStyleFlagLargeRadius) != 0u && !hasDefaultRare()) {
            StyleRareData& r = rareMut();
            r.border_radius_px[corner] = 0.0f;
        }
    }
}

bool ComputedStyleCore::isBorderRadiusPercent(int corner) const noexcept {
    return (corner >= 0 && corner < 4) && ((flags & kBorderRadiusPctMask[corner]) != 0u);
}

float ComputedStyleCore::borderRadiusPercent(int corner) const noexcept {
    return (corner >= 0 && corner < 4) ? static_cast<float>(border_radius_16[corner]) / 16.0f : 0.0f;
}

void ComputedStyleCore::setBorderStyle(int side, uint8_t style) noexcept {
    if (side < 0 || side >= 4) return;
    if (style == DONG_BORDER_STYLE_UNSET || style > 15u) {
        style = DONG_BORDER_STYLE_NONE;
    }
    const uint16_t shift = static_cast<uint16_t>(side * 4);
    border_style_packed = static_cast<uint16_t>(
        (border_style_packed & ~(0xFu << shift)) | ((style & 0xFu) << shift));
}

uint8_t ComputedStyleCore::borderStyle(int side) const noexcept {
    if (side < 0 || side >= 4) return DONG_BORDER_STYLE_NONE;
    return static_cast<uint8_t>((border_style_packed >> (side * 4)) & 0xFu);
}

void ComputedStyleCore::setOpacityFloat(float v) noexcept {
    opacity = css_detail::clampByte(v * 255.0f);
}

// ============================================================================
// CSS Inheritance & Global Keywords (initial, inherit, unset, revert)
// ============================================================================

bool isInheritedProperty(DongPropertyId prop) noexcept {
    switch (prop) {
    case DONG_PROP_COLOR:
    case DONG_PROP_VISIBILITY:
    case DONG_PROP_CURSOR:
    case DONG_PROP_FONT_FAMILY:
    case DONG_PROP_FONT_SIZE:
    case DONG_PROP_FONT_WEIGHT:
    case DONG_PROP_FONT_STYLE:
    case DONG_PROP_FONT_VARIANT:
    case DONG_PROP_FONT:
    case DONG_PROP_TEXT_ALIGN:
    case DONG_PROP_TEXT_ALIGN_LAST:
    case DONG_PROP_LETTER_SPACING:
    case DONG_PROP_WORD_SPACING:
    case DONG_PROP_LINE_HEIGHT:
    case DONG_PROP_TEXT_TRANSFORM:
    case DONG_PROP_WHITE_SPACE:
    case DONG_PROP_WORD_BREAK:
    case DONG_PROP_OVERFLOW_WRAP:
    case DONG_PROP_WORD_WRAP:
    case DONG_PROP_HYPHENS:
    case DONG_PROP_DIRECTION:
    case DONG_PROP_UNICODE_BIDI:
    case DONG_PROP_TEXT_INDENT:
    case DONG_PROP_TAB_SIZE:
    case DONG_PROP_TEXT_SHADOW:
    case DONG_PROP_LIST_STYLE_TYPE:
    case DONG_PROP_LIST_STYLE_POSITION:
    case DONG_PROP_LIST_STYLE:
    case DONG_PROP_ACCENT_COLOR:
    case DONG_PROP_BORDER_COLLAPSE:
    case DONG_PROP_COLOR_SCHEME:
    case DONG_PROP_BORDER_SPACING:
    case DONG_PROP_CAPTION_SIDE:
    case DONG_PROP_POINTER_EVENTS:
    case DONG_PROP_USER_SELECT:
    case DONG_PROP_CARET_COLOR:
    case DONG_PROP_QUOTES:
        return true;
    default:
        return false;
    }
}

namespace {

inline int inlineStartSide(uint8_t direction) noexcept {
    return (direction == DONG_DIRECTION_RTL) ? 1 : 3;
}

inline int inlineEndSide(uint8_t direction) noexcept {
    return (direction == DONG_DIRECTION_RTL) ? 3 : 1;
}

void copyBorderCornerRadius(int corner, const ComputedStyleCore& src, ComputedStyleCore& dst) noexcept {
    if (src.isBorderRadiusPercent(corner)) {
        dst.setBorderRadiusPercent(corner, src.borderRadiusPercent(corner));
    } else {
        dst.setBorderRadiusPx(corner, src.borderRadiusPx(corner));
    }
}

void copyBorderSide(int side, const ComputedStyleCore& src, ComputedStyleCore& dst) {
    dst.setBorderWidthPx(side, src.borderWidthPx(side));
    dst.setBorderStyle(side, src.borderStyle(side));
    const uint8_t bit = static_cast<uint8_t>(1u << side);
    if (!src.hasDefaultRare() && (src.rare().has_border_side_color & bit) != 0u) {
        StyleRareData& dr = dst.rareMut();
        dr.border_side_color[side] = src.rare().border_side_color[side];
        dr.has_border_side_color |= bit;
    } else {
        StyleRareData& dr = dst.rareMut();
        dr.border_side_color[side] = src.border_color;
        dr.has_border_side_color |= bit;
    }
}

void copyPropertyFromStyle(DongPropertyId prop_id,
                           const ComputedStyleCore& src,
                           ComputedStyleCore& dst) {
    const StyleRareData& sr = src.rare();
    const int is_side = inlineStartSide(dst.direction);
    const int ie_side = inlineEndSide(dst.direction);

    switch (prop_id) {
    case DONG_PROP_DISPLAY: dst.display = src.display; break;
    case DONG_PROP_POSITION: dst.position = src.position; break;
    case DONG_PROP_BOX_SIZING: dst.box_sizing = src.box_sizing; break;
    case DONG_PROP_WIDTH: dst.width = src.width; break;
    case DONG_PROP_HEIGHT: dst.height = src.height; break;
    case DONG_PROP_MIN_WIDTH: dst.rareMut().min_width = sr.min_width; break;
    case DONG_PROP_MAX_WIDTH: dst.rareMut().max_width = sr.max_width; break;
    case DONG_PROP_MIN_HEIGHT: dst.rareMut().min_height = sr.min_height; break;
    case DONG_PROP_MAX_HEIGHT: dst.rareMut().max_height = sr.max_height; break;
    case DONG_PROP_MARGIN:
        for (int i = 0; i < 4; ++i) dst.margin[i] = src.margin[i];
        break;
    case DONG_PROP_MARGIN_TOP:
    case DONG_PROP_MARGIN_BLOCK_START: dst.margin[0] = src.margin[0]; break;
    case DONG_PROP_MARGIN_RIGHT: dst.margin[1] = src.margin[1]; break;
    case DONG_PROP_MARGIN_BOTTOM:
    case DONG_PROP_MARGIN_BLOCK_END: dst.margin[2] = src.margin[2]; break;
    case DONG_PROP_MARGIN_LEFT: dst.margin[3] = src.margin[3]; break;
    case DONG_PROP_MARGIN_INLINE_START: dst.margin[is_side] = src.margin[is_side]; break;
    case DONG_PROP_MARGIN_INLINE_END: dst.margin[ie_side] = src.margin[ie_side]; break;
    case DONG_PROP_MARGIN_INLINE:
        dst.margin[is_side] = src.margin[is_side];
        dst.margin[ie_side] = src.margin[ie_side];
        break;
    case DONG_PROP_MARGIN_BLOCK:
        dst.margin[0] = src.margin[0];
        dst.margin[2] = src.margin[2];
        break;
    case DONG_PROP_PADDING:
        for (int i = 0; i < 4; ++i) dst.padding[i] = src.padding[i];
        break;
    case DONG_PROP_PADDING_TOP:
    case DONG_PROP_PADDING_BLOCK_START: dst.padding[0] = src.padding[0]; break;
    case DONG_PROP_PADDING_RIGHT: dst.padding[1] = src.padding[1]; break;
    case DONG_PROP_PADDING_BOTTOM:
    case DONG_PROP_PADDING_BLOCK_END: dst.padding[2] = src.padding[2]; break;
    case DONG_PROP_PADDING_LEFT: dst.padding[3] = src.padding[3]; break;
    case DONG_PROP_PADDING_INLINE_START: dst.padding[is_side] = src.padding[is_side]; break;
    case DONG_PROP_PADDING_INLINE_END: dst.padding[ie_side] = src.padding[ie_side]; break;
    case DONG_PROP_PADDING_INLINE:
        dst.padding[is_side] = src.padding[is_side];
        dst.padding[ie_side] = src.padding[ie_side];
        break;
    case DONG_PROP_PADDING_BLOCK:
        dst.padding[0] = src.padding[0];
        dst.padding[2] = src.padding[2];
        break;
    case DONG_PROP_TOP: dst.rareMut().inset[0] = sr.inset[0]; break;
    case DONG_PROP_RIGHT: dst.rareMut().inset[1] = sr.inset[1]; break;
    case DONG_PROP_BOTTOM: dst.rareMut().inset[2] = sr.inset[2]; break;
    case DONG_PROP_LEFT: dst.rareMut().inset[3] = sr.inset[3]; break;
    case DONG_PROP_INSET:
        for (int i = 0; i < 4; ++i) dst.rareMut().inset[i] = sr.inset[i];
        break;
    case DONG_PROP_Z_INDEX: dst.z_index = src.z_index; break;
    case DONG_PROP_COLOR: dst.color = src.color; break;
    case DONG_PROP_BACKGROUND_COLOR: dst.background_color = src.background_color; break;
    case DONG_PROP_BACKGROUND_IMAGE: {
        StyleRareData& dr = dst.rareMut();
        dr.background_image = sr.background_image;
        dr.gradient_kind = sr.gradient_kind;
        dr.gradient_repeating = sr.gradient_repeating;
        dr.gradient_angle_deg = sr.gradient_angle_deg;
        dr.gradient_cx = sr.gradient_cx;
        dr.gradient_cy = sr.gradient_cy;
        dr.gradient_rx = sr.gradient_rx;
        dr.gradient_ry = sr.gradient_ry;
        dr.gradient_stops = sr.gradient_stops;
        dr.extra_bg_gradients = sr.extra_bg_gradients;
        break;
    }
    case DONG_PROP_BACKGROUND: {
        dst.background_color = src.background_color;
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) {
            StyleRareData& dr = dst.rareMut();
            dr.background_image = sr.background_image;
            dr.background_size = sr.background_size;
            dr.background_pos_x = sr.background_pos_x;
            dr.background_pos_y = sr.background_pos_y;
            dr.background_repeat = sr.background_repeat;
            dr.background_attachment = sr.background_attachment;
            dr.background_clip = sr.background_clip;
            dr.background_origin = sr.background_origin;
            dr.gradient_kind = sr.gradient_kind;
            dr.gradient_repeating = sr.gradient_repeating;
            dr.gradient_angle_deg = sr.gradient_angle_deg;
            dr.gradient_cx = sr.gradient_cx;
            dr.gradient_cy = sr.gradient_cy;
            dr.gradient_rx = sr.gradient_rx;
            dr.gradient_ry = sr.gradient_ry;
            dr.gradient_stops = sr.gradient_stops;
            dr.extra_bg_gradients = sr.extra_bg_gradients;
        }
        break;
    }
    case DONG_PROP_BACKGROUND_SIZE: dst.rareMut().background_size = sr.background_size; break;
    case DONG_PROP_BACKGROUND_REPEAT: dst.rareMut().background_repeat = sr.background_repeat; break;
    case DONG_PROP_BACKGROUND_POSITION:
        dst.rareMut().background_pos_x = sr.background_pos_x;
        dst.rareMut().background_pos_y = sr.background_pos_y;
        break;
    case DONG_PROP_BACKGROUND_ATTACHMENT: dst.rareMut().background_attachment = sr.background_attachment; break;
    case DONG_PROP_BACKGROUND_CLIP: dst.rareMut().background_clip = sr.background_clip; break;
    case DONG_PROP_BACKGROUND_ORIGIN: dst.rareMut().background_origin = sr.background_origin; break;
    case DONG_PROP_OBJECT_FIT: dst.rareMut().object_fit = sr.object_fit; break;
    case DONG_PROP_OBJECT_POSITION: {
        StyleRareData& dr = dst.rareMut();
        dr.object_pos_x = sr.object_pos_x;
        dr.object_pos_y = sr.object_pos_y;
        dr.object_pos_x_pct = sr.object_pos_x_pct;
        dr.object_pos_y_pct = sr.object_pos_y_pct;
        break;
    }
    case DONG_PROP_IMAGE_RENDERING: dst.rareMut().image_rendering = sr.image_rendering; break;
    case DONG_PROP_OPACITY: dst.opacity = src.opacity; break;
    case DONG_PROP_BORDER:
        for (int s = 0; s < 4; ++s) {
            dst.border_width_16[s] = src.border_width_16[s];
            dst.setBorderStyle(s, src.borderStyle(s));
        }
        dst.border_color = src.border_color;
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) {
            StyleRareData& dr = dst.rareMut();
            dr.has_border_side_color = sr.has_border_side_color;
            for (int s = 0; s < 4; ++s) dr.border_side_color[s] = sr.border_side_color[s];
        }
        break;
    case DONG_PROP_BORDER_TOP:
    case DONG_PROP_BORDER_BLOCK_START: copyBorderSide(0, src, dst); break;
    case DONG_PROP_BORDER_RIGHT: copyBorderSide(1, src, dst); break;
    case DONG_PROP_BORDER_BOTTOM:
    case DONG_PROP_BORDER_BLOCK_END: copyBorderSide(2, src, dst); break;
    case DONG_PROP_BORDER_LEFT: copyBorderSide(3, src, dst); break;
    case DONG_PROP_BORDER_INLINE_START: copyBorderSide(is_side, src, dst); break;
    case DONG_PROP_BORDER_INLINE_END: copyBorderSide(ie_side, src, dst); break;
    case DONG_PROP_BORDER_INLINE:
        copyBorderSide(is_side, src, dst);
        copyBorderSide(ie_side, src, dst);
        break;
    case DONG_PROP_BORDER_BLOCK:
        copyBorderSide(0, src, dst);
        copyBorderSide(2, src, dst);
        break;
    case DONG_PROP_BORDER_WIDTH:
        for (int s = 0; s < 4; ++s) dst.border_width_16[s] = src.border_width_16[s];
        break;
    case DONG_PROP_BORDER_TOP_WIDTH:
    case DONG_PROP_BORDER_BLOCK_START_WIDTH: dst.border_width_16[0] = src.border_width_16[0]; break;
    case DONG_PROP_BORDER_RIGHT_WIDTH: dst.border_width_16[1] = src.border_width_16[1]; break;
    case DONG_PROP_BORDER_BOTTOM_WIDTH:
    case DONG_PROP_BORDER_BLOCK_END_WIDTH: dst.border_width_16[2] = src.border_width_16[2]; break;
    case DONG_PROP_BORDER_LEFT_WIDTH: dst.border_width_16[3] = src.border_width_16[3]; break;
    case DONG_PROP_BORDER_INLINE_START_WIDTH: dst.border_width_16[is_side] = src.border_width_16[is_side]; break;
    case DONG_PROP_BORDER_INLINE_END_WIDTH: dst.border_width_16[ie_side] = src.border_width_16[ie_side]; break;
    case DONG_PROP_BORDER_COLOR:
        dst.border_color = src.border_color;
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) {
            StyleRareData& dr = dst.rareMut();
            dr.has_border_side_color = sr.has_border_side_color;
            for (int s = 0; s < 4; ++s) dr.border_side_color[s] = sr.border_side_color[s];
        }
        break;
    case DONG_PROP_BORDER_TOP_COLOR:
    case DONG_PROP_BORDER_BLOCK_START_COLOR:
        dst.rareMut().border_side_color[0] = (sr.has_border_side_color & 1u) ? sr.border_side_color[0] : src.border_color;
        dst.rareMut().has_border_side_color |= 1u;
        break;
    case DONG_PROP_BORDER_RIGHT_COLOR:
        dst.rareMut().border_side_color[1] = (sr.has_border_side_color & 2u) ? sr.border_side_color[1] : src.border_color;
        dst.rareMut().has_border_side_color |= 2u;
        break;
    case DONG_PROP_BORDER_BOTTOM_COLOR:
    case DONG_PROP_BORDER_BLOCK_END_COLOR:
        dst.rareMut().border_side_color[2] = (sr.has_border_side_color & 4u) ? sr.border_side_color[2] : src.border_color;
        dst.rareMut().has_border_side_color |= 4u;
        break;
    case DONG_PROP_BORDER_LEFT_COLOR:
        dst.rareMut().border_side_color[3] = (sr.has_border_side_color & 8u) ? sr.border_side_color[3] : src.border_color;
        dst.rareMut().has_border_side_color |= 8u;
        break;
    case DONG_PROP_BORDER_INLINE_START_COLOR: {
        const uint8_t bit = static_cast<uint8_t>(1u << is_side);
        dst.rareMut().border_side_color[is_side] = (sr.has_border_side_color & bit) ? sr.border_side_color[is_side] : src.border_color;
        dst.rareMut().has_border_side_color |= bit;
        break;
    }
    case DONG_PROP_BORDER_INLINE_END_COLOR: {
        const uint8_t bit = static_cast<uint8_t>(1u << ie_side);
        dst.rareMut().border_side_color[ie_side] = (sr.has_border_side_color & bit) ? sr.border_side_color[ie_side] : src.border_color;
        dst.rareMut().has_border_side_color |= bit;
        break;
    }
    case DONG_PROP_BORDER_STYLE: dst.border_style_packed = src.border_style_packed; break;
    case DONG_PROP_BORDER_TOP_STYLE:
    case DONG_PROP_BORDER_BLOCK_START_STYLE: dst.setBorderStyle(0, src.borderStyle(0)); break;
    case DONG_PROP_BORDER_RIGHT_STYLE: dst.setBorderStyle(1, src.borderStyle(1)); break;
    case DONG_PROP_BORDER_BOTTOM_STYLE:
    case DONG_PROP_BORDER_BLOCK_END_STYLE: dst.setBorderStyle(2, src.borderStyle(2)); break;
    case DONG_PROP_BORDER_LEFT_STYLE: dst.setBorderStyle(3, src.borderStyle(3)); break;
    case DONG_PROP_BORDER_INLINE_START_STYLE: dst.setBorderStyle(is_side, src.borderStyle(is_side)); break;
    case DONG_PROP_BORDER_INLINE_END_STYLE: dst.setBorderStyle(ie_side, src.borderStyle(ie_side)); break;
    case DONG_PROP_BORDER_RADIUS:
        for (int c = 0; c < 4; ++c) copyBorderCornerRadius(c, src, dst);
        break;
    case DONG_PROP_BORDER_TOP_LEFT_RADIUS: copyBorderCornerRadius(0, src, dst); break;
    case DONG_PROP_BORDER_TOP_RIGHT_RADIUS: copyBorderCornerRadius(1, src, dst); break;
    case DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS: copyBorderCornerRadius(2, src, dst); break;
    case DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS: copyBorderCornerRadius(3, src, dst); break;
    case DONG_PROP_BORDER_IMAGE: {
        StyleRareData& dr = dst.rareMut();
        dr.border_image_source = sr.border_image_source;
        for (int k = 0; k < 4; ++k) {
            dr.border_image_slice[k] = sr.border_image_slice[k];
            dr.border_image_slice_pct[k] = sr.border_image_slice_pct[k];
            dr.border_image_width[k] = sr.border_image_width[k];
            dr.border_image_width_unit[k] = sr.border_image_width_unit[k];
        }
        dr.border_image_repeat_h = sr.border_image_repeat_h;
        dr.border_image_repeat_v = sr.border_image_repeat_v;
        dr.border_image_fill = sr.border_image_fill;
        break;
    }
    case DONG_PROP_BORDER_IMAGE_SOURCE: dst.rareMut().border_image_source = sr.border_image_source; break;
    case DONG_PROP_BORDER_IMAGE_SLICE: {
        StyleRareData& dr = dst.rareMut();
        for (int k = 0; k < 4; ++k) {
            dr.border_image_slice[k] = sr.border_image_slice[k];
            dr.border_image_slice_pct[k] = sr.border_image_slice_pct[k];
        }
        dr.border_image_fill = sr.border_image_fill;
        break;
    }
    case DONG_PROP_BORDER_IMAGE_WIDTH: {
        StyleRareData& dr = dst.rareMut();
        for (int k = 0; k < 4; ++k) {
            dr.border_image_width[k] = sr.border_image_width[k];
            dr.border_image_width_unit[k] = sr.border_image_width_unit[k];
        }
        break;
    }
    case DONG_PROP_BORDER_IMAGE_REPEAT:
        dst.rareMut().border_image_repeat_h = sr.border_image_repeat_h;
        dst.rareMut().border_image_repeat_v = sr.border_image_repeat_v;
        break;
    case DONG_PROP_BORDER_IMAGE_FILL: dst.rareMut().border_image_fill = sr.border_image_fill; break;
    case DONG_PROP_MASK:
    case DONG_PROP_WEBKIT_MASK: {
        StyleRareData& dr = dst.rareMut();
        dr.mask_image = sr.mask_image;
        dr.mask_size = sr.mask_size;
        dr.mask_position = sr.mask_position;
        dr.mask_mode = sr.mask_mode;
        dr.mask_clip = sr.mask_clip;
        dr.mask_repeat = sr.mask_repeat;
        break;
    }
    case DONG_PROP_MASK_IMAGE:
    case DONG_PROP_WEBKIT_MASK_IMAGE: dst.rareMut().mask_image = sr.mask_image; break;
    case DONG_PROP_MASK_MODE: dst.rareMut().mask_mode = sr.mask_mode; break;
    case DONG_PROP_MASK_REPEAT: dst.rareMut().mask_repeat = sr.mask_repeat; break;
    case DONG_PROP_MASK_POSITION: dst.rareMut().mask_position = sr.mask_position; break;
    case DONG_PROP_MASK_SIZE: dst.rareMut().mask_size = sr.mask_size; break;
    case DONG_PROP_MASK_CLIP: dst.rareMut().mask_clip = sr.mask_clip; break;
    case DONG_PROP_NAV_UP: dst.rareMut().nav_target[0] = sr.nav_target[0]; break;
    case DONG_PROP_NAV_DOWN: dst.rareMut().nav_target[1] = sr.nav_target[1]; break;
    case DONG_PROP_NAV_LEFT: dst.rareMut().nav_target[2] = sr.nav_target[2]; break;
    case DONG_PROP_NAV_RIGHT: dst.rareMut().nav_target[3] = sr.nav_target[3]; break;
    case DONG_PROP_OUTLINE:
        dst.rareMut().outline_width = sr.outline_width;
        dst.rareMut().outline_color = sr.outline_color;
        dst.rareMut().outline_style = sr.outline_style;
        break;
    case DONG_PROP_OUTLINE_WIDTH: dst.rareMut().outline_width = sr.outline_width; break;
    case DONG_PROP_OUTLINE_COLOR: dst.rareMut().outline_color = sr.outline_color; break;
    case DONG_PROP_OUTLINE_STYLE: dst.rareMut().outline_style = sr.outline_style; break;
    case DONG_PROP_OUTLINE_OFFSET: dst.rareMut().outline_offset = sr.outline_offset; break;
    case DONG_PROP_OVERFLOW:
        dst.overflow_x = src.overflow_x;
        dst.overflow_y = src.overflow_y;
        break;
    case DONG_PROP_OVERFLOW_X: dst.overflow_x = src.overflow_x; break;
    case DONG_PROP_OVERFLOW_Y: dst.overflow_y = src.overflow_y; break;
    case DONG_PROP_OVERSCROLL_BEHAVIOR:
        dst.rareMut().overscroll_behavior_x = sr.overscroll_behavior_x;
        dst.rareMut().overscroll_behavior_y = sr.overscroll_behavior_y;
        break;
    case DONG_PROP_OVERSCROLL_BEHAVIOR_X: dst.rareMut().overscroll_behavior_x = sr.overscroll_behavior_x; break;
    case DONG_PROP_OVERSCROLL_BEHAVIOR_Y: dst.rareMut().overscroll_behavior_y = sr.overscroll_behavior_y; break;
    case DONG_PROP_SCROLL_BEHAVIOR: dst.rareMut().scroll_behavior = sr.scroll_behavior; break;
    case DONG_PROP_VISIBILITY: dst.visibility = src.visibility; break;
    case DONG_PROP_CURSOR: dst.cursor = src.cursor; break;
    case DONG_PROP_ASPECT_RATIO: dst.rareMut().aspect_ratio = sr.aspect_ratio; break;
    case DONG_PROP_BOX_SHADOW:
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) dst.rareMut().box_shadows = sr.box_shadows;
        break;
    case DONG_PROP_FILTER:
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) dst.rareMut().filters = sr.filters;
        break;
    case DONG_PROP_BACKDROP_FILTER:
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) dst.rareMut().backdrop_filters = sr.backdrop_filters;
        break;
    case DONG_PROP_MIX_BLEND_MODE: dst.rareMut().mix_blend_mode = sr.mix_blend_mode; break;
    case DONG_PROP_BACKGROUND_BLEND_MODE: dst.rareMut().background_blend_mode = sr.background_blend_mode; break;
    case DONG_PROP_FONT: {
        dst.font_family_atom = src.font_family_atom;
        dst.font_size = src.font_size;
        dst.font_weight = src.font_weight;
        dst.font_style = src.font_style;
        dst.line_height = src.line_height;
        const uint16_t lh_bits = kStyleFlagHasLineHeight | kStyleFlagLineHeightNum;
        dst.flags = static_cast<uint16_t>((dst.flags & ~lh_bits) | (src.flags & lh_bits));
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) dst.rareMut().font_variant = sr.font_variant;
        break;
    }
    case DONG_PROP_FONT_FAMILY: dst.font_family_atom = src.font_family_atom; break;
    case DONG_PROP_FONT_SIZE: dst.font_size = src.font_size; break;
    case DONG_PROP_FONT_WEIGHT: dst.font_weight = src.font_weight; break;
    case DONG_PROP_FONT_STYLE: dst.font_style = src.font_style; break;
    case DONG_PROP_FONT_VARIANT: dst.rareMut().font_variant = sr.font_variant; break;
    case DONG_PROP_TEXT_ALIGN: dst.text_align = src.text_align; break;
    case DONG_PROP_TEXT_ALIGN_LAST: dst.rareMut().text_align_last = sr.text_align_last; break;
    case DONG_PROP_TEXT_DECORATION:
        dst.text_decoration = src.text_decoration;
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) {
            StyleRareData& dr = dst.rareMut();
            dr.text_decoration_color = sr.text_decoration_color;
            dr.has_text_decoration_color = sr.has_text_decoration_color;
            dr.text_decoration_style = sr.text_decoration_style;
            dr.text_decoration_thickness = sr.text_decoration_thickness;
        }
        break;
    case DONG_PROP_TEXT_DECORATION_LINE: dst.text_decoration = src.text_decoration; break;
    case DONG_PROP_TEXT_DECORATION_COLOR:
        dst.rareMut().text_decoration_color = sr.text_decoration_color;
        dst.rareMut().has_text_decoration_color = sr.has_text_decoration_color;
        break;
    case DONG_PROP_TEXT_DECORATION_STYLE: dst.rareMut().text_decoration_style = sr.text_decoration_style; break;
    case DONG_PROP_TEXT_DECORATION_THICKNESS: dst.rareMut().text_decoration_thickness = sr.text_decoration_thickness; break;
    case DONG_PROP_LETTER_SPACING: dst.rareMut().letter_spacing = sr.letter_spacing; break;
    case DONG_PROP_WORD_SPACING: dst.rareMut().word_spacing = sr.word_spacing; break;
    case DONG_PROP_LINE_HEIGHT: {
        dst.line_height = src.line_height;
        const uint16_t lh_bits = kStyleFlagHasLineHeight | kStyleFlagLineHeightNum;
        dst.flags = static_cast<uint16_t>((dst.flags & ~lh_bits) | (src.flags & lh_bits));
        break;
    }
    case DONG_PROP_TEXT_TRANSFORM: dst.rareMut().text_transform = sr.text_transform; break;
    case DONG_PROP_TEXT_OVERFLOW: dst.text_overflow = src.text_overflow; break;
    case DONG_PROP_WHITE_SPACE: dst.white_space = src.white_space; break;
    case DONG_PROP_WORD_BREAK: dst.word_break = src.word_break; break;
    case DONG_PROP_OVERFLOW_WRAP:
    case DONG_PROP_WORD_WRAP: dst.rareMut().overflow_wrap = sr.overflow_wrap; break;
    case DONG_PROP_HYPHENS: dst.rareMut().hyphens = sr.hyphens; break;
    case DONG_PROP_VERTICAL_ALIGN: dst.rareMut().vertical_align = sr.vertical_align; break;
    case DONG_PROP_DIRECTION: dst.direction = src.direction; break;
    case DONG_PROP_UNICODE_BIDI: dst.rareMut().unicode_bidi = sr.unicode_bidi; break;
    case DONG_PROP_TEXT_INDENT: dst.rareMut().text_indent = sr.text_indent; break;
    case DONG_PROP_TAB_SIZE:
        dst.rareMut().tab_size = sr.tab_size;
        dst.rareMut().tab_size_is_px = sr.tab_size_is_px;
        break;
    case DONG_PROP_WEBKIT_LINE_CLAMP: dst.rareMut().line_clamp = sr.line_clamp; break;
    case DONG_PROP_TEXT_SHADOW:
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) {
            StyleRareData& dr = dst.rareMut();
            dr.text_shadow = sr.text_shadow;
            dr.text_shadows = sr.text_shadows;
        }
        break;
    case DONG_PROP_FLEX_DIRECTION: dst.flex_direction = src.flex_direction; break;
    case DONG_PROP_FLEX_WRAP: dst.flex_wrap = src.flex_wrap; break;
    case DONG_PROP_FLEX_FLOW:
        dst.flex_direction = src.flex_direction;
        dst.flex_wrap = src.flex_wrap;
        break;
    case DONG_PROP_JUSTIFY_CONTENT: dst.justify_content = src.justify_content; break;
    case DONG_PROP_JUSTIFY_ITEMS:
        dst.rareMut().justify_items = sr.justify_items;
        dst.rareMut().has_justify_items = sr.has_justify_items;
        break;
    case DONG_PROP_JUSTIFY_SELF:
        dst.rareMut().justify_self = sr.justify_self;
        dst.rareMut().has_justify_self = sr.has_justify_self;
        break;
    case DONG_PROP_ALIGN_ITEMS: dst.align_items = src.align_items; break;
    case DONG_PROP_ALIGN_CONTENT: dst.align_content = src.align_content; break;
    case DONG_PROP_ALIGN_SELF: dst.align_self = src.align_self; break;
    case DONG_PROP_PLACE_ITEMS:
        dst.align_items = src.align_items;
        dst.rareMut().justify_items = sr.justify_items;
        dst.rareMut().has_justify_items = sr.has_justify_items;
        break;
    case DONG_PROP_PLACE_CONTENT:
        dst.align_content = src.align_content;
        dst.justify_content = src.justify_content;
        break;
    case DONG_PROP_PLACE_SELF:
        dst.align_self = src.align_self;
        dst.rareMut().justify_self = sr.justify_self;
        dst.rareMut().has_justify_self = sr.has_justify_self;
        break;
    case DONG_PROP_FLEX:
        dst.flex_grow = src.flex_grow;
        dst.flex_shrink = src.flex_shrink;
        dst.flex_basis = src.flex_basis;
        break;
    case DONG_PROP_FLEX_GROW: dst.flex_grow = src.flex_grow; break;
    case DONG_PROP_FLEX_SHRINK: dst.flex_shrink = src.flex_shrink; break;
    case DONG_PROP_FLEX_BASIS: dst.flex_basis = src.flex_basis; break;
    case DONG_PROP_ORDER: dst.rareMut().order = sr.order; break;
    case DONG_PROP_GAP:
    case DONG_PROP_GRID_GAP:
        dst.row_gap = src.row_gap;
        dst.column_gap = src.column_gap;
        break;
    case DONG_PROP_ROW_GAP: dst.row_gap = src.row_gap; break;
    case DONG_PROP_COLUMN_GAP: dst.column_gap = src.column_gap; break;
    case DONG_PROP_LIST_STYLE:
        dst.rareMut().list_style_type = sr.list_style_type;
        dst.rareMut().list_style_position = sr.list_style_position;
        break;
    case DONG_PROP_LIST_STYLE_TYPE: dst.rareMut().list_style_type = sr.list_style_type; break;
    case DONG_PROP_LIST_STYLE_POSITION: dst.rareMut().list_style_position = sr.list_style_position; break;
    case DONG_PROP_ACCENT_COLOR:
        dst.rareMut().accent_color = sr.accent_color;
        dst.rareMut().has_accent_color = sr.has_accent_color;
        break;
    case DONG_PROP_APPEARANCE:
    case DONG_PROP_WEBKIT_APPEARANCE: dst.rareMut().appearance = sr.appearance; break;
    case DONG_PROP_RESIZE: dst.rareMut().resize = sr.resize; break;
    case DONG_PROP_WILL_CHANGE: dst.rareMut().will_change = sr.will_change; break;
    case DONG_PROP_CONTAIN: dst.rareMut().contain = sr.contain; break;
    case DONG_PROP_CONTENT_VISIBILITY: dst.rareMut().content_visibility = sr.content_visibility; break;
    case DONG_PROP_CONTAINER_TYPE: dst.rareMut().container_type = sr.container_type; break;
    case DONG_PROP_CONTAINER_NAME:
    case DONG_PROP_CONTAINER: dst.rareMut().container_name = sr.container_name; break;
    case DONG_PROP_SCROLL_SNAP_TYPE: dst.rareMut().scroll_snap_type = sr.scroll_snap_type; break;
    case DONG_PROP_SCROLL_SNAP_ALIGN: dst.rareMut().scroll_snap_align = sr.scroll_snap_align; break;
    case DONG_PROP_SCROLL_SNAP_STOP: dst.rareMut().scroll_snap_stop = sr.scroll_snap_stop; break;
    case DONG_PROP_BORDER_COLLAPSE: dst.rareMut().border_collapse = sr.border_collapse; break;
    case DONG_PROP_COLOR_SCHEME: dst.rareMut().color_scheme = sr.color_scheme; break;
    case DONG_PROP_BORDER_SPACING:
        dst.rareMut().border_spacing_x = sr.border_spacing_x;
        dst.rareMut().border_spacing_y = sr.border_spacing_y;
        break;
    case DONG_PROP_TABLE_LAYOUT: dst.rareMut().table_layout = sr.table_layout; break;
    case DONG_PROP_CAPTION_SIDE: dst.rareMut().caption_side = sr.caption_side; break;
    case DONG_PROP_TRANSFORM: {
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) {
            StyleRareData& dr = dst.rareMut();
            for (int k = 0; k < 6; ++k) dr.transform_matrix[k] = sr.transform_matrix[k];
            dr.transform_e_pct[0] = sr.transform_e_pct[0];
            dr.transform_e_pct[1] = sr.transform_e_pct[1];
            dr.transform_f_pct[0] = sr.transform_f_pct[0];
            dr.transform_f_pct[1] = sr.transform_f_pct[1];
            dr.has_transform_matrix = sr.has_transform_matrix;
            dr.transform_tx = sr.transform_tx;
            dr.transform_ty = sr.transform_ty;
            dr.transform_tx_pct = sr.transform_tx_pct;
            dr.transform_ty_pct = sr.transform_ty_pct;
            dr.transform_sx = sr.transform_sx;
            dr.transform_sy = sr.transform_sy;
            dr.transform_rotate = sr.transform_rotate;
            dr.transform_skew_x = sr.transform_skew_x;
            dr.transform_skew_y = sr.transform_skew_y;
        }
        break;
    }
    case DONG_PROP_TRANSFORM_ORIGIN: {
        StyleRareData& dr = dst.rareMut();
        dr.transform_origin_x = sr.transform_origin_x;
        dr.transform_origin_y = sr.transform_origin_y;
        dr.transform_origin_x_pct = sr.transform_origin_x_pct;
        dr.transform_origin_y_pct = sr.transform_origin_y_pct;
        break;
    }
    case DONG_PROP_TRANSFORM_STYLE: dst.rareMut().transform_style = sr.transform_style; break;
    case DONG_PROP_PERSPECTIVE: dst.rareMut().perspective = sr.perspective; break;
    case DONG_PROP_PERSPECTIVE_ORIGIN:
        dst.rareMut().perspective_origin_x = sr.perspective_origin_x;
        dst.rareMut().perspective_origin_y = sr.perspective_origin_y;
        break;
    case DONG_PROP_BACKFACE_VISIBILITY: dst.rareMut().backface_visibility = sr.backface_visibility; break;
    case DONG_PROP_TRANSITION:
    case DONG_PROP_TRANSITION_PROPERTY:
    case DONG_PROP_TRANSITION_DURATION:
    case DONG_PROP_TRANSITION_TIMING_FUNCTION:
    case DONG_PROP_TRANSITION_DELAY:
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) {
            dst.rareMut().transition_spec = sr.transition_spec;
            dst.rareMut().transitions = sr.transitions;
        }
        break;
    case DONG_PROP_ANIMATION:
    case DONG_PROP_ANIMATION_NAME:
    case DONG_PROP_ANIMATION_DURATION:
    case DONG_PROP_ANIMATION_TIMING_FUNCTION:
    case DONG_PROP_ANIMATION_DELAY:
    case DONG_PROP_ANIMATION_ITERATION_COUNT:
    case DONG_PROP_ANIMATION_DIRECTION:
    case DONG_PROP_ANIMATION_FILL_MODE:
    case DONG_PROP_ANIMATION_PLAY_STATE:
        if (!src.hasDefaultRare() || !dst.hasDefaultRare()) {
            dst.rareMut().animation_spec = sr.animation_spec;
            dst.rareMut().animations = sr.animations;
        }
        break;
    case DONG_PROP_CLIP_PATH: dst.rareMut().clip_path = sr.clip_path; break;
    case DONG_PROP_POINTER_EVENTS: dst.pointer_events = src.pointer_events; break;
    case DONG_PROP_USER_SELECT: dst.user_select = src.user_select; break;
    case DONG_PROP_TOUCH_ACTION: dst.rareMut().touch_action = sr.touch_action; break;
    case DONG_PROP_CARET_COLOR:
        dst.rareMut().caret_color = sr.caret_color;
        dst.rareMut().has_caret_color = sr.has_caret_color;
        break;
    case DONG_PROP_FLOAT: dst.rareMut().css_float = sr.css_float; break;
    case DONG_PROP_CLEAR: dst.rareMut().css_clear = sr.css_clear; break;
    case DONG_PROP_ISOLATION:
        dst.flags = static_cast<uint16_t>((dst.flags & ~kStyleFlagIsolation) | (src.flags & kStyleFlagIsolation));
        break;
    case DONG_PROP_COUNTER_RESET: dst.rareMut().counter_reset = sr.counter_reset; break;
    case DONG_PROP_COUNTER_INCREMENT: dst.rareMut().counter_increment = sr.counter_increment; break;
    case DONG_PROP_QUOTES: dst.rareMut().quotes_atom = sr.quotes_atom; break;
    case DONG_PROP_CONTENT: dst.rareMut().content_atom = sr.content_atom; break;
    default:
        break;
    }
}

void applyGlobalKeyword(DongPropertyId prop_id,
                        uint16_t keyword_val,
                        ComputedStyleCore& style,
                        const StyleResolveContext* ctx) {
    static const ComputedStyleCore kInitialStyle{};
    const ComputedStyleCore* src = &kInitialStyle;
    if (keyword_val == 1u) {
        // inherit
        src = (ctx && ctx->parent_style) ? ctx->parent_style : &kInitialStyle;
    } else if (keyword_val == 2u) {
        // unset: inherit for inherited properties, initial for non-inherited properties
        if (isInheritedProperty(prop_id)) {
            src = (ctx && ctx->parent_style) ? ctx->parent_style : &kInitialStyle;
        } else {
            src = &kInitialStyle;
        }
    } else if (keyword_val == 3u) {
        // revert: revert to UA + inherited baseline if provided, else unset
        if (ctx && ctx->ua_style) {
            src = ctx->ua_style;
        } else if (isInheritedProperty(prop_id) && ctx && ctx->parent_style) {
            src = ctx->parent_style;
        } else {
            src = &kInitialStyle;
        }
    }
    copyPropertyFromStyle(prop_id, *src, style);
}

DongAtomId parseNavTargetAtom(std::string_view raw, AtomTable& atoms) {
    raw = css_detail::trimSpace(raw);
    if (raw.empty() || css_detail::eqIgnoreCase(raw, "auto") || css_detail::eqIgnoreCase(raw, "none")) {
        return DONG_ATOM_INVALID;
    }
    std::vector<std::string_view> toks;
    css_detail::splitWhitespace(raw, toks);
    if (toks.empty()) return DONG_ATOM_INVALID;
    std::string cleaned = css_detail::stripCssQuotes(toks[0]);
    if (cleaned.empty() || css_detail::eqIgnoreCase(cleaned, "auto")) return DONG_ATOM_INVALID;
    return atoms.intern(cleaned);
}

void applyDeclarationInternal(const CSSDeclaration& decl,
                              std::string_view string_arena,
                              AtomTable& atoms,
                              ComputedStyleCore& style,
                              const StyleResolveContext* ctx,
                              int var_depth) {
    if (decl.value_kind == DeclValueKind::GlobalKeyword) {
        applyGlobalKeyword(decl.prop_id, decl.v.enum_val, style, ctx);
        return;
    }

    const std::string_view raw =
        (decl.value_kind == DeclValueKind::RawString &&
         decl.raw_offset <= string_arena.size() &&
         decl.v.raw_len <= string_arena.size() - decl.raw_offset)
            ? string_arena.substr(decl.raw_offset, decl.v.raw_len)
            : std::string_view{};

    // Handle raw global keywords (e.g. from dynamic raw value mutations or var() expansion).
    if (decl.value_kind == DeclValueKind::RawString && !raw.empty()) {
        const std::string_view tr = css_detail::trimSpace(raw);
        if (css_detail::eqIgnoreCase(tr, "initial")) {
            applyGlobalKeyword(decl.prop_id, 0u, style, ctx);
            return;
        }
        if (css_detail::eqIgnoreCase(tr, "inherit")) {
            applyGlobalKeyword(decl.prop_id, 1u, style, ctx);
            return;
        }
        if (css_detail::eqIgnoreCase(tr, "unset")) {
            applyGlobalKeyword(decl.prop_id, 2u, style, ctx);
            return;
        }
        if (css_detail::eqIgnoreCase(tr, "revert")) {
            applyGlobalKeyword(decl.prop_id, 3u, style, ctx);
            return;
        }
    }

    // Resolve CSS custom properties `var(--name[, fallback])`.
    if (decl.value_kind == DeclValueKind::RawString && var_depth < 6 &&
        raw.size() >= 6 &&
        (raw.find("var(") != std::string_view::npos || raw.find("VAR(") != std::string_view::npos ||
         raw.find("Var(") != std::string_view::npos)) {
        static const std::unordered_map<std::string, std::string> kEmptyVars;
        const auto& vars = (ctx && ctx->custom_props) ? *ctx->custom_props : kEmptyVars;
        std::string expanded;
        if (css_detail::substituteCssVars(raw, vars, expanded)) {
            const std::string_view exp_sv = css_detail::trimSpace(expanded);
            if (!exp_sv.empty()) {
                CSSDeclaration sub{};
                sub.prop_id = decl.prop_id;
                sub.flags = decl.flags;
                std::string tmp_arena;
                if (css_detail::eqIgnoreCase(exp_sv, "initial")) {
                    sub.value_kind = DeclValueKind::GlobalKeyword;
                    sub.v.enum_val = 0;
                } else if (css_detail::eqIgnoreCase(exp_sv, "inherit")) {
                    sub.value_kind = DeclValueKind::GlobalKeyword;
                    sub.v.enum_val = 1;
                } else if (css_detail::eqIgnoreCase(exp_sv, "unset")) {
                    sub.value_kind = DeclValueKind::GlobalKeyword;
                    sub.v.enum_val = 2;
                } else if (css_detail::eqIgnoreCase(exp_sv, "revert")) {
                    sub.value_kind = DeclValueKind::GlobalKeyword;
                    sub.v.enum_val = 3;
                } else if (uint16_t ev = 0; parseEnumKeyword(decl.prop_id, exp_sv, &ev)) {
                    sub.value_kind = DeclValueKind::Enum;
                    sub.v.enum_val = ev;
                } else if (StyleColor c; css_detail::isColorProperty(decl.prop_id) && parseColorRgba8(exp_sv, &c)) {
                    sub.value_kind = DeclValueKind::ColorRgba8;
                    sub.v.rgba8 = c.rgba8;
                } else if (CompactLength l; css_detail::isLengthProperty(decl.prop_id) && parseCompactLength(exp_sv, &l)) {
                    sub.value_kind = DeclValueKind::Length;
                    sub.v.compact_len = l.bits;
                } else if (decl.prop_id == DONG_PROP_OPACITY || decl.prop_id == DONG_PROP_FLEX_GROW ||
                           decl.prop_id == DONG_PROP_FLEX_SHRINK || decl.prop_id == DONG_PROP_ASPECT_RATIO) {
                    float fv = 0.0f;
                    std::string_view rest;
                    if (css_detail::parseFloatExact(exp_sv, &fv, &rest) && css_detail::trimSpace(rest).empty()) {
                        sub.value_kind = DeclValueKind::Float;
                        sub.v.f32 = fv;
                    } else {
                        sub.value_kind = DeclValueKind::RawString;
                        sub.raw_offset = 0;
                        sub.v.raw_len = static_cast<uint32_t>(exp_sv.size());
                        tmp_arena.assign(exp_sv);
                    }
                } else if (decl.prop_id == DONG_PROP_Z_INDEX || decl.prop_id == DONG_PROP_ORDER ||
                           decl.prop_id == DONG_PROP_WEBKIT_LINE_CLAMP) {
                    int32_t iv = 0;
                    if (css_detail::parseIntExact(exp_sv, &iv)) {
                        sub.value_kind = DeclValueKind::Int;
                        sub.v.i32 = iv;
                    } else {
                        sub.value_kind = DeclValueKind::RawString;
                        sub.raw_offset = 0;
                        sub.v.raw_len = static_cast<uint32_t>(exp_sv.size());
                        tmp_arena.assign(exp_sv);
                    }
                } else {
                    sub.value_kind = DeclValueKind::RawString;
                    sub.raw_offset = 0;
                    sub.v.raw_len = static_cast<uint32_t>(exp_sv.size());
                    tmp_arena.assign(exp_sv);
                }
                applyDeclarationInternal(sub, tmp_arena, atoms, style, ctx, var_depth + 1);
                return;
            }
        }
    }

    // Evaluate CSS calc(...) expressions for any length property.
    if (decl.value_kind == DeclValueKind::RawString && css_detail::isLengthProperty(decl.prop_id) &&
        raw.size() >= 7 && css_detail::startsWithCI(css_detail::trimSpace(raw), "calc(")) {
        CompactLength cl{};
        const float fs = (decl.prop_id == DONG_PROP_FONT_SIZE && ctx) ? ctx->parent_font_size : style.font_size;
        if (css_detail::tryEvalCalcToLength(raw, decl.prop_id, fs, ctx, &cl)) {
            CSSDeclaration sub{};
            sub.prop_id = decl.prop_id;
            sub.flags = decl.flags;
            sub.value_kind = DeclValueKind::Length;
            sub.v.compact_len = cl.bits;
            applyDeclarationInternal(sub, {}, atoms, style, ctx, var_depth + 1);
            return;
        }
    }

    const CompactLength len{decl.value_kind == DeclValueKind::Length ? decl.v.compact_len : 0u};
    const StyleColor col{decl.value_kind == DeclValueKind::ColorRgba8 ? decl.v.rgba8 : 0u};
    const int is_side = inlineStartSide(style.direction);
    const int ie_side = inlineEndSide(style.direction);

    auto applyRadiusCorner = [&](int corner, CompactLength l) {
        if (l.isPercent()) {
            style.setBorderRadiusPercent(corner, l.value());
        } else if (l.isPx() || l.unit() == LengthUnit::Em || l.unit() == LengthUnit::Rem ||
                   l.unit() == LengthUnit::Vw || l.unit() == LengthUnit::Vh ||
                   l.unit() == LengthUnit::Vmin || l.unit() == LengthUnit::Vmax) {
            style.setBorderRadiusPx(
                corner, std::max(0.0f, css_detail::resolveLengthPxCtx(l, style.font_size, ctx)));
        }
    };

    auto applyBorderSideShorthand = [&](int single_side, std::string_view sv) {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(sv, parts);
        if (parts.empty()) return;

        bool has_w = false, has_st = false, has_col = false;
        float w_px = 0.0f;
        uint8_t bstyle = DONG_BORDER_STYLE_NONE;
        StyleColor bcol = style.color;

        for (std::string_view p : parts) {
            uint8_t st = 0;
            float wp = 0.0f;
            StyleColor c{};
            if (!has_st && css_detail::parseBorderStyleKeyword(p, &st)) {
                bstyle = st;
                has_st = true;
            } else if (!has_w && css_detail::parseBorderWidthToken(p, style.font_size, ctx, &wp)) {
                w_px = wp;
                has_w = true;
            } else if (!has_col && parseColorRgba8(p, &c)) {
                bcol = c;
                has_col = true;
            } else if (!has_col && css_detail::eqIgnoreCase(p, "currentcolor")) {
                bcol = style.color;
                has_col = true;
            }
        }

        if (!has_w && has_st && bstyle != DONG_BORDER_STYLE_NONE && bstyle != DONG_BORDER_STYLE_HIDDEN) {
            w_px = 3.0f;
        }
        if (has_w && w_px == 0.0f && !has_st) {
            bstyle = DONG_BORDER_STYLE_NONE;
        }

        if (single_side < 0) {
            for (int s = 0; s < 4; ++s) {
                style.setBorderWidthPx(s, w_px);
                style.setBorderStyle(s, bstyle);
            }
            if (has_col) {
                style.border_color = bcol;
                if (!style.hasDefaultRare()) {
                    style.rareMut().has_border_side_color = 0;
                }
            }
        } else {
            style.setBorderWidthPx(single_side, w_px);
            style.setBorderStyle(single_side, bstyle);
            if (has_col) {
                StyleRareData& r = style.rareMut();
                r.border_side_color[single_side] = bcol;
                r.has_border_side_color |= static_cast<uint8_t>(1u << single_side);
            }
        }
    };

    auto setSideBorderColor = [&](int side, StyleColor side_col) {
        StyleRareData& r = style.rareMut();
        r.border_side_color[side] = side_col;
        r.has_border_side_color |= static_cast<uint8_t>(1u << side);
    };

    switch (decl.prop_id) {
    case DONG_PROP_DISPLAY:
        if (decl.value_kind == DeclValueKind::Enum) style.display = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_POSITION:
        if (decl.value_kind == DeclValueKind::Enum) style.position = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BOX_SIZING:
        if (decl.value_kind == DeclValueKind::Enum) style.box_sizing = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_ISOLATION:
        if (decl.value_kind == DeclValueKind::Enum) {
            if (decl.v.enum_val == DONG_ISOLATION_ISOLATE) style.flags |= kStyleFlagIsolation;
            else style.flags = static_cast<uint16_t>(style.flags & ~kStyleFlagIsolation);
        }
        break;
    case DONG_PROP_FLOAT:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().css_float = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_CLEAR:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().css_clear = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) style.width = len;
        break;
    case DONG_PROP_HEIGHT:
        if (decl.value_kind == DeclValueKind::Length) style.height = len;
        break;
    case DONG_PROP_MIN_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) style.rareMut().min_width = len;
        break;
    case DONG_PROP_MAX_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) style.rareMut().max_width = len;
        break;
    case DONG_PROP_MIN_HEIGHT:
        if (decl.value_kind == DeclValueKind::Length) style.rareMut().min_height = len;
        break;
    case DONG_PROP_MAX_HEIGHT:
        if (decl.value_kind == DeclValueKind::Length) style.rareMut().max_height = len;
        break;
    case DONG_PROP_MARGIN_TOP:
    case DONG_PROP_MARGIN_BLOCK_START:
        if (decl.value_kind == DeclValueKind::Length) style.margin[0] = len;
        break;
    case DONG_PROP_MARGIN_RIGHT:
        if (decl.value_kind == DeclValueKind::Length) style.margin[1] = len;
        break;
    case DONG_PROP_MARGIN_BOTTOM:
    case DONG_PROP_MARGIN_BLOCK_END:
        if (decl.value_kind == DeclValueKind::Length) style.margin[2] = len;
        break;
    case DONG_PROP_MARGIN_LEFT:
        if (decl.value_kind == DeclValueKind::Length) style.margin[3] = len;
        break;
    case DONG_PROP_MARGIN_INLINE_START:
        if (decl.value_kind == DeclValueKind::Length) style.margin[is_side] = len;
        break;
    case DONG_PROP_MARGIN_INLINE_END:
        if (decl.value_kind == DeclValueKind::Length) style.margin[ie_side] = len;
        break;
    case DONG_PROP_PADDING_TOP:
    case DONG_PROP_PADDING_BLOCK_START:
        if (decl.value_kind == DeclValueKind::Length) style.padding[0] = len;
        break;
    case DONG_PROP_PADDING_RIGHT:
        if (decl.value_kind == DeclValueKind::Length) style.padding[1] = len;
        break;
    case DONG_PROP_PADDING_BOTTOM:
    case DONG_PROP_PADDING_BLOCK_END:
        if (decl.value_kind == DeclValueKind::Length) style.padding[2] = len;
        break;
    case DONG_PROP_PADDING_LEFT:
        if (decl.value_kind == DeclValueKind::Length) style.padding[3] = len;
        break;
    case DONG_PROP_PADDING_INLINE_START:
        if (decl.value_kind == DeclValueKind::Length) style.padding[is_side] = len;
        break;
    case DONG_PROP_PADDING_INLINE_END:
        if (decl.value_kind == DeclValueKind::Length) style.padding[ie_side] = len;
        break;
    case DONG_PROP_MARGIN:
    case DONG_PROP_PADDING: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (parts.empty()) break;
        CompactLength v[4]{};
        bool ok = true;
        for (size_t i = 0; i < std::min<size_t>(parts.size(), 4); ++i) {
            if (!css_detail::parseLengthOrCalc(parts[i], decl.prop_id, style.font_size, ctx, &v[i])) {
                ok = false;
                break;
            }
        }
        if (!ok) break;
        CompactLength* dst = (decl.prop_id == DONG_PROP_MARGIN) ? style.margin : style.padding;
        if (parts.size() == 1) { dst[0] = dst[1] = dst[2] = dst[3] = v[0]; }
        else if (parts.size() == 2) { dst[0] = dst[2] = v[0]; dst[1] = dst[3] = v[1]; }
        else if (parts.size() == 3) { dst[0] = v[0]; dst[1] = dst[3] = v[1]; dst[2] = v[2]; }
        else { dst[0] = v[0]; dst[1] = v[1]; dst[2] = v[2]; dst[3] = v[3]; }
        break;
    }
    case DONG_PROP_MARGIN_INLINE:
    case DONG_PROP_PADDING_INLINE: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (parts.empty()) break;
        CompactLength v0{}, v1{};
        if (!css_detail::parseLengthOrCalc(parts[0], decl.prop_id, style.font_size, ctx, &v0)) break;
        v1 = (parts.size() >= 2 && css_detail::parseLengthOrCalc(parts[1], decl.prop_id, style.font_size, ctx, &v1))
                 ? v1 : v0;
        CompactLength* dst = (decl.prop_id == DONG_PROP_MARGIN_INLINE) ? style.margin : style.padding;
        dst[is_side] = v0;
        dst[ie_side] = v1;
        break;
    }
    case DONG_PROP_MARGIN_BLOCK:
    case DONG_PROP_PADDING_BLOCK: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (parts.empty()) break;
        CompactLength v0{}, v1{};
        if (!css_detail::parseLengthOrCalc(parts[0], decl.prop_id, style.font_size, ctx, &v0)) break;
        v1 = (parts.size() >= 2 && css_detail::parseLengthOrCalc(parts[1], decl.prop_id, style.font_size, ctx, &v1))
                 ? v1 : v0;
        CompactLength* dst = (decl.prop_id == DONG_PROP_MARGIN_BLOCK) ? style.margin : style.padding;
        dst[0] = v0;
        dst[2] = v1;
        break;
    }
    case DONG_PROP_TOP: if (decl.value_kind == DeclValueKind::Length) style.rareMut().inset[0] = len; break;
    case DONG_PROP_RIGHT: if (decl.value_kind == DeclValueKind::Length) style.rareMut().inset[1] = len; break;
    case DONG_PROP_BOTTOM: if (decl.value_kind == DeclValueKind::Length) style.rareMut().inset[2] = len; break;
    case DONG_PROP_LEFT: if (decl.value_kind == DeclValueKind::Length) style.rareMut().inset[3] = len; break;
    case DONG_PROP_INSET:
        if (decl.value_kind == DeclValueKind::Length) {
            StyleRareData& r = style.rareMut();
            r.inset[0] = r.inset[1] = r.inset[2] = r.inset[3] = len;
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            if (!parts.empty()) {
                static constexpr DongPropertyId kInsetAxis[4] = {
                    DONG_PROP_TOP, DONG_PROP_RIGHT, DONG_PROP_BOTTOM, DONG_PROP_LEFT};
                CompactLength v[4]{};
                bool ok = true;
                for (size_t i = 0; i < std::min<size_t>(parts.size(), 4); ++i) {
                    const DongPropertyId ap = (parts.size() == 2 && i == 1) ? DONG_PROP_LEFT : kInsetAxis[i];
                    if (!css_detail::parseLengthOrCalc(parts[i], ap, style.font_size, ctx, &v[i])) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    StyleRareData& r = style.rareMut();
                    if (parts.size() == 1) { r.inset[0] = r.inset[1] = r.inset[2] = r.inset[3] = v[0]; }
                    else if (parts.size() == 2) { r.inset[0] = r.inset[2] = v[0]; r.inset[1] = r.inset[3] = v[1]; }
                    else if (parts.size() == 3) { r.inset[0] = v[0]; r.inset[1] = r.inset[3] = v[1]; r.inset[2] = v[2]; }
                    else { r.inset[0] = v[0]; r.inset[1] = v[1]; r.inset[2] = v[2]; r.inset[3] = v[3]; }
                }
            }
        }
        break;
    case DONG_PROP_Z_INDEX:
        if (decl.value_kind == DeclValueKind::Int) style.z_index = decl.v.i32;
        else if (css_detail::eqIgnoreCase(raw, "auto")) style.z_index = ComputedStyleCore::kZIndexAuto;
        break;
    case DONG_PROP_ORDER:
        if (decl.value_kind == DeclValueKind::Int) style.rareMut().order = decl.v.i32;
        break;
    case DONG_PROP_ASPECT_RATIO:
        if (decl.value_kind == DeclValueKind::Float) style.rareMut().aspect_ratio = decl.v.f32;
        else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "auto")) {
            if (!style.hasDefaultRare()) style.rareMut().aspect_ratio = 0.0f;
        }
        break;
    case DONG_PROP_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) style.color = col;
        else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "currentcolor") && ctx && ctx->parent_style) {
            style.color = ctx->parent_style->color;
        }
        break;
    case DONG_PROP_CARET_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) {
            StyleRareData& r = style.rareMut();
            r.caret_color = col;
            r.has_caret_color = 1u;
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "auto")) {
            if (!style.hasDefaultRare()) style.rareMut().has_caret_color = 0u;
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "currentcolor")) {
            StyleRareData& r = style.rareMut();
            r.caret_color = style.color;
            r.has_caret_color = 1u;
        }
        break;
    case DONG_PROP_ACCENT_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) {
            StyleRareData& r = style.rareMut();
            r.accent_color = col;
            r.has_accent_color = 1u;
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "auto")) {
            if (!style.hasDefaultRare()) style.rareMut().has_accent_color = 0u;
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "currentcolor")) {
            StyleRareData& r = style.rareMut();
            r.accent_color = style.color;
            r.has_accent_color = 1u;
        }
        break;
    case DONG_PROP_APPEARANCE:
    case DONG_PROP_WEBKIT_APPEARANCE:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().appearance = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_COLOR_SCHEME:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().color_scheme = static_cast<uint8_t>(decl.v.enum_val);
        } else if (!raw.empty()) {
            uint16_t ev = 0;
            if (parseEnumKeyword(DONG_PROP_COLOR_SCHEME, raw, &ev)) {
                style.rareMut().color_scheme = static_cast<uint8_t>(ev);
            }
        }
        break;
    case DONG_PROP_RESIZE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().resize = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TOUCH_ACTION:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().touch_action = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BACKGROUND_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) style.background_color = col;
        else if (css_detail::eqIgnoreCase(raw, "currentcolor")) style.background_color = style.color;
        break;
    case DONG_PROP_BACKGROUND: {
        if (raw.empty()) break;
        const std::string_view t = css_detail::trimSpace(raw);
        if (css_detail::eqIgnoreCase(t, "none") || css_detail::eqIgnoreCase(t, "transparent")) {
            style.background_color = StyleColor::transparent();
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                r.background_image = DONG_ATOM_INVALID;
                r.gradient_kind = GradientKind::None;
                r.gradient_stops.clear();
                r.extra_bg_gradients.clear();
            }
            break;
        }
        StyleColor solid_col{};
        if (parseColorRgba8(t, &solid_col)) {
            style.background_color = solid_col;
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                r.background_image = DONG_ATOM_INVALID;
                r.gradient_kind = GradientKind::None;
                r.gradient_stops.clear();
                r.extra_bg_gradients.clear();
            }
            break;
        }
        style.background_color = StyleColor::transparent();
        bool found_grad = false;
        bool found_url = false;
        if (!style.hasDefaultRare()) {
            style.rareMut().extra_bg_gradients.clear();
        }
        std::vector<std::string_view> layers;
        css_detail::splitTopLevelComma(t, layers);
        for (std::string_view layer : layers) {
            std::vector<std::string_view> toks;
            css_detail::splitWhitespace(layer, toks);
            for (std::string_view tok : toks) {
                if (css_detail::startsWithCI(tok, "linear-gradient(") ||
                    css_detail::startsWithCI(tok, "repeating-linear-gradient(") ||
                    css_detail::startsWithCI(tok, "radial-gradient(") ||
                    css_detail::startsWithCI(tok, "repeating-radial-gradient(") ||
                    css_detail::startsWithCI(tok, "conic-gradient(") ||
                    css_detail::startsWithCI(tok, "repeating-conic-gradient(")) {
                    GradientKind gk = GradientKind::None;
                    uint8_t grep = 0;
                    float gang = 180.0f, gcx = 0.5f, gcy = 0.5f, grx = 0.5f, gry = 0.5f;
                    std::vector<GradientStopRecord> gstops;
                    if (css_detail::parseSingleGradientFunction(tok, gk, grep, gang, gcx, gcy, grx, gry, gstops)) {
                        StyleRareData& r = style.rareMut();
                        if (!found_grad) {
                            r.gradient_kind = gk;
                            r.gradient_repeating = grep;
                            r.gradient_angle_deg = gang;
                            r.gradient_cx = gcx;
                            r.gradient_cy = gcy;
                            r.gradient_rx = grx;
                            r.gradient_ry = gry;
                            r.gradient_stops = std::move(gstops);
                            if (!found_url) r.background_image = DONG_ATOM_INVALID;
                            found_grad = true;
                        } else {
                            BgGradientLayerV2 extra{};
                            extra.stops = std::move(gstops);
                            extra.kind = gk;
                            extra.repeating = grep;
                            extra.angle_deg = gang;
                            extra.cx = gcx;
                            extra.cy = gcy;
                            extra.rx = grx;
                            extra.ry = gry;
                            r.extra_bg_gradients.push_back(std::move(extra));
                        }
                    }
                } else if (!found_url && css_detail::startsWithCI(tok, "url(")) {
                    StyleRareData& r = style.rareMut();
                    r.background_image = atoms.intern(tok);
                    if (!found_grad) {
                        r.gradient_kind = GradientKind::None;
                        r.gradient_stops.clear();
                    }
                    found_url = true;
                } else if (StyleColor c{}; parseColorRgba8(tok, &c)) {
                    style.background_color = c;
                } else if (uint16_t ev = 0; parseEnumKeyword(DONG_PROP_BACKGROUND_REPEAT, tok, &ev)) {
                    style.rareMut().background_repeat = static_cast<uint8_t>(ev);
                } else if (css_detail::eqIgnoreCase(tok, "cover") || css_detail::eqIgnoreCase(tok, "contain")) {
                    style.rareMut().background_size = atoms.internAsciiLower(tok);
                } else if (const size_t sl = tok.find('/'); sl != std::string_view::npos && sl + 1 < tok.size()) {
                    const std::string_view sz = css_detail::trimSpace(tok.substr(sl + 1));
                    if (!sz.empty()) style.rareMut().background_size = atoms.intern(sz);
                }
            }
        }
        if (!found_grad && !found_url && !style.hasDefaultRare()) {
            StyleRareData& r = style.rareMut();
            r.background_image = DONG_ATOM_INVALID;
            r.gradient_kind = GradientKind::None;
            r.gradient_stops.clear();
            r.extra_bg_gradients.clear();
        }
        break;
    }
    case DONG_PROP_BACKGROUND_IMAGE: {
        if (raw.empty()) break;
        const std::string_view t = css_detail::trimSpace(raw);
        if (css_detail::eqIgnoreCase(t, "none")) {
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                r.background_image = DONG_ATOM_INVALID;
                r.gradient_kind = GradientKind::None;
                r.gradient_stops.clear();
                r.extra_bg_gradients.clear();
            }
        } else {
            std::vector<std::string_view> layers;
            css_detail::splitTopLevelComma(t, layers);
            StyleRareData& r = style.rareMut();
            r.background_image = DONG_ATOM_INVALID;
            r.gradient_kind = GradientKind::None;
            r.gradient_stops.clear();
            r.extra_bg_gradients.clear();
            bool has_primary_grad = false;
            for (std::string_view layer : layers) {
                layer = css_detail::trimSpace(layer);
                if (layer.empty() || css_detail::eqIgnoreCase(layer, "none")) continue;
                GradientKind gk = GradientKind::None;
                uint8_t grep = 0;
                float gang = 180.0f, gcx = 0.5f, gcy = 0.5f, grx = 0.5f, gry = 0.5f;
                std::vector<GradientStopRecord> gstops;
                if (css_detail::parseSingleGradientFunction(layer, gk, grep, gang, gcx, gcy, grx, gry, gstops)) {
                    if (!has_primary_grad) {
                        r.gradient_kind = gk;
                        r.gradient_repeating = grep;
                        r.gradient_angle_deg = gang;
                        r.gradient_cx = gcx;
                        r.gradient_cy = gcy;
                        r.gradient_rx = grx;
                        r.gradient_ry = gry;
                        r.gradient_stops = std::move(gstops);
                        has_primary_grad = true;
                    } else {
                        BgGradientLayerV2 extra{};
                        extra.stops = std::move(gstops);
                        extra.kind = gk;
                        extra.repeating = grep;
                        extra.angle_deg = gang;
                        extra.cx = gcx;
                        extra.cy = gcy;
                        extra.rx = grx;
                        extra.ry = gry;
                        r.extra_bg_gradients.push_back(std::move(extra));
                    }
                } else if (r.background_image == DONG_ATOM_INVALID && css_detail::startsWithCI(layer, "url(")) {
                    r.background_image = atoms.intern(layer);
                } else if (r.background_image == DONG_ATOM_INVALID && !has_primary_grad) {
                    r.background_image = atoms.intern(layer);
                }
            }
        }
        break;
    }
    case DONG_PROP_BACKGROUND_SIZE:
        if (!raw.empty()) style.rareMut().background_size = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_BACKGROUND_REPEAT:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().background_repeat = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BACKGROUND_ATTACHMENT:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().background_attachment = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BACKGROUND_CLIP:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().background_clip = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BACKGROUND_ORIGIN:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().background_origin = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BACKGROUND_POSITION: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (!parts.empty()) {
            float px = 0.5f, py = 0.5f;
            if (css_detail::parsePosKeywordOrPct(parts[0], false, &px)) {
                style.rareMut().background_pos_x = px * 100.0f;
            }
            if (parts.size() >= 2 && css_detail::parsePosKeywordOrPct(parts[1], true, &py)) {
                style.rareMut().background_pos_y = py * 100.0f;
            } else if (parts.size() == 1 && css_detail::parsePosKeywordOrPct(parts[0], true, &py)) {
                style.rareMut().background_pos_y = py * 100.0f;
            }
        }
        break;
    }
    case DONG_PROP_OBJECT_FIT:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().object_fit = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_OBJECT_POSITION:
        if (!raw.empty()) {
            css_detail::parseObjectPositionValue(raw, style.font_size, ctx, style.rareMut());
        }
        break;
    case DONG_PROP_IMAGE_RENDERING:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().image_rendering = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BORDER_IMAGE:
        if (!raw.empty()) {
            css_detail::parseBorderImageShorthand(raw, atoms, style.font_size, ctx, style.rareMut());
        }
        break;
    case DONG_PROP_BORDER_IMAGE_SOURCE:
        if (!raw.empty()) {
            const std::string_view t = css_detail::trimSpace(raw);
            if (css_detail::eqIgnoreCase(t, "none")) {
                if (!style.hasDefaultRare()) style.rareMut().border_image_source = DONG_ATOM_INVALID;
            } else {
                style.rareMut().border_image_source = atoms.intern(t);
            }
        }
        break;
    case DONG_PROP_BORDER_IMAGE_SLICE:
        if (!raw.empty()) {
            css_detail::parseBorderImageSliceValue(raw, style.rareMut(), true);
        }
        break;
    case DONG_PROP_BORDER_IMAGE_WIDTH:
        if (!raw.empty()) {
            css_detail::parseBorderImageWidthValue(raw, style.font_size, ctx, style.rareMut());
        }
        break;
    case DONG_PROP_BORDER_IMAGE_REPEAT:
        if (decl.value_kind == DeclValueKind::Enum) {
            StyleRareData& r = style.rareMut();
            r.border_image_repeat_h = static_cast<uint8_t>(decl.v.enum_val);
            r.border_image_repeat_v = static_cast<uint8_t>(decl.v.enum_val);
        } else if (!raw.empty()) {
            css_detail::parseBorderImageRepeatValue(raw, style.rareMut());
        }
        break;
    case DONG_PROP_BORDER_IMAGE_FILL:
        if (!raw.empty()) {
            const std::string_view t = css_detail::trimSpace(raw);
            const bool fill = css_detail::eqIgnoreCase(t, "fill") ||
                              css_detail::eqIgnoreCase(t, "true") || t == "1";
            style.rareMut().border_image_fill = fill ? 1u : 0u;
        }
        break;
    case DONG_PROP_NAV_UP:
        style.rareMut().nav_target[0] = parseNavTargetAtom(raw, atoms);
        break;
    case DONG_PROP_NAV_DOWN:
        style.rareMut().nav_target[1] = parseNavTargetAtom(raw, atoms);
        break;
    case DONG_PROP_NAV_LEFT:
        style.rareMut().nav_target[2] = parseNavTargetAtom(raw, atoms);
        break;
    case DONG_PROP_NAV_RIGHT:
        style.rareMut().nav_target[3] = parseNavTargetAtom(raw, atoms);
        break;
    case DONG_PROP_BOX_SHADOW: {
        const std::string_view t = css_detail::trimSpace(raw);
        if (t.empty()) break;
        if (css_detail::eqIgnoreCase(t, "none")) {
            if (!style.hasDefaultRare()) style.rareMut().box_shadows.clear();
            break;
        }
        std::vector<std::string_view> parts;
        css_detail::splitTopLevelComma(t, parts);
        std::vector<ShadowRecord> parsed;
        parsed.reserve(parts.size());
        const StyleColor fallback = style.color.isTransparent() ? StyleColor::black() : style.color;
        for (std::string_view p : parts) {
            ShadowRecord sr{};
            if (css_detail::parseShadowSingle(p, fallback, style.font_size, ctx, &sr)) {
                parsed.push_back(sr);
            }
        }
        if (!parsed.empty()) {
            style.rareMut().box_shadows = std::move(parsed);
        }
        break;
    }
    case DONG_PROP_TEXT_SHADOW: {
        const std::string_view t = css_detail::trimSpace(raw);
        if (t.empty()) break;
        if (css_detail::eqIgnoreCase(t, "none")) {
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                r.text_shadow = ShadowRecord{};
                r.text_shadows.clear();
            }
            break;
        }
        std::vector<std::string_view> parts;
        css_detail::splitTopLevelComma(t, parts);
        std::vector<ShadowRecord> parsed;
        parsed.reserve(parts.size());
        const StyleColor fallback = style.color.isTransparent() ? StyleColor::black() : style.color;
        for (std::string_view p : parts) {
            ShadowRecord sr{};
            if (css_detail::parseShadowSingle(p, fallback, style.font_size, ctx, &sr)) {
                parsed.push_back(sr);
            }
        }
        if (!parsed.empty()) {
            StyleRareData& r = style.rareMut();
            r.text_shadow = parsed.front();
            r.text_shadows = std::move(parsed);
        }
        break;
    }
    case DONG_PROP_TRANSFORM:
        if (!raw.empty()) {
            const std::string_view t = css_detail::trimSpace(raw);
            if (css_detail::eqIgnoreCase(t, "none")) {
                if (!style.hasDefaultRare()) {
                    css_detail::parseTransformValue(t, style.font_size, ctx, style.rareMut());
                }
            } else {
                css_detail::parseTransformValue(t, style.font_size, ctx, style.rareMut());
            }
        }
        break;
    case DONG_PROP_TRANSFORM_ORIGIN: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (!parts.empty()) {
            StyleRareData& r = style.rareMut();
            auto parseOriginAxis = [&](std::string_view tok, bool is_y, float& out_val, uint8_t& out_pct) -> bool {
                if (css_detail::eqIgnoreCase(tok, "center")) { out_val = 50.0f; out_pct = 1; return true; }
                if (!is_y && css_detail::eqIgnoreCase(tok, "left")) { out_val = 0.0f; out_pct = 1; return true; }
                if (!is_y && css_detail::eqIgnoreCase(tok, "right")) { out_val = 100.0f; out_pct = 1; return true; }
                if (is_y && css_detail::eqIgnoreCase(tok, "top")) { out_val = 0.0f; out_pct = 1; return true; }
                if (is_y && css_detail::eqIgnoreCase(tok, "bottom")) { out_val = 100.0f; out_pct = 1; return true; }
                CompactLength cl{};
                if (css_detail::parseLengthOrCalc(tok, is_y ? DONG_PROP_TOP : DONG_PROP_LEFT, style.font_size, ctx, &cl)) {
                    if (cl.isPercent()) {
                        out_val = cl.value();
                        out_pct = 1;
                    } else {
                        out_val = css_detail::resolveLengthPxCtx(cl, style.font_size, ctx);
                        out_pct = 0;
                    }
                    return true;
                }
                return false;
            };
            if (parts.size() == 1) {
                if (css_detail::eqIgnoreCase(parts[0], "top") || css_detail::eqIgnoreCase(parts[0], "bottom")) {
                    r.transform_origin_x = 50.0f;
                    r.transform_origin_x_pct = 1;
                    (void)parseOriginAxis(parts[0], true, r.transform_origin_y, r.transform_origin_y_pct);
                } else {
                    (void)parseOriginAxis(parts[0], false, r.transform_origin_x, r.transform_origin_x_pct);
                    r.transform_origin_y = 50.0f;
                    r.transform_origin_y_pct = 1;
                }
            } else {
                (void)parseOriginAxis(parts[0], false, r.transform_origin_x, r.transform_origin_x_pct);
                (void)parseOriginAxis(parts[1], true, r.transform_origin_y, r.transform_origin_y_pct);
            }
        }
        break;
    }
    case DONG_PROP_PERSPECTIVE:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().perspective = std::max(0.0f, css_detail::resolveLengthPxCtx(len, style.font_size, ctx));
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "none")) {
            if (!style.hasDefaultRare()) style.rareMut().perspective = 0.0f;
        }
        break;
    case DONG_PROP_PERSPECTIVE_ORIGIN: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (!parts.empty()) {
            float px = 0.5f, py = 0.5f;
            if (css_detail::parsePosKeywordOrPct(parts[0], false, &px)) {
                style.rareMut().perspective_origin_x = px * 100.0f;
            }
            if (parts.size() >= 2 && css_detail::parsePosKeywordOrPct(parts[1], true, &py)) {
                style.rareMut().perspective_origin_y = py * 100.0f;
            }
        }
        break;
    }
    case DONG_PROP_MASK:
    case DONG_PROP_WEBKIT_MASK:
    case DONG_PROP_MASK_IMAGE:
    case DONG_PROP_WEBKIT_MASK_IMAGE:
        if (!raw.empty()) style.rareMut().mask_image = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_MASK_MODE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().mask_mode = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_MASK_REPEAT:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().mask_repeat = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_MASK_CLIP:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().mask_clip = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_MASK_POSITION:
        if (!raw.empty()) style.rareMut().mask_position = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_MASK_SIZE:
        if (!raw.empty()) style.rareMut().mask_size = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_CLIP_PATH:
        if (!raw.empty()) style.rareMut().clip_path = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_WILL_CHANGE:
        if (!raw.empty()) style.rareMut().will_change = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_CONTAIN:
        if (!raw.empty()) style.rareMut().contain = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_CONTENT_VISIBILITY:
        if (!raw.empty()) style.rareMut().content_visibility = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_CONTAINER_TYPE:
        if (!raw.empty()) style.rareMut().container_type = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_CONTAINER_NAME:
    case DONG_PROP_CONTAINER:
        if (!raw.empty()) style.rareMut().container_name = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_SCROLL_SNAP_TYPE:
        if (!raw.empty()) style.rareMut().scroll_snap_type = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_SCROLL_SNAP_ALIGN:
        if (!raw.empty()) style.rareMut().scroll_snap_align = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_SCROLL_SNAP_STOP:
        if (!raw.empty()) style.rareMut().scroll_snap_stop = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_COUNTER_RESET:
        if (!raw.empty()) style.rareMut().counter_reset = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_COUNTER_INCREMENT:
        if (!raw.empty()) style.rareMut().counter_increment = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_QUOTES:
        if (!raw.empty()) style.rareMut().quotes_atom = atoms.intern(css_detail::trimSpace(raw));
        break;
    case DONG_PROP_CONTENT:
        if (!raw.empty()) style.rareMut().content_atom = atoms.intern(raw);
        break;
    case DONG_PROP_BORDER:
        if (!raw.empty()) applyBorderSideShorthand(-1, raw);
        break;
    case DONG_PROP_BORDER_TOP:
    case DONG_PROP_BORDER_BLOCK_START:
        if (!raw.empty()) applyBorderSideShorthand(0, raw);
        break;
    case DONG_PROP_BORDER_RIGHT:
        if (!raw.empty()) applyBorderSideShorthand(1, raw);
        break;
    case DONG_PROP_BORDER_BOTTOM:
    case DONG_PROP_BORDER_BLOCK_END:
        if (!raw.empty()) applyBorderSideShorthand(2, raw);
        break;
    case DONG_PROP_BORDER_LEFT:
        if (!raw.empty()) applyBorderSideShorthand(3, raw);
        break;
    case DONG_PROP_BORDER_INLINE_START:
        if (!raw.empty()) applyBorderSideShorthand(is_side, raw);
        break;
    case DONG_PROP_BORDER_INLINE_END:
        if (!raw.empty()) applyBorderSideShorthand(ie_side, raw);
        break;
    case DONG_PROP_BORDER_INLINE:
        if (!raw.empty()) {
            applyBorderSideShorthand(is_side, raw);
            applyBorderSideShorthand(ie_side, raw);
        }
        break;
    case DONG_PROP_BORDER_BLOCK:
        if (!raw.empty()) {
            applyBorderSideShorthand(0, raw);
            applyBorderSideShorthand(2, raw);
        }
        break;
    case DONG_PROP_BORDER_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) {
            style.border_color = col;
            if (!style.hasDefaultRare()) style.rareMut().has_border_side_color = 0;
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            StyleColor v[4]{};
            bool ok = !parts.empty();
            for (size_t i = 0; i < std::min<size_t>(parts.size(), 4) && ok; ++i) {
                if (css_detail::eqIgnoreCase(parts[i], "currentcolor")) v[i] = style.color;
                else if (!parseColorRgba8(parts[i], &v[i])) ok = false;
            }
            if (ok) {
                if (parts.size() == 1) {
                    style.border_color = v[0];
                    if (!style.hasDefaultRare()) style.rareMut().has_border_side_color = 0;
                } else {
                    StyleRareData& r = style.rareMut();
                    if (parts.size() == 2) {
                        r.border_side_color[0] = r.border_side_color[2] = v[0];
                        r.border_side_color[1] = r.border_side_color[3] = v[1];
                    } else if (parts.size() == 3) {
                        r.border_side_color[0] = v[0];
                        r.border_side_color[1] = r.border_side_color[3] = v[1];
                        r.border_side_color[2] = v[2];
                    } else {
                        for (int s = 0; s < 4; ++s) r.border_side_color[s] = v[s];
                    }
                    r.has_border_side_color = 0x0Fu;
                }
            }
        }
        break;
    case DONG_PROP_BORDER_TOP_COLOR:
    case DONG_PROP_BORDER_RIGHT_COLOR:
    case DONG_PROP_BORDER_BOTTOM_COLOR:
    case DONG_PROP_BORDER_LEFT_COLOR: {
        const int side = decl.prop_id - DONG_PROP_BORDER_TOP_COLOR;
        if (decl.value_kind == DeclValueKind::ColorRgba8) setSideBorderColor(side, col);
        else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "currentcolor")) setSideBorderColor(side, style.color);
        break;
    }
    case DONG_PROP_BORDER_BLOCK_START_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) setSideBorderColor(0, col);
        else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "currentcolor")) setSideBorderColor(0, style.color);
        break;
    case DONG_PROP_BORDER_BLOCK_END_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) setSideBorderColor(2, col);
        else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "currentcolor")) setSideBorderColor(2, style.color);
        break;
    case DONG_PROP_BORDER_INLINE_START_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) setSideBorderColor(is_side, col);
        else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "currentcolor")) setSideBorderColor(is_side, style.color);
        break;
    case DONG_PROP_BORDER_INLINE_END_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) setSideBorderColor(ie_side, col);
        else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "currentcolor")) setSideBorderColor(ie_side, style.color);
        break;
    case DONG_PROP_BORDER_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) {
            const float wp = std::max(0.0f, css_detail::resolveLengthPxCtx(len, style.font_size, ctx));
            for (int s = 0; s < 4; ++s) style.setBorderWidthPx(s, wp);
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            float v[4]{};
            bool ok = !parts.empty();
            for (size_t i = 0; i < std::min<size_t>(parts.size(), 4) && ok; ++i) {
                if (!css_detail::parseBorderWidthToken(parts[i], style.font_size, ctx, &v[i])) ok = false;
            }
            if (ok) {
                if (parts.size() == 1) { for (int s = 0; s < 4; ++s) style.setBorderWidthPx(s, v[0]); }
                else if (parts.size() == 2) {
                    style.setBorderWidthPx(0, v[0]); style.setBorderWidthPx(2, v[0]);
                    style.setBorderWidthPx(1, v[1]); style.setBorderWidthPx(3, v[1]);
                } else if (parts.size() == 3) {
                    style.setBorderWidthPx(0, v[0]);
                    style.setBorderWidthPx(1, v[1]); style.setBorderWidthPx(3, v[1]);
                    style.setBorderWidthPx(2, v[2]);
                } else {
                    for (int s = 0; s < 4; ++s) style.setBorderWidthPx(s, v[s]);
                }
            }
        }
        break;
    case DONG_PROP_BORDER_TOP_WIDTH:
    case DONG_PROP_BORDER_RIGHT_WIDTH:
    case DONG_PROP_BORDER_BOTTOM_WIDTH:
    case DONG_PROP_BORDER_LEFT_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) {
            style.setBorderWidthPx(decl.prop_id - DONG_PROP_BORDER_TOP_WIDTH,
                                   std::max(0.0f, css_detail::resolveLengthPxCtx(len, style.font_size, ctx)));
        } else if (!raw.empty()) {
            float wp = 0.0f;
            if (css_detail::parseBorderWidthToken(raw, style.font_size, ctx, &wp)) {
                style.setBorderWidthPx(decl.prop_id - DONG_PROP_BORDER_TOP_WIDTH, wp);
            }
        }
        break;
    case DONG_PROP_BORDER_BLOCK_START_WIDTH:
    case DONG_PROP_BORDER_BLOCK_END_WIDTH:
    case DONG_PROP_BORDER_INLINE_START_WIDTH:
    case DONG_PROP_BORDER_INLINE_END_WIDTH: {
        const int side = (decl.prop_id == DONG_PROP_BORDER_BLOCK_START_WIDTH) ? 0
                       : (decl.prop_id == DONG_PROP_BORDER_BLOCK_END_WIDTH) ? 2
                       : (decl.prop_id == DONG_PROP_BORDER_INLINE_START_WIDTH) ? is_side
                                                                                : ie_side;
        if (decl.value_kind == DeclValueKind::Length) {
            style.setBorderWidthPx(side, std::max(0.0f, css_detail::resolveLengthPxCtx(len, style.font_size, ctx)));
        } else if (!raw.empty()) {
            float wp = 0.0f;
            if (css_detail::parseBorderWidthToken(raw, style.font_size, ctx, &wp)) {
                style.setBorderWidthPx(side, wp);
            }
        }
        break;
    }
    case DONG_PROP_BORDER_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) {
            for (int c = 0; c < 4; ++c) applyRadiusCorner(c, len);
        } else if (!raw.empty()) {
            std::string_view horiz = raw;
            // Strip top-level '/' vertical radius component while keeping '/' inside calc(...).
            int pdepth = 0;
            for (size_t k = 0; k < horiz.size(); ++k) {
                if (horiz[k] == '(') ++pdepth;
                else if (horiz[k] == ')' && pdepth > 0) --pdepth;
                else if (horiz[k] == '/' && pdepth == 0) {
                    horiz = horiz.substr(0, k);
                    break;
                }
            }
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(horiz, parts);
            CompactLength v[4]{};
            bool ok = !parts.empty();
            for (size_t i = 0; i < std::min<size_t>(parts.size(), 4) && ok; ++i) {
                if (!css_detail::parseLengthOrCalc(parts[i], DONG_PROP_BORDER_RADIUS, style.font_size, ctx, &v[i])) {
                    ok = false;
                }
            }
            if (ok) {
                if (parts.size() == 1) {
                    for (int c = 0; c < 4; ++c) applyRadiusCorner(c, v[0]);
                } else if (parts.size() == 2) {
                    applyRadiusCorner(0, v[0]); applyRadiusCorner(2, v[0]);
                    applyRadiusCorner(1, v[1]); applyRadiusCorner(3, v[1]);
                } else if (parts.size() == 3) {
                    applyRadiusCorner(0, v[0]);
                    applyRadiusCorner(1, v[1]); applyRadiusCorner(3, v[1]);
                    applyRadiusCorner(2, v[2]);
                } else {
                    for (int c = 0; c < 4; ++c) applyRadiusCorner(c, v[c]);
                }
            }
        }
        break;
    case DONG_PROP_BORDER_TOP_LEFT_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) applyRadiusCorner(0, len);
        break;
    case DONG_PROP_BORDER_TOP_RIGHT_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) applyRadiusCorner(1, len);
        break;
    case DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) applyRadiusCorner(2, len);
        break;
    case DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) applyRadiusCorner(3, len);
        break;
    case DONG_PROP_BORDER_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) {
            for (int s = 0; s < 4; ++s) style.setBorderStyle(s, static_cast<uint8_t>(decl.v.enum_val));
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            uint8_t v[4]{};
            bool ok = !parts.empty();
            for (size_t i = 0; i < std::min<size_t>(parts.size(), 4) && ok; ++i) {
                if (!css_detail::parseBorderStyleKeyword(parts[i], &v[i])) ok = false;
            }
            if (ok) {
                if (parts.size() == 1) { for (int s = 0; s < 4; ++s) style.setBorderStyle(s, v[0]); }
                else if (parts.size() == 2) {
                    style.setBorderStyle(0, v[0]); style.setBorderStyle(2, v[0]);
                    style.setBorderStyle(1, v[1]); style.setBorderStyle(3, v[1]);
                } else if (parts.size() == 3) {
                    style.setBorderStyle(0, v[0]);
                    style.setBorderStyle(1, v[1]); style.setBorderStyle(3, v[1]);
                    style.setBorderStyle(2, v[2]);
                } else {
                    for (int s = 0; s < 4; ++s) style.setBorderStyle(s, v[s]);
                }
            }
        }
        break;
    case DONG_PROP_BORDER_TOP_STYLE:
    case DONG_PROP_BORDER_RIGHT_STYLE:
    case DONG_PROP_BORDER_BOTTOM_STYLE:
    case DONG_PROP_BORDER_LEFT_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.setBorderStyle(decl.prop_id - DONG_PROP_BORDER_TOP_STYLE,
                                 static_cast<uint8_t>(decl.v.enum_val));
        }
        break;
    case DONG_PROP_BORDER_BLOCK_START_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.setBorderStyle(0, static_cast<uint8_t>(decl.v.enum_val));
        break;
    case DONG_PROP_BORDER_BLOCK_END_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.setBorderStyle(2, static_cast<uint8_t>(decl.v.enum_val));
        break;
    case DONG_PROP_BORDER_INLINE_START_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.setBorderStyle(is_side, static_cast<uint8_t>(decl.v.enum_val));
        break;
    case DONG_PROP_BORDER_INLINE_END_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.setBorderStyle(ie_side, static_cast<uint8_t>(decl.v.enum_val));
        break;
    case DONG_PROP_OPACITY:
        if (decl.value_kind == DeclValueKind::Float) style.setOpacityFloat(decl.v.f32);
        else if (!raw.empty()) {
            float pct = 0.0f;
            std::string_view rest;
            if (css_detail::parseFloatExact(raw, &pct, &rest) && css_detail::trimSpace(rest) == "%") {
                style.setOpacityFloat(pct * 0.01f);
            }
        }
        break;
    case DONG_PROP_FLEX_DIRECTION:
        if (decl.value_kind == DeclValueKind::Enum) style.flex_direction = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FLEX_WRAP:
        if (decl.value_kind == DeclValueKind::Enum) style.flex_wrap = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FLEX_FLOW: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        for (std::string_view p : parts) {
            uint16_t ev = 0;
            if (parseEnumKeyword(DONG_PROP_FLEX_DIRECTION, p, &ev)) {
                style.flex_direction = static_cast<uint8_t>(ev);
            } else if (parseEnumKeyword(DONG_PROP_FLEX_WRAP, p, &ev)) {
                style.flex_wrap = static_cast<uint8_t>(ev);
            }
        }
        break;
    }
    case DONG_PROP_FLEX: {
        const std::string_view t = css_detail::trimSpace(raw);
        if (t.empty()) break;
        if (css_detail::eqIgnoreCase(t, "none")) {
            style.flex_grow = 0.0f;
            style.flex_shrink = 0.0f;
            style.flex_basis = CompactLength::autoLen();
            break;
        }
        if (css_detail::eqIgnoreCase(t, "auto")) {
            style.flex_grow = 1.0f;
            style.flex_shrink = 1.0f;
            style.flex_basis = CompactLength::autoLen();
            break;
        }
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(t, parts);
        auto isPureNumber = [](std::string_view sv, float* out_f) -> bool {
            std::string_view rest;
            return css_detail::parseFloatExact(sv, out_f, &rest) && css_detail::trimSpace(rest).empty();
        };
        if (parts.size() == 1) {
            float g = 0.0f;
            CompactLength b{};
            if (isPureNumber(parts[0], &g)) {
                style.flex_grow = std::max(0.0f, g);
                style.flex_shrink = 1.0f;
                style.flex_basis = CompactLength::px(0.0f);
            } else if (css_detail::parseLengthOrCalc(parts[0], DONG_PROP_FLEX_BASIS, style.font_size, ctx, &b)) {
                style.flex_grow = 1.0f;
                style.flex_shrink = 1.0f;
                style.flex_basis = b;
            }
        } else if (parts.size() == 2) {
            float g = 0.0f, sh = 1.0f;
            CompactLength b{};
            if (isPureNumber(parts[0], &g)) {
                style.flex_grow = std::max(0.0f, g);
                if (isPureNumber(parts[1], &sh)) {
                    style.flex_shrink = std::max(0.0f, sh);
                    style.flex_basis = CompactLength::px(0.0f);
                } else if (css_detail::parseLengthOrCalc(parts[1], DONG_PROP_FLEX_BASIS, style.font_size, ctx, &b)) {
                    style.flex_shrink = 1.0f;
                    style.flex_basis = b;
                }
            }
        } else if (parts.size() >= 3) {
            float g = 0.0f, sh = 1.0f;
            CompactLength b{};
            if (isPureNumber(parts[0], &g) && isPureNumber(parts[1], &sh) &&
                css_detail::parseLengthOrCalc(parts[2], DONG_PROP_FLEX_BASIS, style.font_size, ctx, &b)) {
                style.flex_grow = std::max(0.0f, g);
                style.flex_shrink = std::max(0.0f, sh);
                style.flex_basis = b;
            }
        }
        break;
    }
    case DONG_PROP_JUSTIFY_CONTENT:
        if (decl.value_kind == DeclValueKind::Enum) style.justify_content = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_JUSTIFY_ITEMS:
        if (decl.value_kind == DeclValueKind::Enum) {
            StyleRareData& r = style.rareMut();
            r.justify_items = static_cast<uint8_t>(decl.v.enum_val);
            r.has_justify_items = 1u;
        }
        break;
    case DONG_PROP_JUSTIFY_SELF:
        if (decl.value_kind == DeclValueKind::Enum) {
            StyleRareData& r = style.rareMut();
            r.justify_self = static_cast<uint8_t>(decl.v.enum_val);
            r.has_justify_self = 1u;
        }
        break;
    case DONG_PROP_ALIGN_ITEMS:
        if (decl.value_kind == DeclValueKind::Enum) style.align_items = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_ALIGN_CONTENT:
        if (decl.value_kind == DeclValueKind::Enum) style.align_content = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_ALIGN_SELF:
        if (decl.value_kind == DeclValueKind::Enum) style.align_self = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_PLACE_ITEMS: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (!parts.empty()) {
            uint16_t ev_align = 0, ev_justify = 0;
            if (parseEnumKeyword(DONG_PROP_ALIGN_ITEMS, parts[0], &ev_align)) {
                style.align_items = static_cast<uint8_t>(ev_align);
            }
            const std::string_view jtok = (parts.size() >= 2) ? parts[1] : parts[0];
            if (parseEnumKeyword(DONG_PROP_JUSTIFY_ITEMS, jtok, &ev_justify)) {
                StyleRareData& r = style.rareMut();
                r.justify_items = static_cast<uint8_t>(ev_justify);
                r.has_justify_items = 1u;
            }
        }
        break;
    }
    case DONG_PROP_PLACE_SELF: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (!parts.empty()) {
            uint16_t ev_align = 0, ev_justify = 0;
            if (parseEnumKeyword(DONG_PROP_ALIGN_SELF, parts[0], &ev_align)) {
                style.align_self = static_cast<uint8_t>(ev_align);
            }
            const std::string_view jtok = (parts.size() >= 2) ? parts[1] : parts[0];
            if (parseEnumKeyword(DONG_PROP_JUSTIFY_SELF, jtok, &ev_justify)) {
                StyleRareData& r = style.rareMut();
                r.justify_self = static_cast<uint8_t>(ev_justify);
                r.has_justify_self = 1u;
            }
        }
        break;
    }
    case DONG_PROP_PLACE_CONTENT: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (!parts.empty()) {
            uint16_t ev = 0;
            if (parseEnumKeyword(DONG_PROP_ALIGN_CONTENT, parts[0], &ev)) {
                style.align_content = static_cast<uint8_t>(ev);
            }
            const std::string_view jtok = (parts.size() >= 2) ? parts[1] : parts[0];
            if (parseEnumKeyword(DONG_PROP_JUSTIFY_CONTENT, jtok, &ev)) {
                style.justify_content = static_cast<uint8_t>(ev);
            }
        }
        break;
    }
    case DONG_PROP_FLEX_GROW:
        if (decl.value_kind == DeclValueKind::Float) style.flex_grow = decl.v.f32;
        break;
    case DONG_PROP_FLEX_SHRINK:
        if (decl.value_kind == DeclValueKind::Float) style.flex_shrink = decl.v.f32;
        break;
    case DONG_PROP_FLEX_BASIS:
        if (decl.value_kind == DeclValueKind::Length) style.flex_basis = len;
        break;
    case DONG_PROP_GAP:
    case DONG_PROP_GRID_GAP:
        if (decl.value_kind == DeclValueKind::Length) {
            style.row_gap = len;
            style.column_gap = len;
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            CompactLength r_gap{}, c_gap{};
            if (!parts.empty() && css_detail::parseLengthOrCalc(parts[0], DONG_PROP_ROW_GAP, style.font_size, ctx, &r_gap)) {
                c_gap = (parts.size() >= 2 &&
                         css_detail::parseLengthOrCalc(parts[1], DONG_PROP_COLUMN_GAP, style.font_size, ctx, &c_gap))
                            ? c_gap : r_gap;
                style.row_gap = r_gap;
                style.column_gap = c_gap;
            }
        }
        break;
    case DONG_PROP_ROW_GAP:
        if (decl.value_kind == DeclValueKind::Length) style.row_gap = len;
        break;
    case DONG_PROP_COLUMN_GAP:
        if (decl.value_kind == DeclValueKind::Length) style.column_gap = len;
        break;
    case DONG_PROP_OVERFLOW:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.overflow_x = style.overflow_y = static_cast<uint8_t>(decl.v.enum_val);
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            uint16_t evx = 0, evy = 0;
            if (parts.size() >= 2 &&
                parseEnumKeyword(DONG_PROP_OVERFLOW_X, parts[0], &evx) &&
                parseEnumKeyword(DONG_PROP_OVERFLOW_Y, parts[1], &evy)) {
                style.overflow_x = static_cast<uint8_t>(evx);
                style.overflow_y = static_cast<uint8_t>(evy);
            }
        }
        break;
    case DONG_PROP_OVERFLOW_X:
        if (decl.value_kind == DeclValueKind::Enum) style.overflow_x = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_OVERFLOW_Y:
        if (decl.value_kind == DeclValueKind::Enum) style.overflow_y = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_OVERSCROLL_BEHAVIOR:
        if (decl.value_kind == DeclValueKind::Enum) {
            StyleRareData& r = style.rareMut();
            r.overscroll_behavior_x = r.overscroll_behavior_y = static_cast<uint8_t>(decl.v.enum_val);
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            uint16_t evx = 0, evy = 0;
            if (parts.size() >= 2 &&
                parseEnumKeyword(DONG_PROP_OVERSCROLL_BEHAVIOR_X, parts[0], &evx) &&
                parseEnumKeyword(DONG_PROP_OVERSCROLL_BEHAVIOR_Y, parts[1], &evy)) {
                StyleRareData& r = style.rareMut();
                r.overscroll_behavior_x = static_cast<uint8_t>(evx);
                r.overscroll_behavior_y = static_cast<uint8_t>(evy);
            }
        }
        break;
    case DONG_PROP_OVERSCROLL_BEHAVIOR_X:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().overscroll_behavior_x = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_OVERSCROLL_BEHAVIOR_Y:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().overscroll_behavior_y = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_SCROLL_BEHAVIOR:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().scroll_behavior = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_VISIBILITY:
        if (decl.value_kind == DeclValueKind::Enum) style.visibility = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_POINTER_EVENTS:
        if (decl.value_kind == DeclValueKind::Enum) style.pointer_events = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_CURSOR:
        if (decl.value_kind == DeclValueKind::Enum) style.cursor = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FONT_SIZE:
        if (decl.value_kind == DeclValueKind::Length) {
            const float parent_fs = ctx ? ctx->parent_font_size : 16.0f;
            if (len.isPercent()) {
                style.font_size = std::max(1.0f, (len.value() * 0.01f) * parent_fs);
            } else {
                const float resolved = css_detail::resolveLengthPxCtx(len, parent_fs, ctx);
                if (resolved > 0.0f) style.font_size = resolved;
            }
        } else if (!raw.empty()) {
            const float parent_fs = ctx ? ctx->parent_font_size : 16.0f;
            const std::string_view t = css_detail::trimSpace(raw);
            if (css_detail::eqIgnoreCase(t, "xx-small")) style.font_size = 9.0f;
            else if (css_detail::eqIgnoreCase(t, "x-small")) style.font_size = 10.0f;
            else if (css_detail::eqIgnoreCase(t, "small")) style.font_size = 13.0f;
            else if (css_detail::eqIgnoreCase(t, "medium")) style.font_size = 16.0f;
            else if (css_detail::eqIgnoreCase(t, "large")) style.font_size = 18.0f;
            else if (css_detail::eqIgnoreCase(t, "x-large")) style.font_size = 24.0f;
            else if (css_detail::eqIgnoreCase(t, "xx-large")) style.font_size = 32.0f;
            else if (css_detail::eqIgnoreCase(t, "smaller")) style.font_size = std::max(1.0f, parent_fs * 0.833f);
            else if (css_detail::eqIgnoreCase(t, "larger")) style.font_size = parent_fs * 1.2f;
        }
        break;
    case DONG_PROP_FONT: {
        if (raw.empty()) break;
        const std::string_view t = css_detail::trimSpace(raw);
        size_t pos = 0;
        const size_t n = t.size();
        bool found_size = false;
        while (pos < n) {
            while (pos < n && css_detail::isAsciiSpace(t[pos])) ++pos;
            if (pos >= n) break;
            const size_t tok_start = pos;
            while (pos < n && !css_detail::isAsciiSpace(t[pos])) ++pos;
            const std::string_view tok = t.substr(tok_start, pos - tok_start);

            const size_t sl = tok.find('/');
            const std::string_view sz_part = (sl != std::string_view::npos) ? tok.substr(0, sl) : tok;
            CompactLength sz_len{};
            const bool is_font_size = parseCompactLength(sz_part, &sz_len) &&
                                      sz_len.unit() != LengthUnit::Unitless &&
                                      !sz_len.isAuto() && !sz_len.isNone();
            if (is_font_size) {
                const float parent_fs = ctx ? ctx->parent_font_size : 16.0f;
                if (sz_len.isPercent()) {
                    style.font_size = std::max(1.0f, (sz_len.value() * 0.01f) * parent_fs);
                } else {
                    const float resolved = css_detail::resolveLengthPxCtx(sz_len, parent_fs, ctx);
                    if (resolved > 0.0f) style.font_size = resolved;
                }
                if (sl != std::string_view::npos && sl + 1 < tok.size()) {
                    CompactLength lh_len{};
                    if (parseCompactLength(tok.substr(sl + 1), &lh_len)) {
                        style.line_height = lh_len;
                        style.flags |= kStyleFlagHasLineHeight;
                    }
                }
                found_size = true;
                break;
            }
            uint16_t ev = 0;
            if (parseEnumKeyword(DONG_PROP_FONT_STYLE, tok, &ev)) {
                style.font_style = static_cast<uint8_t>(ev);
            } else if (parseEnumKeyword(DONG_PROP_FONT_WEIGHT, tok, &ev)) {
                style.font_weight = static_cast<uint8_t>(ev);
            } else if (parseEnumKeyword(DONG_PROP_FONT_VARIANT, tok, &ev)) {
                style.rareMut().font_variant = static_cast<uint8_t>(ev);
            }
        }
        if (found_size && pos < n) {
            const std::string_view fam = css_detail::trimSpace(t.substr(pos));
            if (!fam.empty()) style.font_family_atom = atoms.intern(fam);
        }
        break;
    }
    case DONG_PROP_LINE_HEIGHT:
        if (decl.value_kind == DeclValueKind::Length) {
            style.line_height = len;
            style.flags |= kStyleFlagHasLineHeight;
            if (len.unit() == LengthUnit::Unitless) style.flags |= kStyleFlagLineHeightNum;
            else style.flags = static_cast<uint16_t>(style.flags & ~kStyleFlagLineHeightNum);
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "normal")) {
            style.line_height = CompactLength::autoLen();
            style.flags = static_cast<uint16_t>(style.flags & ~(kStyleFlagHasLineHeight | kStyleFlagLineHeightNum));
        }
        break;
    case DONG_PROP_FONT_FAMILY:
        if (!raw.empty()) style.font_family_atom = atoms.intern(raw);
        break;
    case DONG_PROP_FONT_WEIGHT:
        if (decl.value_kind == DeclValueKind::Enum) style.font_weight = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FONT_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.font_style = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FONT_VARIANT:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().font_variant = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TEXT_ALIGN:
        if (decl.value_kind == DeclValueKind::Enum) style.text_align = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TEXT_ALIGN_LAST:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().text_align_last = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_WHITE_SPACE:
        if (decl.value_kind == DeclValueKind::Enum) style.white_space = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TEXT_DECORATION_LINE:
        if (decl.value_kind == DeclValueKind::Enum) style.text_decoration = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TEXT_DECORATION:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.text_decoration = static_cast<uint8_t>(decl.v.enum_val);
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            uint8_t line_mask = 0;
            bool saw_none = false;
            for (std::string_view p : parts) {
                uint16_t ev = 0;
                StyleColor dc{};
                CompactLength dl{};
                if (css_detail::eqIgnoreCase(p, "none")) {
                    saw_none = true;
                } else if (css_detail::eqIgnoreCase(p, "underline")) {
                    line_mask |= DONG_TEXT_DECO_UNDERLINE;
                } else if (css_detail::eqIgnoreCase(p, "overline")) {
                    line_mask |= DONG_TEXT_DECO_OVERLINE;
                } else if (css_detail::eqIgnoreCase(p, "line-through")) {
                    line_mask |= DONG_TEXT_DECO_LINE_THROUGH;
                } else if (parseEnumKeyword(DONG_PROP_TEXT_DECORATION_STYLE, p, &ev)) {
                    style.rareMut().text_decoration_style = static_cast<uint8_t>(ev);
                } else if (parseColorRgba8(p, &dc)) {
                    style.rareMut().text_decoration_color = dc;
                    style.rareMut().has_text_decoration_color = 1u;
                } else if (css_detail::parseLengthOrCalc(p, DONG_PROP_TEXT_DECORATION_THICKNESS, style.font_size, ctx, &dl) &&
                           !dl.isAuto() && !dl.isNone()) {
                    style.rareMut().text_decoration_thickness =
                        std::max(0.0f, css_detail::resolveLengthPxCtx(dl, style.font_size, ctx));
                }
            }
            if (saw_none) style.text_decoration = DONG_TEXT_DECO_NONE;
            else if (line_mask != 0) style.text_decoration = line_mask;
        }
        break;
    case DONG_PROP_TEXT_DECORATION_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) {
            style.rareMut().text_decoration_color = col;
            style.rareMut().has_text_decoration_color = 1u;
        }
        break;
    case DONG_PROP_TEXT_DECORATION_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().text_decoration_style = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_TEXT_DECORATION_THICKNESS:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().text_decoration_thickness =
                std::max(0.0f, css_detail::resolveLengthPxCtx(len, style.font_size, ctx));
        }
        break;
    case DONG_PROP_TEXT_OVERFLOW:
        if (decl.value_kind == DeclValueKind::Enum) style.text_overflow = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_WORD_BREAK:
        if (decl.value_kind == DeclValueKind::Enum) style.word_break = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_HYPHENS:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().hyphens = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_UNICODE_BIDI:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().unicode_bidi = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TAB_SIZE: {
        const std::string_view t = css_detail::trimSpace(raw);
        if (!t.empty()) {
            float fv = 0.0f;
            std::string_view rest;
            if (css_detail::parseFloatExact(t, &fv, &rest) && css_detail::trimSpace(rest).empty()) {
                if (fv >= 0.0f) {
                    StyleRareData& r = style.rareMut();
                    r.tab_size = fv;
                    r.tab_size_is_px = 0u;
                }
            } else {
                CompactLength cl{};
                if (css_detail::parseLengthOrCalc(t, DONG_PROP_TAB_SIZE, style.font_size, ctx, &cl) &&
                    !cl.isAuto() && !cl.isNone() && !cl.isPercent()) {
                    const float px = css_detail::resolveLengthPxCtx(cl, style.font_size, ctx);
                    if (px >= 0.0f) {
                        StyleRareData& r = style.rareMut();
                        r.tab_size = px;
                        r.tab_size_is_px = 1u;
                    }
                }
            }
        }
        break;
    }
    case DONG_PROP_WEBKIT_LINE_CLAMP:
        if (decl.value_kind == DeclValueKind::Int) {
            style.rareMut().line_clamp = std::max<int32_t>(0, decl.v.i32);
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "none")) {
            if (!style.hasDefaultRare()) style.rareMut().line_clamp = 0;
        }
        break;
    case DONG_PROP_LETTER_SPACING:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().letter_spacing = css_detail::resolveLengthPxCtx(len, style.font_size, ctx);
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "normal")) {
            if (!style.hasDefaultRare()) style.rareMut().letter_spacing = 0.0f;
        }
        break;
    case DONG_PROP_WORD_SPACING:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().word_spacing = css_detail::resolveLengthPxCtx(len, style.font_size, ctx);
        } else if (css_detail::eqIgnoreCase(css_detail::trimSpace(raw), "normal")) {
            if (!style.hasDefaultRare()) style.rareMut().word_spacing = 0.0f;
        }
        break;
    case DONG_PROP_TEXT_INDENT:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().text_indent = css_detail::resolveLengthPxCtx(len, style.font_size, ctx);
        }
        break;
    case DONG_PROP_TEXT_TRANSFORM:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().text_transform = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_OVERFLOW_WRAP:
    case DONG_PROP_WORD_WRAP:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().overflow_wrap = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_VERTICAL_ALIGN:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().vertical_align = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_USER_SELECT:
        if (decl.value_kind == DeclValueKind::Enum) style.user_select = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_DIRECTION:
        if (decl.value_kind == DeclValueKind::Enum) style.direction = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_OUTLINE: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        if (parts.empty()) break;
        bool has_w = false, has_st = false, has_col = false;
        float wp = 0.0f;
        uint8_t ost = DONG_BORDER_STYLE_NONE;
        StyleColor ocol = style.color;
        for (std::string_view p : parts) {
            uint8_t st = 0;
            float w = 0.0f;
            StyleColor c{};
            if (!has_st && css_detail::parseBorderStyleKeyword(p, &st)) { ost = st; has_st = true; }
            else if (!has_w && css_detail::parseBorderWidthToken(p, style.font_size, ctx, &w)) { wp = w; has_w = true; }
            else if (!has_col && parseColorRgba8(p, &c)) { ocol = c; has_col = true; }
        }
        if (!has_w && has_st && ost != DONG_BORDER_STYLE_NONE && ost != DONG_BORDER_STYLE_HIDDEN) {
            wp = 3.0f;
        }
        StyleRareData& r = style.rareMut();
        r.outline_width = wp;
        r.outline_style = ost;
        if (has_col) r.outline_color = ocol;
        break;
    }
    case DONG_PROP_OUTLINE_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().outline_width = std::max(0.0f, css_detail::resolveLengthPxCtx(len, style.font_size, ctx));
        } else if (!raw.empty()) {
            float wp = 0.0f;
            if (css_detail::parseBorderWidthToken(raw, style.font_size, ctx, &wp)) {
                style.rareMut().outline_width = wp;
            }
        }
        break;
    case DONG_PROP_OUTLINE_OFFSET:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().outline_offset = css_detail::resolveLengthPxCtx(len, style.font_size, ctx);
        }
        break;
    case DONG_PROP_OUTLINE_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) style.rareMut().outline_color = col;
        break;
    case DONG_PROP_OUTLINE_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().outline_style = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BORDER_COLLAPSE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().border_collapse = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TABLE_LAYOUT:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().table_layout = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_CAPTION_SIDE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().caption_side = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_LIST_STYLE_TYPE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().list_style_type = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_LIST_STYLE_POSITION:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().list_style_position = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_LIST_STYLE: {
        std::vector<std::string_view> parts;
        css_detail::splitWhitespace(raw, parts);
        for (std::string_view p : parts) {
            uint16_t ev = 0;
            if (parseEnumKeyword(DONG_PROP_LIST_STYLE_TYPE, p, &ev)) {
                style.rareMut().list_style_type = static_cast<uint8_t>(ev);
            } else if (parseEnumKeyword(DONG_PROP_LIST_STYLE_POSITION, p, &ev)) {
                style.rareMut().list_style_position = static_cast<uint8_t>(ev);
            }
        }
        break;
    }
    case DONG_PROP_MIX_BLEND_MODE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().mix_blend_mode = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BACKGROUND_BLEND_MODE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().background_blend_mode = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TRANSFORM_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().transform_style = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BACKFACE_VISIBILITY:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().backface_visibility = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BORDER_SPACING: {
        if (decl.value_kind == DeclValueKind::Length) {
            const float px = std::max(0.0f, css_detail::resolveLengthPxCtx(len, style.font_size, ctx));
            StyleRareData& r = style.rareMut();
            r.border_spacing_x = px;
            r.border_spacing_y = px;
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            css_detail::splitWhitespace(raw, parts);
            CompactLength l0{}, l1{};
            if (!parts.empty() && css_detail::parseLengthOrCalc(parts[0], DONG_PROP_BORDER_SPACING, style.font_size, ctx, &l0)) {
                const float x = std::max(0.0f, css_detail::resolveLengthPxCtx(l0, style.font_size, ctx));
                float y = x;
                if (parts.size() >= 2 &&
                    css_detail::parseLengthOrCalc(parts[1], DONG_PROP_BORDER_SPACING, style.font_size, ctx, &l1)) {
                    y = std::max(0.0f, css_detail::resolveLengthPxCtx(l1, style.font_size, ctx));
                }
                StyleRareData& r = style.rareMut();
                r.border_spacing_x = x;
                r.border_spacing_y = y;
            }
        }
        break;
    }
    case DONG_PROP_FILTER:
    case DONG_PROP_BACKDROP_FILTER: {
        const std::string_view t = css_detail::trimSpace(raw);
        if (t.empty()) break;
        const bool is_backdrop = (decl.prop_id == DONG_PROP_BACKDROP_FILTER);
        if (css_detail::eqIgnoreCase(t, "none")) {
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                if (is_backdrop) r.backdrop_filters.clear();
                else r.filters.clear();
            }
            break;
        }
        std::vector<FilterRecord> parsed;
        size_t i = 0;
        const size_t n = t.size();
        while (i < n) {
            while (i < n && css_detail::isAsciiSpace(t[i])) ++i;
            if (i >= n) break;
            const size_t ns = i;
            while (i < n && t[i] != '(' && !css_detail::isAsciiSpace(t[i])) ++i;
            const std::string_view fn = t.substr(ns, i - ns);
            while (i < n && css_detail::isAsciiSpace(t[i])) ++i;
            if (i >= n || t[i] != '(') break;
            ++i;
            const size_t as = i;
            int depth = 1;
            while (i < n && depth > 0) {
                if (t[i] == '(') ++depth;
                else if (t[i] == ')') --depth;
                ++i;
            }
            const size_t ae = (depth == 0) ? (i - 1) : i;
            const std::string_view arg = css_detail::trimSpace(t.substr(as, ae - as));
            if (arg.empty()) continue;

            FilterRecord rec{};
            bool ok = false;
            auto parseUnitOrPct = [&](float& out_v) -> bool {
                float fv = 0.0f;
                std::string_view rest;
                if (!css_detail::parseFloatExact(arg, &fv, &rest)) return false;
                rest = css_detail::trimSpace(rest);
                if (rest == "%") { out_v = fv * 0.01f; return true; }
                if (rest.empty()) { out_v = fv; return true; }
                return false;
            };
            if (css_detail::eqIgnoreCase(fn, "blur")) {
                CompactLength cl{};
                if (css_detail::parseLengthOrCalc(arg, DONG_PROP_FILTER, style.font_size, ctx, &cl)) {
                    rec.kind = FilterRecord::Kind::Blur;
                    rec.amount = std::max(0.0f, css_detail::resolveLengthPxCtx(cl, style.font_size, ctx));
                    ok = true;
                }
            } else if (css_detail::eqIgnoreCase(fn, "brightness")) {
                rec.kind = FilterRecord::Kind::Brightness;
                ok = parseUnitOrPct(rec.amount);
            } else if (css_detail::eqIgnoreCase(fn, "contrast")) {
                rec.kind = FilterRecord::Kind::Contrast;
                ok = parseUnitOrPct(rec.amount);
            } else if (css_detail::eqIgnoreCase(fn, "grayscale")) {
                rec.kind = FilterRecord::Kind::Grayscale;
                ok = parseUnitOrPct(rec.amount);
            } else if (css_detail::eqIgnoreCase(fn, "saturate")) {
                rec.kind = FilterRecord::Kind::Saturate;
                ok = parseUnitOrPct(rec.amount);
            } else if (css_detail::eqIgnoreCase(fn, "sepia")) {
                rec.kind = FilterRecord::Kind::Sepia;
                ok = parseUnitOrPct(rec.amount);
            } else if (css_detail::eqIgnoreCase(fn, "invert")) {
                rec.kind = FilterRecord::Kind::Invert;
                ok = parseUnitOrPct(rec.amount);
            } else if (css_detail::eqIgnoreCase(fn, "opacity")) {
                rec.kind = FilterRecord::Kind::Opacity;
                ok = parseUnitOrPct(rec.amount);
            } else if (css_detail::eqIgnoreCase(fn, "hue-rotate")) {
                rec.kind = FilterRecord::Kind::HueRotate;
                ok = css_detail::parseAngleDeg(arg, &rec.amount);
            }
            if (ok) parsed.push_back(rec);
        }
        StyleRareData& r = style.rareMut();
        if (is_backdrop) r.backdrop_filters = std::move(parsed);
        else r.filters = std::move(parsed);
        break;
    }
    case DONG_PROP_TRANSITION:
    case DONG_PROP_TRANSITION_PROPERTY:
    case DONG_PROP_TRANSITION_DURATION:
    case DONG_PROP_TRANSITION_TIMING_FUNCTION:
    case DONG_PROP_TRANSITION_DELAY: {
        const std::string_view t = css_detail::trimSpace(raw);
        if (t.empty()) break;
        std::vector<std::string_view> items;
        css_detail::splitTopLevelComma(t, items);
        if (items.empty()) break;

        StyleRareData& r = style.rareMut();
        if (decl.prop_id == DONG_PROP_TRANSITION) {
            r.transition_spec = atoms.intern(t);
            r.transitions.clear();
            for (std::string_view item : items) {
                std::vector<std::string_view> toks;
                css_detail::splitWhitespace(item, toks);
                TransitionSpecV2 ts{};
                int time_idx = 0;
                for (std::string_view tok : toks) {
                    float sec = 0.0f;
                    TimingFunctionV2 tf{};
                    if (css_detail::parseTimeSec(tok, sec)) {
                        if (time_idx == 0) ts.duration_sec = std::max(0.0f, sec);
                        else if (time_idx == 1) ts.delay_sec = sec;
                        ++time_idx;
                    } else if (css_detail::parseTimingFn(tok, tf)) {
                        ts.timing = tf;
                    } else if (css_detail::eqIgnoreCase(tok, "none")) {
                        ts.none = true;
                        ts.all_props = false;
                    } else if (css_detail::eqIgnoreCase(tok, "all")) {
                        ts.all_props = true;
                        ts.none = false;
                    } else {
                        const DongPropertyId pid = parsePropertyId(tok);
                        if (pid != DONG_PROP_NONE) {
                            ts.prop_id = pid;
                            ts.all_props = false;
                            ts.none = false;
                        }
                    }
                }
                if (!ts.none) r.transitions.push_back(ts);
            }
        } else {
            if (r.transitions.size() < items.size()) r.transitions.resize(items.size());
            for (size_t idx = 0; idx < items.size(); ++idx) {
                const std::string_view val = css_detail::trimSpace(items[idx]);
                auto& ts = r.transitions[idx];
                if (decl.prop_id == DONG_PROP_TRANSITION_PROPERTY) {
                    if (css_detail::eqIgnoreCase(val, "none")) { ts.none = true; ts.all_props = false; }
                    else if (css_detail::eqIgnoreCase(val, "all")) { ts.all_props = true; ts.none = false; }
                    else { ts.prop_id = parsePropertyId(val); ts.all_props = false; ts.none = (ts.prop_id == DONG_PROP_NONE); }
                } else if (decl.prop_id == DONG_PROP_TRANSITION_DURATION) {
                    float sec = 0.0f;
                    if (css_detail::parseTimeSec(val, sec)) ts.duration_sec = std::max(0.0f, sec);
                } else if (decl.prop_id == DONG_PROP_TRANSITION_DELAY) {
                    float sec = 0.0f;
                    if (css_detail::parseTimeSec(val, sec)) ts.delay_sec = sec;
                } else if (decl.prop_id == DONG_PROP_TRANSITION_TIMING_FUNCTION) {
                    TimingFunctionV2 tf{};
                    if (css_detail::parseTimingFn(val, tf)) ts.timing = tf;
                }
            }
        }
        break;
    }
    case DONG_PROP_ANIMATION:
    case DONG_PROP_ANIMATION_NAME:
    case DONG_PROP_ANIMATION_DURATION:
    case DONG_PROP_ANIMATION_TIMING_FUNCTION:
    case DONG_PROP_ANIMATION_DELAY:
    case DONG_PROP_ANIMATION_ITERATION_COUNT:
    case DONG_PROP_ANIMATION_DIRECTION:
    case DONG_PROP_ANIMATION_FILL_MODE:
    case DONG_PROP_ANIMATION_PLAY_STATE: {
        const std::string_view t = css_detail::trimSpace(raw);
        if (t.empty()) break;
        std::vector<std::string_view> items;
        css_detail::splitTopLevelComma(t, items);
        if (items.empty()) break;

        StyleRareData& r = style.rareMut();
        if (decl.prop_id == DONG_PROP_ANIMATION) {
            r.animation_spec = atoms.intern(t);
            r.animations.clear();
            if (css_detail::eqIgnoreCase(t, "none")) break;
            for (std::string_view item : items) {
                std::vector<std::string_view> toks;
                css_detail::splitWhitespace(item, toks);
                AnimationSpecV2 as{};
                int time_idx = 0;
                for (std::string_view tok : toks) {
                    float sec = 0.0f;
                    float num = 0.0f;
                    std::string_view rest;
                    TimingFunctionV2 tf{};
                    if (css_detail::parseTimeSec(tok, sec)) {
                        if (time_idx == 0) as.duration_sec = std::max(0.0f, sec);
                        else if (time_idx == 1) as.delay_sec = sec;
                        ++time_idx;
                    } else if (css_detail::parseTimingFn(tok, tf)) {
                        as.timing = tf;
                    } else if (css_detail::eqIgnoreCase(tok, "infinite")) {
                        as.iteration_count = -1.0f;
                    } else if (css_detail::eqIgnoreCase(tok, "normal")) {
                        as.direction = AnimationSpecV2::Direction::Normal;
                    } else if (css_detail::eqIgnoreCase(tok, "reverse")) {
                        as.direction = AnimationSpecV2::Direction::Reverse;
                    } else if (css_detail::eqIgnoreCase(tok, "alternate")) {
                        as.direction = AnimationSpecV2::Direction::Alternate;
                    } else if (css_detail::eqIgnoreCase(tok, "alternate-reverse")) {
                        as.direction = AnimationSpecV2::Direction::AlternateReverse;
                    } else if (css_detail::eqIgnoreCase(tok, "forwards")) {
                        as.fill_mode = AnimationSpecV2::FillMode::Forwards;
                    } else if (css_detail::eqIgnoreCase(tok, "backwards")) {
                        as.fill_mode = AnimationSpecV2::FillMode::Backwards;
                    } else if (css_detail::eqIgnoreCase(tok, "both")) {
                        as.fill_mode = AnimationSpecV2::FillMode::Both;
                    } else if (css_detail::eqIgnoreCase(tok, "running")) {
                        as.play_state = AnimationSpecV2::PlayState::Running;
                    } else if (css_detail::eqIgnoreCase(tok, "paused")) {
                        as.play_state = AnimationSpecV2::PlayState::Paused;
                    } else if (css_detail::eqIgnoreCase(tok, "none")) {
                        if (as.name.empty()) as.name.clear();
                        else as.fill_mode = AnimationSpecV2::FillMode::None;
                    } else if (css_detail::parseFloatExact(tok, &num, &rest) &&
                               css_detail::trimSpace(rest).empty() && num >= 0.0f) {
                        as.iteration_count = num;
                    } else if (as.name.empty()) {
                        as.name = css_detail::stripCssQuotes(tok);
                    }
                }
                if (!as.name.empty()) r.animations.push_back(std::move(as));
            }
        } else {
            if (r.animations.size() < items.size()) r.animations.resize(items.size());
            for (size_t idx = 0; idx < items.size(); ++idx) {
                const std::string_view val = css_detail::trimSpace(items[idx]);
                auto& as = r.animations[idx];
                if (decl.prop_id == DONG_PROP_ANIMATION_NAME) {
                    if (css_detail::eqIgnoreCase(val, "none")) as.name.clear();
                    else as.name = css_detail::stripCssQuotes(val);
                } else if (decl.prop_id == DONG_PROP_ANIMATION_DURATION) {
                    float sec = 0.0f;
                    if (css_detail::parseTimeSec(val, sec)) as.duration_sec = std::max(0.0f, sec);
                } else if (decl.prop_id == DONG_PROP_ANIMATION_DELAY) {
                    float sec = 0.0f;
                    if (css_detail::parseTimeSec(val, sec)) as.delay_sec = sec;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_TIMING_FUNCTION) {
                    TimingFunctionV2 tf{};
                    if (css_detail::parseTimingFn(val, tf)) as.timing = tf;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_ITERATION_COUNT) {
                    float num = 0.0f;
                    std::string_view rest;
                    if (css_detail::eqIgnoreCase(val, "infinite")) as.iteration_count = -1.0f;
                    else if (css_detail::parseFloatExact(val, &num, &rest) &&
                             css_detail::trimSpace(rest).empty() && num >= 0.0f) {
                        as.iteration_count = num;
                    }
                } else if (decl.prop_id == DONG_PROP_ANIMATION_DIRECTION) {
                    if (css_detail::eqIgnoreCase(val, "normal")) as.direction = AnimationSpecV2::Direction::Normal;
                    else if (css_detail::eqIgnoreCase(val, "reverse")) as.direction = AnimationSpecV2::Direction::Reverse;
                    else if (css_detail::eqIgnoreCase(val, "alternate")) as.direction = AnimationSpecV2::Direction::Alternate;
                    else if (css_detail::eqIgnoreCase(val, "alternate-reverse")) as.direction = AnimationSpecV2::Direction::AlternateReverse;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_FILL_MODE) {
                    if (css_detail::eqIgnoreCase(val, "none")) as.fill_mode = AnimationSpecV2::FillMode::None;
                    else if (css_detail::eqIgnoreCase(val, "forwards")) as.fill_mode = AnimationSpecV2::FillMode::Forwards;
                    else if (css_detail::eqIgnoreCase(val, "backwards")) as.fill_mode = AnimationSpecV2::FillMode::Backwards;
                    else if (css_detail::eqIgnoreCase(val, "both")) as.fill_mode = AnimationSpecV2::FillMode::Both;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_PLAY_STATE) {
                    if (css_detail::eqIgnoreCase(val, "paused")) as.play_state = AnimationSpecV2::PlayState::Paused;
                    else if (css_detail::eqIgnoreCase(val, "running")) as.play_state = AnimationSpecV2::PlayState::Running;
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

void accumulateSelectorInvalidationFlags(const CompiledSelector& sel,
                                         uint16_t& ancestor_pseudo_mask,
                                         bool& has_ancestor_combinators,
                                         bool& has_structural_or_sibling) noexcept {
    constexpr uint16_t kStructuralMask =
        kPseudoFirstChild | kPseudoLastChild | kPseudoFirstOfType | kPseudoLastOfType | kPseudoEmpty;
    for (size_t k = 0; k < sel.steps.size(); ++k) {
        const SelectorStep& st = sel.steps[k];
        if ((st.pseudo_mask & kStructuralMask) != 0 || !st.nth_rules.empty()) {
            has_structural_or_sibling = true;
        }
        if (st.combinator == SelectorCombinator::NextSibling ||
            st.combinator == SelectorCombinator::SubsequentSibling) {
            has_structural_or_sibling = true;
        }
        if (k > 0) {
            if (st.combinator == SelectorCombinator::Descendant ||
                st.combinator == SelectorCombinator::Child) {
                has_ancestor_combinators = true;
            }
            ancestor_pseudo_mask |= st.pseudo_mask;
            for (const CompiledSelector& ns : st.not_selectors) {
                for (const SelectorStep& nst : ns.steps) ancestor_pseudo_mask |= nst.pseudo_mask;
            }
            for (const auto& grp : st.is_groups) {
                for (const CompiledSelector& gs : grp) {
                    for (const SelectorStep& gst : gs.steps) ancestor_pseudo_mask |= gst.pseudo_mask;
                }
            }
        }
        for (const CompiledSelector& ns : st.not_selectors) {
            accumulateSelectorInvalidationFlags(
                ns, ancestor_pseudo_mask, has_ancestor_combinators, has_structural_or_sibling);
        }
        for (const auto& grp : st.is_groups) {
            for (const CompiledSelector& gs : grp) {
                accumulateSelectorInvalidationFlags(
                    gs, ancestor_pseudo_mask, has_ancestor_combinators, has_structural_or_sibling);
            }
        }
    }
}

} // namespace

void applyDeclaration(const CSSDeclaration& decl,
                      std::string_view string_arena,
                      AtomTable& atoms,
                      ComputedStyleCore& style,
                      const StyleResolveContext* ctx) {
    applyDeclarationInternal(decl, string_arena, atoms, style, ctx, 0);
}

// ============================================================================
// StyleSheetV2
// ============================================================================

void StyleSheetV2::clear() {
    rules_.clear();
    declarations_.clear();
    font_faces_.clear();
    keyframes_.clear();
    media_queries_.clear();
    custom_prop_entries_.clear();
    string_arena_.clear();
    by_id_.clear();
    by_class_.clear();
    by_tag_.clear();
    universal_.clear();
    root_custom_props_.clear();
    ancestor_pseudo_mask_ = kPseudoNone;
    has_ancestor_combinators_ = false;
    has_structural_or_sibling_ = false;
}

const KeyframesRuleV2* StyleSheetV2::findKeyframes(std::string_view name) const noexcept {
    for (size_t i = keyframes_.size(); i > 0u; --i) {
        if (keyframes_[i - 1u].name == name) {
            return &keyframes_[i - 1u];
        }
    }
    return nullptr;
}

void StyleSheetV2::indexRule(uint32_t rule_index) {
    const CompiledSelector& sel = rules_[rule_index].selector;
    accumulateSelectorInvalidationFlags(
        sel, ancestor_pseudo_mask_, has_ancestor_combinators_, has_structural_or_sibling_);
    if (const DongAtomId id = sel.keyId(); id != DONG_ATOM_INVALID) {
        by_id_[id].push_back(rule_index);
    } else if (const DongAtomId cls = sel.keyClass(); cls != DONG_ATOM_INVALID) {
        by_class_[cls].push_back(rule_index);
    } else if (const DongAtomId tag = sel.keyTag(); tag != DONG_ATOM_INVALID) {
        by_tag_[tag].push_back(rule_index);
    } else {
        universal_.push_back(rule_index);
    }
}

void StyleSheetV2::parse(std::string_view css_text, AtomTable& atoms, std::string_view base_dir) {
    uint32_t order = static_cast<uint32_t>(rules_.size());
    parseBlock(css_text, atoms, base_dir, UINT32_MAX, order);
}

void StyleSheetV2::parseBlock(std::string_view css_text,
                              AtomTable& atoms,
                              std::string_view base_dir,
                              uint32_t media_query_index,
                              uint32_t& order) {
    size_t i = 0;
    const size_t n = css_text.size();

    while (i < n) {
        i = css_detail::skipWsAndComments(css_text, i);
        if (i >= n) break;

        const size_t head_start = i;
        char quote = '\0';
        while (i < n) {
            const char c = css_text[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < n) { i += 2; continue; }
                if (c == quote) quote = '\0';
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < n && css_text[i + 1] == '*') {
                i += 2;
                while (i + 1 < n && !(css_text[i] == '*' && css_text[i + 1] == '/')) ++i;
                i = (i + 1 < n) ? i + 2 : n;
                continue;
            }
            if (c == '"' || c == '\'') { quote = c; ++i; continue; }
            if (c == '{' || c == ';') break;
            ++i;
        }
        if (i >= n) break;
        const std::string_view head = css_detail::trimSpace(css_text.substr(head_start, i - head_start));
        const char term = css_text[i++];
        if (term == ';') continue;

        const size_t body_start = i;
        int depth = 1;
        quote = '\0';
        while (i < n && depth > 0) {
            const char c = css_text[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < n) { i += 2; continue; }
                if (c == quote) quote = '\0';
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < n && css_text[i + 1] == '*') {
                i += 2;
                while (i + 1 < n && !(css_text[i] == '*' && css_text[i + 1] == '/')) ++i;
                i = (i + 1 < n) ? i + 2 : n;
                continue;
            }
            if (c == '"' || c == '\'') { quote = c; ++i; continue; }
            if (c == '{') ++depth;
            else if (c == '}') --depth;
            ++i;
        }
        const size_t body_end = (depth == 0) ? (i - 1) : i;
        const std::string_view body = css_text.substr(body_start, body_end - body_start);

        if (head.empty()) continue;

        if (head.front() == '@') {
            if (css_detail::startsWithCI(head, "@font-face")) {
                std::vector<RawDeclaration> raws;
                tokenizeDeclarations(body, raws);
                FontFaceRuleV2 ff{};
                for (const RawDeclaration& rd : raws) {
                    if (css_detail::eqIgnoreCase(rd.name, "font-family")) {
                        ff.family = css_detail::stripCssQuotes(rd.value);
                    } else if (css_detail::eqIgnoreCase(rd.name, "src")) {
                        ff.src_url = css_detail::pickFontFaceSrcUrl(rd.value, base_dir);
                    } else if (css_detail::eqIgnoreCase(rd.name, "font-weight")) {
                        const std::string_view wv = css_detail::trimSpace(rd.value);
                        int32_t wi = 0;
                        if (css_detail::eqIgnoreCase(wv, "bold")) ff.weight = 700;
                        else if (css_detail::eqIgnoreCase(wv, "normal")) ff.weight = 400;
                        else if (css_detail::parseIntExact(wv, &wi) && wi >= 100 && wi <= 1000) {
                            ff.weight = static_cast<uint16_t>(wi);
                        }
                    } else if (css_detail::eqIgnoreCase(rd.name, "font-style")) {
                        const std::string_view sv = css_detail::trimSpace(rd.value);
                        if (css_detail::eqIgnoreCase(sv, "italic") || css_detail::eqIgnoreCase(sv, "oblique")) {
                            ff.italic = true;
                        }
                    }
                }
                if (!ff.family.empty() && !ff.src_url.empty()) {
                    font_faces_.push_back(std::move(ff));
                }
            } else if (css_detail::startsWithCI(head, "@media")) {
                const std::string_view mq_expr = css_detail::trimSpace(head.substr(6));
                const uint32_t mq_idx = static_cast<uint32_t>(media_queries_.size());
                media_queries_.push_back(css_detail::parseMediaQueryHeader(mq_expr));
                parseBlock(body, atoms, base_dir, mq_idx, order);
            } else if (css_detail::startsWithCI(head, "@keyframes") ||
                       css_detail::startsWithCI(head, "@-webkit-keyframes")) {
                const size_t pref_len = css_detail::startsWithCI(head, "@-webkit-keyframes") ? 18u : 10u;
                const std::string kf_name = css_detail::stripCssQuotes(css_detail::trimSpace(head.substr(pref_len)));
                if (!kf_name.empty()) {
                    KeyframesRuleV2 kf{};
                    kf.name = kf_name;
                    size_t ki = 0;
                    const size_t kn = body.size();
                    while (ki < kn) {
                        ki = css_detail::skipWsAndComments(body, ki);
                        if (ki >= kn) break;
                        const size_t ks = ki;
                        while (ki < kn && body[ki] != '{') ++ki;
                        if (ki >= kn) break;
                        const std::string_view sel_str = css_detail::trimSpace(body.substr(ks, ki - ks));
                        ++ki;
                        const size_t bs = ki;
                        int kd = 1;
                        while (ki < kn && kd > 0) {
                            if (body[ki] == '{') ++kd;
                            else if (body[ki] == '}') --kd;
                            ++ki;
                        }
                        const size_t be = (kd == 0) ? (ki - 1) : ki;
                        const std::string_view kbody = body.substr(bs, be - bs);
                        const uint32_t d_off = static_cast<uint32_t>(declarations_.size());
                        compileDeclarations(kbody, atoms, string_arena_, declarations_);
                        const uint32_t d_cnt = static_cast<uint32_t>(declarations_.size()) - d_off;
                        if (d_cnt > 0u) {
                            std::vector<std::string_view> stops;
                            css_detail::splitTopLevelComma(sel_str, stops);
                            for (std::string_view st : stops) {
                                st = css_detail::trimSpace(st);
                                float pct = -1.0f;
                                if (css_detail::eqIgnoreCase(st, "from")) {
                                    pct = 0.0f;
                                } else if (css_detail::eqIgnoreCase(st, "to")) {
                                    pct = 1.0f;
                                } else if (!st.empty() && st.back() == '%') {
                                    float v = 0.0f;
                                    if (css_detail::parseFloatExact(st.substr(0, st.size() - 1), &v)) {
                                        pct = std::clamp(v * 0.01f, 0.0f, 1.0f);
                                    }
                                }
                                if (pct >= 0.0f) {
                                    kf.stops.push_back(KeyframeStopV2{pct, d_off, d_cnt});
                                }
                            }
                        }
                    }
                    if (!kf.stops.empty()) {
                        std::stable_sort(kf.stops.begin(), kf.stops.end(),
                                         [](const KeyframeStopV2& a, const KeyframeStopV2& b) {
                                             return a.offset < b.offset;
                                         });
                        keyframes_.push_back(std::move(kf));
                    }
                }
            }
            continue;
        }

        std::vector<CompiledSelector> sels;
        if (!parseSelectorList(head, atoms, sels)) continue;

        uint32_t cp_off = static_cast<uint32_t>(custom_prop_entries_.size());
        uint16_t cp_cnt = 0;
        if (body.find("--") != std::string_view::npos) {
            bool collects_root_vars = false;
            if (media_query_index == UINT32_MAX) {
                for (const CompiledSelector& sel : sels) {
                    if (sel.steps.size() == 1 && sel.pseudo_element == DONG_PSEUDO_NONE) {
                        const SelectorStep& st = sel.steps[0];
                        const bool unqualified = st.id == DONG_ATOM_INVALID &&
                                                 st.classes.empty() && st.attrs.empty() &&
                                                 st.not_selectors.empty() && st.is_groups.empty() &&
                                                 st.nth_rules.empty();
                        if (unqualified &&
                            ((st.pseudo_mask == kPseudoRoot) ||
                             (st.pseudo_mask == kPseudoNone &&
                              (st.universal || st.tag == static_cast<DongAtomId>(BuiltinAtom::Html))))) {
                            collects_root_vars = true;
                            break;
                        }
                    }
                }
            }
            std::vector<RawDeclaration> raws;
            tokenizeDeclarations(body, raws);
            for (const RawDeclaration& rd : raws) {
                if (rd.name.size() > 2 && rd.name[0] == '-' && rd.name[1] == '-') {
                    if (collects_root_vars) {
                        root_custom_props_[std::string(rd.name)] = std::string(rd.value);
                    }
                    CustomPropEntryV2 entry{};
                    entry.name_offset = static_cast<uint32_t>(string_arena_.size());
                    entry.name_len = static_cast<uint16_t>(std::min<size_t>(rd.name.size(), UINT16_MAX));
                    string_arena_.append(rd.name.data(), entry.name_len);
                    entry.val_offset = static_cast<uint32_t>(string_arena_.size());
                    entry.val_len = static_cast<uint32_t>(rd.value.size());
                    string_arena_.append(rd.value.data(), rd.value.size());
                    custom_prop_entries_.push_back(entry);
                    if (cp_cnt < UINT16_MAX) ++cp_cnt;
                }
            }
        }

        const uint32_t decl_off = static_cast<uint32_t>(declarations_.size());
        compileDeclarations(body, atoms, string_arena_, declarations_);
        const uint32_t decl_cnt = static_cast<uint32_t>(declarations_.size()) - decl_off;
        if (decl_cnt == 0 && cp_cnt == 0) continue;

        for (CompiledSelector& sel : sels) {
            const uint32_t ridx = static_cast<uint32_t>(rules_.size());
            CSSRuleV2 rule{};
            rule.selector = std::move(sel);
            rule.decl_offset = decl_off;
            rule.decl_count = decl_cnt;
            rule.source_order = order++;
            rule.media_query_index = media_query_index;
            rule.custom_prop_offset = cp_off;
            rule.custom_prop_count = cp_cnt;
            rules_.push_back(std::move(rule));
            indexRule(ridx);
        }
    }
}

void StyleSheetV2::collectMatchingRules(const DOMArena& arena,
                                        DongNodeHandle node,
                                        AncestorBloomFilter ancestor_bloom,
                                        std::vector<MatchedRule>& out,
                                        MatchStats* stats,
                                        float viewport_w,
                                        float viewport_h,
                                        bool prefer_dark) const {
    out.clear();
    const ElementData* e = arena.getElement(node);
    if (!e) return;

    auto checkBucket = [&](const std::vector<uint32_t>& bucket) {
        for (uint32_t ridx : bucket) {
            const CSSRuleV2& r = rules_[ridx];
            if (stats) ++stats->candidates_checked;
            if (r.selector.pseudo_element != DONG_PSEUDO_NONE) continue;
            if (r.media_query_index != UINT32_MAX) {
                if (r.media_query_index >= media_queries_.size()) continue;
                const float vw = viewport_w > 0.0f ? viewport_w : 800.0f;
                const float vh = viewport_h > 0.0f ? viewport_h : 600.0f;
                if (!media_queries_[r.media_query_index].matches(vw, vh, prefer_dark)) continue;
            }
            if (r.selector.ancestor_bloom_mask != 0 && ancestor_bloom.bits != 0 &&
                !ancestor_bloom.mayContain(r.selector.ancestor_bloom_mask)) {
                if (stats) ++stats->bloom_pruned;
                continue;
            }
            if (css_detail::matchSelectorIgnoringPseudoElem(arena, node, r.selector)) {
                if (stats) ++stats->matched;
                out.push_back(MatchedRule{ridx, r.selector.specificity, r.source_order});
            }
        }
    };

    if (e->id_atom != DONG_ATOM_INVALID) {
        if (auto it = by_id_.find(e->id_atom); it != by_id_.end()) checkBucket(it->second);
    }
    for (DongAtomId cls : arena.classes(node)) {
        if (auto it = by_class_.find(cls); it != by_class_.end()) checkBucket(it->second);
    }
    if (e->tag != DONG_ATOM_INVALID) {
        if (auto it = by_tag_.find(e->tag); it != by_tag_.end()) checkBucket(it->second);
    }
    checkBucket(universal_);

    if (out.size() > 1) {
        std::sort(out.begin(), out.end(), [](const MatchedRule& a, const MatchedRule& b) {
            if (a.specificity != b.specificity) return a.specificity < b.specificity;
            return a.source_order < b.source_order;
        });
    }
}

void StyleSheetV2::collectMatchingPseudoRules(const DOMArena& arena,
                                              DongNodeHandle node,
                                              uint8_t pseudo_element,
                                              AncestorBloomFilter ancestor_bloom,
                                              std::vector<MatchedRule>& out,
                                              float viewport_w,
                                              float viewport_h,
                                              bool prefer_dark) const {
    out.clear();
    if (pseudo_element == DONG_PSEUDO_NONE) return;
    const ElementData* e = arena.getElement(node);
    if (!e) return;

    auto checkBucket = [&](const std::vector<uint32_t>& bucket) {
        for (uint32_t ridx : bucket) {
            const CSSRuleV2& r = rules_[ridx];
            if (r.selector.pseudo_element != pseudo_element) continue;
            if (r.media_query_index != UINT32_MAX) {
                if (r.media_query_index >= media_queries_.size()) continue;
                const float vw = viewport_w > 0.0f ? viewport_w : 800.0f;
                const float vh = viewport_h > 0.0f ? viewport_h : 600.0f;
                if (!media_queries_[r.media_query_index].matches(vw, vh, prefer_dark)) continue;
            }
            if (r.selector.ancestor_bloom_mask != 0 && ancestor_bloom.bits != 0 &&
                !ancestor_bloom.mayContain(r.selector.ancestor_bloom_mask)) {
                continue;
            }
            if (css_detail::matchSelectorIgnoringPseudoElem(arena, node, r.selector)) {
                out.push_back(MatchedRule{ridx, r.selector.specificity, r.source_order});
            }
        }
    };

    if (e->id_atom != DONG_ATOM_INVALID) {
        if (auto it = by_id_.find(e->id_atom); it != by_id_.end()) checkBucket(it->second);
    }
    for (DongAtomId cls : arena.classes(node)) {
        if (auto it = by_class_.find(cls); it != by_class_.end()) checkBucket(it->second);
    }
    if (e->tag != DONG_ATOM_INVALID) {
        if (auto it = by_tag_.find(e->tag); it != by_tag_.end()) checkBucket(it->second);
    }
    checkBucket(universal_);

    if (out.size() > 1) {
        std::sort(out.begin(), out.end(), [](const MatchedRule& a, const MatchedRule& b) {
            if (a.specificity != b.specificity) return a.specificity < b.specificity;
            return a.source_order < b.source_order;
        });
    }
}

void StyleSheetV2::computeCascade(const DOMArena& arena,
                                  DongNodeHandle node,
                                  AncestorBloomFilter ancestor_bloom,
                                  AtomTable& atoms,
                                  ComputedStyleCore& out_style,
                                  PropertyBitset* out_set_mask,
                                  PropertyBitset* out_important_mask,
                                  MatchStats* stats) const {
    std::vector<MatchedRule> matched;
    collectMatchingRules(arena, node, ancestor_bloom, matched, stats);

    PropertyBitset local_imp{};
    PropertyBitset* imp = out_important_mask ? out_important_mask : &local_imp;

    ComputedStyleCore parent_snap{};
    const DongNodeHandle p = arena.parent(node);
    const bool has_parent_elem = (p.index != 0 && arena.nodeKind(p) == DONG_NODE_ELEMENT);
    if (has_parent_elem) {
        AncestorBloomFilter pbloom{};
        for (DongNodeHandle anc = arena.parent(p); anc.index != 0; anc = arena.parent(anc)) {
            if (arena.nodeKind(anc) == DONG_NODE_ELEMENT) pbloom.addElement(arena, anc);
        }
        computeCascade(arena, p, pbloom, atoms, parent_snap);
    }

    StyleResolveContext rctx{};
    rctx.custom_props = root_custom_props_.empty() ? nullptr : &root_custom_props_;
    rctx.parent_style = has_parent_elem ? &parent_snap : nullptr;
    if (has_parent_elem) {
        rctx.parent_font_size = parent_snap.font_size;
    }

    for (const MatchedRule& mr : matched) {
        const CSSRuleV2& r = rules_[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const CSSDeclaration& d = declarations_[r.decl_offset + k];
            if (d.isImportant()) continue;
            if (out_set_mask) out_set_mask->set(d.prop_id);
            if (!imp->test(d.prop_id)) {
                applyDeclaration(d, string_arena_, atoms, out_style, &rctx);
            }
        }
    }
    for (const MatchedRule& mr : matched) {
        const CSSRuleV2& r = rules_[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const CSSDeclaration& d = declarations_[r.decl_offset + k];
            if (!d.isImportant()) continue;
            if (out_set_mask) out_set_mask->set(d.prop_id);
            imp->set(d.prop_id);
            applyDeclaration(d, string_arena_, atoms, out_style, &rctx);
        }
    }
}

} // namespace dong::dom
