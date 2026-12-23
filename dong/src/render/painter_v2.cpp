#include "painter_v2.hpp"

#include <algorithm>
#include <cmath>

namespace dong::render::v2 {

namespace {

inline constexpr float kPi = 3.14159265358979323846f;

inline uint32_t toPremulRgba8(dom::StyleColor c) noexcept {
    return packRgba8Premul(c.r(), c.g(), c.b(), c.a());
}

inline RectF offsetRect(RectF r, float dx, float dy) noexcept {
    return RectF{r.x + dx, r.y + dy, r.w, r.h};
}

inline RectF paddingBoxOf(const LayoutBoxV2& b) noexcept {
    const float x = b.border_box.x + b.border[3];
    const float y = b.border_box.y + b.border[0];
    const float w = std::max(0.0f, b.border_box.w - b.border[3] - b.border[1]);
    const float h = std::max(0.0f, b.border_box.h - b.border[0] - b.border[2]);
    return RectF{x, y, w, h};
}

inline CornerRadiiV2 insetRadii(CornerRadiiV2 r, const float b[4]) noexcept {
    return CornerRadiiV2{
        std::max(0.0f, r.tl - std::max(b[0], b[3])),
        std::max(0.0f, r.tr - std::max(b[0], b[1])),
        std::max(0.0f, r.br - std::max(b[2], b[1])),
        std::max(0.0f, r.bl - std::max(b[2], b[3])),
    };
}

inline bool hasNonZeroRadii(const CornerRadiiV2& r) noexcept {
    return r.tl > 0.0f || r.tr > 0.0f || r.br > 0.0f || r.bl > 0.0f;
}

inline bool hasEllipticalPercentRadii(const dom::ComputedStyleCore& style, RectF bounds) noexcept {
    if (bounds.w <= 0.0f || bounds.h <= 0.0f || std::fabs(bounds.w - bounds.h) <= 0.5f) {
        return false;
    }
    for (int c = 0; c < 4; ++c) {
        if (style.isBorderRadiusPercent(c) && style.borderRadiusPercent(c) > 0.0f) {
            return true;
        }
    }
    return false;
}

inline uint8_t strokePatternFlags(uint8_t bstyle) noexcept {
    if (bstyle == DONG_BORDER_STYLE_DASHED) return kItemFlagStrokeDashed;
    if (bstyle == DONG_BORDER_STYLE_DOTTED) return kItemFlagStrokeDotted;
    return 0u;
}

inline void emitPatternedBorderSide(RectF seg, bool horizontal, uint8_t bstyle,
                                    uint32_t premul, DrawListEmitterV2& emitter) {
    if (seg.w <= 0.0f || seg.h <= 0.0f) return;
    if (bstyle != DONG_BORDER_STYLE_DASHED && bstyle != DONG_BORDER_STYLE_DOTTED) {
        emitter.emitRect(seg, premul);
        return;
    }
    const float thick = horizontal ? seg.h : seg.w;
    const float len = horizontal ? seg.w : seg.h;
    const bool dotted = (bstyle == DONG_BORDER_STYLE_DOTTED);
    const float dash = dotted ? std::max(thick, 1.5f) : std::max(thick * 3.0f, 4.0f);
    const float gap = dotted ? std::max(thick * 1.1f, 2.0f) : std::max(thick * 2.0f, 3.0f);
    const float step = std::max(2.0f, dash + gap);
    const float r = dotted ? (dash * 0.5f) : 0.0f;
    const CornerRadiiV2 cr{r, r, r, r};
    int count = 0;
    for (float pos = 0.0f; pos < len && count < 256; pos += step, ++count) {
        const float seg_len = std::min(dash, len - pos);
        if (seg_len <= 0.25f) break;
        const RectF piece = horizontal
            ? RectF{seg.x + pos, seg.y, seg_len, seg.h}
            : RectF{seg.x, seg.y + pos, seg.w, seg_len};
        if (dotted) emitter.emitRoundedRect(piece, premul, cr, 0.0f);
        else emitter.emitRect(piece, premul);
    }
}

inline bool isVisibleBorderStyle(uint8_t st) noexcept {
    return st != DONG_BORDER_STYLE_NONE &&
           st != DONG_BORDER_STYLE_HIDDEN &&
           st != DONG_BORDER_STYLE_UNSET;
}

inline float resolveInsetPx(dom::CompactLength len, float ref_size) noexcept {
    if (len.isPx()) return len.value();
    if (len.isPercent()) return (len.value() * 0.01f) * ref_size;
    return 0.0f;
}

inline bool isInsetDefined(dom::CompactLength len) noexcept {
    return len.isPx() || len.isPercent();
}

inline dom::StyleColor borderColorForSide(const dom::ComputedStyleCore& style, int side) noexcept {
    const auto& rare = style.rare();
    if (rare.has_border_side_color & (1u << side)) {
        return rare.border_side_color[side];
    }
    return style.border_color;
}

inline bool hasAnyExplicitPaddingOrBorder(const LayoutBoxV2& b) noexcept {
    return b.padding[0] > 0.0f || b.padding[1] > 0.0f || b.padding[2] > 0.0f || b.padding[3] > 0.0f ||
           b.border[0] > 0.0f || b.border[1] > 0.0f || b.border[2] > 0.0f || b.border[3] > 0.0f;
}

inline void emitOverlayScrollbars(RectF vp,
                                  float content_w,
                                  float content_h,
                                  float scroll_x,
                                  float scroll_y,
                                  bool allow_h,
                                  bool allow_v,
                                  DrawListEmitterV2& emitter) {
    constexpr float kBarThickness = 6.0f;
    constexpr float kBarInset = 2.0f;
    constexpr float kMinThumb = 24.0f;
    const uint32_t track_col = packRgba8Premul(128u, 140u, 160u, 36u);
    const uint32_t thumb_col = packRgba8Premul(176u, 194u, 220u, 148u);
    const CornerRadiiV2 bar_r{3.0f, 3.0f, 3.0f, 3.0f};

    const bool need_v = allow_v && (content_h > vp.h + 1.5f) && (vp.h >= 28.0f) && (vp.w >= 14.0f);
    const bool need_h = allow_h && (content_w > vp.w + 1.5f) && (vp.w >= 28.0f) && (vp.h >= 14.0f);

    if (need_v) {
        const float track_len = std::max(1.0f, vp.h - 2.0f * kBarInset - (need_h ? (kBarThickness + kBarInset) : 0.0f));
        const float track_x = vp.x + vp.w - kBarThickness - kBarInset;
        const float track_y = vp.y + kBarInset;
        emitter.emitRoundedRect(RectF{track_x, track_y, kBarThickness, track_len}, track_col, bar_r);
        const float ratio = std::clamp(vp.h / content_h, 0.0f, 1.0f);
        const float thumb_h = std::clamp(track_len * ratio, std::min(kMinThumb, track_len), track_len);
        const float max_sy = std::max(1.0f, content_h - vp.h);
        const float frac = std::clamp(scroll_y / max_sy, 0.0f, 1.0f);
        const float thumb_y = track_y + frac * (track_len - thumb_h);
        emitter.emitRoundedRect(RectF{track_x, thumb_y, kBarThickness, thumb_h}, thumb_col, bar_r);
    }
    if (need_h) {
        const float track_len = std::max(1.0f, vp.w - 2.0f * kBarInset - (need_v ? (kBarThickness + kBarInset) : 0.0f));
        const float track_x = vp.x + kBarInset;
        const float track_y = vp.y + vp.h - kBarThickness - kBarInset;
        emitter.emitRoundedRect(RectF{track_x, track_y, track_len, kBarThickness}, track_col, bar_r);
        const float ratio = std::clamp(vp.w / content_w, 0.0f, 1.0f);
        const float thumb_w = std::clamp(track_len * ratio, std::min(kMinThumb, track_len), track_len);
        const float max_sx = std::max(1.0f, content_w - vp.w);
        const float frac = std::clamp(scroll_x / max_sx, 0.0f, 1.0f);
        const float thumb_x = track_x + frac * (track_len - thumb_w);
        emitter.emitRoundedRect(RectF{thumb_x, track_y, thumb_w, kBarThickness}, thumb_col, bar_r);
    }
}

inline uint64_t packNodeHandle(DongNodeHandle h) noexcept {
    return (static_cast<uint64_t>(h.generation) << 32u) | static_cast<uint64_t>(h.index);
}

inline bool hasNonTranslateTransform(const dom::ComputedStyleCore& style) noexcept {
    if (style.hasDefaultRare()) return false;
    const auto& r = style.rare();
    return std::fabs(r.transform_sx - 1.0f) > 1e-4f ||
           std::fabs(r.transform_sy - 1.0f) > 1e-4f ||
           std::fabs(r.transform_rotate) > 1e-4f ||
           std::fabs(r.transform_skew_x) > 1e-4f ||
           std::fabs(r.transform_skew_y) > 1e-4f;
}

inline bool hasAnyTransform(const dom::ComputedStyleCore& style) noexcept {
    if (style.hasDefaultRare()) return false;
    if (hasNonTranslateTransform(style)) return true;
    const auto& r = style.rare();
    return std::fabs(r.transform_tx) > 1e-4f || std::fabs(r.transform_ty) > 1e-4f;
}

inline bool hasCssFilter(const dom::ComputedStyleCore& style) noexcept {
    return !style.hasDefaultRare() && !style.rare().filters.empty();
}

inline bool hasCssBackdropFilter(const dom::ComputedStyleCore& style) noexcept {
    return !style.hasDefaultRare() && !style.rare().backdrop_filters.empty();
}

inline void multiplyColorMatrix(float dst_r0[3], float dst_r1[3], float dst_r2[3], float dst_off[3],
                                const float m0[3], const float m1[3], const float m2[3], const float o[3]) noexcept {
    // dst' = M * dst + o
    float nr0[3], nr1[3], nr2[3], no[3];
    for (int j = 0; j < 3; ++j) {
        nr0[j] = m0[0] * dst_r0[j] + m0[1] * dst_r1[j] + m0[2] * dst_r2[j];
        nr1[j] = m1[0] * dst_r0[j] + m1[1] * dst_r1[j] + m1[2] * dst_r2[j];
        nr2[j] = m2[0] * dst_r0[j] + m2[1] * dst_r1[j] + m2[2] * dst_r2[j];
    }
    no[0] = m0[0] * dst_off[0] + m0[1] * dst_off[1] + m0[2] * dst_off[2] + o[0];
    no[1] = m1[0] * dst_off[0] + m1[1] * dst_off[1] + m1[2] * dst_off[2] + o[1];
    no[2] = m2[0] * dst_off[0] + m2[1] * dst_off[1] + m2[2] * dst_off[2] + o[2];
    for (int j = 0; j < 3; ++j) {
        dst_r0[j] = nr0[j];
        dst_r1[j] = nr1[j];
        dst_r2[j] = nr2[j];
        dst_off[j] = no[j];
    }
}

inline bool composeCssFilters(const std::vector<dom::FilterRecord>& list, FilterEffectV2& out) noexcept {
    out = FilterEffectV2{};
    if (list.empty()) return false;
    float r0[3] = {1.0f, 0.0f, 0.0f};
    float r1[3] = {0.0f, 1.0f, 0.0f};
    float r2[3] = {0.0f, 0.0f, 1.0f};
    float off[3] = {0.0f, 0.0f, 0.0f};
    float alpha_mul = 1.0f;
    bool color_touched = false;

    for (const auto& f : list) {
        switch (f.kind) {
            case dom::FilterRecord::Kind::Blur:
                out.blur_radius += std::max(0.0f, f.amount);
                break;
            case dom::FilterRecord::Kind::Brightness: {
                const float b = std::max(0.0f, f.amount);
                const float m0[3] = {b, 0.0f, 0.0f}, m1[3] = {0.0f, b, 0.0f}, m2[3] = {0.0f, 0.0f, b}, o[3] = {0, 0, 0};
                multiplyColorMatrix(r0, r1, r2, off, m0, m1, m2, o);
                color_touched = true;
                break;
            }
            case dom::FilterRecord::Kind::Contrast: {
                const float c = std::max(0.0f, f.amount);
                const float t = 0.5f * (1.0f - c);
                const float m0[3] = {c, 0.0f, 0.0f}, m1[3] = {0.0f, c, 0.0f}, m2[3] = {0.0f, 0.0f, c}, o[3] = {t, t, t};
                multiplyColorMatrix(r0, r1, r2, off, m0, m1, m2, o);
                color_touched = true;
                break;
            }
            case dom::FilterRecord::Kind::Grayscale: {
                const float s = 1.0f - std::clamp(f.amount, 0.0f, 1.0f);
                const float m0[3] = {0.2126f + 0.7874f * s, 0.7152f - 0.7152f * s, 0.0722f - 0.0722f * s};
                const float m1[3] = {0.2126f - 0.2126f * s, 0.7152f + 0.2848f * s, 0.0722f - 0.0722f * s};
                const float m2[3] = {0.2126f - 0.2126f * s, 0.7152f - 0.7152f * s, 0.0722f + 0.9278f * s};
                const float o[3] = {0, 0, 0};
                multiplyColorMatrix(r0, r1, r2, off, m0, m1, m2, o);
                color_touched = true;
                break;
            }
            case dom::FilterRecord::Kind::Saturate: {
                const float s = std::max(0.0f, f.amount);
                const float m0[3] = {0.213f + 0.787f * s, 0.715f - 0.715f * s, 0.072f - 0.072f * s};
                const float m1[3] = {0.213f - 0.213f * s, 0.715f + 0.285f * s, 0.072f - 0.072f * s};
                const float m2[3] = {0.213f - 0.213f * s, 0.715f - 0.715f * s, 0.072f + 0.928f * s};
                const float o[3] = {0, 0, 0};
                multiplyColorMatrix(r0, r1, r2, off, m0, m1, m2, o);
                color_touched = true;
                break;
            }
            case dom::FilterRecord::Kind::Sepia: {
                const float t = std::clamp(f.amount, 0.0f, 1.0f);
                const float inv = 1.0f - t;
                const float m0[3] = {inv + 0.393f * t, 0.769f * t, 0.189f * t};
                const float m1[3] = {0.349f * t, inv + 0.686f * t, 0.168f * t};
                const float m2[3] = {0.272f * t, 0.534f * t, inv + 0.131f * t};
                const float o[3] = {0, 0, 0};
                multiplyColorMatrix(r0, r1, r2, off, m0, m1, m2, o);
                color_touched = true;
                break;
            }
            case dom::FilterRecord::Kind::Invert: {
                const float t = std::clamp(f.amount, 0.0f, 1.0f);
                const float s = 1.0f - 2.0f * t;
                const float m0[3] = {s, 0.0f, 0.0f}, m1[3] = {0.0f, s, 0.0f}, m2[3] = {0.0f, 0.0f, s}, o[3] = {t, t, t};
                multiplyColorMatrix(r0, r1, r2, off, m0, m1, m2, o);
                color_touched = true;
                break;
            }
            case dom::FilterRecord::Kind::HueRotate: {
                const float rad = f.amount * (kPi / 180.0f);
                const float c = std::cos(rad);
                const float s = std::sin(rad);
                const float m0[3] = {0.213f + c * 0.787f - s * 0.213f, 0.715f - c * 0.715f - s * 0.715f, 0.072f - c * 0.072f + s * 0.928f};
                const float m1[3] = {0.213f - c * 0.213f + s * 0.143f, 0.715f + c * 0.285f + s * 0.140f, 0.072f - c * 0.072f - s * 0.283f};
                const float m2[3] = {0.213f - c * 0.213f - s * 0.787f, 0.715f - c * 0.715f + s * 0.715f, 0.072f + c * 0.928f + s * 0.072f};
                const float o[3] = {0, 0, 0};
                multiplyColorMatrix(r0, r1, r2, off, m0, m1, m2, o);
                color_touched = true;
                break;
            }
            case dom::FilterRecord::Kind::Opacity:
                alpha_mul *= std::clamp(f.amount, 0.0f, 1.0f);
                color_touched = true;
                break;
        }
    }

    for (int i = 0; i < 3; ++i) {
        out.color_row0[i] = r0[i];
        out.color_row1[i] = r1[i];
        out.color_row2[i] = r2[i];
        out.color_offset[i] = off[i];
    }
    out.color_offset[3] = alpha_mul;
    out.has_color_matrix = color_touched;
    return out.isActive();
}

inline bool createsRealStackingContext(const dom::ComputedStyleCore& style, bool is_root) noexcept {
    if (is_root) return true;
    if (style.position != DONG_POSITION_STATIC &&
        style.z_index != dom::ComputedStyleCore::kZIndexAuto) {
        return true;
    }
    if (style.opacity < 255) return true;
    if (hasAnyTransform(style)) return true;
    if (hasCssFilter(style) || hasCssBackdropFilter(style)) return true;
    if ((style.flags & dom::kStyleFlagIsolation) != 0) return true;
    return false;
}

inline Mat4V2 buildElementTransformMat4(const dom::ComputedStyleCore& style,
                                       RectF bounds,
                                       float acc_scroll_dx,
                                       float acc_scroll_dy) noexcept {
    Mat4V2 mat{};
    if (style.hasDefaultRare()) return mat;
    const auto& r = style.rare();
    const float tx = r.transform_tx_pct ? (r.transform_tx * 0.01f * bounds.w) : r.transform_tx;
    const float ty = r.transform_ty_pct ? (r.transform_ty * 0.01f * bounds.h) : r.transform_ty;
    const float ox = r.transform_origin_x_pct ? (r.transform_origin_x * 0.01f * bounds.w) : r.transform_origin_x;
    const float oy = r.transform_origin_y_pct ? (r.transform_origin_y * 0.01f * bounds.h) : r.transform_origin_y;
    const float cx = bounds.x + acc_scroll_dx + ox;
    const float cy = bounds.y + acc_scroll_dy + oy;

    const float rad = r.transform_rotate * (kPi / 180.0f);
    const float cs = std::cos(rad);
    const float sn = std::sin(rad);
    const float tkx = std::tan(r.transform_skew_x * (kPi / 180.0f));
    const float tky = std::tan(r.transform_skew_y * (kPi / 180.0f));
    const float sx = r.transform_sx;
    const float sy = r.transform_sy;

    const float k00 = sx;
    const float k01 = tkx * sy;
    const float k10 = tky * sx;
    const float k11 = sy;

    const float a = cs * k00 - sn * k10;
    const float b = sn * k00 + cs * k10;
    const float c = cs * k01 - sn * k11;
    const float d = sn * k01 + cs * k11;

    mat.m[0] = a;
    mat.m[1] = b;
    mat.m[4] = c;
    mat.m[5] = d;
    mat.m[12] = cx + tx - a * cx - c * cy;
    mat.m[13] = cy + ty - b * cx - d * cy;
    return mat;
}

} // namespace

const dom::ComputedStyleCore* PainterV2::getStyle(const PainterV2Input& input,
                                                  const dom::ElementData* elem) const noexcept {
    if (!elem || !input.styles) return nullptr;
    if (elem->style_index >= input.style_count) return nullptr;
    return &input.styles[elem->style_index];
}

bool PainterV2::lookupBox(const PainterV2Input& input,
                          DongNodeHandle node,
                          LayoutBoxV2& out) const {
    out = LayoutBoxV2{};
    if (!input.layout_lookup) return false;
    return input.layout_lookup(input.layout_ctx, node, out);
}

CornerRadiiV2 PainterV2::computeClampedRadii(const dom::ComputedStyleCore& style,
                                             RectF box) const noexcept {
    if (box.w <= 0.0f || box.h <= 0.0f) return {};
    const float min_dim = std::min(box.w, box.h);
    auto cornerPx = [&](int c) noexcept -> float {
        if (style.isBorderRadiusPercent(c)) {
            return std::max(0.0f, (style.borderRadiusPercent(c) * 0.01f) * min_dim);
        }
        return std::max(0.0f, style.borderRadiusPx(c));
    };
    CornerRadiiV2 r{
        cornerPx(0),
        cornerPx(1),
        cornerPx(2),
        cornerPx(3),
    };
    if (!hasNonZeroRadii(r)) return {};

    // CSS Backgrounds & Borders §5.5 overlapping corner scaling.
    float f = 1.0f;
    if (r.tl + r.tr > box.w) f = std::min(f, box.w / (r.tl + r.tr));
    if (r.bl + r.br > box.w) f = std::min(f, box.w / (r.bl + r.br));
    if (r.tl + r.bl > box.h) f = std::min(f, box.h / (r.tl + r.bl));
    if (r.tr + r.br > box.h) f = std::min(f, box.h / (r.tr + r.br));
    if (f < 1.0f) {
        r.tl *= f;
        r.tr *= f;
        r.br *= f;
        r.bl *= f;
    }
    return r;
}

bool PainterV2::isScrollContainer(const dom::ComputedStyleCore& style) const noexcept {
    return style.overflow_x == DONG_OVERFLOW_SCROLL ||
           style.overflow_x == DONG_OVERFLOW_AUTO ||
           style.overflow_y == DONG_OVERFLOW_SCROLL ||
           style.overflow_y == DONG_OVERFLOW_AUTO;
}

bool PainterV2::clipsOverflow(const dom::ComputedStyleCore& style) const noexcept {
    return style.overflow_x == DONG_OVERFLOW_HIDDEN ||
           style.overflow_x == DONG_OVERFLOW_CLIP ||
           style.overflow_x == DONG_OVERFLOW_SCROLL ||
           style.overflow_x == DONG_OVERFLOW_AUTO ||
           style.overflow_y == DONG_OVERFLOW_HIDDEN ||
           style.overflow_y == DONG_OVERFLOW_CLIP ||
           style.overflow_y == DONG_OVERFLOW_SCROLL ||
           style.overflow_y == DONG_OVERFLOW_AUTO;
}

void PainterV2::computeStickyOffset(const dom::ComputedStyleCore& style,
                                    const LayoutBoxV2& box,
                                    const ContainingBlock& cb,
                                    const ScrollFrame& sf,
                                    float inherited_dx,
                                    float inherited_dy,
                                    float& out_dx,
                                    float& out_dy) const noexcept {
    out_dx = 0.0f;
    out_dy = 0.0f;
    if (style.position != DONG_POSITION_STICKY) return;

    const auto& rare = style.rare();
    const float el_x = box.border_box.x + inherited_dx;
    const float el_y = box.border_box.y + inherited_dy;
    const float el_w = box.border_box.w;
    const float el_h = box.border_box.h;
    const RectF& pad = cb.padding_box;

    // Viewport in un-scrolled layout space (already shifted by ancestor sticky offsets).
    const float vp_top = sf.viewport.y + sf.scroll_y;
    const float vp_bottom = vp_top + sf.viewport.h;
    const float vp_left = sf.viewport.x + sf.scroll_x;
    const float vp_right = vp_left + sf.viewport.w;

    // Vertical sticky clamped strictly to containing block's padding box.
    if (isInsetDefined(rare.inset[0])) {
        const float top_px = resolveInsetPx(rare.inset[0], sf.viewport.h);
        const float desired_y = vp_top + top_px;
        const float max_dy = std::max(0.0f, (pad.y + pad.h) - (el_y + el_h));
        out_dy = std::clamp(desired_y - el_y, 0.0f, max_dy);
    } else if (isInsetDefined(rare.inset[2])) {
        const float bottom_px = resolveInsetPx(rare.inset[2], sf.viewport.h);
        const float desired_y = (vp_bottom - bottom_px) - el_h;
        const float min_dy = std::min(0.0f, pad.y - el_y);
        out_dy = std::clamp(desired_y - el_y, min_dy, 0.0f);
    }

    // Horizontal sticky clamped strictly to containing block's padding box.
    if (isInsetDefined(rare.inset[3])) {
        const float left_px = resolveInsetPx(rare.inset[3], sf.viewport.w);
        const float desired_x = vp_left + left_px;
        const float max_dx = std::max(0.0f, (pad.x + pad.w) - (el_x + el_w));
        out_dx = std::clamp(desired_x - el_x, 0.0f, max_dx);
    } else if (isInsetDefined(rare.inset[1])) {
        const float right_px = resolveInsetPx(rare.inset[1], sf.viewport.w);
        const float desired_x = (vp_right - right_px) - el_w;
        const float min_dx = std::min(0.0f, pad.x - el_x);
        out_dx = std::clamp(desired_x - el_x, min_dx, 0.0f);
    }
}

void PainterV2::emitBorders(const dom::ComputedStyleCore& style,
                            RectF bounds,
                            const CornerRadiiV2& radii,
                            DrawListEmitterV2& emitter) {
    const float w_t = style.borderWidthPx(0);
    const float w_r = style.borderWidthPx(1);
    const float w_b = style.borderWidthPx(2);
    const float w_l = style.borderWidthPx(3);

    const bool v_t = w_t > 0.0f && isVisibleBorderStyle(style.borderStyle(0));
    const bool v_r = w_r > 0.0f && isVisibleBorderStyle(style.borderStyle(1));
    const bool v_b = w_b > 0.0f && isVisibleBorderStyle(style.borderStyle(2));
    const bool v_l = w_l > 0.0f && isVisibleBorderStyle(style.borderStyle(3));
    if (!v_t && !v_r && !v_b && !v_l) return;

    const dom::StyleColor c_t = borderColorForSide(style, 0);
    const dom::StyleColor c_r = borderColorForSide(style, 1);
    const dom::StyleColor c_b = borderColorForSide(style, 2);
    const dom::StyleColor c_l = borderColorForSide(style, 3);

    const uint8_t st_t = style.borderStyle(0);
    const uint8_t st_r = style.borderStyle(1);
    const uint8_t st_b = style.borderStyle(2);
    const uint8_t st_l = style.borderStyle(3);

    const bool uniform =
        v_t && v_r && v_b && v_l &&
        std::fabs(w_t - w_r) < 1e-3f && std::fabs(w_t - w_b) < 1e-3f &&
        std::fabs(w_t - w_l) < 1e-3f &&
        c_t == c_r && c_t == c_b && c_t == c_l &&
        st_t == st_r && st_t == st_b && st_t == st_l;

    if (uniform) {
        if (!c_t.isTransparent()) {
            const uint8_t extra = static_cast<uint8_t>(
                strokePatternFlags(st_t) |
                (hasEllipticalPercentRadii(style, bounds) ? kItemFlagEllipticalRadii : 0u));
            emitter.emitRoundedRect(bounds, toPremulRgba8(c_t), radii, w_t, extra);
        }
        return;
    }

    // Per-side border segments.
    if (v_t && !c_t.isTransparent()) {
        emitPatternedBorderSide(RectF{bounds.x, bounds.y, bounds.w, w_t}, true, st_t, toPremulRgba8(c_t), emitter);
    }
    if (v_b && !c_b.isTransparent()) {
        emitPatternedBorderSide(RectF{bounds.x, bounds.y + bounds.h - w_b, bounds.w, w_b}, true, st_b, toPremulRgba8(c_b), emitter);
    }
    if (v_l && !c_l.isTransparent()) {
        emitPatternedBorderSide(RectF{bounds.x, bounds.y + (v_t ? w_t : 0.0f), w_l,
                                      std::max(0.0f, bounds.h - (v_t ? w_t : 0.0f) - (v_b ? w_b : 0.0f))},
                                false, st_l, toPremulRgba8(c_l), emitter);
    }
    if (v_r && !c_r.isTransparent()) {
        emitPatternedBorderSide(RectF{bounds.x + bounds.w - w_r, bounds.y + (v_t ? w_t : 0.0f), w_r,
                                      std::max(0.0f, bounds.h - (v_t ? w_t : 0.0f) - (v_b ? w_b : 0.0f))},
                                false, st_r, toPremulRgba8(c_r), emitter);
    }
}

void PainterV2::paintElementBox(const PainterV2Input& input,
                                DongNodeHandle node,
                                const dom::ElementData& elem,
                                const dom::ComputedStyleCore& style,
                                const LayoutBoxV2& box,
                                float sticky_dx,
                                float sticky_dy,
                                DrawListEmitterV2& emitter,
                                PainterV2Stats& stats) {
    if (style.visibility != DONG_VISIBILITY_VISIBLE) return;
    const RectF bounds = offsetRect(box.border_box, sticky_dx, sticky_dy);
    if (bounds.w <= 0.0f || bounds.h <= 0.0f) return;

    const CornerRadiiV2 radii = computeClampedRadii(style, bounds);
    const auto& rare = style.rare();
    const bool has_radii = hasNonZeroRadii(radii);
    const uint8_t ellip_flag = hasEllipticalPercentRadii(style, bounds) ? kItemFlagEllipticalRadii : 0u;

    // 1. Outer box shadows (CSS Backgrounds L3 §7.1: last listed shadow paints first / bottom-most).
    for (size_t si = rare.box_shadows.size(); si > 0u; --si) {
        const auto& sh = rare.box_shadows[si - 1u];
        if (sh.inset || sh.color.isTransparent()) continue;
        emitter.emitShadow(bounds, toPremulRgba8(sh.color), radii,
                           sh.blur, sh.spread, sh.offset_x, sh.offset_y, false, ellip_flag);
    }

    // 1b. CSS backdrop-filter (blurs / color-adjusts backdrop behind translucent background).
    if (!style.hasDefaultRare() && !rare.backdrop_filters.empty()) {
        FilterEffectV2 bf{};
        if (composeCssFilters(rare.backdrop_filters, bf)) {
            emitter.emitBackdropFilter(bounds, bf, radii, ellip_flag);
        }
    }

    const bool bg_clip_text = (!style.hasDefaultRare() && rare.background_clip == dom::StyleRareData::kBgClipText);

    // 2. Background color (solid rect fast-path when all corner radii == 0).
    if (!bg_clip_text && !style.background_color.isTransparent()) {
        const uint32_t premul = toPremulRgba8(style.background_color);
        if (has_radii) {
            emitter.emitRoundedRect(bounds, premul, radii, 0.0f, ellip_flag);
        } else {
            emitter.emitRect(bounds, premul);
        }
    }

    // 3. Gradient fills (multi-layer extra_bg_gradients bottom-to-top, then primary gradient).
    auto emitRawGradientLayer = [&](dom::GradientKind kind, uint8_t repeating, float angle_deg,
                                    float cx, float cy, float rx, float ry,
                                    const std::vector<dom::GradientStopRecord>& raw_stops) {
        if (raw_stops.empty()) return;
        grad_stop_scratch_.clear();
        grad_stop_scratch_.reserve(raw_stops.size());
        for (const auto& s : raw_stops) {
            DongGradientStopV2 ds{};
            const uint32_t premul = toPremulRgba8(s.color);
            unpackRgba8ToFloat4(premul, ds.color);
            ds.pos = s.position;
            grad_stop_scratch_.push_back(ds);
        }
        uint8_t extra_flags = ellip_flag;
        if (repeating != 0u) extra_flags |= kItemFlagRepeating;
        switch (kind) {
            case dom::GradientKind::Radial:
                emitter.emitRadialGradient(bounds, radii, cx, cy, rx, ry,
                                           grad_stop_scratch_.data(),
                                           static_cast<uint32_t>(grad_stop_scratch_.size()),
                                           extra_flags);
                break;
            case dom::GradientKind::Conic:
                emitter.emitConicGradient(bounds, radii, angle_deg * (kPi / 180.0f), cx, cy,
                                          grad_stop_scratch_.data(),
                                          static_cast<uint32_t>(grad_stop_scratch_.size()),
                                          extra_flags);
                break;
            case dom::GradientKind::Linear:
            case dom::GradientKind::None:
            default:
                emitter.emitLinearGradient(bounds, radii, angle_deg * (kPi / 180.0f),
                                           grad_stop_scratch_.data(),
                                           static_cast<uint32_t>(grad_stop_scratch_.size()),
                                           extra_flags);
                break;
        }
    };

    if (!bg_clip_text && !rare.extra_bg_gradients.empty()) {
        for (size_t gi = rare.extra_bg_gradients.size(); gi > 0u; --gi) {
            const auto& eg = rare.extra_bg_gradients[gi - 1u];
            emitRawGradientLayer(eg.kind, eg.repeating, eg.angle_deg,
                                 eg.cx, eg.cy, eg.rx, eg.ry, eg.stops);
        }
    }

    GradientMetaV2 grad{};
    bool has_grad = false;
    if (!bg_clip_text && input.resolve_gradient &&
        input.resolve_gradient(input.gradient_ctx, node, style, grad) &&
        grad.kind != GradientMetaV2::Kind::None && grad.stops && grad.stop_count > 0) {
        has_grad = true;
    } else if (!bg_clip_text && !rare.gradient_stops.empty()) {
        emitRawGradientLayer(rare.gradient_kind, rare.gradient_repeating, rare.gradient_angle_deg,
                             rare.gradient_cx, rare.gradient_cy, rare.gradient_rx, rare.gradient_ry,
                             rare.gradient_stops);
    }
    if (has_grad) {
        uint8_t extra_flags = ellip_flag;
        if (grad.repeating) extra_flags |= kItemFlagRepeating;
        if (grad.stops_straight_alpha) extra_flags |= kItemFlagGradStopStraight;
        switch (grad.kind) {
            case GradientMetaV2::Kind::Linear:
                emitter.emitLinearGradient(bounds, radii, grad.angle_rad,
                                           grad.stops, grad.stop_count, extra_flags);
                break;
            case GradientMetaV2::Kind::Radial:
                emitter.emitRadialGradient(bounds, radii, grad.cx_norm, grad.cy_norm,
                                           grad.rx_norm, grad.ry_norm,
                                           grad.stops, grad.stop_count, extra_flags);
                break;
            case GradientMetaV2::Kind::Conic:
                emitter.emitConicGradient(bounds, radii, grad.from_rad, grad.cx_norm, grad.cy_norm,
                                          grad.stops, grad.stop_count, extra_flags);
                break;
            case GradientMetaV2::Kind::None:
                break;
        }
    }

    // 4a. <video> element payload (decoded GPU YUV/packed frame, poster fallback, placeholder, controls).
    bool painted_video_frame = false;
    if (elem.tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video)) {
        VideoMetaV2 vm{};
        const bool resolved_video = input.resolve_video &&
                                    input.resolve_video(input.video_ctx, node, style, box, vm);
        if (resolved_video && vm.has_frame && vm.frame.video_id != 0u) {
            const RectF vid_rect = vm.has_custom_rect
                                       ? offsetRect(vm.custom_rect, sticky_dx, sticky_dy)
                                       : bounds;
            const bool needs_clip = vm.has_custom_rect &&
                (vid_rect.x < bounds.x - 0.5f || vid_rect.y < bounds.y - 0.5f ||
                 vid_rect.x + vid_rect.w > bounds.x + bounds.w + 0.5f ||
                 vid_rect.y + vid_rect.h > bounds.y + bounds.h + 0.5f);
            if (needs_clip) {
                if (has_radii) emitter.pushClipRoundedRect(bounds, radii, ellip_flag);
                else emitter.pushClipRect(bounds);
            }
            const CornerRadiiV2 use_r = needs_clip ? CornerRadiiV2{} : radii;
            const uint8_t use_f = needs_clip ? 0u : ellip_flag;
            emitter.emitVideoFrame(vid_rect, vm.frame, use_r, vm.tint_premul_rgba8, use_f);
            if (needs_clip) emitter.popClip();
            painted_video_frame = true;
        } else {
            // Try poster image via resolve_image; if absent, paint clean video placeholder.
            ImageMetaV2 poster{};
            if (input.resolve_image && input.resolve_image(input.image_ctx, node, style, poster) &&
                poster.image_id != 0u) {
                const RectF img_rect = poster.has_custom_rect
                                           ? offsetRect(poster.custom_rect, sticky_dx, sticky_dy)
                                           : bounds;
                const bool needs_clip = poster.has_custom_rect &&
                    (img_rect.x < bounds.x - 0.5f || img_rect.y < bounds.y - 0.5f ||
                     img_rect.x + img_rect.w > bounds.x + bounds.w + 0.5f ||
                     img_rect.y + img_rect.h > bounds.y + bounds.h + 0.5f);
                if (needs_clip) {
                    if (has_radii) emitter.pushClipRoundedRect(bounds, radii, ellip_flag);
                    else emitter.pushClipRect(bounds);
                }
                emitter.emitImage(img_rect, poster.image_id, poster.uv, poster.tint_premul_rgba8,
                                  needs_clip ? CornerRadiiV2{} : radii, poster.texture_premul,
                                  needs_clip ? 0u : ellip_flag);
                if (needs_clip) emitter.popClip();
            } else {
                const uint32_t bg = packRgba8Premul(0x0F, 0x11, 0x15, 0xFF);
                if (has_radii) emitter.emitRoundedRect(bounds, bg, radii, 0.0f, ellip_flag);
                else emitter.emitRect(bounds, bg);
                const float badge_s = std::min(44.0f, std::min(bounds.w, bounds.h) * 0.35f);
                if (badge_s >= 16.0f) {
                    const RectF badge{
                        bounds.x + (bounds.w - badge_s) * 0.5f,
                        bounds.y + (bounds.h - badge_s) * 0.5f,
                        badge_s, badge_s
                    };
                    const float br = badge_s * 0.5f;
                    emitter.emitRoundedRect(badge, packRgba8Premul(0xFF, 0xFF, 0xFF, 0x38),
                                            CornerRadiiV2{br, br, br, br});
                }
            }
            painted_video_frame = true;
        }

        // Translucent controls overlay bar (play/pause badge + scrub progress track).
        if (resolved_video && vm.has_controls && bounds.h >= 24.0f && bounds.w >= 48.0f) {
            const float bar_h = std::min(30.0f, bounds.h * 0.3f);
            const RectF bar{bounds.x, bounds.y + bounds.h - bar_h, bounds.w, bar_h};
            const CornerRadiiV2 bar_r{0.0f, 0.0f, radii.br, radii.bl};
            emitter.emitRoundedRect(bar, packRgba8Premul(0x08, 0x0C, 0x14, 0xB8), bar_r);
            // Play / pause indicator at left of controls bar
            const float btn_s = std::min(12.0f, bar_h - 10.0f);
            const float btn_x = bar.x + 12.0f;
            const float btn_y = bar.y + (bar_h - btn_s) * 0.5f;
            const uint32_t icon_col = packRgba8Premul(0xE8, 0xF1, 0xFF, 0xF0);
            if (vm.paused) {
                // Play chevron/pill indicator
                emitter.emitRoundedRect(RectF{btn_x, btn_y, btn_s, btn_s}, icon_col,
                                        CornerRadiiV2{2.0f, btn_s * 0.5f, btn_s * 0.5f, 2.0f});
            } else {
                // Pause twin bars
                const float pw = std::max(2.5f, btn_s * 0.3f);
                emitter.emitRect(RectF{btn_x, btn_y, pw, btn_s}, icon_col);
                emitter.emitRect(RectF{btn_x + btn_s - pw, btn_y, pw, btn_s}, icon_col);
            }
            // Progress track & fill
            const float track_x = btn_x + btn_s + 12.0f;
            const float track_w = std::max(16.0f, bar.w - (track_x - bar.x) - 14.0f);
            const float track_h = 4.0f;
            const float track_y = bar.y + (bar_h - track_h) * 0.5f;
            const CornerRadiiV2 tr{2.0f, 2.0f, 2.0f, 2.0f};
            emitter.emitRoundedRect(RectF{track_x, track_y, track_w, track_h},
                                    packRgba8Premul(0xFF, 0xFF, 0xFF, 0x44), tr);
            const float fill_w = track_w * std::clamp(vm.progress_01, 0.0f, 1.0f);
            if (fill_w > 0.5f) {
                emitter.emitRoundedRect(RectF{track_x, track_y, fill_w, track_h},
                                        packRgba8Premul(0x4F, 0xC3, 0xF7, 0xFF), tr);
            }
        }
    }

