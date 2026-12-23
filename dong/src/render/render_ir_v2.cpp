#include "render_ir_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dong::render::v2 {

namespace {

constexpr uint32_t kInvalidIndex = UINT32_MAX;

inline bool aabbsOverlap(float ax0, float ay0, float ax1, float ay1,
                         float bx0, float by0, float bx1, float by1) noexcept {
    // Strictly positive intersection area (touching edges do not overlap).
    return (ax0 < bx1) && (bx0 < ax1) && (ay0 < by1) && (by0 < ay1);
}

inline void expandUnion(float& ux0, float& uy0, float& ux1, float& uy1,
                        float x0, float y0, float x1, float y1) noexcept {
    if (x0 < ux0) ux0 = x0;
    if (y0 < uy0) uy0 = y0;
    if (x1 > ux1) ux1 = x1;
    if (y1 > uy1) uy1 = y1;
}

inline bool isEmptyRect(float x0, float y0, float x1, float y1) noexcept {
    return (x1 <= x0) || (y1 <= y0);
}

inline uint32_t uberMaterialFromItem(const DisplayItemV2& item) noexcept {
    switch (item.kind) {
        case DisplayItemKindV2::Rect:
            return DONG_UBER_MAT_SOLID_RECT;
        case DisplayItemKindV2::RoundedRect:
            return (item.flags & kItemFlagStroke) ? DONG_UBER_MAT_ROUNDED_RECT_STROKE
                                                  : DONG_UBER_MAT_ROUNDED_RECT_FILL;
        case DisplayItemKindV2::Shadow:
            return (item.flags & kItemFlagShadowInset) ? DONG_UBER_MAT_INSET_BOX_SHADOW
                                                       : DONG_UBER_MAT_OUTER_BOX_SHADOW;
        case DisplayItemKindV2::LinearGradient:
            return DONG_UBER_MAT_LINEAR_GRADIENT;
        case DisplayItemKindV2::RadialGradient:
            return DONG_UBER_MAT_RADIAL_GRADIENT;
        case DisplayItemKindV2::ConicGradient:
            return DONG_UBER_MAT_CONIC_GRADIENT;
        case DisplayItemKindV2::Image:
            return DONG_UBER_MAT_IMAGE_ATLAS;
        case DisplayItemKindV2::NineSlice:
            return DONG_UBER_MAT_NINE_SLICE;
        default:
            return DONG_UBER_MAT_SOLID_RECT;
    }
}

inline uint32_t uberFlagsFromItem(uint8_t item_flags) noexcept {
    uint32_t out = 0u;
    if (item_flags & kItemFlagRepeating) out |= DONG_UBER_FLAG_REPEATING;
    if (item_flags & kItemFlagTexturePremul) out |= DONG_UBER_FLAG_TEXTURE_PREMUL;
    if (item_flags & kItemFlagGradStopStraight) out |= DONG_UBER_FLAG_GRAD_STOP_STRAIGHT;
    if (item_flags & kItemFlagStrokeDashed) out |= DONG_UBER_FLAG_STROKE_DASHED;
    if (item_flags & kItemFlagStrokeDotted) out |= DONG_UBER_FLAG_STROKE_DOTTED;
    if (item_flags & kItemFlagEllipticalRadii) out |= DONG_UBER_FLAG_ELLIPTICAL_RADII;
    return out;
}

inline CornerRadiiV2 fetchRadii(const DisplayListV2& list, uint32_t idx) noexcept {
    if (idx < list.radii.size()) {
        return list.radii[idx];
    }
    return {};
}

inline UvRectV2 fetchUv(const DisplayListV2& list, uint32_t idx) noexcept {
    if (idx < list.uvs.size()) {
        return list.uvs[idx];
    }
    return {};
}

inline Float4V2 fetchGradParams(const DisplayListV2& list, uint32_t idx) noexcept {
    if (idx < list.grad_params.size()) {
        return list.grad_params[idx];
    }
    return {};
}

} // namespace

// ============================================================================
// DisplayListV2
// ============================================================================

DisplayListV2::DisplayListV2() {
    reset();
}

void DisplayListV2::reset() noexcept {
    items.clear();
    glyphs.clear();
    gradient_stops.clear();
    radii.clear();
    grad_params.clear();
    uvs.clear();
    nine_slices.clear();
    transforms.clear();
    scroll_slots.clear();
    videos.clear();
    filters.clear();

    // Immutable identity entries at index 0 (zero alloc once capacity >= 1).
    radii.push_back(CornerRadiiV2{});
    uvs.push_back(UvRectV2{0.0f, 0.0f, 1.0f, 1.0f});
    transforms.push_back(Mat4V2{});
    scroll_slots.push_back(ScrollSlotV2{0.0f, 0.0f, 0u, 0u});
}

uint16_t DisplayListV2::addScrollSlot(float offset_x, float offset_y, uint16_t parent_slot) {
    if (scroll_slots.size() >= 65535u) {
        return kIdentityScrollSlot;
    }
    const uint16_t id = static_cast<uint16_t>(scroll_slots.size());
    const uint16_t safe_parent =
        (parent_slot < scroll_slots.size()) ? parent_slot : kIdentityScrollSlot;
    scroll_slots.push_back(ScrollSlotV2{offset_x, offset_y, safe_parent, 0u});
    return id;
}

bool DisplayListV2::setScrollOffset(uint16_t slot, float offset_x, float offset_y) noexcept {
    if (slot == kIdentityScrollSlot || slot >= scroll_slots.size()) {
        return false;
    }
    scroll_slots[slot].offset_x = offset_x;
    scroll_slots[slot].offset_y = offset_y;
    return true;
}

uint32_t DisplayListV2::pushRadii(const CornerRadiiV2& r) {
    if (r.tl == 0.0f && r.tr == 0.0f && r.br == 0.0f && r.bl == 0.0f) {
        return kZeroRadiiIndex;
    }
    const uint32_t idx = static_cast<uint32_t>(radii.size());
    radii.push_back(r);
    return idx;
}

uint32_t DisplayListV2::pushUv(const UvRectV2& uv) {
    if (uv.u0 == 0.0f && uv.v0 == 0.0f && uv.u1 == 1.0f && uv.v1 == 1.0f) {
        return kFullUvIndex;
    }
    const uint32_t idx = static_cast<uint32_t>(uvs.size());
    uvs.push_back(uv);
    return idx;
}

uint32_t DisplayListV2::pushGradParams(const Float4V2& p) {
    const uint32_t idx = static_cast<uint32_t>(grad_params.size());
    grad_params.push_back(p);
    return idx;
}

