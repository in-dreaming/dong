#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "../../backends/gpu/shaders/dong_shader_types_v2.h"

namespace dong::render::v2 {

// ============================================================================
// Color & Geometry Conventions (M6-1)
// ============================================================================
// - Packed color format matches DongColorRgba8 / DongSlugGlyphInstanceV2:
//     0xRRGGBBAA (R = bits 24..31, G = bits 16..23, B = bits 8..15, A = bits 0..7)
// - All v2 display items and shader instances use PREMULTIPLIED alpha:
//     rgb = straight_rgb * a
//   unless kItemFlagGradStopStraight is explicitly set on a gradient item,
//   telling uber_quad_v2.slang to premultiply GradientStopV2 colors in-shader.
// - Target blend state: src = One, dst = InvSrcAlpha, op = Add (no opacity^2).
// - All DisplayItemV2 bounds/clip coordinates are stored in un-scrolled local
//   space; scroll_slot injects external scroll offsets during batch compile.

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

struct CornerRadiiV2 {
    float tl = 0.0f;
    float tr = 0.0f;
    float br = 0.0f;
    float bl = 0.0f;
};

struct UvRectV2 {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 1.0f;
    float v1 = 1.0f;
};

struct Float4V2 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

// Column-major 4x4 matrix matching Slang (-matrix-layout-column-major).
struct Mat4V2 {
    float m[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
};

// External scroll offset slot injected during RenderBatchCompilerV2::compile().
// Positive content translation moves content down/right; negative moves up/left.
// Slot 0 is always the immutable zero identity slot.
struct ScrollSlotV2 {
    float offset_x = 0.0f;
    float offset_y = 0.0f;
    uint16_t parent_slot = 0;
    uint16_t reserved = 0;
};

inline constexpr uint32_t kZeroRadiiIndex = 0u;
inline constexpr uint32_t kFullUvIndex = 0u;
inline constexpr uint32_t kIdentityTransformIndex = 0u;
inline constexpr uint32_t kNoFilterIndex = 0xFFFFFFFFu;
inline constexpr uint16_t kNoFilterIndexU16 = 0xFFFFu;
inline constexpr uint16_t kIdentityScrollSlot = 0u;
inline constexpr uint32_t kMaxUberInstancesPerBatch = 4096u;
inline constexpr uint32_t kMaxSlugGlyphsPerBatch = 16384u;

inline constexpr uint32_t packRgba8Premul(uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
    const uint32_t pr = (static_cast<uint32_t>(r) * a + 127u) / 255u;
    const uint32_t pg = (static_cast<uint32_t>(g) * a + 127u) / 255u;
    const uint32_t pb = (static_cast<uint32_t>(b) * a + 127u) / 255u;
    return (pr << 24u) | (pg << 16u) | (pb << 8u) | static_cast<uint32_t>(a);
}

inline constexpr uint32_t packRgba8Raw(uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
    return (static_cast<uint32_t>(r) << 24u) |
           (static_cast<uint32_t>(g) << 16u) |
           (static_cast<uint32_t>(b) << 8u) |
           static_cast<uint32_t>(a);
}

inline void unpackRgba8ToFloat4(uint32_t rgba8, float out[4]) noexcept {
    constexpr float kInv255 = 1.0f / 255.0f;
    out[0] = static_cast<float>((rgba8 >> 24u) & 0xFFu) * kInv255;
    out[1] = static_cast<float>((rgba8 >> 16u) & 0xFFu) * kInv255;
    out[2] = static_cast<float>((rgba8 >> 8u) & 0xFFu) * kInv255;
    out[3] = static_cast<float>(rgba8 & 0xFFu) * kInv255;
}

// ============================================================================
// DisplayItemV2: 48-byte trivially copyable POD tagged union (M6-1)
// ============================================================================

enum class DisplayItemKindV2 : uint8_t {
    Rect = 0,
    RoundedRect = 1,
    Shadow = 2,
    LinearGradient = 3,
    RadialGradient = 4,
    ConicGradient = 5,
    Image = 6,
    NineSlice = 7,
    GlyphRun = 8,
    PushClipRect = 9,
    PushClipRoundedRect = 10,
    PopClip = 11,
    PushLayer = 12,
    PopLayer = 13,
    HostView = 14,
    VideoFrame = 15,
    BackdropFilter = 16,
};

enum DisplayItemFlagsV2 : uint8_t {
    kItemFlagNone = 0u,
    kItemFlagShadowInset = 1u << 0,
    kItemFlagRepeating = 1u << 1,
    kItemFlagStroke = 1u << 2,
    kItemFlagTexturePremul = 1u << 3,
    kItemFlagGradStopStraight = 1u << 4,
    kItemFlagStrokeDashed = 1u << 5,
    kItemFlagStrokeDotted = 1u << 6,
    kItemFlagEllipticalRadii = 1u << 7,
};

struct DisplayItemV2 {
    DisplayItemKindV2 kind; // offset 0
    uint8_t flags;          // offset 1 (DisplayItemFlagsV2)
    uint16_t scroll_slot;   // offset 2 (index into DisplayListV2::scroll_slots)
    uint32_t color_rgba8;   // offset 4 (premultiplied 0xRRGGBBAA)
    RectF bounds;           // offset 8..24 (un-scrolled local px; Shadow uses caster rect)