    // 4. Image / Nine-Slice payload (zero string parsing; resolved via callback).
    if (!painted_video_frame && input.resolve_image) {
        ImageMetaV2 img{};
        if (input.resolve_image(input.image_ctx, node, style, img) && img.image_id != 0u) {
            if (!img.is_nine_slice && (img.repeat_x || img.repeat_y) &&
                img.tile_w >= 1.0f && img.tile_h >= 1.0f) {
                const float start_x = img.tile_origin_x + sticky_dx;
                const float start_y = img.tile_origin_y + sticky_dy;
                float x0 = start_x;
                float y0 = start_y;
                if (img.repeat_x) {
                    x0 = start_x - std::ceil(std::max(0.0f, start_x - bounds.x) / img.tile_w) * img.tile_w;
                    while (x0 + img.tile_w <= bounds.x) x0 += img.tile_w;
                }
                if (img.repeat_y) {
                    y0 = start_y - std::ceil(std::max(0.0f, start_y - bounds.y) / img.tile_h) * img.tile_h;
                    while (y0 + img.tile_h <= bounds.y) y0 += img.tile_h;
                }
                if (has_radii) emitter.pushClipRoundedRect(bounds, radii, ellip_flag);
                else emitter.pushClipRect(bounds);
                int emitted_tiles = 0;
                for (float ty = y0; ty < bounds.y + bounds.h && emitted_tiles < 512;
                     ty += img.tile_h) {
                    for (float tx = x0; tx < bounds.x + bounds.w && emitted_tiles < 512;
                         tx += img.tile_w) {
                        emitter.emitImage(RectF{tx, ty, img.tile_w, img.tile_h},
                                          img.image_id, img.uv, img.tint_premul_rgba8,
                                          {}, img.texture_premul);
                        ++emitted_tiles;
                        if (!img.repeat_x) break;
                    }
                    if (!img.repeat_y) break;
                }
                emitter.popClip();
            } else {
                const RectF img_rect = img.has_custom_rect
                                           ? offsetRect(img.custom_rect, sticky_dx, sticky_dy)
                                           : bounds;
                const bool needs_clip = img.has_custom_rect &&
                    (img_rect.x < bounds.x - 0.5f || img_rect.y < bounds.y - 0.5f ||
                     img_rect.x + img_rect.w > bounds.x + bounds.w + 0.5f ||
                     img_rect.y + img_rect.h > bounds.y + bounds.h + 0.5f);
                if (needs_clip) {
                    if (has_radii) emitter.pushClipRoundedRect(bounds, radii, ellip_flag);
                    else emitter.pushClipRect(bounds);
                }
                const CornerRadiiV2 use_r = needs_clip ? CornerRadiiV2{} : radii;
                const uint8_t use_f = needs_clip ? 0u : ellip_flag;
                if (img.is_nine_slice) {
                    emitter.emitNineSlice(img_rect, img.image_id, img.uv, img.nine_slice,
                                          img.tint_premul_rgba8, use_r, img.texture_premul, use_f);
                } else {
                    emitter.emitImage(img_rect, img.image_id, img.uv,
                                      img.tint_premul_rgba8, use_r, img.texture_premul, use_f);
                }
                if (needs_clip) emitter.popClip();
            }
        }
    }

