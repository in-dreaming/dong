/**
 * @file dong_drawlist_v2.h
 * @brief Platform-agnostic, zero-Vulkan, zero-FreeType DrawList v2 C11 ABI.
 *
 * Consumed by:
 *   - WebAssembly WebGL2 Reactor (`@dong/web`, `@dong/minigame`)
 *   - Godot 4.3+ GDExtension (`DongContextSingleton`, `DongDrawListRenderer`)
 *   - Custom game engine renderers (Unreal, Unity, Bevy, SDL, Metal, DX12)
 */

#ifndef DONG_DRAWLIST_V2_H
#define DONG_DRAWLIST_V2_H

#include "dong_view_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DONG_DRAWLIST_V2_ABI_VERSION 3u

typedef struct DongHostContextV2 DongHostContextV2;

typedef enum DongDrawCmdTypeV2 {
    DONG_DRAW_V2_RECT            = 0,
    DONG_DRAW_V2_ROUNDED_RECT    = 1,
    DONG_DRAW_V2_IMAGE           = 2,
    DONG_DRAW_V2_TEXT            = 3,
    DONG_DRAW_V2_SHADOW          = 4,
    DONG_DRAW_V2_LINEAR_GRADIENT = 5,
    DONG_DRAW_V2_RADIAL_GRADIENT = 6,
    DONG_DRAW_V2_CONIC_GRADIENT  = 7,
    DONG_DRAW_V2_NINE_SLICE      = 8,
    DONG_DRAW_V2_CLIP_PUSH       = 10,
    DONG_DRAW_V2_CLIP_POP        = 11,
    DONG_DRAW_V2_LAYER_PUSH      = 12,
    DONG_DRAW_V2_LAYER_POP       = 13,
    DONG_DRAW_V2_HOST_VIEW       = 20,
    DONG_DRAW_V2_VIDEO_FRAME     = 21,
    DONG_DRAW_V2_BACKDROP_FILTER = 22,
} DongDrawCmdTypeV2;

typedef enum DongDrawCmdFlagsV2 {
    DONG_DRAW_V2_FLAG_NONE             = 0u,
    DONG_DRAW_V2_FLAG_INSET_SHADOW     = 1u << 0,
    DONG_DRAW_V2_FLAG_BORDER_DASHED    = 1u << 1,
    DONG_DRAW_V2_FLAG_BORDER_DOTTED    = 1u << 2,
    DONG_DRAW_V2_FLAG_HAS_TRANSFORM    = 1u << 3,
    DONG_DRAW_V2_FLAG_REPEATING        = 1u << 4,
    DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII = 1u << 5,
    DONG_DRAW_V2_FLAG_HAS_FILTER       = 1u << 6,
    DONG_DRAW_V2_FLAG_COLOR_MATRIX     = 1u << 7,
    DONG_DRAW_V2_FLAG_TEXTURE_PREMUL   = 1u << 8,
    DONG_DRAW_V2_FLAG_ADDITIVE         = 1u << 9,
    DONG_DRAW_V2_FLAG_PIXELATED        = 1u << 10,
} DongDrawCmdFlagsV2;

typedef enum DongDrawGlyphFlagsV2 {
    DONG_GLYPH_V2_NONE           = 0u,
    DONG_GLYPH_V2_COLOR_EMOJI    = 1u << 0,
    DONG_GLYPH_V2_HOST_CODEPOINT = 1u << 1,
} DongDrawGlyphFlagsV2;

typedef struct DongDrawRectV2 {
    float x;
    float y;
    float width;
    float height;
} DongDrawRectV2;

typedef struct DongDrawColorV2 {
    float r;
    float g;
    float b;
    float a;
} DongDrawColorV2;

typedef struct DongDrawGlyphV2 {
    uint32_t glyph_id;      /* HarfBuzz glyph index, or Unicode codepoint when HOST_CODEPOINT set */
    float pen_x;            /* Font units when units_per_em > 0, else logical px */
    float pen_y;            /* Font units when units_per_em > 0, else logical px */
    uint32_t font_id;       /* Interned font ID resolved via dong_host_ctx_v2_get_font_path */
    uint32_t units_per_em;  /* 0 when pen_x/pen_y are already in logical px (e.g. host://) */
    uint32_t flags;         /* DongDrawGlyphFlagsV2 bitmask */
} DongDrawGlyphV2;

typedef struct DongDrawGradientStopV2 {
    float position;         /* Normalized [0, 1] */
    DongDrawColorV2 color;  /* Straight (non-premultiplied) RGBA [0, 1] */
} DongDrawGradientStopV2;