    union Payload {
        struct {
            uint32_t radii_index;
            float stroke_width;
        } rounded;

        struct {
            uint32_t radii_index;
            float blur;
            float spread;
            float offset_x;
            float offset_y;
        } shadow;

        struct {
            uint32_t radii_index;
            uint32_t stop_offset;
            uint32_t stop_count;
            float angle_rad;
        } linear_gradient;

        struct {
            uint32_t radii_index;
            uint32_t stop_offset;
            uint32_t stop_count;
            uint32_t params_index; // Float4V2: radial=(cx,cy,rx,ry), conic=(from_rad,cx,cy,0)
        } gradient;

        struct {
            uint32_t image_id;
            uint32_t uv_index;
            uint32_t radii_index;
        } image;

        struct {
            uint32_t image_id;
            uint32_t uv_index;
            uint32_t radii_index;
            uint32_t nine_slice_index;
        } nine_slice;

        struct {
            uint32_t glyph_offset;
            uint32_t glyph_count;
            uint32_t font_atlas_id;
        } glyph_run;

        struct {
            uint32_t radii_index;
        } clip;

        struct {
            uint64_t layer_id;
            float opacity;
            uint32_t transform_index;
            uint32_t filter_index;
        } layer;

        struct {
            uint32_t host_view_id;
        } host_view;

        struct {
            uint32_t video_index;
            uint32_t radii_index;
        } video;

        struct {
            uint32_t filter_index;
            uint32_t radii_index;
        } backdrop_filter;