    // 5. Inset box shadows (inside padding box; last listed paints bottom-most).
    const RectF pad_box = offsetRect(paddingBoxOf(box), sticky_dx, sticky_dy);
    const CornerRadiiV2 pad_radii = insetRadii(radii, box.border);
    for (size_t si = rare.box_shadows.size(); si > 0u; --si) {
        const auto& sh = rare.box_shadows[si - 1u];
        if (!sh.inset || sh.color.isTransparent()) continue;
        emitter.emitShadow(pad_box, toPremulRgba8(sh.color), pad_radii,
                           sh.blur, sh.spread, sh.offset_x, sh.offset_y, true, ellip_flag);
    }

    // 6. Borders (uniform rounded stroke or per-side segments).
    emitBorders(style, bounds, radii, emitter);

    // 7. CSS Outline (drawn outside border box, does not affect layout).
    if (!style.hasDefaultRare() && rare.outline_width > 0.0f &&
        isVisibleBorderStyle(rare.outline_style) && !rare.outline_color.isTransparent()) {
        const float expand = rare.outline_offset + rare.outline_width;
        const RectF ob{
            bounds.x - expand,
            bounds.y - expand,
            std::max(0.0f, bounds.w + expand * 2.0f),
            std::max(0.0f, bounds.h + expand * 2.0f),
        };
        const float r_add = std::max(0.0f, expand);
        const CornerRadiiV2 orad = has_radii
            ? CornerRadiiV2{radii.tl + r_add, radii.tr + r_add, radii.br + r_add, radii.bl + r_add}
            : CornerRadiiV2{};
        if (ob.w > 0.0f && ob.h > 0.0f) {
            const uint8_t oflags = static_cast<uint8_t>(
                strokePatternFlags(rare.outline_style) | ellip_flag);
            emitter.emitRoundedRect(ob, toPremulRgba8(rare.outline_color), orad,
                                    rare.outline_width, oflags);
        }
    }