typedef struct DongDrawCmdV2 {
    uint32_t type;              /* DongDrawCmdTypeV2 */
    uint32_t flags;             /* DongDrawCmdFlagsV2 */
    DongDrawRectV2 rect;        /* Target bounding box in logical CSS px */
    DongDrawColorV2 color;      /* Straight (non-premultiplied) RGBA [0, 1] */
    float radii[4];             /* Corner radii: TL, TR, BR, BL in logical px */
    float stroke_width;         /* Border/outline stroke width (0 = filled) */
    float blur;                 /* Shadow blur radius in logical px */
    float spread;               /* Shadow spread radius in logical px */
    float opacity;              /* Layer/image opacity [0, 1] */
    uint32_t image_id;          /* Interned texture/image ID */
    float uv[4];                /* u0, v0, u1, v1 */
    uint32_t glyph_offset;      /* Index into DongDrawListV2::glyphs */
    uint32_t glyph_count;       /* Number of glyphs in DongDrawListV2::glyphs */
    float gradient_angle;       /* Degrees (CSS convention: 0=up, 90=right, 180=down) */
    float grad_cx;              /* Normalized radial/conic center X [0, 1] */
    float grad_cy;              /* Normalized radial/conic center Y [0, 1] */
    float grad_rx;              /* Normalized radial radius X */
    float grad_ry;              /* Normalized radial radius Y */
    uint32_t stop_offset;       /* Index into DongDrawListV2::stops */
    uint32_t stop_count;        /* Number of stops in DongDrawListV2::stops */
    uint32_t host_view_id;      /* Host-embedded view ID for HOST_VIEW */
    float text_font_size;       /* Logical font size in px */
    float text_baseline_x;      /* Baseline origin X in logical px */
    float text_baseline_y;      /* Baseline origin Y in logical px */
    float transform[6];         /* 2D affine matrix [a, b, c, d, tx, ty] for LAYER_PUSH */
    /* ABI v3 appended fields (offsets 0..167 preserved identically). */
    float nine_slice_uv[4];     /* top, right, bottom, left fractions of source sub-rect [0..1] */
    float nine_slice_border[4]; /* top, right, bottom, left destination border widths (px) */
    float filter_blur;          /* Blur radius in logical px (LAYER_PUSH / BACKDROP_FILTER) */
    float filter_opacity;       /* Filter alpha multiplier [0, 1] (default 1.0) */
    float filter_color_mtx[16]; /* row0[4], row1[4], row2[4], offset[4] (identity when unset) */
    uint32_t video_id;          /* Interned video stream handle for VIDEO_FRAME */
    uint32_t video_format;      /* DongVideoPlaneFormat for VIDEO_FRAME */
    uint32_t video_color_space; /* DongVideoColorSpace for VIDEO_FRAME */
    uint32_t video_color_range; /* DongVideoColorRange for VIDEO_FRAME */
} DongDrawCmdV2;

DONG_STATIC_ASSERT(sizeof(DongDrawCmdV2) == 288, "DongDrawCmdV2 must be 288 bytes");
DONG_STATIC_ASSERT(offsetof(DongDrawCmdV2, transform) == 144, "DongDrawCmdV2.transform offset");
DONG_STATIC_ASSERT(offsetof(DongDrawCmdV2, nine_slice_uv) == 168, "DongDrawCmdV2.nine_slice_uv offset");
DONG_STATIC_ASSERT(offsetof(DongDrawCmdV2, nine_slice_border) == 184, "DongDrawCmdV2.nine_slice_border offset");
DONG_STATIC_ASSERT(offsetof(DongDrawCmdV2, filter_blur) == 200, "DongDrawCmdV2.filter_blur offset");
DONG_STATIC_ASSERT(offsetof(DongDrawCmdV2, filter_opacity) == 204, "DongDrawCmdV2.filter_opacity offset");
DONG_STATIC_ASSERT(offsetof(DongDrawCmdV2, filter_color_mtx) == 208, "DongDrawCmdV2.filter_color_mtx offset");
DONG_STATIC_ASSERT(offsetof(DongDrawCmdV2, video_id) == 272, "DongDrawCmdV2.video_id offset");

typedef struct DongDrawListV2 {
    const DongDrawCmdV2* commands;
    uint32_t command_count;
    const DongDrawGlyphV2* glyphs;
    uint32_t glyph_count;
    const DongDrawGradientStopV2* stops;
    uint32_t stop_count;
    uint32_t viewport_width;
    uint32_t viewport_height;
} DongDrawListV2;

typedef struct DongDrawTextureInfoV2 {
    uint32_t image_id;
    uint32_t width;
    uint32_t height;
    const char* source_path;
    const uint8_t* rgba_pixels;
    uint32_t rgba_byte_len;
} DongDrawTextureInfoV2;

