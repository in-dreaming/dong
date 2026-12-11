#pragma once

#include "slug_types.hpp"
#include <string>
#include <vector>

struct FT_FaceRec_;
typedef struct FT_FaceRec_* FT_Face;
struct FT_Outline_;
typedef struct FT_Outline_ FT_Outline;

namespace dong::render::slug {

// Extract quadratic Bezier curves from a FreeType glyph outline.
// All coordinates are normalized to em-space (divided by units_per_em).
// Cubic curves (CFF/OTF) are approximated as quadratics.
//
// Returns empty vector if the glyph has no outline (e.g. space).
std::vector<QuadraticBezier> loadGlyphOutline(FT_Face face, uint32_t glyph_id);

// Extract quadratic Bezier curves directly from an FT_Outline scaled by `scale`.
std::vector<QuadraticBezier> extractOutlineCurves(const FT_Outline& outline, float scale);

// Convert a cubic Bezier (p0, c0, c1, p1) to C1-continuous quadratic Bezier segments
// scaled into em-space by `scale`.
void cubicToQuadratics(Point2D p0, Point2D c0, Point2D c1, Point2D p1,
                       float scale,
                       std::vector<QuadraticBezier>& out);

} // namespace dong::render::slug