uint32_t DisplayListV2::pushNineSlice(const DongNineSliceParamsV2& ns) {
    const uint32_t idx = static_cast<uint32_t>(nine_slices.size());
    nine_slices.push_back(ns);
    return idx;
}

uint32_t DisplayListV2::pushTransform(const Mat4V2& mat) {
    const uint32_t idx = static_cast<uint32_t>(transforms.size());
    transforms.push_back(mat);
    return idx;
}

uint32_t DisplayListV2::pushVideo(const VideoFrameMetaV2& v) {
    const uint32_t idx = static_cast<uint32_t>(videos.size());
    videos.push_back(v);
    return idx;
}

uint32_t DisplayListV2::pushFilter(const FilterEffectV2& f) {
    const uint32_t idx = static_cast<uint32_t>(filters.size());
    filters.push_back(f);
    return idx;
}

uint32_t DisplayListV2::pushGradientStops(const DongGradientStopV2* stops, uint32_t count) {
    if (!stops || count == 0u) {
        return static_cast<uint32_t>(gradient_stops.size());
    }
    const uint32_t offset = static_cast<uint32_t>(gradient_stops.size());
    gradient_stops.insert(gradient_stops.end(), stops, stops + count);
    return offset;
}

uint32_t DisplayListV2::pushGlyphs(const DongSlugGlyphInstanceV2* instances, uint32_t count) {
    if (!instances || count == 0u) {
        return static_cast<uint32_t>(glyphs.size());
    }
    const uint32_t offset = static_cast<uint32_t>(glyphs.size());
    glyphs.insert(glyphs.end(), instances, instances + count);
    return offset;
}

void DisplayListV2::appendItems(const DisplayItemV2* src, size_t count) {
    if (!src || count == 0u) {
        return;
    }
    items.insert(items.end(), src, src + count);
}

// ============================================================================
// DrawListEmitterV2
// ============================================================================

DrawListEmitterV2::DrawListEmitterV2(DisplayListV2& target) noexcept : target_(target) {}

void DrawListEmitterV2::reset() noexcept {
    target_.reset();
    scroll_stack_.clear();
}

void DrawListEmitterV2::pushScrollSlot(uint16_t scroll_slot) {
    const uint16_t safe_slot =
        (scroll_slot < target_.scroll_slots.size()) ? scroll_slot : kIdentityScrollSlot;
    scroll_stack_.push_back(safe_slot);
}

void DrawListEmitterV2::popScrollSlot() noexcept {
    if (!scroll_stack_.empty()) {
        scroll_stack_.pop_back();
    }
}

uint16_t DrawListEmitterV2::currentScrollSlot() const noexcept {
    return scroll_stack_.empty() ? kIdentityScrollSlot : scroll_stack_.back();
}

