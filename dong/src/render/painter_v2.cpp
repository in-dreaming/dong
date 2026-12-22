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

    const bool uniform =
        v_t && v_r && v_b && v_l &&
        std::fabs(w_t - w_r) < 1e-3f && std::fabs(w_t - w_b) < 1e-3f &&
        std::fabs(w_t - w_l) < 1e-3f &&
        c_t == c_r && c_t == c_b && c_t == c_l;

    if (uniform) {
        if (!c_t.isTransparent()) {
            emitter.emitRoundedRect(bounds, toPremulRgba8(c_t), radii, w_t);
        }
        return;
    }

    // Per-side border segments.
    if (v_t && !c_t.isTransparent()) {
        emitter.emitRect(RectF{bounds.x, bounds.y, bounds.w, w_t}, toPremulRgba8(c_t));
    }
    if (v_b && !c_b.isTransparent()) {
        emitter.emitRect(RectF{bounds.x, bounds.y + bounds.h - w_b, bounds.w, w_b}, toPremulRgba8(c_b));
    }
    if (v_l && !c_l.isTransparent()) {
        emitter.emitRect(RectF{bounds.x, bounds.y + (v_t ? w_t : 0.0f), w_l,
                               std::max(0.0f, bounds.h - (v_t ? w_t : 0.0f) - (v_b ? w_b : 0.0f))},
                         toPremulRgba8(c_l));
    }
    if (v_r && !c_r.isTransparent()) {
        emitter.emitRect(RectF{bounds.x + bounds.w - w_r, bounds.y + (v_t ? w_t : 0.0f), w_r,
                               std::max(0.0f, bounds.h - (v_t ? w_t : 0.0f) - (v_b ? w_b : 0.0f))},
                         toPremulRgba8(c_r));
    }
}