    // 8. Element-specific extras (form control value/placeholder/caret, list markers, etc.).
    if (input.emit_element_extras) {
        input.emit_element_extras(input.element_extras_ctx, node, elem, style, box, bounds, emitter);
    }
    (void)stats;
}

void PainterV2::paintTextNode(const PainterV2Input& input,
                              DongNodeHandle node,
                              const dom::TextData& text_data,
                              const LayoutBoxV2& box,
                              float sticky_dx,
                              float sticky_dy,
                              DrawListEmitterV2& emitter,
                              PainterV2Stats& stats) {
    ++stats.text_nodes_visited;
    if (!input.text_cache) return;

    uint64_t hash = 0;
    float avail_w = std::max(
        0.0f, box.border_box.w - box.border[3] - box.border[1] - box.padding[3] - box.padding[1]);
    if (input.text_hash_lookup) {
        if (!input.text_hash_lookup(input.text_hash_ctx, node, hash, avail_w)) {
            return;
        }
    } else if (text_data.layout_cache_id != 0u) {
        hash = static_cast<uint64_t>(text_data.layout_cache_id);
    } else {
        return;
    }

    // Strictly read-only lookup: ZERO shaping calls in PainterV2.
    const render::ParagraphLayout* layout = input.text_cache->findLayout(hash, avail_w);
    if (!layout) {
        ++stats.text_cache_misses;
        return;
    }
    ++stats.text_cache_hits;
    if (!input.resolve_glyphs) return;

    float origin_x = box.border_box.x + sticky_dx;
    const float origin_y = box.border_box.y + sticky_dy;

    // Align narrow single-child text leaves inside wider block containers honoring text-align.
    const DongNodeHandle parent_node = input.arena->parent(node);
    if (input.arena->isAlive(parent_node)) {
        const dom::ElementData* pe = input.arena->getElement(parent_node);
        const dom::ComputedStyleCore* ps = getStyle(input, pe);
        if (ps &&
            (ps->text_align == DONG_TEXT_ALIGN_CENTER ||
             ps->text_align == DONG_TEXT_ALIGN_RIGHT ||
             ps->text_align == DONG_TEXT_ALIGN_END) &&
            (ps->display == DONG_DISPLAY_BLOCK ||
             ps->display == DONG_DISPLAY_FLOW_ROOT ||
             ps->display == DONG_DISPLAY_LIST_ITEM ||
             ps->display == DONG_DISPLAY_INLINE_BLOCK)) {
            LayoutBoxV2 pbox{};
            if (lookupBox(input, parent_node, pbox)) {
                const float parent_content_x = pbox.border_box.x + pbox.border[3] + pbox.padding[3];
                const float parent_content_w = std::max(
                    0.0f, pbox.border_box.w - pbox.border[3] - pbox.border[1] -
                          pbox.padding[3] - pbox.padding[1]);
                const float text_w = std::max(box.border_box.w, layout->content_width);
                if (parent_content_w > text_w + 0.5f &&
                    std::fabs(box.border_box.x - parent_content_x) < 1.0f) {
                    const float extra = parent_content_w - text_w;
                    if (ps->text_align == DONG_TEXT_ALIGN_CENTER) {
                        origin_x += extra * 0.5f;
                    } else {
                        origin_x += extra;
                    }
                }
            }
        }
    }

    for (const auto& run : layout->positioned_runs) {
        if (run.glyph_count == 0) continue;
        glyph_scratch_.clear();
        uint32_t font_atlas_id = 0u;
        if (!input.resolve_glyphs(input.glyph_ctx, *layout, run, origin_x, origin_y,
                                  font_atlas_id, glyph_scratch_) ||
            glyph_scratch_.empty()) {
            continue;
        }
        float min_x = glyph_scratch_[0].rect[0];
        float min_y = glyph_scratch_[0].rect[1];
        float max_x = min_x + glyph_scratch_[0].rect[2];
        float max_y = min_y + glyph_scratch_[0].rect[3];
        for (size_t gi = 1; gi < glyph_scratch_.size(); ++gi) {
            const auto& g = glyph_scratch_[gi];
            min_x = std::min(min_x, g.rect[0]);
            min_y = std::min(min_y, g.rect[1]);
            max_x = std::max(max_x, g.rect[0] + g.rect[2]);
            max_y = std::max(max_y, g.rect[1] + g.rect[3]);
        }
        const RectF run_bounds{
            min_x,
            min_y,
            std::max(1.0f, max_x - min_x),
            std::max(1.0f, max_y - min_y),
        };
        emitter.emitGlyphRun(run_bounds, font_atlas_id,
                             glyph_scratch_.data(),
                             static_cast<uint32_t>(glyph_scratch_.size()));
    }

    if (input.emit_text_extras) {
        input.emit_text_extras(input.text_extras_ctx, node, *layout, origin_x, origin_y, emitter);
    }
}

