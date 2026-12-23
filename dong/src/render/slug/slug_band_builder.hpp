#pragma once

#include "slug_types.hpp"
#include "slug_curve_encoder.hpp"
#include <vector>

namespace dong::render::slug {

// Result of building band data for one glyph.
struct BandBuildResult {
    std::vector<BandTexel> texels;
    std::vector<uint32_t> band_curve_indices; // curve index (in input `curves`) for each data texel
    uint32_t texels_used = 0;
    uint16_t hband_count = 0;   // horizontal bands (Y direction)
    uint16_t vband_count = 0;   // vertical bands (X direction)
    std::vector<uint16_t> hband_counts;
    std::vector<uint16_t> vband_counts;
    float band_scale_x = 0.0f;
    float band_scale_y = 0.0f;
};

// Build horizontal and vertical band index data for a glyph.
// curves: the glyph's quadratic Bezier curves
// curve_encode: the encoded curve texel data (for texel locations)
// bbox: the glyph's bounding box in em-space
// curve_tex_base_x/y: where this glyph's curves start in the curve texture
BandBuildResult buildBands(const std::vector<QuadraticBezier>& curves,
                           const CurveEncodeResult& curve_encode,
                           const BBox& bbox,
                           uint32_t curve_tex_base_x,
                           uint32_t curve_tex_base_y);

// Build band metadata in curve-index space (no single-row curve-texture assumption).
// Callers place each curve on a row-safe (x, y) and each band's curve-index list on
// a single row, rebasing headers to linear offsets relative to glyphLoc.
BandBuildResult buildBandsUnplaced(const std::vector<QuadraticBezier>& curves,
                                   const BBox& bbox);

} // namespace dong::render::slug