        uint32_t raw[6];
    } data; // offset 24..48
};

static_assert(sizeof(DisplayItemV2) == 48, "DisplayItemV2 must be exactly 48 bytes");
static_assert(sizeof(DisplayItemV2) <= 48, "DisplayItemV2 must be <= 48 bytes");
static_assert(std::is_trivially_copyable_v<DisplayItemV2>,
              "DisplayItemV2 must be trivially copyable");
static_assert(std::is_standard_layout_v<DisplayItemV2>,
              "DisplayItemV2 must be standard layout");

// ============================================================================
// DisplayListV2: Contiguous reusable per-frame side buffers (M6-1)
// ============================================================================

struct VideoFrameMetaV2 {
    uint32_t video_id = 0;
    UvRectV2 uv{0.0f, 0.0f, 1.0f, 1.0f};
    uint32_t format = 0;
    uint32_t color_space = 0;
    uint32_t color_range = 0;
    uint32_t flags = 0;
};

struct FilterEffectV2 {
    float blur_radius = 0.0f;
    float color_row0[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    float color_row1[4] = {0.0f, 1.0f, 0.0f, 0.0f};
    float color_row2[4] = {0.0f, 0.0f, 1.0f, 0.0f};
    float color_offset[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    bool has_color_matrix = false;

    bool isActive() const noexcept {
        return blur_radius > 0.05f || has_color_matrix;
    }
};

struct BackdropFilterDrawV2 {
    RectF rect{};
    CornerRadiiV2 radii{};
    float clip_rect[4]{};
    float clip_radii[4]{};
    uint32_t filter_index = kNoFilterIndex;
    uint32_t flags = 0;
};

struct DisplayListV2 {
    std::vector<DisplayItemV2> items;
    std::vector<DongSlugGlyphInstanceV2> glyphs;
    std::vector<DongGradientStopV2> gradient_stops;
    std::vector<CornerRadiiV2> radii;
    std::vector<Float4V2> grad_params;
    std::vector<UvRectV2> uvs;
    std::vector<DongNineSliceParamsV2> nine_slices;
    std::vector<Mat4V2> transforms;
    std::vector<ScrollSlotV2> scroll_slots;
    std::vector<VideoFrameMetaV2> videos;
    std::vector<FilterEffectV2> filters;

    DisplayListV2();

    // Clears all arrays while retaining allocated capacity and re-inserting
    // immutable identity slots (index 0). Zero heap allocations in steady state.
    void reset() noexcept;

    uint16_t addScrollSlot(float offset_x = 0.0f, float offset_y = 0.0f,
                           uint16_t parent_slot = kIdentityScrollSlot);
    bool setScrollOffset(uint16_t slot, float offset_x, float offset_y) noexcept;

    uint32_t pushRadii(const CornerRadiiV2& r);
    uint32_t pushUv(const UvRectV2& uv);
    uint32_t pushGradParams(const Float4V2& p);
    uint32_t pushNineSlice(const DongNineSliceParamsV2& ns);
    uint32_t pushTransform(const Mat4V2& mat);
    uint32_t pushVideo(const VideoFrameMetaV2& v);
    uint32_t pushFilter(const FilterEffectV2& f);
    uint32_t pushGradientStops(const DongGradientStopV2* stops, uint32_t count);
    uint32_t pushGlyphs(const DongSlugGlyphInstanceV2* instances, uint32_t count);

    // Appends a previously recorded subtree item range (all side-buffer indices
    // remain valid while the backing side buffers are preserved).
    void appendItems(const DisplayItemV2* src, size_t count);
};

// ============================================================================
// DrawListEmitterV2: Thread-safe, caller-owned emitter helper (M7-2 prep)
// ============================================================================

class DrawListEmitterV2 {
public:
    explicit DrawListEmitterV2(DisplayListV2& target) noexcept;

    void reset() noexcept;

    void pushScrollSlot(uint16_t scroll_slot);
    void popScrollSlot() noexcept;
    uint16_t currentScrollSlot() const noexcept;

    void emitRect(RectF bounds, uint32_t premul_rgba8);
    void emitRoundedRect(RectF bounds, uint32_t premul_rgba8,
                         const CornerRadiiV2& radii, float stroke_width = 0.0f,
                         uint8_t extra_flags = 0u);
    void emitShadow(RectF caster_bounds, uint32_t premul_rgba8,
                    const CornerRadiiV2& radii, float blur, float spread,
                    float offset_x, float offset_y, bool inset = false,
                    uint8_t extra_flags = 0u);
    void emitLinearGradient(RectF bounds, const CornerRadiiV2& radii,
                            float angle_rad, const DongGradientStopV2* stops,
                            uint32_t stop_count, uint8_t extra_flags = 0u);
    void emitRadialGradient(RectF bounds, const CornerRadiiV2& radii,
                            float cx_norm, float cy_norm, float rx_norm, float ry_norm,
                            const DongGradientStopV2* stops, uint32_t stop_count,
                            uint8_t extra_flags = 0u);
    void emitConicGradient(RectF bounds, const CornerRadiiV2& radii,
                           float from_rad, float cx_norm, float cy_norm,
                           const DongGradientStopV2* stops, uint32_t stop_count,
                           uint8_t extra_flags = 0u);
    void emitImage(RectF bounds, uint32_t image_id, const UvRectV2& uv,
                   uint32_t premul_tint_rgba8 = 0xFFFFFFFFu,
                   const CornerRadiiV2& radii = {},
                   bool texture_premul = true,
                   uint8_t extra_flags = 0u);
    void emitNineSlice(RectF bounds, uint32_t image_id, const UvRectV2& uv,
                       const DongNineSliceParamsV2& params,
                       uint32_t premul_tint_rgba8 = 0xFFFFFFFFu,
                       const CornerRadiiV2& radii = {},
                       bool texture_premul = true,
                       uint8_t extra_flags = 0u);
    void emitGlyphRun(RectF bounds, uint32_t font_atlas_id,
                      const DongSlugGlyphInstanceV2* glyphs, uint32_t glyph_count);

    void pushClipRect(RectF rect);
    void pushClipRoundedRect(RectF rect, const CornerRadiiV2& radii, uint8_t extra_flags = 0u);
    void popClip();

    void pushLayer(uint64_t layer_id, float opacity,
                   const Mat4V2* transform = nullptr,
                   RectF bounds = {},
                   const FilterEffectV2* filter = nullptr);
    void popLayer();

    void emitHostView(RectF bounds, uint32_t host_view_id);
    void emitVideoFrame(RectF bounds, const VideoFrameMetaV2& video,
                        const CornerRadiiV2& radii = {},
                        uint32_t premul_tint_rgba8 = 0xFFFFFFFFu,
                        uint8_t extra_flags = 0u);
    void emitBackdropFilter(RectF bounds, const FilterEffectV2& filter,
                            const CornerRadiiV2& radii = {},
                            uint8_t extra_flags = 0u);

    DisplayListV2& list() noexcept { return target_; }
    const DisplayListV2& list() const noexcept { return target_; }

private:
    DisplayListV2& target_;
    std::vector<uint16_t> scroll_stack_;
};

// ============================================================================
// GPUCommandV2: 32-byte POD command & stream (M6-1 / M6-2)
// ============================================================================

enum class GPUCommandKindV2 : uint8_t {
    UberQuadBatch = 0,
    SlugTextBatch = 1,
    PushScissor = 2,
    PopScissor = 3,
    BeginLayer = 4,
    EndLayer = 5,
    HostView = 6,
    VideoYuvDraw = 7,
    BackdropFilter = 8,
};

struct GPUCommandV2 {
    GPUCommandKindV2 kind; // offset 0
    uint8_t flags;         // offset 1
    uint16_t reserved;     // offset 2
    uint32_t offset;       // offset 4 (pool start index)
    uint32_t count;        // offset 8 (instance count, or host_view_id for HostView)
    uint32_t resource_id;  // offset 12 (image_id / font_atlas_id / transform_index)

    union Payload {
        struct {
            float x0;
            float y0;
            float x1;
            float y1;
        } rect;

        struct {
            uint64_t layer_id;
            float opacity;
            uint32_t pad;
        } layer;

        float raw[4];
    } data; // offset 16..32
};

static_assert(sizeof(GPUCommandV2) == 32, "GPUCommandV2 must be <= 32 bytes");
static_assert(std::is_trivially_copyable_v<GPUCommandV2>,
              "GPUCommandV2 must be trivially copyable");
static_assert(std::is_standard_layout_v<GPUCommandV2>,
              "GPUCommandV2 must be standard layout");

struct GPUCommandStreamV2 {
    std::vector<GPUCommandV2> commands;
    std::vector<DongUberQuadInstanceV2> uber_instances;
    std::vector<DongSlugGlyphInstanceV2> slug_instances;
    std::vector<DongGradientStopV2> gradient_stops;
    std::vector<DongNineSliceParamsV2> nine_slices;
    std::vector<DongClipRectV2> clips;
    std::vector<uint8_t> clip_flags; // Parallel to clips[] (DisplayItemFlagsV2, e.g. kItemFlagEllipticalRadii)
    std::vector<RectF> layer_bounds; // Tight scrolled bounds indexed by BeginLayer::data.layer.pad - 1
    std::vector<Mat4V2> transforms;
    std::vector<DongVideoYuvInstanceV2> video_instances;
    std::vector<FilterEffectV2> filters;
    std::vector<BackdropFilterDrawV2> backdrop_filters;

    uint32_t draw_call_count = 0;   // UberQuadBatch + SlugTextBatch + HostView + VideoYuvDraw
    uint32_t culled_item_count = 0; // Items clipped to empty area

    void reset() noexcept;
};

// ============================================================================
// RenderBatchCompilerV2: Spatial Disjoint Bucketing Batcher (M6-2)
// ============================================================================

struct BatchCompilerOptionsV2 {
    // Emit explicit PushScissor/PopScissor commands around clip scopes.
    // Disabled by default because v2 shaders perform analytical AA rounded
    // clipping per instance, allowing clipped and unclipped siblings to batch.
    bool emit_scissor_commands = false;
    bool enable_spatial_bucketing = true;
    uint32_t max_uber_batch_size = kMaxUberInstancesPerBatch;
    uint32_t max_slug_batch_size = kMaxSlugGlyphsPerBatch;
};

class RenderBatchCompilerV2 {
public:
    RenderBatchCompilerV2() = default;

    // Pre-allocates internal scratch buffers so steady-state compile() performs
    // zero heap allocations.
    void reserve(size_t max_items, size_t max_open_batches = 32);

    void compile(const DisplayListV2& list, GPUCommandStreamV2& out,
                 const BatchCompilerOptionsV2& options = {});

private:
    enum class BatchKind : uint8_t {
        UberQuad = 0,
        SlugText = 1,
    };

    struct ResolvedScroll {
        float dx = 0.0f;
        float dy = 0.0f;
    };

    struct ActiveClip {
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        CornerRadiiV2 radii{};
        uint32_t slug_clip_index = DONG_NO_CLIP_INDEX;
        bool active = false;
        bool empty = false;
        bool elliptical = false;
    };

    struct Aabb {
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
    };

    struct PendingEntry {
        uint32_t item_index = 0;
        uint32_t next_entry = UINT32_MAX;
        uint32_t clip_entry_index = UINT32_MAX;
        float scroll_dx = 0.0f;
        float scroll_dy = 0.0f;
        Aabb visual_aabb{};
    };

    struct OpenBatch {
        BatchKind kind = BatchKind::UberQuad;
        uint32_t resource_id = 0; // 0 = untextured wildcard for UberQuad
        uint32_t head_entry = UINT32_MAX;
        uint32_t tail_entry = UINT32_MAX;
        uint32_t item_count = 0;      // DisplayItem count (for overlap list & UberQuad)
        uint32_t instance_count = 0;  // GPU instance count (UberQuad=items, Slug=glyphs)
        Aabb union_aabb{};
    };

    void resolveScrollSlots(const DisplayListV2& list);
    void flushOpenBatches(const DisplayListV2& list, GPUCommandStreamV2& out);
    void addPendingItem(BatchKind kind, uint32_t resource_id, uint32_t instance_count,
                        uint32_t item_index, uint32_t clip_entry_index,
                        float scroll_dx, float scroll_dy, const Aabb& visual_aabb,
                        const BatchCompilerOptionsV2& options);
    uint32_t internClipState(const ActiveClip& clip);
    bool batchOverlaps(const OpenBatch& batch, const Aabb& aabb) const noexcept;
    Aabb computeVisualAabb(const DisplayListV2& list, const DisplayItemV2& item,
                           float scroll_dx, float scroll_dy) const noexcept;

    struct SavedClipFrame {
        size_t offset = 0;
        size_t count = 0;
        bool isolated = false;
    };

    std::vector<ResolvedScroll> resolved_scrolls_;
    std::vector<ActiveClip> clip_stack_;
    std::vector<ActiveClip> clip_states_;
    std::vector<SavedClipFrame> saved_clip_frames_;
    std::vector<ActiveClip> saved_clips_;
    std::vector<PendingEntry> pending_entries_;
    std::vector<OpenBatch> open_batches_;
};

} // namespace dong::render::v2
