#include "slug_outline_loader.hpp"
#include "../../core/log.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

namespace dong::render::slug {

namespace {

// Convert a cubic Bezier to C1-continuous quadratic Bezier segments via
// standard midpoint subdivision with adaptive de Casteljau splitting.
// For a cubic (p0, c0, c1, p1):
//   q1 = (p0 + 3*c0) / 4,  q2 = (p1 + 3*c1) / 4,  m = (q1 + q2) / 2 == C(0.5)
// The two quadratics (p0, q1, m) and (m, q2, p1) preserve the exact endpoint
// tangents at p0 and p1 and share the exact tangent (q2 - q1) at midpoint m.
void cubicToQuadraticsRecursive(Point2D p0, Point2D c0, Point2D c1, Point2D p1,
                                float scale,
                                int depth,
                                std::vector<QuadraticBezier>& out) {
    // Deviation vector of the cubic from a degree-elevated quadratic, in em space.
    const float dx = (p1.x - 3.0f * c1.x + 3.0f * c0.x - p0.x) * scale;
    const float dy = (p1.y - 3.0f * c1.y + 3.0f * c0.y - p0.y) * scale;
    // Max error of two-segment midpoint quadratic approximation is ||d|| / (36 * sqrt(3)) ~ ||d|| / 62.35.
    // Subdivide when max error exceeds 0.001 em (i.e. ||d||^2 > (0.06235)^2).
    constexpr float kSubdivideThresholdSq = 0.06235f * 0.06235f;
    constexpr int kMaxSubdivDepth = 4;

    if (depth < kMaxSubdivDepth && (dx * dx + dy * dy) > kSubdivideThresholdSq) {
        auto mid = [](Point2D a, Point2D b) -> Point2D {
            return {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
        };
        const Point2D m01 = mid(p0, c0);
        const Point2D m12 = mid(c0, c1);
        const Point2D m23 = mid(c1, p1);
        const Point2D m012 = mid(m01, m12);
        const Point2D m123 = mid(m12, m23);
        const Point2D m0123 = mid(m012, m123);

        cubicToQuadraticsRecursive(p0, m01, m012, m0123, scale, depth + 1, out);
        cubicToQuadraticsRecursive(m0123, m123, m23, p1, scale, depth + 1, out);
        return;
    }

    const Point2D q1_ctrl = {(p0.x + 3.0f * c0.x) * 0.25f, (p0.y + 3.0f * c0.y) * 0.25f};
    const Point2D q2_ctrl = {(p1.x + 3.0f * c1.x) * 0.25f, (p1.y + 3.0f * c1.y) * 0.25f};
    const Point2D join_mid = {(q1_ctrl.x + q2_ctrl.x) * 0.5f, (q1_ctrl.y + q2_ctrl.y) * 0.5f};

    QuadraticBezier q1;
    q1.p0 = {p0.x * scale, p0.y * scale};
    q1.p1 = {q1_ctrl.x * scale, q1_ctrl.y * scale};
    q1.p2 = {join_mid.x * scale, join_mid.y * scale};
    out.push_back(q1);

    QuadraticBezier q2;
    q2.p0 = {join_mid.x * scale, join_mid.y * scale};
    q2.p1 = {q2_ctrl.x * scale, q2_ctrl.y * scale};
    q2.p2 = {p1.x * scale, p1.y * scale};
    out.push_back(q2);
}

// Process a single contour from the outline.
void processContour(const FT_Outline& outline,
                    int contour_idx,
                    float scale,
                    std::vector<QuadraticBezier>& out) {
    int start = (contour_idx == 0) ? 0 : (outline.contours[contour_idx - 1] + 1);
    int end = outline.contours[contour_idx];
    int count = end - start + 1;
    if (count < 2) return;

    auto getPoint = [&](int idx) -> Point2D {
        int i = start + ((idx % count) + count) % count;
        return {static_cast<float>(outline.points[i].x),
                static_cast<float>(outline.points[i].y)};
    };

    auto isOnCurve = [&](int idx) -> bool {
        int i = start + ((idx % count) + count) % count;
        return (outline.tags[i] & FT_CURVE_TAG_ON) != 0;
    };

    auto isCubic = [&](int idx) -> bool {
        int i = start + ((idx % count) + count) % count;
        return (outline.tags[i] & FT_CURVE_TAG_CUBIC) != 0;
    };

    // Walk through the contour emitting quadratic Bezier curves.
    // TrueType outlines use on-curve and off-curve (conic) points, including
    // legal contours where ALL points are off-curve (implicit on-curve midpoints
    // between every consecutive pair). CFF outlines may have cubic control points.
    int first_on = -1;
    for (int k = 0; k < count; ++k) {
        if (isOnCurve(k)) {
            first_on = k;
            break;
        }
    }

    if (first_on < 0) {
        // All-off-curve TrueType contour: start at the implicit midpoint between
        // the last and first off-curve control points.
        const Point2D last_pt = getPoint(count - 1);
        const Point2D first_pt = getPoint(0);
        Point2D prev_on_curve = {(last_pt.x + first_pt.x) * 0.5f,
                                 (last_pt.y + first_pt.y) * 0.5f};

        for (int k = 0; k < count; ++k) {
            const Point2D off_curve = getPoint(k);
            const Point2D next_off = getPoint((k + 1) % count);
            const Point2D end_pt = {(off_curve.x + next_off.x) * 0.5f,
                                    (off_curve.y + next_off.y) * 0.5f};

            QuadraticBezier q;
            q.p0 = {prev_on_curve.x * scale, prev_on_curve.y * scale};
            q.p1 = {off_curve.x * scale, off_curve.y * scale};
            q.p2 = {end_pt.x * scale, end_pt.y * scale};
            out.push_back(q);

            prev_on_curve = end_pt;
        }
        return;
    }

    int step = 0;
    while (step < count) {
        const int idx = (first_on + step) % count;
        const Point2D p0 = getPoint(idx);
        const int next = (idx + 1) % count;

        if (isOnCurve(next)) {
            // Line segment: emit as degenerate quadratic
            const Point2D p1 = getPoint(next);
            QuadraticBezier q;
            q.p0 = {p0.x * scale, p0.y * scale};
            q.p1 = {(p0.x + p1.x) * 0.5f * scale, (p0.y + p1.y) * 0.5f * scale};
            q.p2 = {p1.x * scale, p1.y * scale};
            out.push_back(q);
            step += 1;
            continue;
        }

        if (isCubic(next)) {
            // Cubic Bezier: need two off-curve control points
            const int next2 = (next + 1) % count;
            const int next3 = (next2 + 1) % count;
            const Point2D c0 = getPoint(next);
            const Point2D c1 = getPoint(next2);
            const Point2D endPt = getPoint(next3);
            cubicToQuadratics(p0, c0, c1, endPt, scale, out);
            step += 3;
            continue;
        }

        // Off-curve conic (TrueType quadratic)
        // Handle consecutive off-curve points by inserting implicit on-curve midpoints
        int j = next;
        int consumed = 0;
        Point2D prevOnCurve = p0;

        while (!isOnCurve(j)) {
            const int jnext = (j + 1) % count;
            const Point2D offCurve = getPoint(j);
            Point2D endPt;

            if (isOnCurve(jnext)) {
                endPt = getPoint(jnext);
            } else {
                // Implicit on-curve midpoint
                const Point2D nextOff = getPoint(jnext);
                endPt = {(offCurve.x + nextOff.x) * 0.5f,
                         (offCurve.y + nextOff.y) * 0.5f};
            }

            QuadraticBezier q;
            q.p0 = {prevOnCurve.x * scale, prevOnCurve.y * scale};
            q.p1 = {offCurve.x * scale, offCurve.y * scale};
            q.p2 = {endPt.x * scale, endPt.y * scale};
            out.push_back(q);

            prevOnCurve = endPt;
            j = jnext;
            ++consumed;
        }

        // Advance past the consumed off-curve points to the terminating on-curve point
        step += consumed + 1;
    }
}

} // namespace

std::vector<QuadraticBezier> extractOutlineCurves(const FT_Outline& outline, float scale) {
    std::vector<QuadraticBezier> curves;
    if (outline.n_contours <= 0 || outline.n_points <= 0 || !outline.points || !outline.tags || !outline.contours) {
        return curves;
    }

    curves.reserve(static_cast<size_t>(outline.n_points));
    for (int c = 0; c < outline.n_contours; c++) {
        processContour(outline, c, scale, curves);
    }
    return curves;
}

std::vector<QuadraticBezier> loadGlyphOutline(FT_Face face, uint32_t glyph_id) {
    if (!face) return {};

    FT_Error err = FT_Load_Glyph(face, glyph_id,
                                  FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP);
    if (err) {
        DONG_LOG_WARN("[SlugOutline] FT_Load_Glyph failed for glyph %u: error %d",
                      glyph_id, err);
        return {};
    }

    if (face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) {
        return {};  // No outline (e.g. bitmap-only or space glyph)
    }

    const FT_Outline& outline = face->glyph->outline;
    if (outline.n_contours <= 0 || outline.n_points <= 0) {
        return {};
    }

    // Normalize to em-space
    float units_per_em = static_cast<float>(face->units_per_EM);
    float scale = (units_per_em > 0.0f) ? (1.0f / units_per_em) : 1.0f;

    return extractOutlineCurves(outline, scale);
}

void cubicToQuadratics(Point2D p0, Point2D c0, Point2D c1, Point2D p1,
                       float scale,
                       std::vector<QuadraticBezier>& out) {
    cubicToQuadraticsRecursive(p0, c0, c1, p1, scale, 0, out);
}

} // namespace dong::render::slug