typedef struct DongGlyphBitmapInfoV2 {
    uint32_t width;
    uint32_t height;
    int32_t bearing_x;
    int32_t bearing_y;
    float advance_x;
    uint32_t is_rgba;
    uint32_t required_bytes;
    uint32_t actual_px_size;
} DongGlyphBitmapInfoV2;

typedef struct DongHostContextStatsV2 {
    uint32_t attached_views;
    uint32_t font_count;
    uint32_t image_count;
    uint32_t last_command_count;
    uint32_t last_glyph_count;
} DongHostContextStatsV2;

/* Optional external text provider (e.g. Browser/Minigame Canvas2D 0-KB CJK system fonts). */
typedef struct DongHostTextProviderV2 {
    void* user_data;
    int (*can_handle_codepoint)(void* user_data, uint32_t codepoint, const char* family, size_t family_len);
    int (*measure_text)(void* user_data,
                        const char* text, size_t text_len,
                        const char* family, size_t family_len,
                        int32_t weight, int32_t italic, float size_px,
                        float out_metrics[4]); /* [width, ascent, descent, line_height] */
    void (*request_font_load)(void* user_data,
                              const char* family, size_t family_len,
                              int32_t weight, int32_t italic,
                              const char* src, size_t src_len);
} DongHostTextProviderV2;

/* ============================================================================
 * Shared Host Context Lifecycle & Multi-View DrawList Generation
 * ============================================================================ */

DONG_API DongHostContextV2* dong_host_ctx_v2_create(void);
DONG_API void dong_host_ctx_v2_destroy(DongHostContextV2* ctx);

DONG_API DongResult dong_host_ctx_v2_set_text_provider(DongHostContextV2* ctx,
                                                       const DongHostTextProviderV2* provider);

DONG_API DongResult dong_host_ctx_v2_register_memory_font(DongHostContextV2* ctx,
                                                          const char* family,
                                                          int32_t weight,
                                                          int32_t italic,
                                                          const uint8_t* data,
                                                          size_t len);

DONG_API DongResult dong_host_ctx_v2_attach_view(DongHostContextV2* ctx, DongView* view);
DONG_API DongResult dong_host_ctx_v2_detach_view(DongHostContextV2* ctx, DongView* view);

/* Computes style, layout, stacking order, and emits DongDrawListV2 for `view`. */
DONG_API DongResult dong_host_ctx_v2_build_drawlist(DongHostContextV2* ctx,
                                                    DongView* view,
                                                    DongDrawListV2* out_list);

/* Query the last built DrawList for `view` without re-running layout/paint. */
DONG_API DongResult dong_host_ctx_v2_get_drawlist(const DongHostContextV2* ctx,
                                                  const DongView* view,
                                                  DongDrawListV2* out_list);

/* Invalidates cached drawlists/font metrics (e.g. after dynamic font registration). */
DONG_API void dong_host_ctx_v2_invalidate_view(DongHostContextV2* ctx, DongView* view);

/* Image & Font metadata accessors referenced by DongDrawCmdV2::image_id / DongDrawGlyphV2::font_id. */
DONG_API DongBool dong_host_ctx_v2_get_texture_info(const DongHostContextV2* ctx,
                                                    uint32_t image_id,
                                                    DongDrawTextureInfoV2* out_info);

DONG_API void dong_host_ctx_v2_set_external_image_dimensions(DongHostContextV2* ctx,
                                                             uint32_t image_id,
                                                             uint32_t width,
                                                             uint32_t height);

DONG_API const char* dong_host_ctx_v2_get_font_path(const DongHostContextV2* ctx,
                                                    uint32_t font_id);

/* Pure HarfBuzz-lean analytical Bezier + COLRv0/CBDT glyph rasterizer (zero FreeType). */
DONG_API DongBool dong_host_ctx_v2_rasterize_glyph(DongHostContextV2* ctx,
                                                   uint32_t font_id,
                                                   uint32_t glyph_id,
                                                   float px_size,
                                                   uint8_t* out_pixels,
                                                   uint32_t out_capacity,
                                                   DongGlyphBitmapInfoV2* out_info);

DONG_API DongResult dong_host_ctx_v2_get_stats(const DongHostContextV2* ctx,
                                               DongHostContextStatsV2* out_stats);

/* Binary ABI layout descriptor for static Wasm/JS offset verification. */
DONG_API uint32_t dong_drawlist_v2_layout_info(uint32_t* out_u32, uint32_t max_count);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* DONG_DRAWLIST_V2_H */
