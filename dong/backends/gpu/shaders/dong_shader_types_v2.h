#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#define DONG_V2_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define DONG_V2_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

// ============================================================================
// Dong v2 Shader Instance & Auxiliary Buffer ABI (M5-3 + M6-3)
// ============================================================================
// Pipeline blend convention for all v2 UI shaders:
//   Premultiplied alpha output: src = One, dst = InvSrcAlpha, op = Add
//   (both color and alpha channels). Host MUST premultiply RGBA inputs
//   (rgb = straight_rgb * a) unless a flag explicitly states otherwise.
//
// Matrix layout convention:
//   All shaders are compiled with -matrix-layout-column-major (matching
//   dong_mat4_t / DXC / GLM / Vulkan conventions).
//
// Packed color convention (matching dong_dom_abi.h DongColorRgba8):
//   0xRRGGBBAA (R = bits 24..31, G = bits 16..23, B = bits 8..15, A = bits 0..7)

enum {
    DONG_UBER_MAT_SOLID_RECT         = 0,
    DONG_UBER_MAT_ROUNDED_RECT_FILL  = 1,
    DONG_UBER_MAT_ROUNDED_RECT_STROKE = 2,
    DONG_UBER_MAT_OUTER_BOX_SHADOW   = 3,
    DONG_UBER_MAT_INSET_BOX_SHADOW   = 4,
    DONG_UBER_MAT_LINEAR_GRADIENT    = 5,
    DONG_UBER_MAT_RADIAL_GRADIENT    = 6,
    DONG_UBER_MAT_CONIC_GRADIENT     = 7,
    DONG_UBER_MAT_IMAGE_ATLAS        = 8,
    DONG_UBER_MAT_NINE_SLICE         = 9,
};

// UberQuadInstanceV2::flags bits
enum {
    DONG_UBER_FLAG_REPEATING          = 1u << 0, // Repeating linear/radial/conic gradient
    DONG_UBER_FLAG_TEXTURE_PREMUL     = 1u << 1, // Image/nine-slice texture is already premultiplied
    DONG_UBER_FLAG_GRAD_STOP_STRAIGHT = 1u << 2, // GradientStopV2.color is straight alpha (premultiply in shader)
};

// Per-instance payload for uber_quad_v2.slang (StructuredBuffer<UberQuadInstanceV2>).
// Total size: 128 bytes (8 x 16B), natural 16-byte alignment, zero implicit padding.
#if defined(_MSC_VER)
__declspec(align(16))
#endif
typedef struct DongUberQuadInstanceV2 {
    // offset 0: logical viewport quad (x, y, width, height) in px.
    // For OuterBoxShadow, the shader automatically expands the vertex quad
    // by blur*2 + max(spread, 0) + 1.0 shifted by offset around this caster rect.
    float rect[4];

    // offset 16: premultiplied RGBA color (r*a, g*a, b*a, a) in 0..1.
    // Used as fill/stroke/shadow color, or premultiplied tint for image/nine-slice.
    float color[4];

    // offset 32: independent corner radii (top-left, top-right, bottom-right, bottom-left) in px.
    float radii[4];

    // offset 48:
    //   x = material_type (DONG_UBER_MAT_*)
    //   y = stroke_width_px (RoundedRectStroke)
    //   z = blur_radius_px (OuterBoxShadow / InsetBoxShadow)
    //   w = spread_px (OuterBoxShadow / InsetBoxShadow)
    float params[4];

    // offset 64: material-specific parameters:
    //   ImageAtlas / NineSlice : (u0, v0, u1, v1) atlas sub-rect UV
    //   LinearGradient         : (angle_rad, 0, 0, 0)
    //   RadialGradient         : (center_x_norm, center_y_norm, radius_x_norm, radius_y_norm)
    //   ConicGradient          : (from_rad, center_x_norm, center_y_norm, 0)
    //   Outer / Inset Shadow   : (offset_x_px, offset_y_px, 0, 0)
    float uv_or_grad[4];

    // offset 80: clip rectangle (x0, y0, x1, y1) in viewport px.
    // Disabled when x1 <= x0 or y1 <= y0.
    float clip_rect[4];

    // offset 96: clip independent corner radii (tl, tr, br, bl) in px.
    float clip_radii[4];

    // offset 112: auxiliary indices & flags.
    uint32_t aux_index; // Gradients: start index in GradientStopV2[]. NineSlice: index in NineSliceParamsV2[].
    uint32_t aux_count; // Gradients: stop count. Otherwise 0.
    uint32_t flags;     // DONG_UBER_FLAG_*
    uint32_t reserved;  // must be 0
}
#if !defined(_MSC_VER)
__attribute__((aligned(16)))
#endif
DongUberQuadInstanceV2;