void PainterV2::paintRecursive(const PainterV2Input& input,
                               DongNodeHandle node,
                               const ContainingBlock& cb,
                               const ScrollFrame& sf,
                               float inherited_sticky_dx,
                               float inherited_sticky_dy,
                               DrawListEmitterV2& emitter,
                               DisplayListV2& out_list,
                               PainterV2Output& out_info) {
    const dom::NodeHeader* hdr = input.arena->getHeader(node);
    if (!hdr) return;

    if (hdr->kind == DONG_NODE_DOCUMENT || hdr->kind == DONG_NODE_DOCUMENT_FRAGMENT) {
        for (DongNodeHandle child = input.arena->firstChild(node);
             input.arena->isAlive(child);
             child = input.arena->nextSibling(child)) {
            paintRecursive(input, child, cb, sf, inherited_sticky_dx, inherited_sticky_dy,
                           emitter, out_list, out_info);
        }
        return;
    }

    if (hdr->kind == DONG_NODE_TEXT) {
        const dom::TextData* td = input.arena->getTextData(node);
        if (!td) return;
        LayoutBoxV2 box{};
        if (!lookupBox(input, node, box)) return;
        paintTextNode(input, node, *td, box, inherited_sticky_dx, inherited_sticky_dy,
                      emitter, out_info.stats);
        return;
    }

    if (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT) return;
    if (input.top_layer_dialog.generation != 0u &&
        node.index == input.top_layer_dialog.index &&
        node.generation == input.top_layer_dialog.generation) {
        return;
    }
    const dom::ElementData* elem = input.arena->getElement(node);
    const dom::ComputedStyleCore* style = getStyle(input, elem);
    if (!elem || !style || style->display == DONG_DISPLAY_NONE) return;
    if (style->opacity == 0) return;

    // Defer position: fixed subtrees to viewport root (exempt from root/ancestor scroll & clips).
    if (style->position == DONG_POSITION_FIXED &&
        !(current_fixed_root_.generation != 0u &&
          node.index == current_fixed_root_.index &&
          node.generation == current_fixed_root_.generation)) {
        const int32_t z = (style->z_index != dom::ComputedStyleCore::kZIndexAuto) ? style->z_index : 0;
        deferred_fixed_scratch_.push_back(DeferredFixedEntry{
            node, z, fixed_order_counter_++, createsRealStackingContext(*style, false)});
        return;
    }

    // display: contents generates no box of its own, but still paints its descendants.
    if (style->display == DONG_DISPLAY_CONTENTS) {
        for (DongNodeHandle child = input.arena->firstChild(node);
             input.arena->isAlive(child);
             child = input.arena->nextSibling(child)) {
            paintRecursive(input, child, cb, sf, inherited_sticky_dx, inherited_sticky_dy,
                           emitter, out_list, out_info);
        }
        return;
    }

    LayoutBoxV2 box{};
    if (!lookupBox(input, node, box)) return;
    ++out_info.stats.elements_visited;

    float local_sticky_dx = 0.0f;
    float local_sticky_dy = 0.0f;
    computeStickyOffset(*style, box, cb, sf,
                        inherited_sticky_dx, inherited_sticky_dy,
                        local_sticky_dx, local_sticky_dy);
    if (local_sticky_dx != 0.0f || local_sticky_dy != 0.0f) {
        ++out_info.stats.sticky_elements_adjusted;
    }

    const bool non_tx = hasNonTranslateTransform(*style);
    float tx = 0.0f;
    float ty = 0.0f;
    if (!non_tx && !style->hasDefaultRare()) {
        const auto& r = style->rare();
        tx = r.transform_tx_pct ? (r.transform_tx * 0.01f * box.border_box.w) : r.transform_tx;
        ty = r.transform_ty_pct ? (r.transform_ty * 0.01f * box.border_box.h) : r.transform_ty;
    }
    const float total_sticky_dx = inherited_sticky_dx + local_sticky_dx + tx;
    const float total_sticky_dy = inherited_sticky_dy + local_sticky_dy + ty;

    FilterEffectV2 elem_filter{};
    const bool has_filter = hasCssFilter(*style) && composeCssFilters(style->rare().filters, elem_filter);
    const bool pushed_layer = (style->opacity < 255) || non_tx || has_filter;
    if (pushed_layer) {
        const uint64_t layer_id = packNodeHandle(node);
        const RectF shifted_bounds = offsetRect(box.border_box, total_sticky_dx, total_sticky_dy);
        if (non_tx) {
            const Mat4V2 mat = buildElementTransformMat4(*style, shifted_bounds,
                                                         sf.acc_scroll_dx, sf.acc_scroll_dy);
            emitter.pushLayer(layer_id, style->opacityFloat(), &mat, shifted_bounds,
                              has_filter ? &elem_filter : nullptr);
        } else {
            emitter.pushLayer(layer_id, style->opacityFloat(), nullptr, shifted_bounds,
                              has_filter ? &elem_filter : nullptr);
        }
        ++out_info.stats.layers_pushed;
    }

    paintElementBox(input, node, *elem, *style, box,
                    total_sticky_dx, total_sticky_dy, emitter, out_info.stats);

    const RectF unshifted_pad =
        hasAnyExplicitPaddingOrBorder(box) ? paddingBoxOf(box) : box.border_box;
    const RectF shifted_pad = offsetRect(unshifted_pad, total_sticky_dx, total_sticky_dy);

    const bool clips = clipsOverflow(*style);
    if (clips) {
        const CornerRadiiV2 clip_radii =
            insetRadii(computeClampedRadii(*style, box.border_box), box.border);
        if (hasNonZeroRadii(clip_radii)) {
            const uint8_t clip_ellip = hasEllipticalPercentRadii(*style, box.border_box) ? kItemFlagEllipticalRadii : 0u;
            emitter.pushClipRoundedRect(shifted_pad, clip_radii, clip_ellip);
        } else {
            emitter.pushClipRect(shifted_pad);
        }
        ++out_info.stats.clips_pushed;
    }

    ScrollFrame child_sf = sf;
    bool pushed_scroll = false;
    if (isScrollContainer(*style)) {
        const uint16_t slot = out_list.addScrollSlot(-box.scroll_x, -box.scroll_y, sf.scroll_slot);
        out_info.scroll_slots.push_back(PainterNodeScrollSlot{node, slot});
        ++out_info.stats.scroll_slots_created;
        emitter.pushScrollSlot(slot);
        pushed_scroll = true;
        child_sf.node = node;
        child_sf.scroll_slot = slot;
        child_sf.viewport = shifted_pad;
        child_sf.scroll_x = box.scroll_x;
        child_sf.scroll_y = box.scroll_y;
        child_sf.acc_scroll_dx = sf.acc_scroll_dx - box.scroll_x;
        child_sf.acc_scroll_dy = sf.acc_scroll_dy - box.scroll_y;
    }

    const ContainingBlock child_cb{shifted_pad};

    for (DongNodeHandle child = input.arena->firstChild(node);
         input.arena->isAlive(child);
         child = input.arena->nextSibling(child)) {
        paintRecursive(input, child, child_cb, child_sf,
                       total_sticky_dx, total_sticky_dy,
                       emitter, out_list, out_info);
    }

    if (pushed_scroll) {
        emitter.popScrollSlot();
        if (input.draw_overlay_scrollbars) {
            const bool allow_h =
                (style->overflow_x == DONG_OVERFLOW_SCROLL || style->overflow_x == DONG_OVERFLOW_AUTO);
            const bool allow_v =
                (style->overflow_y == DONG_OVERFLOW_SCROLL || style->overflow_y == DONG_OVERFLOW_AUTO);
            emitOverlayScrollbars(shifted_pad, box.content_w, box.content_h,
                                  box.scroll_x, box.scroll_y, allow_h, allow_v, emitter);
        }
    }
    if (clips) emitter.popClip();
    if (pushed_layer) emitter.popLayer();
}