void DrawListEmitterV2::emitRect(RectF bounds, uint32_t premul_rgba8) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::Rect;
    item.flags = kItemFlagNone;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = premul_rgba8;
    item.bounds = bounds;
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitRoundedRect(RectF bounds, uint32_t premul_rgba8,
                                        const CornerRadiiV2& radii, float stroke_width,
                                        uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::RoundedRect;
    item.flags = static_cast<uint8_t>(((stroke_width > 0.0f) ? kItemFlagStroke : kItemFlagNone) | extra_flags);
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = premul_rgba8;
    item.bounds = bounds;
    item.data.rounded.radii_index = target_.pushRadii(radii);
    item.data.rounded.stroke_width = (stroke_width > 0.0f) ? stroke_width : 0.0f;
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitShadow(RectF caster_bounds, uint32_t premul_rgba8,
                                   const CornerRadiiV2& radii, float blur, float spread,
                                   float offset_x, float offset_y, bool inset,
                                   uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::Shadow;
    item.flags = static_cast<uint8_t>((inset ? kItemFlagShadowInset : kItemFlagNone) | extra_flags);
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = premul_rgba8;
    item.bounds = caster_bounds;
    item.data.shadow.radii_index = target_.pushRadii(radii);
    item.data.shadow.blur = (blur > 0.0f) ? blur : 0.0f;
    item.data.shadow.spread = spread;
    item.data.shadow.offset_x = offset_x;
    item.data.shadow.offset_y = offset_y;
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitLinearGradient(RectF bounds, const CornerRadiiV2& radii,
                                           float angle_rad, const DongGradientStopV2* stops,
                                           uint32_t stop_count, uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::LinearGradient;
    item.flags = extra_flags;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = 0xFFFFFFFFu;
    item.bounds = bounds;
    item.data.linear_gradient.radii_index = target_.pushRadii(radii);
    item.data.linear_gradient.stop_offset = target_.pushGradientStops(stops, stop_count);
    item.data.linear_gradient.stop_count = stop_count;
    item.data.linear_gradient.angle_rad = angle_rad;
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitRadialGradient(RectF bounds, const CornerRadiiV2& radii,
                                           float cx_norm, float cy_norm,
                                           float rx_norm, float ry_norm,
                                           const DongGradientStopV2* stops,
                                           uint32_t stop_count, uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::RadialGradient;
    item.flags = extra_flags;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = 0xFFFFFFFFu;
    item.bounds = bounds;
    item.data.gradient.radii_index = target_.pushRadii(radii);
    item.data.gradient.stop_offset = target_.pushGradientStops(stops, stop_count);
    item.data.gradient.stop_count = stop_count;
    item.data.gradient.params_index =
        target_.pushGradParams(Float4V2{cx_norm, cy_norm, rx_norm, ry_norm});
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitConicGradient(RectF bounds, const CornerRadiiV2& radii,
                                          float from_rad, float cx_norm, float cy_norm,
                                          const DongGradientStopV2* stops,
                                          uint32_t stop_count, uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::ConicGradient;
    item.flags = extra_flags;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = 0xFFFFFFFFu;
    item.bounds = bounds;
    item.data.gradient.radii_index = target_.pushRadii(radii);
    item.data.gradient.stop_offset = target_.pushGradientStops(stops, stop_count);
    item.data.gradient.stop_count = stop_count;
    item.data.gradient.params_index =
        target_.pushGradParams(Float4V2{from_rad, cx_norm, cy_norm, 0.0f});
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitImage(RectF bounds, uint32_t image_id, const UvRectV2& uv,
                                  uint32_t premul_tint_rgba8, const CornerRadiiV2& radii,
                                  bool texture_premul, uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::Image;
    item.flags = static_cast<uint8_t>((texture_premul ? kItemFlagTexturePremul : kItemFlagNone) | extra_flags);
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = premul_tint_rgba8;
    item.bounds = bounds;
    item.data.image.image_id = image_id;
    item.data.image.uv_index = target_.pushUv(uv);
    item.data.image.radii_index = target_.pushRadii(radii);
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitNineSlice(RectF bounds, uint32_t image_id, const UvRectV2& uv,
                                      const DongNineSliceParamsV2& params,
                                      uint32_t premul_tint_rgba8,
                                      const CornerRadiiV2& radii,
                                      bool texture_premul, uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::NineSlice;
    item.flags = static_cast<uint8_t>((texture_premul ? kItemFlagTexturePremul : kItemFlagNone) | extra_flags);
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = premul_tint_rgba8;
    item.bounds = bounds;
    item.data.nine_slice.image_id = image_id;
    item.data.nine_slice.uv_index = target_.pushUv(uv);
    item.data.nine_slice.radii_index = target_.pushRadii(radii);
    item.data.nine_slice.nine_slice_index = target_.pushNineSlice(params);
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitGlyphRun(RectF bounds, uint32_t font_atlas_id,
                                     const DongSlugGlyphInstanceV2* glyphs,
                                     uint32_t glyph_count) {
    if (!glyphs || glyph_count == 0u) {
        return;
    }
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::GlyphRun;
    item.flags = kItemFlagNone;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = 0xFFFFFFFFu;
    item.bounds = bounds;
    item.data.glyph_run.glyph_offset = target_.pushGlyphs(glyphs, glyph_count);
    item.data.glyph_run.glyph_count = glyph_count;
    item.data.glyph_run.font_atlas_id = font_atlas_id;
    target_.items.push_back(item);
}

void DrawListEmitterV2::pushClipRect(RectF rect) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::PushClipRect;
    item.flags = kItemFlagNone;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = 0u;
    item.bounds = rect;
    item.data.clip.radii_index = kZeroRadiiIndex;
    target_.items.push_back(item);
}

void DrawListEmitterV2::pushClipRoundedRect(RectF rect, const CornerRadiiV2& radii, uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::PushClipRoundedRect;
    item.flags = extra_flags;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = 0u;
    item.bounds = rect;
    item.data.clip.radii_index = target_.pushRadii(radii);
    target_.items.push_back(item);
}

void DrawListEmitterV2::popClip() {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::PopClip;
    item.scroll_slot = currentScrollSlot();
    target_.items.push_back(item);
}

void DrawListEmitterV2::pushLayer(uint64_t layer_id, float opacity,
                                  const Mat4V2* transform, RectF bounds,
                                  const FilterEffectV2* filter) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::PushLayer;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = 0u;
    item.bounds = bounds;
    item.data.layer.layer_id = layer_id;
    item.data.layer.opacity = opacity;
    item.data.layer.transform_index =
        transform ? target_.pushTransform(*transform) : kIdentityTransformIndex;
    item.data.layer.filter_index =
        (filter && filter->isActive()) ? target_.pushFilter(*filter) : kNoFilterIndex;
    target_.items.push_back(item);
}

void DrawListEmitterV2::popLayer() {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::PopLayer;
    item.scroll_slot = currentScrollSlot();
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitHostView(RectF bounds, uint32_t host_view_id) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::HostView;
    item.scroll_slot = currentScrollSlot();
    item.bounds = bounds;
    item.data.host_view.host_view_id = host_view_id;
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitVideoFrame(RectF bounds, const VideoFrameMetaV2& video,
                                       const CornerRadiiV2& radii,
                                       uint32_t premul_tint_rgba8,
                                       uint8_t extra_flags) {
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::VideoFrame;
    item.flags = extra_flags;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = premul_tint_rgba8;
    item.bounds = bounds;
    item.data.video.video_index = target_.pushVideo(video);
    item.data.video.radii_index = target_.pushRadii(radii);
    target_.items.push_back(item);
}

void DrawListEmitterV2::emitBackdropFilter(RectF bounds, const FilterEffectV2& filter,
                                           const CornerRadiiV2& radii,
                                           uint8_t extra_flags) {
    if (!filter.isActive()) return;
    DisplayItemV2 item{};
    item.kind = DisplayItemKindV2::BackdropFilter;
    item.flags = extra_flags;
    item.scroll_slot = currentScrollSlot();
    item.color_rgba8 = 0xFFFFFFFFu;
    item.bounds = bounds;
    item.data.backdrop_filter.filter_index = target_.pushFilter(filter);
    item.data.backdrop_filter.radii_index = target_.pushRadii(radii);
    target_.items.push_back(item);
}

// ============================================================================
// GPUCommandStreamV2
// ============================================================================

void GPUCommandStreamV2::reset() noexcept {
    commands.clear();
    uber_instances.clear();
    slug_instances.clear();
    gradient_stops.clear();
    nine_slices.clear();
    clips.clear();
    clip_flags.clear();
    layer_bounds.clear();
    transforms.clear();
    video_instances.clear();
    filters.clear();
    backdrop_filters.clear();
    draw_call_count = 0u;
    culled_item_count = 0u;
}

// ============================================================================
// RenderBatchCompilerV2
// ============================================================================

void RenderBatchCompilerV2::reserve(size_t max_items, size_t max_open_batches) {
    resolved_scrolls_.reserve(32u);
    clip_stack_.reserve(16u);
    clip_states_.reserve(64u);
    saved_clip_frames_.reserve(16u);
    saved_clips_.reserve(32u);
    pending_entries_.reserve(max_items);
    open_batches_.reserve(max_open_batches);
}

void RenderBatchCompilerV2::resolveScrollSlots(const DisplayListV2& list) {
    const size_t n = list.scroll_slots.size();
    resolved_scrolls_.resize(n);
    for (size_t i = 0; i < n; ++i) {
        float dx = 0.0f;
        float dy = 0.0f;
        uint16_t cur = static_cast<uint16_t>(i);
        // Bounded walk guards against malformed cyclic parent links.
        for (uint32_t depth = 0; depth < 64u && cur != kIdentityScrollSlot && cur < n; ++depth) {
            dx += list.scroll_slots[cur].offset_x;
            dy += list.scroll_slots[cur].offset_y;
            const uint16_t next = list.scroll_slots[cur].parent_slot;
            if (next == cur) break;
            cur = next;
        }
        resolved_scrolls_[i] = ResolvedScroll{dx, dy};
    }
}

uint32_t RenderBatchCompilerV2::internClipState(const ActiveClip& clip) {
    const uint32_t idx = static_cast<uint32_t>(clip_states_.size());
    clip_states_.push_back(clip);
    return idx;
}

RenderBatchCompilerV2::Aabb RenderBatchCompilerV2::computeVisualAabb(
    const DisplayListV2& list, const DisplayItemV2& item,
    float scroll_dx, float scroll_dy) const noexcept {
    float x0 = item.bounds.x + scroll_dx;
    float y0 = item.bounds.y + scroll_dy;
    float x1 = x0 + item.bounds.w;
    float y1 = y0 + item.bounds.h;

    // Match uber_quad_v2.slang expansion for outer box shadows (+1px AA pad).
    if (item.kind == DisplayItemKindV2::Shadow && !(item.flags & kItemFlagShadowInset)) {
        const float pad = item.data.shadow.blur * 3.0f +
                          std::max(item.data.shadow.spread, 0.0f) + 1.0f;
        const float ox = std::fabs(item.data.shadow.offset_x);
        const float oy = std::fabs(item.data.shadow.offset_y);
        x0 -= pad + ox;
        x1 += pad + ox;
        y0 -= pad + oy;
        y1 += pad + oy;
    }

    if (!clip_stack_.empty()) {
        const ActiveClip& c = clip_stack_.back();
        if (c.empty) {
            return Aabb{0.0f, 0.0f, 0.0f, 0.0f};
        }
        if (c.active) {
            if (c.x0 > x0) x0 = c.x0;
            if (c.y0 > y0) y0 = c.y0;
            if (c.x1 < x1) x1 = c.x1;
            if (c.y1 < y1) y1 = c.y1;
        }
    }

    (void)list;
    return Aabb{x0, y0, x1, y1};
}

bool RenderBatchCompilerV2::batchOverlaps(const OpenBatch& batch,
                                          const Aabb& aabb) const noexcept {
    if (!aabbsOverlap(batch.union_aabb.x0, batch.union_aabb.y0,
                      batch.union_aabb.x1, batch.union_aabb.y1,
                      aabb.x0, aabb.y0, aabb.x1, aabb.y1)) {
        return false;
    }
    uint32_t entry_idx = batch.head_entry;
    while (entry_idx != kInvalidIndex) {
        const PendingEntry& e = pending_entries_[entry_idx];
        if (aabbsOverlap(e.visual_aabb.x0, e.visual_aabb.y0,
                         e.visual_aabb.x1, e.visual_aabb.y1,
                         aabb.x0, aabb.y0, aabb.x1, aabb.y1)) {
            return true;
        }
        entry_idx = e.next_entry;
    }
    return false;
}

void RenderBatchCompilerV2::addPendingItem(
    BatchKind kind, uint32_t resource_id, uint32_t instance_count,
    uint32_t item_index, uint32_t clip_entry_index,
    float scroll_dx, float scroll_dy, const Aabb& visual_aabb,
    const BatchCompilerOptionsV2& options) {
    const uint32_t entry_idx = static_cast<uint32_t>(pending_entries_.size());
    pending_entries_.push_back(PendingEntry{
        item_index,
        kInvalidIndex,
        clip_entry_index,
        scroll_dx,
        scroll_dy,
        visual_aabb,
    });

    const uint32_t max_batch = (kind == BatchKind::UberQuad)
                                   ? options.max_uber_batch_size
                                   : options.max_slug_batch_size;

    size_t target_batch = open_batches_.size();

    if (options.enable_spatial_bucketing) {
        // Scan backward from topmost batch: stop at the first compatible batch
        // or the first batch containing an overlapping item (preserves exact
        // painter's order for all overlapping pairs).
        for (size_t i = open_batches_.size(); i > 0u; --i) {
            const size_t idx = i - 1u;
            const OpenBatch& b = open_batches_[idx];
            const bool kind_match = (b.kind == kind);
            const bool resource_match =
                (kind == BatchKind::SlugText)
                    ? (b.resource_id == resource_id)
                    : (b.resource_id == resource_id || b.resource_id == 0u || resource_id == 0u);
            const bool fits = (b.instance_count + instance_count <= max_batch);

            if (kind_match && resource_match && fits) {
                target_batch = idx;
                break;
            }
            if (batchOverlaps(b, visual_aabb)) {
                break;
            }
        }
    } else if (!open_batches_.empty()) {
        // In-order coalescing only (no reordering past different pipelines).
        const OpenBatch& b = open_batches_.back();
        const bool resource_match =
            (kind == BatchKind::SlugText)
                ? (b.resource_id == resource_id)
                : (b.resource_id == resource_id || b.resource_id == 0u || resource_id == 0u);
        if (b.kind == kind && resource_match && (b.instance_count + instance_count <= max_batch)) {
            target_batch = open_batches_.size() - 1u;
        }
    }

    if (target_batch < open_batches_.size()) {
        OpenBatch& b = open_batches_[target_batch];
        if (kind == BatchKind::UberQuad && b.resource_id == 0u && resource_id != 0u) {
            b.resource_id = resource_id;
        }
        pending_entries_[b.tail_entry].next_entry = entry_idx;
        b.tail_entry = entry_idx;
        b.item_count++;
        b.instance_count += instance_count;
        expandUnion(b.union_aabb.x0, b.union_aabb.y0, b.union_aabb.x1, b.union_aabb.y1,
                    visual_aabb.x0, visual_aabb.y0, visual_aabb.x1, visual_aabb.y1);
    } else {
        open_batches_.push_back(OpenBatch{
            kind,
            resource_id,
            entry_idx,
            entry_idx,
            1u,
            instance_count,
            visual_aabb,
        });
    }
}

void RenderBatchCompilerV2::flushOpenBatches(const DisplayListV2& list,
                                             GPUCommandStreamV2& out) {
    for (const OpenBatch& batch : open_batches_) {
        if (batch.instance_count == 0u) {
            continue;
        }

        if (batch.kind == BatchKind::UberQuad) {
            const uint32_t start_offset = static_cast<uint32_t>(out.uber_instances.size());
            uint32_t entry_idx = batch.head_entry;
            while (entry_idx != kInvalidIndex) {
                const PendingEntry& e = pending_entries_[entry_idx];
                const DisplayItemV2& item = list.items[e.item_index];

                DongUberQuadInstanceV2 inst{};
                inst.rect[0] = item.bounds.x + e.scroll_dx;
                inst.rect[1] = item.bounds.y + e.scroll_dy;
                inst.rect[2] = item.bounds.w;
                inst.rect[3] = item.bounds.h;
                unpackRgba8ToFloat4(item.color_rgba8, inst.color);
                inst.params[0] = static_cast<float>(uberMaterialFromItem(item));
                inst.flags = uberFlagsFromItem(item.flags);

                uint32_t radii_idx = kZeroRadiiIndex;
                switch (item.kind) {
                    case DisplayItemKindV2::Rect:
                        break;
                    case DisplayItemKindV2::RoundedRect:
                        radii_idx = item.data.rounded.radii_index;
                        inst.params[1] = item.data.rounded.stroke_width;
                        break;
                    case DisplayItemKindV2::Shadow:
                        radii_idx = item.data.shadow.radii_index;
                        inst.params[2] = item.data.shadow.blur;
                        inst.params[3] = item.data.shadow.spread;
                        inst.uv_or_grad[0] = item.data.shadow.offset_x;
                        inst.uv_or_grad[1] = item.data.shadow.offset_y;
                        break;
                    case DisplayItemKindV2::LinearGradient: {
                        radii_idx = item.data.linear_gradient.radii_index;
                        inst.uv_or_grad[0] = item.data.linear_gradient.angle_rad;
                        const uint32_t src_off = item.data.linear_gradient.stop_offset;
                        const uint32_t cnt = item.data.linear_gradient.stop_count;
                        if (cnt > 0u && src_off <= list.gradient_stops.size() &&
                            cnt <= list.gradient_stops.size() - src_off) {
                            inst.aux_index = static_cast<uint32_t>(out.gradient_stops.size());
                            inst.aux_count = cnt;
                            out.gradient_stops.insert(
                                out.gradient_stops.end(),
                                list.gradient_stops.begin() + static_cast<std::ptrdiff_t>(src_off),
                                list.gradient_stops.begin() +
                                    static_cast<std::ptrdiff_t>(src_off + cnt));
                        }
                        break;
                    }
                    case DisplayItemKindV2::RadialGradient:
                    case DisplayItemKindV2::ConicGradient: {
                        radii_idx = item.data.gradient.radii_index;
                        const Float4V2 gp = fetchGradParams(list, item.data.gradient.params_index);
                        inst.uv_or_grad[0] = gp.x;
                        inst.uv_or_grad[1] = gp.y;
                        inst.uv_or_grad[2] = gp.z;
                        inst.uv_or_grad[3] = gp.w;
                        const uint32_t src_off = item.data.gradient.stop_offset;
                        const uint32_t cnt = item.data.gradient.stop_count;
                        if (cnt > 0u && src_off <= list.gradient_stops.size() &&
                            cnt <= list.gradient_stops.size() - src_off) {
                            inst.aux_index = static_cast<uint32_t>(out.gradient_stops.size());
                            inst.aux_count = cnt;
                            out.gradient_stops.insert(
                                out.gradient_stops.end(),
                                list.gradient_stops.begin() + static_cast<std::ptrdiff_t>(src_off),
                                list.gradient_stops.begin() +
                                    static_cast<std::ptrdiff_t>(src_off + cnt));
                        }
                        break;
                    }
                    case DisplayItemKindV2::Image: {
                        radii_idx = item.data.image.radii_index;
                        const UvRectV2 uv = fetchUv(list, item.data.image.uv_index);
                        inst.uv_or_grad[0] = uv.u0;
                        inst.uv_or_grad[1] = uv.v0;
                        inst.uv_or_grad[2] = uv.u1;
                        inst.uv_or_grad[3] = uv.v1;
                        break;
                    }
                    case DisplayItemKindV2::NineSlice: {
                        radii_idx = item.data.nine_slice.radii_index;
                        const UvRectV2 uv = fetchUv(list, item.data.nine_slice.uv_index);
                        inst.uv_or_grad[0] = uv.u0;
                        inst.uv_or_grad[1] = uv.v0;
                        inst.uv_or_grad[2] = uv.u1;
                        inst.uv_or_grad[3] = uv.v1;
                        const uint32_t ns_idx = item.data.nine_slice.nine_slice_index;
                        if (ns_idx < list.nine_slices.size()) {
                            inst.aux_index = static_cast<uint32_t>(out.nine_slices.size());
                            out.nine_slices.push_back(list.nine_slices[ns_idx]);
                        }
                        break;
                    }
                    default:
                        break;
                }

                const CornerRadiiV2 r = fetchRadii(list, radii_idx);
                inst.radii[0] = r.tl;
                inst.radii[1] = r.tr;
                inst.radii[2] = r.br;
                inst.radii[3] = r.bl;

                if (e.clip_entry_index != kInvalidIndex) {
                    const ActiveClip& c = clip_states_[e.clip_entry_index];
                    if (c.active) {
                        inst.clip_rect[0] = c.x0;
                        inst.clip_rect[1] = c.y0;
                        inst.clip_rect[2] = c.x1;
                        inst.clip_rect[3] = c.y1;
                        inst.clip_radii[0] = c.radii.tl;
                        inst.clip_radii[1] = c.radii.tr;
                        inst.clip_radii[2] = c.radii.br;
                        inst.clip_radii[3] = c.radii.bl;
                    }
                }

                out.uber_instances.push_back(inst);
                entry_idx = e.next_entry;
            }

            GPUCommandV2 cmd{};
            cmd.kind = GPUCommandKindV2::UberQuadBatch;
            cmd.offset = start_offset;
            cmd.count = static_cast<uint32_t>(out.uber_instances.size()) - start_offset;
            cmd.resource_id = batch.resource_id;
            out.commands.push_back(cmd);
            out.draw_call_count++;
        } else {
            const uint32_t start_offset = static_cast<uint32_t>(out.slug_instances.size());
            uint32_t entry_idx = batch.head_entry;
            while (entry_idx != kInvalidIndex) {
                const PendingEntry& e = pending_entries_[entry_idx];
                const DisplayItemV2& item = list.items[e.item_index];
                const uint32_t g_off = item.data.glyph_run.glyph_offset;
                const uint32_t g_cnt = item.data.glyph_run.glyph_count;

                uint32_t clip_idx = DONG_NO_CLIP_INDEX;
                if (e.clip_entry_index != kInvalidIndex) {
                    ActiveClip& c = clip_states_[e.clip_entry_index];
                    if (c.active) {
                        if (c.slug_clip_index == DONG_NO_CLIP_INDEX) {
                            DongClipRectV2 gpu_clip{};
                            gpu_clip.rect[0] = c.x0;
                            gpu_clip.rect[1] = c.y0;
                            gpu_clip.rect[2] = c.x1;
                            gpu_clip.rect[3] = c.y1;
                            gpu_clip.radii[0] = c.radii.tl;
                            gpu_clip.radii[1] = c.radii.tr;
                            gpu_clip.radii[2] = c.radii.br;
                            gpu_clip.radii[3] = c.radii.bl;
                            c.slug_clip_index = static_cast<uint32_t>(out.clips.size());
                            out.clips.push_back(gpu_clip);
                            out.clip_flags.push_back(c.elliptical ? kItemFlagEllipticalRadii : kItemFlagNone);
                        }
                        clip_idx = c.slug_clip_index;
                    }
                }

                if (g_off <= list.glyphs.size() && g_cnt <= list.glyphs.size() - g_off) {
                    for (uint32_t i = 0; i < g_cnt; ++i) {
                        DongSlugGlyphInstanceV2 g = list.glyphs[g_off + i];
                        g.rect[0] += e.scroll_dx;
                        g.rect[1] += e.scroll_dy;
                        g.clip_index = clip_idx;
                        out.slug_instances.push_back(g);
                    }
                }
                entry_idx = e.next_entry;
            }

            GPUCommandV2 cmd{};
            cmd.kind = GPUCommandKindV2::SlugTextBatch;
            cmd.offset = start_offset;
            cmd.count = static_cast<uint32_t>(out.slug_instances.size()) - start_offset;
            cmd.resource_id = batch.resource_id;
            out.commands.push_back(cmd);
            out.draw_call_count++;
        }
    }

    open_batches_.clear();
    pending_entries_.clear();
}

void RenderBatchCompilerV2::compile(const DisplayListV2& list, GPUCommandStreamV2& out,
                                    const BatchCompilerOptionsV2& options) {
    out.reset();
    clip_stack_.clear();
    clip_states_.clear();
    pending_entries_.clear();
    open_batches_.clear();

    resolveScrollSlots(list);

    uint32_t active_clip_entry = kInvalidIndex;
    saved_clip_frames_.clear();
    saved_clips_.clear();

    auto effectiveCornerRadius = [](float r, float dx, float dy) noexcept -> float {
        if (r <= 0.0f || dx >= r || dy >= r) return 0.0f;
        if (dx <= 0.0f && dy <= 0.0f) return r;
        const float ox = r - std::max(0.0f, dx);
        const float oy = r - std::max(0.0f, dy);
        if (ox * ox + oy * oy <= r * r) return 0.0f;
        const float ix = std::max(0.0f, ox - std::sqrt(std::max(0.0f, r * r - oy * oy)));
        const float iy = std::max(0.0f, oy - std::sqrt(std::max(0.0f, r * r - ox * ox)));
        return 0.5f * (ix + iy);
    };

    auto intersectClipRadii = [&](const ActiveClip& parent,
                                  float cx0, float cy0, float cx1, float cy1,
                                  const CornerRadiiV2& cr,
                                  float nx0, float ny0, float nx1, float ny1) noexcept -> CornerRadiiV2 {
        CornerRadiiV2 res{};
        res.tl = std::max(effectiveCornerRadius(parent.radii.tl, nx0 - parent.x0, ny0 - parent.y0),
                          effectiveCornerRadius(cr.tl, nx0 - cx0, ny0 - cy0));
        res.tr = std::max(effectiveCornerRadius(parent.radii.tr, parent.x1 - nx1, ny0 - parent.y0),
                          effectiveCornerRadius(cr.tr, cx1 - nx1, ny0 - cy0));
        res.br = std::max(effectiveCornerRadius(parent.radii.br, parent.x1 - nx1, parent.y1 - ny1),
                          effectiveCornerRadius(cr.br, cx1 - nx1, cy1 - ny1));
        res.bl = std::max(effectiveCornerRadius(parent.radii.bl, nx0 - parent.x0, parent.y1 - ny1),
                          effectiveCornerRadius(cr.bl, nx0 - cx0, cy1 - ny1));
        const float w = nx1 - nx0;
        const float h = ny1 - ny0;
        if (w > 0.0f && h > 0.0f) {
            float f = 1.0f;
            if (res.tl + res.tr > w) f = std::min(f, w / (res.tl + res.tr));
            if (res.bl + res.br > w) f = std::min(f, w / (res.bl + res.br));
            if (res.tl + res.bl > h) f = std::min(f, h / (res.tl + res.bl));
            if (res.tr + res.br > h) f = std::min(f, h / (res.tr + res.br));
            if (f < 1.0f) {
                res.tl *= f;
                res.tr *= f;
                res.br *= f;
                res.bl *= f;
            }
        }
        return res;
    };

    const size_t item_count = list.items.size();
    for (size_t i = 0; i < item_count; ++i) {
        const DisplayItemV2& item = list.items[i];
        const ResolvedScroll sc =
            (item.scroll_slot < resolved_scrolls_.size())
                ? resolved_scrolls_[item.scroll_slot]
                : ResolvedScroll{};

        switch (item.kind) {
            case DisplayItemKindV2::PushClipRect:
            case DisplayItemKindV2::PushClipRoundedRect: {
                if (options.emit_scissor_commands) {
                    flushOpenBatches(list, out);
                }
                const float cx0 = item.bounds.x + sc.dx;
                const float cy0 = item.bounds.y + sc.dy;
                const float cx1 = cx0 + item.bounds.w;
                const float cy1 = cy0 + item.bounds.h;
                const CornerRadiiV2 cr = (item.kind == DisplayItemKindV2::PushClipRoundedRect)
                                             ? fetchRadii(list, item.data.clip.radii_index)
                                             : CornerRadiiV2{};
                const bool cr_ellip = (item.kind == DisplayItemKindV2::PushClipRoundedRect) &&
                                      ((item.flags & kItemFlagEllipticalRadii) != 0u);
                ActiveClip next{};
                next.active = true;
                next.x0 = cx0;
                next.y0 = cy0;
                next.x1 = cx1;
                next.y1 = cy1;
                next.radii = cr;
                next.elliptical = cr_ellip;
                if (!clip_stack_.empty()) {
                    const ActiveClip& parent = clip_stack_.back();
                    if (parent.empty) {
                        next.empty = true;
                    } else if (parent.active) {
                        next.x0 = std::max(next.x0, parent.x0);
                        next.y0 = std::max(next.y0, parent.y0);
                        next.x1 = std::min(next.x1, parent.x1);
                        next.y1 = std::min(next.y1, parent.y1);
                        next.radii = intersectClipRadii(parent, cx0, cy0, cx1, cy1, cr,
                                                        next.x0, next.y0, next.x1, next.y1);
                        next.elliptical = parent.elliptical || cr_ellip;
                    }
                }
                if (isEmptyRect(next.x0, next.y0, next.x1, next.y1)) {
                    next.empty = true;
                }
                clip_stack_.push_back(next);
                active_clip_entry = internClipState(next);

                if (options.emit_scissor_commands) {
                    GPUCommandV2 cmd{};
                    cmd.kind = GPUCommandKindV2::PushScissor;
                    cmd.flags = next.elliptical ? kItemFlagEllipticalRadii : kItemFlagNone;
                    cmd.data.rect = {next.x0, next.y0, next.x1, next.y1};
                    out.commands.push_back(cmd);
                }
                break;
            }

            case DisplayItemKindV2::PopClip: {
                if (options.emit_scissor_commands) {
                    flushOpenBatches(list, out);
                    GPUCommandV2 cmd{};
                    cmd.kind = GPUCommandKindV2::PopScissor;
                    out.commands.push_back(cmd);
                }
                if (!clip_stack_.empty()) {
                    clip_stack_.pop_back();
                }
                active_clip_entry = clip_stack_.empty()
                                        ? kInvalidIndex
                                        : internClipState(clip_stack_.back());
                break;
            }

            case DisplayItemKindV2::PushLayer: {
                flushOpenBatches(list, out);
                const bool has_transform =
                    (item.data.layer.transform_index != kIdentityTransformIndex &&
                     item.data.layer.transform_index < list.transforms.size());
                uint32_t gpu_tx_idx = 0u;
                if (item.data.layer.transform_index < list.transforms.size()) {
                    gpu_tx_idx = static_cast<uint32_t>(out.transforms.size());
                    out.transforms.push_back(list.transforms[item.data.layer.transform_index]);
                }
                // Only transformed layers change coordinate space; identity opacity layers keep parent clips active.
                uint32_t parent_clip_idx = DONG_NO_CLIP_INDEX;
                if (has_transform) {
                    if (active_clip_entry != kInvalidIndex) {
                        ActiveClip& c = clip_states_[active_clip_entry];
                        if (c.active) {
                            if (c.slug_clip_index == DONG_NO_CLIP_INDEX) {
                                DongClipRectV2 gpu_clip{};
                                gpu_clip.rect[0] = c.x0;
                                gpu_clip.rect[1] = c.y0;
                                gpu_clip.rect[2] = c.x1;
                                gpu_clip.rect[3] = c.y1;
                                gpu_clip.radii[0] = c.radii.tl;
                                gpu_clip.radii[1] = c.radii.tr;
                                gpu_clip.radii[2] = c.radii.br;
                                gpu_clip.radii[3] = c.radii.bl;
                                c.slug_clip_index = static_cast<uint32_t>(out.clips.size());
                                out.clips.push_back(gpu_clip);
                                out.clip_flags.push_back(c.elliptical ? kItemFlagEllipticalRadii : kItemFlagNone);
                            }
                            parent_clip_idx = c.slug_clip_index;
                        }
                    }
                    SavedClipFrame frame{saved_clips_.size(), clip_stack_.size(), true};
                    saved_clips_.insert(saved_clips_.end(), clip_stack_.begin(), clip_stack_.end());
                    saved_clip_frames_.push_back(frame);
                    clip_stack_.clear();
                    active_clip_entry = kInvalidIndex;
                } else {
                    saved_clip_frames_.push_back(SavedClipFrame{0u, 0u, false});
                }

                uint16_t gpu_filter_idx = kNoFilterIndexU16;
                if (item.data.layer.filter_index != kNoFilterIndex &&
                    item.data.layer.filter_index < list.filters.size() &&
                    out.filters.size() < 65534u) {
                    gpu_filter_idx = static_cast<uint16_t>(out.filters.size());
                    out.filters.push_back(list.filters[item.data.layer.filter_index]);
                }

                uint32_t bounds_idx_1based = 0u;
                if (item.bounds.w > 0.0f && item.bounds.h > 0.0f) {
                    out.layer_bounds.push_back(RectF{
                        item.bounds.x + sc.dx,
                        item.bounds.y + sc.dy,
                        item.bounds.w,
                        item.bounds.h,
                    });
                    bounds_idx_1based = static_cast<uint32_t>(out.layer_bounds.size());
                }

                GPUCommandV2 cmd{};
                cmd.kind = GPUCommandKindV2::BeginLayer;
                cmd.reserved = gpu_filter_idx;
                cmd.offset = parent_clip_idx;
                cmd.resource_id = gpu_tx_idx;
                cmd.data.layer.layer_id = item.data.layer.layer_id;
                cmd.data.layer.opacity = item.data.layer.opacity;
                cmd.data.layer.pad = bounds_idx_1based;
                out.commands.push_back(cmd);
                break;
            }

            case DisplayItemKindV2::PopLayer: {
                flushOpenBatches(list, out);
                if (!saved_clip_frames_.empty()) {
                    const SavedClipFrame frame = saved_clip_frames_.back();
                    saved_clip_frames_.pop_back();
                    if (frame.isolated) {
                        clip_stack_.assign(
                            saved_clips_.begin() + static_cast<std::ptrdiff_t>(frame.offset),
                            saved_clips_.begin() + static_cast<std::ptrdiff_t>(frame.offset + frame.count));
                        saved_clips_.resize(frame.offset);
                        active_clip_entry = clip_stack_.empty()
                                                ? kInvalidIndex
                                                : internClipState(clip_stack_.back());
                    }
                }
                GPUCommandV2 cmd{};
                cmd.kind = GPUCommandKindV2::EndLayer;
                out.commands.push_back(cmd);
                break;
            }

            case DisplayItemKindV2::HostView: {
                flushOpenBatches(list, out);
                const Aabb vis = computeVisualAabb(list, item, sc.dx, sc.dy);
                if (isEmptyRect(vis.x0, vis.y0, vis.x1, vis.y1)) {
                    out.culled_item_count++;
                    break;
                }
                GPUCommandV2 cmd{};
                cmd.kind = GPUCommandKindV2::HostView;
                cmd.count = item.data.host_view.host_view_id;
                cmd.data.rect = {vis.x0, vis.y0, vis.x1, vis.y1};
                out.commands.push_back(cmd);
                out.draw_call_count++;
                break;
            }

            case DisplayItemKindV2::VideoFrame: {
                flushOpenBatches(list, out);
                const Aabb vis = computeVisualAabb(list, item, sc.dx, sc.dy);
                if (isEmptyRect(vis.x0, vis.y0, vis.x1, vis.y1)) {
                    out.culled_item_count++;
                    break;
                }
                if (item.data.video.video_index >= list.videos.size()) break;
                const VideoFrameMetaV2& vm = list.videos[item.data.video.video_index];
                const CornerRadiiV2 r = fetchRadii(list, item.data.video.radii_index);

                DongVideoYuvInstanceV2 inst{};
                inst.rect[0] = item.bounds.x + sc.dx;
                inst.rect[1] = item.bounds.y + sc.dy;
                inst.rect[2] = item.bounds.w;
                inst.rect[3] = item.bounds.h;
                inst.uv_rect[0] = vm.uv.u0;
                inst.uv_rect[1] = vm.uv.v0;
                inst.uv_rect[2] = vm.uv.u1;
                inst.uv_rect[3] = vm.uv.v1;
                inst.radii[0] = r.tl;
                inst.radii[1] = r.tr;
                inst.radii[2] = r.br;
                inst.radii[3] = r.bl;
                unpackRgba8ToFloat4(item.color_rgba8, inst.tint);
                inst.format = vm.format;
                inst.color_space = vm.color_space;
                inst.color_range = vm.color_range;
                inst.flags = vm.flags | ((item.flags & kItemFlagEllipticalRadii) ? DONG_VIDEO_YUV_FLAG_ELLIPTICAL_RADII : 0u);
                if (active_clip_entry != kInvalidIndex) {
                    const ActiveClip& c = clip_states_[active_clip_entry];
                    if (c.active) {
                        inst.clip_rect[0] = c.x0;
                        inst.clip_rect[1] = c.y0;
                        inst.clip_rect[2] = c.x1;
                        inst.clip_rect[3] = c.y1;
                        inst.clip_radii[0] = c.radii.tl;
                        inst.clip_radii[1] = c.radii.tr;
                        inst.clip_radii[2] = c.radii.br;
                        inst.clip_radii[3] = c.radii.bl;
                    }
                }
                const uint32_t idx = static_cast<uint32_t>(out.video_instances.size());
                out.video_instances.push_back(inst);

                GPUCommandV2 cmd{};
                cmd.kind = GPUCommandKindV2::VideoYuvDraw;
                cmd.offset = idx;
                cmd.count = 1u;
                cmd.resource_id = vm.video_id;
                out.commands.push_back(cmd);
                out.draw_call_count++;
                break;
            }

            case DisplayItemKindV2::BackdropFilter: {
                flushOpenBatches(list, out);
                const Aabb vis = computeVisualAabb(list, item, sc.dx, sc.dy);
                if (isEmptyRect(vis.x0, vis.y0, vis.x1, vis.y1)) {
                    out.culled_item_count++;
                    break;
                }
                if (item.data.backdrop_filter.filter_index >= list.filters.size()) break;
                const uint32_t gpu_f_idx = static_cast<uint32_t>(out.filters.size());
                out.filters.push_back(list.filters[item.data.backdrop_filter.filter_index]);

                BackdropFilterDrawV2 bf{};
                bf.rect = RectF{item.bounds.x + sc.dx, item.bounds.y + sc.dy, item.bounds.w, item.bounds.h};
                bf.radii = fetchRadii(list, item.data.backdrop_filter.radii_index);
                bf.filter_index = gpu_f_idx;
                bf.flags = (item.flags & kItemFlagEllipticalRadii) ? DONG_FILTER_FLAG_ELLIPTICAL_RADII : 0u;
                if (active_clip_entry != kInvalidIndex) {
                    const ActiveClip& c = clip_states_[active_clip_entry];
                    if (c.active) {
                        bf.clip_rect[0] = c.x0;
                        bf.clip_rect[1] = c.y0;
                        bf.clip_rect[2] = c.x1;
                        bf.clip_rect[3] = c.y1;
                        bf.clip_radii[0] = c.radii.tl;
                        bf.clip_radii[1] = c.radii.tr;
                        bf.clip_radii[2] = c.radii.br;
                        bf.clip_radii[3] = c.radii.bl;
                    }
                }
                const uint32_t bf_idx = static_cast<uint32_t>(out.backdrop_filters.size());
                out.backdrop_filters.push_back(bf);

                GPUCommandV2 cmd{};
                cmd.kind = GPUCommandKindV2::BackdropFilter;
                cmd.offset = bf_idx;
                cmd.count = 1u;
                cmd.resource_id = gpu_f_idx;
                out.commands.push_back(cmd);
                out.draw_call_count++;
                break;
            }

            case DisplayItemKindV2::GlyphRun: {
                const uint32_t g_cnt = item.data.glyph_run.glyph_count;
                const uint32_t g_off = item.data.glyph_run.glyph_offset;
                if (g_cnt == 0u || g_off > list.glyphs.size() || g_cnt > list.glyphs.size() - g_off) {
                    break;
                }
                const Aabb vis = computeVisualAabb(list, item, sc.dx, sc.dy);
                if (isEmptyRect(vis.x0, vis.y0, vis.x1, vis.y1)) {
                    out.culled_item_count++;
                    break;
                }
                addPendingItem(BatchKind::SlugText, item.data.glyph_run.font_atlas_id, g_cnt,
                               static_cast<uint32_t>(i), active_clip_entry,
                               sc.dx, sc.dy, vis, options);
                break;
            }

            case DisplayItemKindV2::Rect:
            case DisplayItemKindV2::RoundedRect:
            case DisplayItemKindV2::Shadow:
            case DisplayItemKindV2::LinearGradient:
            case DisplayItemKindV2::RadialGradient:
            case DisplayItemKindV2::ConicGradient:
            case DisplayItemKindV2::Image:
            case DisplayItemKindV2::NineSlice: {
                const Aabb vis = computeVisualAabb(list, item, sc.dx, sc.dy);
                if (isEmptyRect(vis.x0, vis.y0, vis.x1, vis.y1)) {
                    out.culled_item_count++;
                    break;
                }
                uint32_t res_id = 0u;
                if (item.kind == DisplayItemKindV2::Image) {
                    res_id = item.data.image.image_id;
                } else if (item.kind == DisplayItemKindV2::NineSlice) {
                    res_id = item.data.nine_slice.image_id;
                }
                addPendingItem(BatchKind::UberQuad, res_id, 1u,
                               static_cast<uint32_t>(i), active_clip_entry,
                               sc.dx, sc.dy, vis, options);
                break;
            }
        }
    }

    flushOpenBatches(list, out);
}

} // namespace dong::render::v2