DONG_V2_STATIC_ASSERT(sizeof(DongUberQuadInstanceV2) == 128, "DongUberQuadInstanceV2 must be 128 bytes");
DONG_V2_STATIC_ASSERT(offsetof(DongUberQuadInstanceV2, color) == 16, "color offset");
DONG_V2_STATIC_ASSERT(offsetof(DongUberQuadInstanceV2, radii) == 32, "radii offset");
DONG_V2_STATIC_ASSERT(offsetof(DongUberQuadInstanceV2, params) == 48, "params offset");
DONG_V2_STATIC_ASSERT(offsetof(DongUberQuadInstanceV2, uv_or_grad) == 64, "uv_or_grad offset");
DONG_V2_STATIC_ASSERT(offsetof(DongUberQuadInstanceV2, clip_rect) == 80, "clip_rect offset");
DONG_V2_STATIC_ASSERT(offsetof(DongUberQuadInstanceV2, clip_radii) == 96, "clip_radii offset");
DONG_V2_STATIC_ASSERT(offsetof(DongUberQuadInstanceV2, aux_index) == 112, "aux_index offset");

// StructuredBuffer<GradientStopV2>, 32 bytes.
#if defined(_MSC_VER)
__declspec(align(16))
#endif
typedef struct DongGradientStopV2 {
    float color[4]; // premultiplied RGBA (or straight if DONG_UBER_FLAG_GRAD_STOP_STRAIGHT)
    float pos;      // normalized stop position [0, 1]
    float pad[3];
}
#if !defined(_MSC_VER)
__attribute__((aligned(16)))
#endif
DongGradientStopV2;

DONG_V2_STATIC_ASSERT(sizeof(DongGradientStopV2) == 32, "DongGradientStopV2 must be 32 bytes");

// StructuredBuffer<NineSliceParamsV2>, 32 bytes.
#if defined(_MSC_VER)
__declspec(align(16))
#endif
typedef struct DongNineSliceParamsV2 {
    float slice_uv[4];  // top, right, bottom, left fractions of source sub-rect [0..1]
    float border_px[4]; // top, right, bottom, left destination border widths in px
}
#if !defined(_MSC_VER)
__attribute__((aligned(16)))
#endif
DongNineSliceParamsV2;

DONG_V2_STATIC_ASSERT(sizeof(DongNineSliceParamsV2) == 32, "DongNineSliceParamsV2 must be 32 bytes");

// Shared 4-corner rounded clip rect for slug_text_v2.slang (StructuredBuffer<ClipRectV2>), 32 bytes.
// Use clip_index = DONG_NO_CLIP_INDEX (0xFFFFFFFFu) to disable clipping.
#define DONG_NO_CLIP_INDEX 0xFFFFFFFFu

#if defined(_MSC_VER)
__declspec(align(16))
#endif
typedef struct DongClipRectV2 {
    float rect[4];  // x0, y0, x1, y1 in viewport px
    float radii[4]; // tl, tr, br, bl in px
}
#if !defined(_MSC_VER)
__attribute__((aligned(16)))
#endif
DongClipRectV2;

DONG_V2_STATIC_ASSERT(sizeof(DongClipRectV2) == 32, "DongClipRectV2 must be 32 bytes");

// Per-glyph instance for slug_text_v2.slang (StructuredBuffer<SlugGlyphInstanceV2>).
// Total size: 64 bytes/glyph (down from 480 bytes/glyph expanded 6-vertex mesh = 86.7% savings).
#if defined(_MSC_VER)
__declspec(align(16))
#endif
typedef struct DongSlugGlyphInstanceV2 {
    float rect[4];            // offset 0:  (x, y, w, h) quad bounds in logical px
    float em_rect[4];         // offset 16: (em_x0, em_y_top, em_x1, em_y_bottom) em-space bounds
    float band_transform[4];  // offset 32: (scale_x, scale_y, offset_x, offset_y)
    uint32_t packed_glyph_loc; // offset 48: band_loc_x | (band_loc_y << 16)
    uint32_t packed_band_max;  // offset 52: vband_max | ((hband_max & 0xFF) << 16) | ((flags & 0xFF) << 24)
    uint32_t color_rgba8;      // offset 56: premultiplied 0xRRGGBBAA
    uint32_t clip_index;       // offset 60: index in ClipRectV2[], or DONG_NO_CLIP_INDEX
}
#if !defined(_MSC_VER)
__attribute__((aligned(16)))
#endif
DongSlugGlyphInstanceV2;

DONG_V2_STATIC_ASSERT(sizeof(DongSlugGlyphInstanceV2) == 64, "DongSlugGlyphInstanceV2 must be 64 bytes");
DONG_V2_STATIC_ASSERT(offsetof(DongSlugGlyphInstanceV2, em_rect) == 16, "em_rect offset");
DONG_V2_STATIC_ASSERT(offsetof(DongSlugGlyphInstanceV2, band_transform) == 32, "band_transform offset");
DONG_V2_STATIC_ASSERT(offsetof(DongSlugGlyphInstanceV2, packed_glyph_loc) == 48, "packed_glyph_loc offset");
DONG_V2_STATIC_ASSERT(offsetof(DongSlugGlyphInstanceV2, color_rgba8) == 56, "color_rgba8 offset");
DONG_V2_STATIC_ASSERT(offsetof(DongSlugGlyphInstanceV2, clip_index) == 60, "clip_index offset");

#ifdef __cplusplus
}
#endif
#undef DONG_V2_STATIC_ASSERT