void PainterV2::paintInFlowChildren(const PainterV2Input& input,
                                    DongNodeHandle parent,
                                    const ContainingBlock& cb,
                                    const ScrollFrame& sf,
                                    float inherited_sticky_dx,
                                    float inherited_sticky_dy,
                                    DrawListEmitterV2& emitter,
                                    DisplayListV2& out_list,
                                    PainterV2Output& out_info) {
    for (DongNodeHandle child = input.arena->firstChild(parent);
         input.arena->isAlive(child);
         child = input.arena->nextSibling(child)) {
        const dom::NodeHeader* hdr = input.arena->getHeader(child);
        if (!hdr) continue;

        if (hdr->kind == DONG_NODE_TEXT) {
            const dom::TextData* td = input.arena->getTextData(child);
            if (!td) continue;
            LayoutBoxV2 box{};
            if (!lookupBox(input, child, box)) continue;
            paintTextNode(input, child, *td, box, inherited_sticky_dx, inherited_sticky_dy,
                          emitter, out_info.stats);
            continue;
        }
        if (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT) continue;
        if (input.top_layer_dialog.generation != 0u &&
            child.index == input.top_layer_dialog.index &&
            child.generation == input.top_layer_dialog.generation) {
            continue;
        }
        const dom::ElementData* elem = input.arena->getElement(child);
        const dom::ComputedStyleCore* style = getStyle(input, elem);
        if (!elem || !style || style->display == DONG_DISPLAY_NONE || style->opacity == 0) continue;

        if (style->display == DONG_DISPLAY_CONTENTS) {
            paintInFlowChildren(input, child, cb, sf, inherited_sticky_dx, inherited_sticky_dy,
                                emitter, out_list, out_info);
            continue;
        }

        // Skip child stacking contexts & positioned pseudo-SCs (painted in Appendix E steps 3/8/9).
        if (createsRealStackingContext(*style, false) || style->position != DONG_POSITION_STATIC) {
            continue;
        }

        LayoutBoxV2 box{};
        if (!lookupBox(input, child, box)) continue;
        ++out_info.stats.elements_visited;

        paintElementBox(input, child, *elem, *style, box,
                        inherited_sticky_dx, inherited_sticky_dy, emitter, out_info.stats);

        const RectF unshifted_pad =
            hasAnyExplicitPaddingOrBorder(box) ? paddingBoxOf(box) : box.border_box;
        const RectF shifted_pad = offsetRect(unshifted_pad, inherited_sticky_dx, inherited_sticky_dy);

        const bool clips = clipsOverflow(*style);
        if (clips) {
            const CornerRadiiV2 clip_radii =
                insetRadii(computeClampedRadii(*style, box.border_box), box.border);
            if (hasNonZeroRadii(clip_radii)) {
                const uint8_t clip_ellip = hasEllipticalPercentRadii(*style, box.border_box) ? kItemFlagEllipticalRadii : 0u;
                emitter.pushClipRoundedRect(shifted_pad, clip_radii, clip_ellip);
            } else {
                emitter.pushClipRect(shifted_pad);
            }
            ++out_info.stats.clips_pushed;
        }

        ScrollFrame child_sf = sf;
        bool pushed_scroll = false;
        if (isScrollContainer(*style)) {
            const uint64_t key = packNodeHandle(child);
            uint16_t slot = kIdentityScrollSlot;
            if (auto it = slot_map_scratch_.find(key); it != slot_map_scratch_.end()) {
                slot = it->second;
            } else {
                slot = out_list.addScrollSlot(-box.scroll_x, -box.scroll_y, sf.scroll_slot);
                slot_map_scratch_.emplace(key, slot);
                out_info.scroll_slots.push_back(PainterNodeScrollSlot{child, slot});
                ++out_info.stats.scroll_slots_created;
            }
            emitter.pushScrollSlot(slot);
            pushed_scroll = true;
            child_sf.node = child;
            child_sf.scroll_slot = slot;
            child_sf.viewport = shifted_pad;
            child_sf.scroll_x = box.scroll_x;
            child_sf.scroll_y = box.scroll_y;
            child_sf.acc_scroll_dx = sf.acc_scroll_dx - box.scroll_x;
            child_sf.acc_scroll_dy = sf.acc_scroll_dy - box.scroll_y;
        }

        const ContainingBlock child_cb{shifted_pad};
        paintInFlowChildren(input, child, child_cb, child_sf,
                            inherited_sticky_dx, inherited_sticky_dy,
                            emitter, out_list, out_info);

        if (pushed_scroll) {
            emitter.popScrollSlot();
            if (input.draw_overlay_scrollbars) {
                const bool allow_h =
                    (style->overflow_x == DONG_OVERFLOW_SCROLL || style->overflow_x == DONG_OVERFLOW_AUTO);
                const bool allow_v =
                    (style->overflow_y == DONG_OVERFLOW_SCROLL || style->overflow_y == DONG_OVERFLOW_AUTO);
                emitOverlayScrollbars(shifted_pad, box.content_w, box.content_h,
                                      box.scroll_x, box.scroll_y, allow_h, allow_v, emitter);
            }
        }
        if (clips) emitter.popClip();
    }
}