void PainterV2::paintElementBox(const PainterV2Input& input,
                                DongNodeHandle node,
                                const dom::ElementData&,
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

    // 1. Outer box shadows (painted behind element background).
    for (const auto& sh : rare.box_shadows) {
        if (sh.inset || sh.color.isTransparent()) continue;
        emitter.emitShadow(bounds, toPremulRgba8(sh.color), radii,
                           sh.blur, sh.spread, sh.offset_x, sh.offset_y, false);
    }

    const bool bg_clip_text = (!style.hasDefaultRare() && rare.background_clip == dom::StyleRareData::kBgClipText);

    // 2. Background color (solid rect fast-path when all corner radii == 0).
    if (!bg_clip_text && !style.background_color.isTransparent()) {
        const uint32_t premul = toPremulRgba8(style.background_color);
        if (has_radii) {
            emitter.emitRoundedRect(bounds, premul, radii, 0.0f);
        } else {
            emitter.emitRect(bounds, premul);
        }
    }

    // 3. Gradient fill (callback supports linear/radial/conic; fallback reads RareData stops + kind).
    GradientMetaV2 grad{};
    bool has_grad = false;
    if (!bg_clip_text && input.resolve_gradient &&
        input.resolve_gradient(input.gradient_ctx, node, style, grad) &&
        grad.kind != GradientMetaV2::Kind::None && grad.stops && grad.stop_count > 0) {
        has_grad = true;
    } else if (!bg_clip_text && !rare.gradient_stops.empty()) {
        grad_stop_scratch_.clear();
        grad_stop_scratch_.reserve(rare.gradient_stops.size());
        for (const auto& s : rare.gradient_stops) {
            DongGradientStopV2 ds{};
            const uint32_t premul = toPremulRgba8(s.color);
            unpackRgba8ToFloat4(premul, ds.color);
            ds.pos = s.position;
            grad_stop_scratch_.push_back(ds);
        }
        switch (rare.gradient_kind) {
            case dom::GradientKind::Radial:
                grad.kind = GradientMetaV2::Kind::Radial;
                grad.cx_norm = rare.gradient_cx;
                grad.cy_norm = rare.gradient_cy;
                grad.rx_norm = rare.gradient_rx;
                grad.ry_norm = rare.gradient_ry;
                break;
            case dom::GradientKind::Conic:
                grad.kind = GradientMetaV2::Kind::Conic;
                grad.from_rad = rare.gradient_angle_deg * (kPi / 180.0f);
                grad.cx_norm = rare.gradient_cx;
                grad.cy_norm = rare.gradient_cy;
                break;
            case dom::GradientKind::Linear:
            case dom::GradientKind::None:
            default:
                grad.kind = GradientMetaV2::Kind::Linear;
                grad.angle_rad = rare.gradient_angle_deg * (kPi / 180.0f);
                break;
        }
        grad.repeating = (rare.gradient_repeating != 0u);
        grad.stops = grad_stop_scratch_.data();
        grad.stop_count = static_cast<uint32_t>(grad_stop_scratch_.size());
        has_grad = true;
    }
    if (has_grad) {
        uint8_t extra_flags = 0u;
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

    // 4. Image / Nine-Slice payload (zero string parsing; resolved via callback).
    if (input.resolve_image) {
        ImageMetaV2 img{};
        if (input.resolve_image(input.image_ctx, node, style, img) && img.image_id != 0u) {
            const RectF img_rect = img.has_custom_rect
                                       ? offsetRect(img.custom_rect, sticky_dx, sticky_dy)
                                       : bounds;
            if (img.is_nine_slice) {
                emitter.emitNineSlice(img_rect, img.image_id, img.uv, img.nine_slice,
                                      img.tint_premul_rgba8, radii, img.texture_premul);
            } else {
                emitter.emitImage(img_rect, img.image_id, img.uv,
                                  img.tint_premul_rgba8, radii, img.texture_premul);
            }
        }
    }

    // 5. Inset box shadows (inside padding box).
    const RectF pad_box = offsetRect(paddingBoxOf(box), sticky_dx, sticky_dy);
    const CornerRadiiV2 pad_radii = insetRadii(radii, box.border);
    for (const auto& sh : rare.box_shadows) {
        if (!sh.inset || sh.color.isTransparent()) continue;
        emitter.emitShadow(pad_box, toPremulRgba8(sh.color), pad_radii,
                           sh.blur, sh.spread, sh.offset_x, sh.offset_y, true);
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
            emitter.emitRoundedRect(ob, toPremulRgba8(rare.outline_color), orad, rare.outline_width);
        }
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
    const dom::ElementData* elem = input.arena->getElement(node);
    const dom::ComputedStyleCore* style = getStyle(input, elem);
    if (!elem || !style || style->display == DONG_DISPLAY_NONE) return;
    if (style->opacity == 0) return;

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

    float tx = 0.0f;
    float ty = 0.0f;
    if (!style->hasDefaultRare()) {
        const auto& r = style->rare();
        tx = r.transform_tx_pct ? (r.transform_tx * 0.01f * box.border_box.w) : r.transform_tx;
        ty = r.transform_ty_pct ? (r.transform_ty * 0.01f * box.border_box.h) : r.transform_ty;
    }
    const float total_sticky_dx = inherited_sticky_dx + local_sticky_dx + tx;
    const float total_sticky_dy = inherited_sticky_dy + local_sticky_dy + ty;

    const bool pushed_layer = (style->opacity < 255);
    if (pushed_layer) {
        const uint64_t layer_id =
            (static_cast<uint64_t>(node.generation) << 32u) | static_cast<uint64_t>(node.index);
        emitter.pushLayer(layer_id, style->opacityFloat(), nullptr,
                          offsetRect(box.border_box, total_sticky_dx, total_sticky_dy));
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
            emitter.pushClipRoundedRect(shifted_pad, clip_radii);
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
    }

    const ContainingBlock child_cb{shifted_pad};

    for (DongNodeHandle child = input.arena->firstChild(node);
         input.arena->isAlive(child);
         child = input.arena->nextSibling(child)) {
        paintRecursive(input, child, child_cb, child_sf,
                       total_sticky_dx, total_sticky_dy,
                       emitter, out_list, out_info);
    }

    if (pushed_scroll) emitter.popScrollSlot();
    if (clips) emitter.popClip();
    if (pushed_layer) emitter.popLayer();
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

        // Gather ancestor chain (root -> direct parent) to resolve visibility, opacity, scroll & CB.
        ancestor_chain_scratch_.clear();
        for (DongNodeHandle cur = input.arena->parent(node);
             input.arena->isAlive(cur);
             cur = input.arena->parent(cur)) {
            ancestor_chain_scratch_.push_back(cur);
        }

        ScrollFrame sf{DongNodeHandle{}, kIdentityScrollSlot, input.viewport,
                       input.root_scroll_x, input.root_scroll_y};
        ContainingBlock cb{input.viewport};
        float inherited_sticky_dx = 0.0f;
        float inherited_sticky_dy = 0.0f;
        float combined_opacity = 1.0f;
        bool hidden = false;
        size_t pushed_clips = 0;
        size_t pushed_scrolls = 0;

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
            if (clipsOverflow(*as)) {
                const CornerRadiiV2 clip_radii =
                    insetRadii(computeClampedRadii(*as, abox.border_box), abox.border);
                if (hasNonZeroRadii(clip_radii)) {
                    emitter.pushClipRoundedRect(anc_pad, clip_radii);
                } else {
                    emitter.pushClipRect(anc_pad);
                }
                ++pushed_clips;
                ++out_info.stats.clips_pushed;
            }
            if (isScrollContainer(*as)) {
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

void PainterV2::paint(const PainterV2Input& input,
                      DisplayListV2& out_list,
                      PainterV2Output* out_info) {
    PainterV2Output local_info;
    PainterV2Output& info = out_info ? *out_info : local_info;
    info.clear();
    if (!input.arena) return;

    DrawListEmitterV2 emitter(out_list);
    const size_t before_items = out_list.items.size();

    if (input.ordered_nodes && input.ordered_node_count > 0) {
        paintOrdered(input, emitter, out_list, info);
    } else if (input.arena->isAlive(input.root)) {
        const ScrollFrame root_sf{
            DongNodeHandle{}, kIdentityScrollSlot, input.viewport,
            input.root_scroll_x, input.root_scroll_y
        };
        const ContainingBlock root_cb{input.viewport};
        paintRecursive(input, input.root, root_cb, root_sf, 0.0f, 0.0f,
                       emitter, out_list, info);
    }
    info.stats.items_emitted = out_list.items.size() - before_items;
}

} // namespace dong::render::v2