void PainterV2::paintStackingContext(const PainterV2Input& input,
                                     DongNodeHandle node,
                                     const ContainingBlock& cb,
                                     const ScrollFrame& sf,
                                     float inherited_sticky_dx,
                                     float inherited_sticky_dy,
                                     bool is_root_sc,
                                     bool is_real_sc,
                                     DrawListEmitterV2& emitter,
                                     DisplayListV2& out_list,
                                     PainterV2Output& out_info) {
    const dom::NodeHeader* hdr = input.arena->getHeader(node);
    if (!hdr) return;

    if (hdr->kind == DONG_NODE_DOCUMENT || hdr->kind == DONG_NODE_DOCUMENT_FRAGMENT) {
        for (DongNodeHandle child = input.arena->firstChild(node);
             input.arena->isAlive(child);
             child = input.arena->nextSibling(child)) {
            paintStackingContext(input, child, cb, sf, inherited_sticky_dx, inherited_sticky_dy,
                                 true, true, emitter, out_list, out_info);
        }
        return;
    }

    if (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT) return;
    if (input.top_layer_dialog.generation != 0u &&
        node.index == input.top_layer_dialog.index &&
        node.generation == input.top_layer_dialog.generation) {
        return;
    }
    const dom::ElementData* elem = input.arena->getElement(node);
    const dom::ComputedStyleCore* style = getStyle(input, elem);
    if (!elem || !style || style->display == DONG_DISPLAY_NONE || style->opacity == 0) return;

    // Exempt position: fixed subtrees from root/ancestor scroll slots and overflow clips.
    if (style->position == DONG_POSITION_FIXED &&
        !(current_fixed_root_.generation != 0u &&
          node.index == current_fixed_root_.index &&
          node.generation == current_fixed_root_.generation)) {
        const bool has_explicit_z = (style->z_index != dom::ComputedStyleCore::kZIndexAuto);
        deferred_fixed_scratch_.push_back(DeferredFixedEntry{
            node, has_explicit_z ? style->z_index : 0, fixed_order_counter_++,
            createsRealStackingContext(*style, false)});
        return;
    }

    LayoutBoxV2 box{};
    if (!lookupBox(input, node, box)) return;
    ++out_info.stats.elements_visited;

    float local_sticky_dx = 0.0f;
    float local_sticky_dy = 0.0f;
    computeStickyOffset(*style, box, cb, sf, inherited_sticky_dx, inherited_sticky_dy,
                        local_sticky_dx, local_sticky_dy);
    if (local_sticky_dx != 0.0f || local_sticky_dy != 0.0f) {
        ++out_info.stats.sticky_elements_adjusted;
    }

    const bool non_tx = hasNonTranslateTransform(*style);
    float tx = 0.0f;
    float ty = 0.0f;
    if (!non_tx && !style->hasDefaultRare()) {
        const auto& r = style->rare();
        tx = r.transform_tx_pct ? (r.transform_tx * 0.01f * box.border_box.w) : r.transform_tx;
        ty = r.transform_ty_pct ? (r.transform_ty * 0.01f * box.border_box.h) : r.transform_ty;
    }
    const float total_sticky_dx = inherited_sticky_dx + local_sticky_dx + tx;
    const float total_sticky_dy = inherited_sticky_dy + local_sticky_dy + ty;

    FilterEffectV2 elem_filter{};
    const bool has_filter = hasCssFilter(*style) && composeCssFilters(style->rare().filters, elem_filter);
    const bool pushed_layer = (style->opacity < 255) || non_tx || has_filter;
    if (pushed_layer) {
        const uint64_t layer_id = packNodeHandle(node);
        const RectF shifted_bounds = offsetRect(box.border_box, total_sticky_dx, total_sticky_dy);
        if (non_tx) {
            const Mat4V2 mat = buildElementTransformMat4(*style, shifted_bounds,
                                                         sf.acc_scroll_dx, sf.acc_scroll_dy);
            emitter.pushLayer(layer_id, style->opacityFloat(), &mat, shifted_bounds,
                              has_filter ? &elem_filter : nullptr);
        } else {
            emitter.pushLayer(layer_id, style->opacityFloat(), nullptr, shifted_bounds,
                              has_filter ? &elem_filter : nullptr);
        }
        ++out_info.stats.layers_pushed;
    }

    // Steps 1-2: Stacking context root's own background, borders, shadows, outline.
    paintElementBox(input, node, *elem, *style, box,
                    total_sticky_dx, total_sticky_dy, emitter, out_info.stats);

    const RectF unshifted_pad =
        hasAnyExplicitPaddingOrBorder(box) ? paddingBoxOf(box) : box.border_box;
    const RectF shifted_pad = offsetRect(unshifted_pad, total_sticky_dx, total_sticky_dy);

    const bool clips = clipsOverflow(*style);
    if (clips) {
        const CornerRadiiV2 clip_radii =
            insetRadii(computeClampedRadii(*style, box.border_box), box.border);
        if (hasNonZeroRadii(clip_radii)) {
            const uint8_t clip_ellip = hasEllipticalPercentRadii(*style, box.border_box) ? kItemFlagEllipticalRadii : 0u;
            emitter.pushClipRoundedRect(shifted_pad, clip_radii, clip_ellip);
        } else {
            emitter.pushClipRect(shifted_pad);
        }
        ++out_info.stats.clips_pushed;
    }

    ScrollFrame child_sf = sf;
    bool pushed_scroll = false;
    if (isScrollContainer(*style)) {
        const uint64_t key = packNodeHandle(node);
        uint16_t slot = kIdentityScrollSlot;
        if (auto it = slot_map_scratch_.find(key); it != slot_map_scratch_.end()) {
            slot = it->second;
        } else {
            slot = out_list.addScrollSlot(-box.scroll_x, -box.scroll_y, sf.scroll_slot);
            slot_map_scratch_.emplace(key, slot);
            out_info.scroll_slots.push_back(PainterNodeScrollSlot{node, slot});
            ++out_info.stats.scroll_slots_created;
        }
        emitter.pushScrollSlot(slot);
        pushed_scroll = true;
        child_sf.node = node;
        child_sf.scroll_slot = slot;
        child_sf.viewport = shifted_pad;
        child_sf.scroll_x = box.scroll_x;
        child_sf.scroll_y = box.scroll_y;
        child_sf.acc_scroll_dx = sf.acc_scroll_dx - box.scroll_x;
        child_sf.acc_scroll_dy = sf.acc_scroll_dy - box.scroll_y;
    }
    const ContainingBlock child_cb{shifted_pad};

    // Collect descendant stacking contexts & positioned pseudo-SCs per CSS 2.2 Appendix E.
    struct ScChild {
        DongNodeHandle handle{};
        int32_t z_index = 0;
        uint32_t dom_order = 0;
        bool is_real_sc = true;
    };
    std::vector<ScChild> neg_z;
    std::vector<ScChild> step8;
    std::vector<ScChild> pos_z;
    uint32_t order_counter = 0;

    auto collectRec = [&](auto& self, DongNodeHandle cur, bool inside_pseudo_sc) -> void {
        for (DongNodeHandle c = input.arena->firstChild(cur);
             input.arena->isAlive(c);
             c = input.arena->nextSibling(c)) {
            if (input.top_layer_dialog.generation != 0u &&
                c.index == input.top_layer_dialog.index &&
                c.generation == input.top_layer_dialog.generation) {
                continue;
            }
            const dom::NodeHeader* ch = input.arena->getHeader(c);
            if (!ch || (ch->kind != DONG_NODE_ELEMENT && ch->kind != DONG_NODE_PSEUDO_ELEMENT)) continue;
            const dom::ElementData* ce = input.arena->getElement(c);
            const dom::ComputedStyleCore* cs = getStyle(input, ce);
            if (!ce || !cs || cs->display == DONG_DISPLAY_NONE || cs->opacity == 0) continue;
            if (cs->display == DONG_DISPLAY_CONTENTS) {
                self(self, c, inside_pseudo_sc);
                continue;
            }
            const bool real_sc = createsRealStackingContext(*cs, false);
            const bool has_explicit_z =
                (cs->position != DONG_POSITION_STATIC &&
                 cs->z_index != dom::ComputedStyleCore::kZIndexAuto);

            // Exempt position: fixed subtrees from root/ancestor scroll slots and overflow clips.
            if (cs->position == DONG_POSITION_FIXED &&
                !(current_fixed_root_.generation != 0u &&
                  c.index == current_fixed_root_.index &&
                  c.generation == current_fixed_root_.generation)) {
                if (!inside_pseudo_sc) {
                    deferred_fixed_scratch_.push_back(DeferredFixedEntry{
                        c, has_explicit_z ? cs->z_index : 0, fixed_order_counter_++, real_sc});
                }
                continue;
            }

            if (real_sc) {
                if (has_explicit_z) {
                    // Explicit z-index stacking contexts always belong to the nearest REAL stacking context.
                    if (is_real_sc) {
                        const ScChild entry{c, cs->z_index, order_counter++, true};
                        if (cs->z_index < 0) neg_z.push_back(entry);
                        else if (cs->z_index > 0) pos_z.push_back(entry);
                        else step8.push_back(entry);
                    }
                } else if (!inside_pseudo_sc) {
                    // Opacity / transform / isolation stacking contexts (z-index: auto) paint in Step 8 of local SC.
                    step8.push_back(ScChild{c, 0, order_counter++, true});
                }
                // Never descend past a real stacking context boundary.
                continue;
            }
            if (cs->position != DONG_POSITION_STATIC) {
                // Positioned with z-index: auto -> Step 8 pseudo-SC.
                if (!inside_pseudo_sc) {
                    step8.push_back(ScChild{c, 0, order_counter++, false});
                }
                // Real stacking contexts with explicit z-index inside a pseudo-SC escape to enclosing real SC.
                if (is_real_sc) {
                    self(self, c, true);
                }
                continue;
            }
            self(self, c, inside_pseudo_sc);
        }
    };
    collectRec(collectRec, node, false);

    auto cmpZ = [](const ScChild& a, const ScChild& b) noexcept {
        if (a.z_index != b.z_index) return a.z_index < b.z_index;
        return a.dom_order < b.dom_order;
    };
    if (neg_z.size() > 1) std::stable_sort(neg_z.begin(), neg_z.end(), cmpZ);
    if (pos_z.size() > 1) std::stable_sort(pos_z.begin(), pos_z.end(), cmpZ);

    auto paintChildSc = [&](const ScChild& entry) {
        // Apply clips, scroll slots & sticky offsets of any intermediate DOM ancestors between `node` and `entry.handle`.
        std::vector<DongNodeHandle> chain;
        for (DongNodeHandle anc = input.arena->parent(entry.handle);
             input.arena->isAlive(anc) && anc.index != node.index;
             anc = input.arena->parent(anc)) {
            chain.push_back(anc);
        }
        std::reverse(chain.begin(), chain.end());

        ContainingBlock cur_cb = child_cb;
        ScrollFrame cur_sf = child_sf;
        float cur_dx = total_sticky_dx;
        float cur_dy = total_sticky_dy;
        size_t inter_clips = 0;
        size_t inter_scrolls = 0;

        for (DongNodeHandle anc : chain) {
            const dom::ElementData* ae = input.arena->getElement(anc);
            const dom::ComputedStyleCore* as = getStyle(input, ae);
            if (!ae || !as || as->display == DONG_DISPLAY_CONTENTS) continue;
            LayoutBoxV2 abox{};
            if (!lookupBox(input, anc, abox)) continue;

            float sdx = 0.0f, sdy = 0.0f;
            computeStickyOffset(*as, abox, cur_cb, cur_sf, cur_dx, cur_dy, sdx, sdy);
            float atx = 0.0f, aty = 0.0f;
            if (!hasNonTranslateTransform(*as) && !as->hasDefaultRare()) {
                const auto& ar = as->rare();
                atx = ar.transform_tx_pct ? (ar.transform_tx * 0.01f * abox.border_box.w) : ar.transform_tx;
                aty = ar.transform_ty_pct ? (ar.transform_ty * 0.01f * abox.border_box.h) : ar.transform_ty;
            }
            cur_dx += sdx + atx;
            cur_dy += sdy + aty;
            const RectF anc_pad = offsetRect(
                hasAnyExplicitPaddingOrBorder(abox) ? paddingBoxOf(abox) : abox.border_box,
                cur_dx, cur_dy);
            cur_cb.padding_box = anc_pad;

            if (clipsOverflow(*as)) {
                const CornerRadiiV2 cr = insetRadii(computeClampedRadii(*as, abox.border_box), abox.border);
                if (hasNonZeroRadii(cr)) {
                    const uint8_t clip_ellip = hasEllipticalPercentRadii(*as, abox.border_box) ? kItemFlagEllipticalRadii : 0u;
                    emitter.pushClipRoundedRect(anc_pad, cr, clip_ellip);
                } else {
                    emitter.pushClipRect(anc_pad);
                }
                ++inter_clips;
                ++out_info.stats.clips_pushed;
            }
            if (isScrollContainer(*as)) {
                const uint64_t key = packNodeHandle(anc);
                uint16_t slot = kIdentityScrollSlot;
                if (auto it = slot_map_scratch_.find(key); it != slot_map_scratch_.end()) {
                    slot = it->second;
                } else {
                    slot = out_list.addScrollSlot(-abox.scroll_x, -abox.scroll_y, cur_sf.scroll_slot);
                    slot_map_scratch_.emplace(key, slot);
                    out_info.scroll_slots.push_back(PainterNodeScrollSlot{anc, slot});
                    ++out_info.stats.scroll_slots_created;
                }
                emitter.pushScrollSlot(slot);
                ++inter_scrolls;
                cur_sf.node = anc;
                cur_sf.scroll_slot = slot;
                cur_sf.viewport = anc_pad;
                cur_sf.scroll_x = abox.scroll_x;
                cur_sf.scroll_y = abox.scroll_y;
                cur_sf.acc_scroll_dx -= abox.scroll_x;
                cur_sf.acc_scroll_dy -= abox.scroll_y;
            }
        }

        paintStackingContext(input, entry.handle, cur_cb, cur_sf, cur_dx, cur_dy,
                             false, entry.is_real_sc, emitter, out_list, out_info);

        for (size_t s = 0; s < inter_scrolls; ++s) emitter.popScrollSlot();
        for (size_t c = 0; c < inter_clips; ++c) emitter.popClip();
    };

    // Step 3: Negative z-index stacking contexts.
    for (const ScChild& e : neg_z) paintChildSc(e);

    // Steps 4-7: In-flow non-positioned descendants (blocks, inline content, text).
    paintInFlowChildren(input, node, child_cb, child_sf,
                        total_sticky_dx, total_sticky_dy, emitter, out_list, out_info);

    // Step 8: z-index: 0 stacking contexts & positioned z-index: auto elements.
    for (const ScChild& e : step8) paintChildSc(e);

    // Step 9: Positive z-index stacking contexts.
    for (const ScChild& e : pos_z) paintChildSc(e);

    if (pushed_scroll) {
        emitter.popScrollSlot();
        if (input.draw_overlay_scrollbars) {
            const bool allow_h =
                (style->overflow_x == DONG_OVERFLOW_SCROLL || style->overflow_x == DONG_OVERFLOW_AUTO);
            const bool allow_v =
                (style->overflow_y == DONG_OVERFLOW_SCROLL || style->overflow_y == DONG_OVERFLOW_AUTO);
            emitOverlayScrollbars(shifted_pad, box.content_w, box.content_h,
                                  box.scroll_x, box.scroll_y, allow_h, allow_v, emitter);
        }
    }
    if (clips) emitter.popClip();
    if (pushed_layer) emitter.popLayer();
    (void)is_root_sc;
}

void PainterV2::paintOrdered(const PainterV2Input& input,
                             DrawListEmitterV2& emitter,
                             DisplayListV2& out_list,
                             PainterV2Output& out_info) {
    slot_map_scratch_.clear();
    auto packHandle = [](DongNodeHandle h) noexcept -> uint64_t {
        return (static_cast<uint64_t>(h.generation) << 32u) | static_cast<uint64_t>(h.index);
    };

    for (size_t i = 0; i < input.ordered_node_count; ++i) {
        const DongNodeHandle node = input.ordered_nodes[i];
        const dom::NodeHeader* hdr = input.arena->getHeader(node);
        if (!hdr) continue;

        // Determine whether this node (or any ancestor) is position: fixed so it bypasses
        // root & ancestor scroll slots and ancestor overflow clips.
        bool is_fixed_node = false;
        if (hdr->kind == DONG_NODE_ELEMENT || hdr->kind == DONG_NODE_PSEUDO_ELEMENT) {
            const dom::ComputedStyleCore* ns = getStyle(input, input.arena->getElement(node));
            is_fixed_node = (ns && ns->position == DONG_POSITION_FIXED);
        }

        // Gather ancestor chain (root -> direct parent) to resolve visibility, opacity, scroll & CB.
        ancestor_chain_scratch_.clear();
        for (DongNodeHandle cur = input.arena->parent(node);
             input.arena->isAlive(cur);
             cur = input.arena->parent(cur)) {
            ancestor_chain_scratch_.push_back(cur);
            if (!is_fixed_node) {
                const dom::ComputedStyleCore* cs = getStyle(input, input.arena->getElement(cur));
                if (cs && cs->position == DONG_POSITION_FIXED) is_fixed_node = true;
            }
        }

        ScrollFrame sf{DongNodeHandle{}, kIdentityScrollSlot, input.viewport,
                       is_fixed_node ? 0.0f : input.root_scroll_x,
                       is_fixed_node ? 0.0f : input.root_scroll_y};
        ContainingBlock cb{input.viewport};
        float inherited_sticky_dx = 0.0f;
        float inherited_sticky_dy = 0.0f;
        float combined_opacity = 1.0f;
        bool hidden = false;
        size_t pushed_clips = 0;
        size_t pushed_scrolls = 0;
        if (is_fixed_node) {
            // Override any outer root scroll slot on the emitter stack.
            emitter.pushScrollSlot(kIdentityScrollSlot);
            ++pushed_scrolls;
        }
        bool passed_fixed_ancestor = false;

        for (size_t a = ancestor_chain_scratch_.size(); a > 0; --a) {
            const DongNodeHandle anc = ancestor_chain_scratch_[a - 1];
            const dom::ElementData* ae = input.arena->getElement(anc);
            const dom::ComputedStyleCore* as = getStyle(input, ae);
            if (!ae || !as) continue;
            if (as->display == DONG_DISPLAY_NONE || as->opacity == 0) {
                hidden = true;
                break;
            }
            if (as->opacity < 255) {
                combined_opacity *= as->opacityFloat();
            }
            if (as->display == DONG_DISPLAY_CONTENTS) continue;
            if (as->position == DONG_POSITION_FIXED) passed_fixed_ancestor = true;
            const bool exempt_anc = is_fixed_node && !passed_fixed_ancestor;
            LayoutBoxV2 abox{};
            if (!lookupBox(input, anc, abox)) continue;
            float sdx = 0.0f, sdy = 0.0f;
            computeStickyOffset(*as, abox, cb, sf,
                                inherited_sticky_dx, inherited_sticky_dy,
                                sdx, sdy);
            float atx = 0.0f, aty = 0.0f;
            if (!as->hasDefaultRare()) {
                const auto& r = as->rare();
                atx = r.transform_tx_pct ? (r.transform_tx * 0.01f * abox.border_box.w) : r.transform_tx;
                aty = r.transform_ty_pct ? (r.transform_ty * 0.01f * abox.border_box.h) : r.transform_ty;
            }
            inherited_sticky_dx += sdx + atx;
            inherited_sticky_dy += sdy + aty;
            const RectF anc_pad = offsetRect(
                hasAnyExplicitPaddingOrBorder(abox) ? paddingBoxOf(abox) : abox.border_box,
                inherited_sticky_dx, inherited_sticky_dy);
            cb.padding_box = anc_pad;
            if (!exempt_anc && clipsOverflow(*as)) {
                const CornerRadiiV2 clip_radii =
                    insetRadii(computeClampedRadii(*as, abox.border_box), abox.border);
                if (hasNonZeroRadii(clip_radii)) {
                    const uint8_t clip_ellip = hasEllipticalPercentRadii(*as, abox.border_box) ? kItemFlagEllipticalRadii : 0u;
                    emitter.pushClipRoundedRect(anc_pad, clip_radii, clip_ellip);
                } else {
                    emitter.pushClipRect(anc_pad);
                }
                ++pushed_clips;
                ++out_info.stats.clips_pushed;
            }
            if (!exempt_anc && isScrollContainer(*as)) {
                const uint64_t key = packHandle(anc);
                auto it = slot_map_scratch_.find(key);
                uint16_t slot = kIdentityScrollSlot;
                if (it == slot_map_scratch_.end()) {
                    slot = out_list.addScrollSlot(-abox.scroll_x, -abox.scroll_y, sf.scroll_slot);
                    slot_map_scratch_.emplace(key, slot);
                    out_info.scroll_slots.push_back(PainterNodeScrollSlot{anc, slot});
                    ++out_info.stats.scroll_slots_created;
                } else {
                    slot = it->second;
                }
                emitter.pushScrollSlot(slot);
                ++pushed_scrolls;
                sf.node = anc;
                sf.scroll_slot = slot;
                sf.viewport = anc_pad;
                sf.scroll_x = abox.scroll_x;
                sf.scroll_y = abox.scroll_y;
            }
        }

        if (!hidden && combined_opacity > 0.0f) {
            if (hdr->kind == DONG_NODE_TEXT) {
                const dom::TextData* td = input.arena->getTextData(node);
                LayoutBoxV2 box{};
                if (td && lookupBox(input, node, box)) {
                    const bool pushed_layer = (combined_opacity < 1.0f);
                    if (pushed_layer) {
                        emitter.pushLayer(packHandle(node), combined_opacity, nullptr,
                                          offsetRect(box.border_box, inherited_sticky_dx, inherited_sticky_dy));
                        ++out_info.stats.layers_pushed;
                    }
                    paintTextNode(input, node, *td, box, inherited_sticky_dx, inherited_sticky_dy,
                                  emitter, out_info.stats);
                    if (pushed_layer) emitter.popLayer();
                }
            } else if (hdr->kind == DONG_NODE_ELEMENT || hdr->kind == DONG_NODE_PSEUDO_ELEMENT) {
                const dom::ElementData* elem = input.arena->getElement(node);
                const dom::ComputedStyleCore* style = getStyle(input, elem);
                LayoutBoxV2 box{};
                if (elem && style && style->display != DONG_DISPLAY_NONE &&
                    style->display != DONG_DISPLAY_CONTENTS && style->opacity > 0 &&
                    lookupBox(input, node, box)) {
                    ++out_info.stats.elements_visited;
                    float local_dx = 0.0f, local_dy = 0.0f;
                    computeStickyOffset(*style, box, cb, sf,
                                        inherited_sticky_dx, inherited_sticky_dy,
                                        local_dx, local_dy);
                    if (local_dx != 0.0f || local_dy != 0.0f) ++out_info.stats.sticky_elements_adjusted;
                    float tx = 0.0f, ty = 0.0f;
                    if (!style->hasDefaultRare()) {
                        const auto& r = style->rare();
                        tx = r.transform_tx_pct ? (r.transform_tx * 0.01f * box.border_box.w) : r.transform_tx;
                        ty = r.transform_ty_pct ? (r.transform_ty * 0.01f * box.border_box.h) : r.transform_ty;
                    }
                    const float total_dx = inherited_sticky_dx + local_dx + tx;
                    const float total_dy = inherited_sticky_dy + local_dy + ty;
                    const float node_opacity = combined_opacity * style->opacityFloat();
                    const bool pushed_layer = (node_opacity < 1.0f);
                    if (pushed_layer) {
                        emitter.pushLayer(packHandle(node), node_opacity, nullptr,
                                          offsetRect(box.border_box, total_dx, total_dy));
                        ++out_info.stats.layers_pushed;
                    }
                    paintElementBox(input, node, *elem, *style, box,
                                    total_dx, total_dy,
                                    emitter, out_info.stats);
                    if (pushed_layer) emitter.popLayer();
                }
            }
        }

        for (size_t s = 0; s < pushed_scrolls; ++s) emitter.popScrollSlot();
        for (size_t c = 0; c < pushed_clips; ++c) emitter.popClip();
    }
}

void PainterV2::flushDeferredFixed(const PainterV2Input& input,
                                   DrawListEmitterV2& emitter,
                                   DisplayListV2& out_list,
                                   PainterV2Output& out_info) {
    const ScrollFrame fixed_sf{
        DongNodeHandle{}, kIdentityScrollSlot, input.viewport,
        0.0f, 0.0f, 0.0f, 0.0f
    };
    const ContainingBlock fixed_cb{input.viewport};
    const DongNodeHandle prev_fixed_root = current_fixed_root_;

    while (!deferred_fixed_scratch_.empty()) {
        std::vector<DeferredFixedEntry> batch;
        batch.swap(deferred_fixed_scratch_);
        std::stable_sort(batch.begin(), batch.end(),
                         [](const DeferredFixedEntry& a, const DeferredFixedEntry& b) noexcept {
                             if (a.z_index != b.z_index) return a.z_index < b.z_index;
                             return a.dom_order < b.dom_order;
                         });
        for (const DeferredFixedEntry& entry : batch) {
            current_fixed_root_ = entry.handle;
            if (input.use_stacking_order) {
                paintStackingContext(input, entry.handle, fixed_cb, fixed_sf, 0.0f, 0.0f,
                                     false, entry.is_real_sc, emitter, out_list, out_info);
            } else {
                paintRecursive(input, entry.handle, fixed_cb, fixed_sf, 0.0f, 0.0f,
                               emitter, out_list, out_info);
            }
        }
    }
    current_fixed_root_ = prev_fixed_root;
}

void PainterV2::paint(const PainterV2Input& input,
                      DisplayListV2& out_list,
                      PainterV2Output* out_info) {
    PainterV2Output local_info;
    PainterV2Output& info = out_info ? *out_info : local_info;
    info.clear();
    if (!input.arena) return;

    deferred_fixed_scratch_.clear();
    fixed_order_counter_ = 0u;
    current_fixed_root_ = DONG_NODE_HANDLE_INVALID;

    DrawListEmitterV2 emitter(out_list);
    const size_t before_items = out_list.items.size();

    if (input.ordered_nodes && input.ordered_node_count > 0) {
        uint16_t root_slot = kIdentityScrollSlot;
        const bool has_root_scroll = (input.root_scroll_x != 0.0f || input.root_scroll_y != 0.0f);
        if (has_root_scroll) {
            root_slot = out_list.addScrollSlot(-input.root_scroll_x, -input.root_scroll_y, kIdentityScrollSlot);
            emitter.pushScrollSlot(root_slot);
        }
        paintOrdered(input, emitter, out_list, info);
        if (has_root_scroll) {
            emitter.popScrollSlot();
        }
    } else if (input.arena->isAlive(input.root)) {
        uint16_t root_slot = kIdentityScrollSlot;
        const bool has_root_scroll = (input.root_scroll_x != 0.0f || input.root_scroll_y != 0.0f);
        if (has_root_scroll) {
            root_slot = out_list.addScrollSlot(-input.root_scroll_x, -input.root_scroll_y, kIdentityScrollSlot);
            emitter.pushScrollSlot(root_slot);
        }
        const ScrollFrame root_sf{
            DongNodeHandle{}, root_slot, input.viewport,
            input.root_scroll_x, input.root_scroll_y,
            -input.root_scroll_x, -input.root_scroll_y
        };
        const ContainingBlock root_cb{input.viewport};
        if (input.use_stacking_order) {
            slot_map_scratch_.clear();
            paintStackingContext(input, input.root, root_cb, root_sf, 0.0f, 0.0f,
                                 true, true, emitter, out_list, info);
        } else {
            paintRecursive(input, input.root, root_cb, root_sf, 0.0f, 0.0f,
                           emitter, out_list, info);
        }
        if (has_root_scroll) {
            emitter.popScrollSlot();
        }

        // Paint position: fixed subtrees after popping root scroll & all ancestor clips.
        flushDeferredFixed(input, emitter, out_list, info);

        // Subtle viewport scrollbar when root page overflows viewport and is scrollable.
        if (input.draw_overlay_scrollbars) {
            LayoutBoxV2 rbox{};
            if (lookupBox(input, input.root, rbox)) {
                const dom::ElementData* re = input.arena->getElement(input.root);
                const dom::ComputedStyleCore* rs = getStyle(input, re);
                const bool root_explicit = rs && isScrollContainer(*rs);
                if (!root_explicit) {
                    const bool allow_h = !rs || (rs->overflow_x != DONG_OVERFLOW_HIDDEN && rs->overflow_x != DONG_OVERFLOW_CLIP);
                    const bool allow_v = !rs || (rs->overflow_y != DONG_OVERFLOW_HIDDEN && rs->overflow_y != DONG_OVERFLOW_CLIP);
                    emitOverlayScrollbars(input.viewport, rbox.content_w, rbox.content_h,
                                          input.root_scroll_x, input.root_scroll_y,
                                          allow_h, allow_v, emitter);
                }
            }
        }

        // Top Layer: modal <dialog>::backdrop + centered modal <dialog> subtree.
        if (input.top_layer_dialog.generation != 0u && input.arena->isAlive(input.top_layer_dialog)) {
            const uint32_t bd_col = (input.top_layer_backdrop_rgba8 != 0u)
                                        ? input.top_layer_backdrop_rgba8
                                        : packRgba8Premul(0, 0, 0, 128);
            emitter.emitRect(input.viewport, bd_col);

            PainterV2Input modal_in = input;
            modal_in.top_layer_dialog = DONG_NODE_HANDLE_INVALID;
            const ScrollFrame modal_sf{
                DongNodeHandle{}, kIdentityScrollSlot, input.viewport,
                0.0f, 0.0f, 0.0f, 0.0f
            };
            const ContainingBlock modal_cb{input.viewport};
            if (modal_in.use_stacking_order) {
                paintStackingContext(modal_in, input.top_layer_dialog, modal_cb, modal_sf, 0.0f, 0.0f,
                                     true, true, emitter, out_list, info);
            } else {
                paintRecursive(modal_in, input.top_layer_dialog, modal_cb, modal_sf, 0.0f, 0.0f,
                               emitter, out_list, info);
            }
            flushDeferredFixed(modal_in, emitter, out_list, info);
        }
    }

    // Host top-layer overlays (e.g. open <select> dropdown popup).
    if (input.emit_top_layer) {
        input.emit_top_layer(input.top_layer_ctx, emitter);
    }
    info.stats.items_emitted = out_list.items.size() - before_items;
}

} // namespace dong::render::v2
