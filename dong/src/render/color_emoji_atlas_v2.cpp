#include "color_emoji_atlas_v2.hpp"
#include "stb_image_impl.hpp"

#include <hb.h>
#include <hb-ot.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>

namespace dong::render {

namespace {

// Convert straight-alpha RGBA8 pixels in-place to premultiplied RGBA8.
void premultiplyRgba8(uint8_t* rgba, size_t pixel_count) noexcept {
    for (size_t i = 0; i < pixel_count; ++i) {
        uint8_t* p = rgba + i * 4;
        const uint32_t a = p[3];
        if (a == 255u) continue;
        if (a == 0u) {
            p[0] = 0;
            p[1] = 0;
            p[2] = 0;
            continue;
        }
        p[0] = static_cast<uint8_t>((static_cast<uint32_t>(p[0]) * a + 127u) / 255u);
        p[1] = static_cast<uint8_t>((static_cast<uint32_t>(p[1]) * a + 127u) / 255u);
        p[2] = static_cast<uint8_t>((static_cast<uint32_t>(p[2]) * a + 127u) / 255u);
    }
}

// Simple area-box downscale on already premultiplied RGBA8 pixels.
std::vector<uint8_t> downscalePremulRgba8(const uint8_t* src,
                                          uint32_t sw, uint32_t sh,
                                          uint32_t dw, uint32_t dh) {
    std::vector<uint8_t> dst(static_cast<size_t>(dw) * dh * 4u, 0);
    for (uint32_t dy = 0; dy < dh; ++dy) {
        const uint32_t sy0 = (dy * sh) / dh;
        const uint32_t sy1 = std::max(sy0 + 1u, ((dy + 1u) * sh + dh - 1u) / dh);
        const uint32_t y_end = std::min(sy1, sh);
        for (uint32_t dx = 0; dx < dw; ++dx) {
            const uint32_t sx0 = (dx * sw) / dw;
            const uint32_t sx1 = std::max(sx0 + 1u, ((dx + 1u) * sw + dw - 1u) / dw);
            const uint32_t x_end = std::min(sx1, sw);

            uint32_t sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0, count = 0;
            for (uint32_t sy = sy0; sy < y_end; ++sy) {
                const uint8_t* row = src + (static_cast<size_t>(sy) * sw + sx0) * 4u;
                for (uint32_t sx = sx0; sx < x_end; ++sx) {
                    sum_r += row[0];
                    sum_g += row[1];
                    sum_b += row[2];
                    sum_a += row[3];
                    row += 4;
                    ++count;
                }
            }
            if (count > 0) {
                uint8_t* out = dst.data() + (static_cast<size_t>(dy) * dw + dx) * 4u;
                const uint32_t half = count / 2u;
                out[0] = static_cast<uint8_t>((sum_r + half) / count);
                out[1] = static_cast<uint8_t>((sum_g + half) / count);
                out[2] = static_cast<uint8_t>((sum_b + half) / count);
                out[3] = static_cast<uint8_t>((sum_a + half) / count);
            }
        }
    }
    return dst;
}

} // namespace

namespace {

// =============================================================================
// Software COLRv1 hb_paint_funcs_t Rasterizer (premultiplied RGBA8 output)
// =============================================================================

constexpr float kColrTwoPi = 6.28318530717958647692f;
constexpr int kMaxColrDepth = 32;

struct Affine2D {
    float xx = 1.0f, yx = 0.0f;
    float xy = 0.0f, yy = 1.0f;
    float dx = 0.0f, dy = 0.0f;

    Affine2D concat(const Affine2D& b) const noexcept {
        Affine2D r;
        r.xx = xx * b.xx + xy * b.yx;
        r.yx = yx * b.xx + yy * b.yx;
        r.xy = xx * b.xy + xy * b.yy;
        r.yy = yx * b.xy + yy * b.yy;
        r.dx = xx * b.dx + xy * b.dy + dx;
        r.dy = yx * b.dx + yy * b.dy + dy;
        return r;
    }

    void transformPoint(float x, float y, float& ox, float& oy) const noexcept {
        ox = xx * x + xy * y + dx;
        oy = yx * x + yy * y + dy;
    }

    bool invert(Affine2D& out) const noexcept {
        const float det = xx * yy - xy * yx;
        if (std::fabs(det) < 1e-12f) return false;
        const float inv = 1.0f / det;
        out.xx = yy * inv;
        out.yx = -yx * inv;
        out.xy = -xy * inv;
        out.yy = xx * inv;
        out.dx = (xy * dy - yy * dx) * inv;
        out.dy = (yx * dx - xx * dy) * inv;
        return true;
    }
};

struct RgbaF {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f; // Premultiplied
};

inline RgbaF premulFromHbColor(hb_color_t c) noexcept {
    const float a = static_cast<float>(hb_color_get_alpha(c)) * (1.0f / 255.0f);
    const float r = static_cast<float>(hb_color_get_red(c)) * (1.0f / 255.0f);
    const float g = static_cast<float>(hb_color_get_green(c)) * (1.0f / 255.0f);
    const float b = static_cast<float>(hb_color_get_blue(c)) * (1.0f / 255.0f);
    return {r * a, g * a, b * a, a};
}

inline RgbaF premulFromPackedRgba8(uint32_t rgba8) noexcept {
    const float r = static_cast<float>((rgba8 >> 24) & 0xFFu) * (1.0f / 255.0f);
    const float g = static_cast<float>((rgba8 >> 16) & 0xFFu) * (1.0f / 255.0f);
    const float b = static_cast<float>((rgba8 >> 8) & 0xFFu) * (1.0f / 255.0f);
    const float a = static_cast<float>(rgba8 & 0xFFu) * (1.0f / 255.0f);
    return {r * a, g * a, b * a, a};
}

struct ColrEdge {
    float x0 = 0.0f, y0 = 0.0f;
    float x1 = 0.0f, y1 = 0.0f;
};

struct ColrPathCollector {
    std::vector<ColrEdge> edges;
    Affine2D xform{};
    float cur_x = 0.0f, cur_y = 0.0f;
    float start_x = 0.0f, start_y = 0.0f;
    bool has_contour = false;

    void addLine(float x0, float y0, float x1, float y1) {
        if (std::fabs(y1 - y0) < 1e-6f && std::fabs(x1 - x0) < 1e-6f) return;
        edges.push_back(ColrEdge{x0, y0, x1, y1});
    }

    void flattenQuad(float x0, float y0, float cx, float cy, float x1, float y1, int depth = 0) {
        const float mx = 0.5f * (x0 + x1);
        const float my = 0.5f * (y0 + y1);
        const float dx = cx - mx;
        const float dy = cy - my;
        if (depth >= 7 || (dx * dx + dy * dy) <= 0.04f) {
            addLine(x0, y0, x1, y1);
            return;
        }
        const float q0x = 0.5f * (x0 + cx), q0y = 0.5f * (y0 + cy);
        const float q1x = 0.5f * (cx + x1), q1y = 0.5f * (cy + y1);
        const float midx = 0.5f * (q0x + q1x), midy = 0.5f * (q0y + q1y);
        flattenQuad(x0, y0, q0x, q0y, midx, midy, depth + 1);
        flattenQuad(midx, midy, q1x, q1y, x1, y1, depth + 1);
    }

    void flattenCubic(float x0, float y0,
                      float c1x, float c1y,
                      float c2x, float c2y,
                      float x1, float y1,
                      int depth = 0) {
        const float d1x = c1x - (x0 + (x1 - x0) * (1.0f / 3.0f));
        const float d1y = c1y - (y0 + (y1 - y0) * (1.0f / 3.0f));
        const float d2x = c2x - (x0 + (x1 - x0) * (2.0f / 3.0f));
        const float d2y = c2y - (y0 + (y1 - y0) * (2.0f / 3.0f));
        const float err = std::max(d1x * d1x + d1y * d1y, d2x * d2x + d2y * d2y);
        if (depth >= 7 || err <= 0.04f) {
            addLine(x0, y0, x1, y1);
            return;
        }
        const float x01 = 0.5f * (x0 + c1x), y01 = 0.5f * (y0 + c1y);
        const float x12 = 0.5f * (c1x + c2x), y12 = 0.5f * (c1y + c2y);
        const float x23 = 0.5f * (c2x + x1);
        const float y23 = 0.5f * (c2y + y1);
        const float x012 = 0.5f * (x01 + x12), y012 = 0.5f * (y01 + y12);
        const float x123 = 0.5f * (x12 + x23), y123 = 0.5f * (y12 + y23);
        const float x0123 = 0.5f * (x012 + x123), y0123 = 0.5f * (y012 + y123);
        flattenCubic(x0, y0, x01, y01, x012, y012, x0123, y0123, depth + 1);
        flattenCubic(x0123, y0123, x123, y123, x23, y23, x1, y1, depth + 1);
    }
};

void colrMoveTo(hb_draw_funcs_t*, void* dd, hb_draw_state_t*, float tx, float ty, void*) {
    auto* c = static_cast<ColrPathCollector*>(dd);
    float x = 0.0f, y = 0.0f;
    c->xform.transformPoint(tx, ty, x, y);
    c->cur_x = c->start_x = x;
    c->cur_y = c->start_y = y;
    c->has_contour = true;
}

void colrLineTo(hb_draw_funcs_t*, void* dd, hb_draw_state_t*, float tx, float ty, void*) {
    auto* c = static_cast<ColrPathCollector*>(dd);
    float x = 0.0f, y = 0.0f;
    c->xform.transformPoint(tx, ty, x, y);
    c->addLine(c->cur_x, c->cur_y, x, y);
    c->cur_x = x;
    c->cur_y = y;
}

void colrQuadTo(hb_draw_funcs_t*, void* dd, hb_draw_state_t*,
                float cx, float cy, float tx, float ty, void*) {
    auto* c = static_cast<ColrPathCollector*>(dd);
    float qx = 0.0f, qy = 0.0f, x = 0.0f, y = 0.0f;
    c->xform.transformPoint(cx, cy, qx, qy);
    c->xform.transformPoint(tx, ty, x, y);
    c->flattenQuad(c->cur_x, c->cur_y, qx, qy, x, y);
    c->cur_x = x;
    c->cur_y = y;
}

void colrCubicTo(hb_draw_funcs_t*, void* dd, hb_draw_state_t*,
                 float c1x, float c1y, float c2x, float c2y,
                 float tx, float ty, void*) {
    auto* c = static_cast<ColrPathCollector*>(dd);
    float p1x = 0.0f, p1y = 0.0f, p2x = 0.0f, p2y = 0.0f, x = 0.0f, y = 0.0f;
    c->xform.transformPoint(c1x, c1y, p1x, p1y);
    c->xform.transformPoint(c2x, c2y, p2x, p2y);
    c->xform.transformPoint(tx, ty, x, y);
    c->flattenCubic(c->cur_x, c->cur_y, p1x, p1y, p2x, p2y, x, y);
    c->cur_x = x;
    c->cur_y = y;
}

void colrClosePath(hb_draw_funcs_t*, void* dd, hb_draw_state_t*, void*) {
    auto* c = static_cast<ColrPathCollector*>(dd);
    if (c->has_contour) {
        c->addLine(c->cur_x, c->cur_y, c->start_x, c->start_y);
        c->cur_x = c->start_x;
        c->cur_y = c->start_y;
        c->has_contour = false;
    }
}

hb_draw_funcs_t* getColrDrawFuncs() noexcept {
    static hb_draw_funcs_t* f = []() {
        hb_draw_funcs_t* funcs = hb_draw_funcs_create();
        hb_draw_funcs_set_move_to_func(funcs, colrMoveTo, nullptr, nullptr);
        hb_draw_funcs_set_line_to_func(funcs, colrLineTo, nullptr, nullptr);
        hb_draw_funcs_set_quadratic_to_func(funcs, colrQuadTo, nullptr, nullptr);
        hb_draw_funcs_set_cubic_to_func(funcs, colrCubicTo, nullptr, nullptr);
        hb_draw_funcs_set_close_path_func(funcs, colrClosePath, nullptr, nullptr);
        hb_draw_funcs_make_immutable(funcs);
        return funcs;
    }();
    return f;
}

void rasterizeMaskFromEdges(const std::vector<ColrEdge>& edges,
                            uint32_t width, uint32_t height,
                            std::vector<float>& out_mask) {
    out_mask.assign(static_cast<size_t>(width) * height, 0.0f);
    if (edges.empty() || width == 0u || height == 0u) return;

    constexpr int kSubY = 4;
    const float inv_sub = 1.0f / static_cast<float>(kSubY);
    std::vector<float> scan(width + 1u, 0.0f);

    for (uint32_t row = 0; row < height; ++row) {
        float* dst = out_mask.data() + static_cast<size_t>(row) * width;
        for (int s = 0; s < kSubY; ++s) {
            const float sy = static_cast<float>(row) + (static_cast<float>(s) + 0.5f) * inv_sub;
            std::fill(scan.begin(), scan.end(), 0.0f);
            for (const ColrEdge& e : edges) {
                float y0 = e.y0, y1 = e.y1, x0 = e.x0, x1 = e.x1;
                float dir = 1.0f;
                if (y0 > y1) {
                    std::swap(y0, y1);
                    std::swap(x0, x1);
                    dir = -1.0f;
                }
                if (sy < y0 || sy >= y1) continue;
                const float t = (sy - y0) / (y1 - y0);
                const float x = x0 + t * (x1 - x0);
                if (x <= 0.0f) {
                    scan[0] += dir;
                } else if (x < static_cast<float>(width)) {
                    const uint32_t xi = static_cast<uint32_t>(x);
                    const float frac = x - static_cast<float>(xi);
                    scan[xi] += dir * (1.0f - frac);
                    scan[xi + 1u] += dir * frac;
                }
            }
            float winding = 0.0f;
            for (uint32_t col = 0; col < width; ++col) {
                winding += scan[col];
                dst[col] += std::min(1.0f, std::fabs(winding)) * inv_sub;
            }
        }
    }
}

struct ColorStopPremul {
    float offset = 0.0f;
    RgbaF color{};
};

std::vector<ColorStopPremul> fetchColorStops(hb_color_line_t* color_line,
                                             RgbaF foreground,
                                             hb_paint_extend_t& out_extend) {
    out_extend = hb_color_line_get_extend(color_line);
    unsigned int total = hb_color_line_get_color_stops(color_line, 0, nullptr, nullptr);
    if (total == 0u) return {};
    std::vector<hb_color_stop_t> raw(total);
    unsigned int got = total;
    hb_color_line_get_color_stops(color_line, 0, &got, raw.data());
    raw.resize(got);

    std::vector<ColorStopPremul> out;
    out.reserve(raw.size());
    for (const auto& s : raw) {
        out.push_back(ColorStopPremul{
            s.offset,
            s.is_foreground ? foreground : premulFromHbColor(s.color),
        });
    }
    std::stable_sort(out.begin(), out.end(), [](const ColorStopPremul& a, const ColorStopPremul& b) {
        return a.offset < b.offset;
    });
    return out;
}

RgbaF sampleColorStops(const std::vector<ColorStopPremul>& stops,
                       hb_paint_extend_t extend,
                       float t) noexcept {
    if (stops.empty()) return {};
    if (stops.size() == 1u) return stops[0].color;

    const float min_off = stops.front().offset;
    const float max_off = stops.back().offset;
    const float span = max_off - min_off;
    if (span <= 1e-6f) {
        return (t < min_off) ? stops.front().color : stops.back().color;
    }

    float u = (t - min_off) / span;
    if (extend == HB_PAINT_EXTEND_PAD) {
        u = std::clamp(u, 0.0f, 1.0f);
    } else if (extend == HB_PAINT_EXTEND_REPEAT) {
        u = u - std::floor(u);
    } else { // REFLECT
        u = u - 2.0f * std::floor(u * 0.5f);
        if (u > 1.0f) u = 2.0f - u;
    }
    const float te = min_off + u * span;

    if (te <= min_off) return stops.front().color;
    if (te >= max_off) return stops.back().color;

    for (size_t i = 0; i + 1u < stops.size(); ++i) {
        const auto& s0 = stops[i];
        const auto& s1 = stops[i + 1u];
        if (te >= s0.offset && te <= s1.offset) {
            const float d = s1.offset - s0.offset;
            const float f = (d > 1e-6f) ? ((te - s0.offset) / d) : 1.0f;
            return RgbaF{
                s0.color.r + (s1.color.r - s0.color.r) * f,
                s0.color.g + (s1.color.g - s0.color.g) * f,
                s0.color.b + (s1.color.b - s0.color.b) * f,
                s0.color.a + (s1.color.a - s0.color.a) * f,
            };
        }
    }
    return stops.back().color;
}

inline float blendChannel(hb_paint_composite_mode_t mode, float cs, float cb) noexcept {
    switch (mode) {
        case HB_PAINT_COMPOSITE_MODE_MULTIPLY:    return cs * cb;
        case HB_PAINT_COMPOSITE_MODE_SCREEN:      return cs + cb - cs * cb;
        case HB_PAINT_COMPOSITE_MODE_OVERLAY:
            return (cb <= 0.5f) ? (2.0f * cs * cb) : (1.0f - 2.0f * (1.0f - cs) * (1.0f - cb));
        case HB_PAINT_COMPOSITE_MODE_DARKEN:      return std::min(cs, cb);
        case HB_PAINT_COMPOSITE_MODE_LIGHTEN:     return std::max(cs, cb);
        case HB_PAINT_COMPOSITE_MODE_COLOR_DODGE:
            if (cb <= 0.0f) return 0.0f;
            if (cs >= 1.0f) return 1.0f;
            return std::min(1.0f, cb / (1.0f - cs));
        case HB_PAINT_COMPOSITE_MODE_COLOR_BURN:
            if (cb >= 1.0f) return 1.0f;
            if (cs <= 0.0f) return 0.0f;
            return 1.0f - std::min(1.0f, (1.0f - cb) / cs);
        case HB_PAINT_COMPOSITE_MODE_HARD_LIGHT:
            return (cs <= 0.5f) ? (2.0f * cs * cb) : (1.0f - 2.0f * (1.0f - cs) * (1.0f - cb));
        case HB_PAINT_COMPOSITE_MODE_SOFT_LIGHT:
            if (cs <= 0.5f) return cb - (1.0f - 2.0f * cs) * cb * (1.0f - cb);
            return cb + (2.0f * cs - 1.0f) * (((cb <= 0.25f) ? (((16.0f * cb - 12.0f) * cb + 4.0f) * cb) : std::sqrt(cb)) - cb);
        case HB_PAINT_COMPOSITE_MODE_DIFFERENCE:  return std::fabs(cb - cs);
        case HB_PAINT_COMPOSITE_MODE_EXCLUSION:   return cb + cs - 2.0f * cb * cs;
        default:                                  return cs;
    }
}

inline float lum(float r, float g, float b) noexcept {
    return 0.3f * r + 0.59f * g + 0.11f * b;
}

inline void clipColor(float& r, float& g, float& b) noexcept {
    const float l = lum(r, g, b);
    const float n = std::min({r, g, b});
    const float x = std::max({r, g, b});
    if (n < 0.0f && l > n) {
        const float s = l / (l - n);
        r = l + (r - l) * s;
        g = l + (g - l) * s;
        b = l + (b - l) * s;
    }
    if (x > 1.0f && x > l) {
        const float s = (1.0f - l) / (x - l);
        r = l + (r - l) * s;
        g = l + (g - l) * s;
        b = l + (b - l) * s;
    }
}

inline void setLum(float& r, float& g, float& b, float l) noexcept {
    const float d = l - lum(r, g, b);
    r += d; g += d; b += d;
    clipColor(r, g, b);
}

inline float sat(float r, float g, float b) noexcept {
    return std::max({r, g, b}) - std::min({r, g, b});
}

inline void setSat(float& r, float& g, float& b, float s) noexcept {
    float* c[3] = {&r, &g, &b};
    if (*c[0] > *c[1]) std::swap(c[0], c[1]);
    if (*c[1] > *c[2]) std::swap(c[1], c[2]);
    if (*c[0] > *c[1]) std::swap(c[0], c[1]);
    if (*c[2] > *c[0]) {
        *c[1] = ((*c[1] - *c[0]) * s) / (*c[2] - *c[0]);
        *c[2] = s;
    } else {
        *c[1] = 0.0f;
        *c[2] = 0.0f;
    }
    *c[0] = 0.0f;
}

RgbaF compositePixel(RgbaF s, RgbaF d, hb_paint_composite_mode_t mode) noexcept {
    const float sa = std::clamp(s.a, 0.0f, 1.0f);
    const float da = std::clamp(d.a, 0.0f, 1.0f);
    auto pd = [&](float fa, float fb) noexcept -> RgbaF {
        return {
            std::clamp(s.r * fa + d.r * fb, 0.0f, 1.0f),
            std::clamp(s.g * fa + d.g * fb, 0.0f, 1.0f),
            std::clamp(s.b * fa + d.b * fb, 0.0f, 1.0f),
            std::clamp(sa * fa + da * fb, 0.0f, 1.0f),
        };
    };
    switch (mode) {
        case HB_PAINT_COMPOSITE_MODE_CLEAR:     return {};
        case HB_PAINT_COMPOSITE_MODE_SRC:       return s;
        case HB_PAINT_COMPOSITE_MODE_DEST:      return d;
        case HB_PAINT_COMPOSITE_MODE_SRC_OVER:  return pd(1.0f, 1.0f - sa);
        case HB_PAINT_COMPOSITE_MODE_DEST_OVER: return pd(1.0f - da, 1.0f);
        case HB_PAINT_COMPOSITE_MODE_SRC_IN:    return pd(da, 0.0f);
        case HB_PAINT_COMPOSITE_MODE_DEST_IN:   return pd(0.0f, sa);
        case HB_PAINT_COMPOSITE_MODE_SRC_OUT:   return pd(1.0f - da, 0.0f);
        case HB_PAINT_COMPOSITE_MODE_DEST_OUT:  return pd(0.0f, 1.0f - sa);
        case HB_PAINT_COMPOSITE_MODE_SRC_ATOP:  return pd(da, 1.0f - sa);
        case HB_PAINT_COMPOSITE_MODE_DEST_ATOP: return pd(1.0f - da, sa);
        case HB_PAINT_COMPOSITE_MODE_XOR:       return pd(1.0f - da, 1.0f - sa);
        case HB_PAINT_COMPOSITE_MODE_PLUS:      return pd(1.0f, 1.0f);
        default: break;
    }

    const float sr = (sa > 1e-6f) ? std::clamp(s.r / sa, 0.0f, 1.0f) : 0.0f;
    const float sg = (sa > 1e-6f) ? std::clamp(s.g / sa, 0.0f, 1.0f) : 0.0f;
    const float sb = (sa > 1e-6f) ? std::clamp(s.b / sa, 0.0f, 1.0f) : 0.0f;
    const float dr = (da > 1e-6f) ? std::clamp(d.r / da, 0.0f, 1.0f) : 0.0f;
    const float dg = (da > 1e-6f) ? std::clamp(d.g / da, 0.0f, 1.0f) : 0.0f;
    const float db = (da > 1e-6f) ? std::clamp(d.b / da, 0.0f, 1.0f) : 0.0f;

    float br = dr, bg = dg, bb = db;
    if (mode == HB_PAINT_COMPOSITE_MODE_HSL_HUE) {
        br = sr; bg = sg; bb = sb;
        setSat(br, bg, bb, sat(dr, dg, db));
        setLum(br, bg, bb, lum(dr, dg, db));
    } else if (mode == HB_PAINT_COMPOSITE_MODE_HSL_SATURATION) {
        br = dr; bg = dg; bb = db;
        setSat(br, bg, bb, sat(sr, sg, sb));
        setLum(br, bg, bb, lum(dr, dg, db));
    } else if (mode == HB_PAINT_COMPOSITE_MODE_HSL_COLOR) {
        br = sr; bg = sg; bb = sb;
        setLum(br, bg, bb, lum(dr, dg, db));
    } else if (mode == HB_PAINT_COMPOSITE_MODE_HSL_LUMINOSITY) {
        br = dr; bg = dg; bb = db;
        setLum(br, bg, bb, lum(sr, sg, sb));
    } else {
        br = blendChannel(mode, sr, dr);
        bg = blendChannel(mode, sg, dg);
        bb = blendChannel(mode, sb, db);
    }

    const float inv_da = 1.0f - da;
    const float inv_sa = 1.0f - sa;
    const float s_da = sa * da;
    return RgbaF{
        std::clamp(s.r * inv_da + d.r * inv_sa + s_da * br, 0.0f, 1.0f),
        std::clamp(s.g * inv_da + d.g * inv_sa + s_da * bg, 0.0f, 1.0f),
        std::clamp(s.b * inv_da + d.b * inv_sa + s_da * bb, 0.0f, 1.0f),
        std::clamp(sa + da * inv_sa, 0.0f, 1.0f),
    };
}

struct ColrPaintState {
    uint32_t width = 0;
    uint32_t height = 0;
    RgbaF foreground{};
    std::vector<Affine2D> transforms;
    std::vector<std::vector<float>> clips;
    std::vector<std::vector<RgbaF>> groups;
    int depth = 0;
    bool painted_any = false;

    std::vector<RgbaF>& activeSurface() noexcept { return groups.back(); }
    const std::vector<float>& activeClip() const noexcept { return clips.back(); }
    const Affine2D& activeTransform() const noexcept { return transforms.back(); }

    void blendPixel(size_t idx, RgbaF src, float mask) noexcept {
        if (mask <= 0.0f || src.a <= 0.0f) return;
        const RgbaF sm{src.r * mask, src.g * mask, src.b * mask, src.a * mask};
        auto& dst = activeSurface()[idx];
        const float inv = 1.0f - sm.a;
        dst.r = sm.r + dst.r * inv;
        dst.g = sm.g + dst.g * inv;
        dst.b = sm.b + dst.b * inv;
        dst.a = sm.a + dst.a * inv;
        painted_any = true;
    }
};

void cpPushTransform(hb_paint_funcs_t*, void* pd,
                     float xx, float yx, float xy, float yy, float dx, float dy, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    if (st->transforms.size() > 128u) return;
    st->transforms.push_back(st->activeTransform().concat(Affine2D{xx, yx, xy, yy, dx, dy}));
}

void cpPopTransform(hb_paint_funcs_t*, void* pd, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    if (st->transforms.size() > 1u) st->transforms.pop_back();
}

void cpPushClipGlyph(hb_paint_funcs_t*, void* pd, hb_codepoint_t glyph, hb_font_t* font, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    if (st->clips.size() > 64u) return;
    ColrPathCollector col;
    col.xform = st->activeTransform();
    hb_font_draw_glyph(font, glyph, getColrDrawFuncs(), &col);
    std::vector<float> mask;
    rasterizeMaskFromEdges(col.edges, st->width, st->height, mask);
    const auto& parent = st->activeClip();
    for (size_t i = 0; i < mask.size(); ++i) {
        mask[i] *= parent[i];
    }
    st->clips.push_back(std::move(mask));
}

void cpPushClipRect(hb_paint_funcs_t*, void* pd,
                    float xmin, float ymin, float xmax, float ymax, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    if (st->clips.size() > 64u) return;
    Affine2D inv;
    std::vector<float> mask(static_cast<size_t>(st->width) * st->height, 0.0f);
    if (st->activeTransform().invert(inv)) {
        const auto& parent = st->activeClip();
        for (uint32_t y = 0; y < st->height; ++y) {
            for (uint32_t x = 0; x < st->width; ++x) {
                const size_t idx = static_cast<size_t>(y) * st->width + x;
                if (parent[idx] <= 0.0f) continue;
                float lx = 0.0f, ly = 0.0f;
                inv.transformPoint(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, lx, ly);
                if (lx >= xmin && lx <= xmax && ly >= ymin && ly <= ymax) {
                    mask[idx] = parent[idx];
                }
            }
        }
    }
    st->clips.push_back(std::move(mask));
}

void cpPopClip(hb_paint_funcs_t*, void* pd, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    if (st->clips.size() > 1u) st->clips.pop_back();
}

void cpColor(hb_paint_funcs_t*, void* pd, hb_bool_t is_fg, hb_color_t color, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    const RgbaF src = is_fg ? st->foreground : premulFromHbColor(color);
    const auto& clip = st->activeClip();
    for (size_t i = 0; i < clip.size(); ++i) {
        st->blendPixel(i, src, clip[i]);
    }
}

void cpLinearGradient(hb_paint_funcs_t*, void* pd, hb_color_line_t* cl,
                      float x0, float y0, float x1, float y1, float x2, float y2, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    hb_paint_extend_t extend = HB_PAINT_EXTEND_PAD;
    const auto stops = fetchColorStops(cl, st->foreground, extend);
    if (stops.empty()) return;
    Affine2D inv;
    if (!st->activeTransform().invert(inv)) return;

    const float rx = x2 - x0;
    const float ry = y2 - y0;
    const float rlen2 = rx * rx + ry * ry;
    float vx = x1 - x0;
    float vy = y1 - y0;
    if (rlen2 > 1e-12f) {
        // OpenType COLRv1: project (p1 - p0) onto normal to (p2 - p0).
        const float nx = -ry;
        const float ny = rx;
        const float s = (vx * nx + vy * ny) / (nx * nx + ny * ny);
        vx = nx * s;
        vy = ny * s;
    }
    const float vlen2 = vx * vx + vy * vy;
    const float inv_vlen2 = (vlen2 > 1e-12f) ? (1.0f / vlen2) : 0.0f;

    const auto& clip = st->activeClip();
    for (uint32_t y = 0; y < st->height; ++y) {
        for (uint32_t x = 0; x < st->width; ++x) {
            const size_t idx = static_cast<size_t>(y) * st->width + x;
            const float m = clip[idx];
            if (m <= 0.0f) continue;
            float lx = 0.0f, ly = 0.0f;
            inv.transformPoint(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, lx, ly);
            const float t = ((lx - x0) * vx + (ly - y0) * vy) * inv_vlen2;
            st->blendPixel(idx, sampleColorStops(stops, extend, t), m);
        }
    }
}

void cpRadialGradient(hb_paint_funcs_t*, void* pd, hb_color_line_t* cl,
                      float x0, float y0, float r0,
                      float x1, float y1, float r1, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    hb_paint_extend_t extend = HB_PAINT_EXTEND_PAD;
    const auto stops = fetchColorStops(cl, st->foreground, extend);
    if (stops.empty()) return;
    Affine2D inv;
    if (!st->activeTransform().invert(inv)) return;

    const float cdx = x1 - x0;
    const float cdy = y1 - y0;
    const float dr = r1 - r0;
    const float A = cdx * cdx + cdy * cdy - dr * dr;

    const auto& clip = st->activeClip();
    for (uint32_t y = 0; y < st->height; ++y) {
        for (uint32_t x = 0; x < st->width; ++x) {
            const size_t idx = static_cast<size_t>(y) * st->width + x;
            const float m = clip[idx];
            if (m <= 0.0f) continue;
            float lx = 0.0f, ly = 0.0f;
            inv.transformPoint(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, lx, ly);
            const float dx = lx - x0;
            const float dy = ly - y0;
            const float B = -2.0f * (dx * cdx + dy * cdy + r0 * dr);
            const float C = dx * dx + dy * dy - r0 * r0;
            float t = 0.0f;
            bool valid = false;
            if (std::fabs(A) < 1e-6f) {
                if (std::fabs(B) > 1e-6f) {
                    t = -C / B;
                    valid = (r0 + t * dr >= -1e-5f);
                }
            } else {
                const float disc = B * B - 4.0f * A * C;
                if (disc >= 0.0f) {
                    const float sq = std::sqrt(disc);
                    const float t0 = (-B + sq) / (2.0f * A);
                    const float t1 = (-B - sq) / (2.0f * A);
                    const bool v0 = (r0 + t0 * dr >= -1e-5f);
                    const bool v1 = (r0 + t1 * dr >= -1e-5f);
                    if (v0 && v1) { t = std::max(t0, t1); valid = true; }
                    else if (v0) { t = t0; valid = true; }
                    else if (v1) { t = t1; valid = true; }
                }
            }
            if (!valid) continue;
            st->blendPixel(idx, sampleColorStops(stops, extend, t), m);
        }
    }
}

void cpSweepGradient(hb_paint_funcs_t*, void* pd, hb_color_line_t* cl,
                     float x0, float y0, float start_angle, float end_angle, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    hb_paint_extend_t extend = HB_PAINT_EXTEND_PAD;
    const auto stops = fetchColorStops(cl, st->foreground, extend);
    if (stops.empty()) return;
    Affine2D inv;
    if (!st->activeTransform().invert(inv)) return;

    const float span = end_angle - start_angle;
    const bool reverse = (span < 0.0f);
    const float abs_span = std::fabs(span);
    const float s_mod = std::fmod(std::fmod(start_angle, kColrTwoPi) + kColrTwoPi, kColrTwoPi);

    const auto& clip = st->activeClip();
    for (uint32_t y = 0; y < st->height; ++y) {
        for (uint32_t x = 0; x < st->width; ++x) {
            const size_t idx = static_cast<size_t>(y) * st->width + x;
            const float m = clip[idx];
            if (m <= 0.0f) continue;
            float lx = 0.0f, ly = 0.0f;
            inv.transformPoint(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, lx, ly);
            float ang = std::atan2(ly - y0, lx - x0);
            if (ang < 0.0f) ang += kColrTwoPi;
            if (abs_span < 1e-6f) {
                st->blendPixel(idx, sampleColorStops(stops, extend, 0.0f), m);
                continue;
            }
            float rel = reverse ? (s_mod - ang) : (ang - s_mod);
            rel = std::fmod(std::fmod(rel, kColrTwoPi) + kColrTwoPi, kColrTwoPi);
            float t = rel / abs_span;
            if (extend == HB_PAINT_EXTEND_PAD && abs_span < kColrTwoPi && rel > abs_span) {
                const float gap_mid = abs_span + (kColrTwoPi - abs_span) * 0.5f;
                t = (rel < gap_mid) ? 1.0f : 0.0f;
            }
            st->blendPixel(idx, sampleColorStops(stops, extend, t), m);
        }
    }
}

void cpPushGroup(hb_paint_funcs_t*, void* pd, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    if (st->groups.size() > 16u) return;
    st->groups.emplace_back(static_cast<size_t>(st->width) * st->height, RgbaF{});
}

void cpPopGroup(hb_paint_funcs_t*, void* pd, hb_paint_composite_mode_t mode, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    if (st->groups.size() <= 1u) return;
    std::vector<RgbaF> src = std::move(st->groups.back());
    st->groups.pop_back();
    auto& dst = st->activeSurface();
    for (size_t i = 0; i < dst.size(); ++i) {
        dst[i] = compositePixel(src[i], dst[i], mode);
    }
    st->painted_any = true;
}

hb_bool_t cpColorGlyph(hb_paint_funcs_t* funcs, void* pd,
                       hb_codepoint_t glyph, hb_font_t* font, void*) {
    auto* st = static_cast<ColrPaintState*>(pd);
    if (st->depth >= kMaxColrDepth) return 0;
    ++st->depth;
    // Returning false lets HarfBuzz fall back to painting the nested color glyph itself.
    (void)funcs;
    (void)glyph;
    (void)font;
    --st->depth;
    return 0;
}

hb_bool_t cpImage(hb_paint_funcs_t*, void* pd,
                  hb_blob_t* image,
                  unsigned int img_w, unsigned int img_h,
                  hb_tag_t format,
                  float /*slant*/,
                  hb_glyph_extents_t* extents,
                  void*) {
    if (format != HB_PAINT_IMAGE_FORMAT_PNG || !image || !extents) return 0;
    auto* st = static_cast<ColrPaintState*>(pd);
    unsigned int len = 0;
    const char* raw = hb_blob_get_data(image, &len);
    if (!raw || len == 0u) return 0;
    int w = 0, h = 0, comp = 0;
    uint8_t* rgba = stbiLoadFromMemory(reinterpret_cast<const uint8_t*>(raw), len, &w, &h, &comp, 4);
    if (!rgba) return 0;
    (void)img_w;
    (void)img_h;
    Affine2D inv;
    if (!st->activeTransform().invert(inv) || extents->width == 0 || extents->height == 0) {
        stbiImageFree(rgba);
        return 0;
    }
    const auto& clip = st->activeClip();
    for (uint32_t y = 0; y < st->height; ++y) {
        for (uint32_t x = 0; x < st->width; ++x) {
            const size_t idx = static_cast<size_t>(y) * st->width + x;
            const float m = clip[idx];
            if (m <= 0.0f) continue;
            float lx = 0.0f, ly = 0.0f;
            inv.transformPoint(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, lx, ly);
            const float u = (lx - static_cast<float>(extents->x_bearing)) / static_cast<float>(extents->width);
            const float v = (ly - static_cast<float>(extents->y_bearing)) / static_cast<float>(extents->height);
            if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;
            const uint32_t sx = std::min<uint32_t>(static_cast<uint32_t>(w - 1), static_cast<uint32_t>(u * w));
            const uint32_t sy = std::min<uint32_t>(static_cast<uint32_t>(h - 1), static_cast<uint32_t>(v * h));
            const uint8_t* p = rgba + (static_cast<size_t>(sy) * w + sx) * 4u;
            const float a = static_cast<float>(p[3]) * (1.0f / 255.0f);
            st->blendPixel(idx, RgbaF{
                static_cast<float>(p[0]) * (1.0f / 255.0f) * a,
                static_cast<float>(p[1]) * (1.0f / 255.0f) * a,
                static_cast<float>(p[2]) * (1.0f / 255.0f) * a,
                a,
            }, m);
        }
    }
    stbiImageFree(rgba);
    return 1;
}

hb_paint_funcs_t* getColrPaintFuncs() noexcept {
    static hb_paint_funcs_t* f = []() {
        hb_paint_funcs_t* funcs = hb_paint_funcs_create();
        hb_paint_funcs_set_push_transform_func(funcs, cpPushTransform, nullptr, nullptr);
        hb_paint_funcs_set_pop_transform_func(funcs, cpPopTransform, nullptr, nullptr);
        hb_paint_funcs_set_push_clip_glyph_func(funcs, cpPushClipGlyph, nullptr, nullptr);
        hb_paint_funcs_set_push_clip_rectangle_func(funcs, cpPushClipRect, nullptr, nullptr);
        hb_paint_funcs_set_pop_clip_func(funcs, cpPopClip, nullptr, nullptr);
        hb_paint_funcs_set_color_func(funcs, cpColor, nullptr, nullptr);
        hb_paint_funcs_set_linear_gradient_func(funcs, cpLinearGradient, nullptr, nullptr);
        hb_paint_funcs_set_radial_gradient_func(funcs, cpRadialGradient, nullptr, nullptr);
        hb_paint_funcs_set_sweep_gradient_func(funcs, cpSweepGradient, nullptr, nullptr);
        hb_paint_funcs_set_push_group_func(funcs, cpPushGroup, nullptr, nullptr);
        hb_paint_funcs_set_pop_group_func(funcs, cpPopGroup, nullptr, nullptr);
        hb_paint_funcs_set_color_glyph_func(funcs, cpColorGlyph, nullptr, nullptr);
        hb_paint_funcs_set_image_func(funcs, cpImage, nullptr, nullptr);
        hb_paint_funcs_make_immutable(funcs);
        return funcs;
    }();
    return f;
}

} // namespace

size_t EmojiAtlasKeyHash::operator()(const EmojiAtlasKey& k) const noexcept {
    size_t h = std::hash<uint64_t>{}(k.font_id);
    h ^= std::hash<uint32_t>{}(k.glyph_id) + 0x9e3779b9u + (h << 6) + (h >> 2);
    h ^= std::hash<uint16_t>{}(k.strike_ppem) + 0x9e3779b9u + (h << 6) + (h >> 2);
    return h;
}

ColorEmojiAtlasV2::ColorEmojiAtlasV2(const EmojiAtlasConfig& config)
    : config_(config),
      cursor_x_(config.padding),
      cursor_y_(config.padding) {}

bool ColorEmojiAtlasV2::ensureAllocatedLocked() {
    if (!pixels_.empty()) return true;
    if (config_.width == 0 || config_.height == 0) return false;

    const size_t w = static_cast<size_t>(config_.width);
    const size_t h = static_cast<size_t>(config_.height);
    if (w > std::numeric_limits<size_t>::max() / 4u / h) return false;

    const size_t total_bytes = w * h * 4u;
    pixels_.assign(total_bytes, 0u);
    cursor_x_ = config_.padding;
    cursor_y_ = config_.padding;
    shelf_height_ = 0;
    dirty_y_begin_ = 0;
    dirty_y_end_ = config_.height;
    dirty_generation_.fetch_add(1u, std::memory_order_release);
    return true;
}

void ColorEmojiAtlasV2::resetPageLocked() {
    entries_.clear();
    if (!pixels_.empty()) {
        std::memset(pixels_.data(), 0, pixels_.size());
    }
    cursor_x_ = config_.padding;
    cursor_y_ = config_.padding;
    shelf_height_ = 0;
    ++epoch_;
    ++reset_count_;
    if (!pixels_.empty()) {
        dirty_y_begin_ = 0;
        dirty_y_end_ = config_.height;
        dirty_generation_.fetch_add(1u, std::memory_order_release);
    } else {
        dirty_y_begin_ = 0;
        dirty_y_end_ = 0;
    }
}

void ColorEmojiAtlasV2::markDirtyLocked(uint32_t y_begin, uint32_t y_end) {
    if (y_begin >= y_end || config_.height == 0) return;
    y_end = std::min(y_end, config_.height);
    if (dirty_y_begin_ >= dirty_y_end_) {
        dirty_y_begin_ = y_begin;
        dirty_y_end_ = y_end;
    } else {
        dirty_y_begin_ = std::min(dirty_y_begin_, y_begin);
        dirty_y_end_ = std::max(dirty_y_end_, y_end);
    }
    dirty_generation_.fetch_add(1u, std::memory_order_release);
}

bool ColorEmojiAtlasV2::hasPinnedEntriesInCurrentFrameLocked() const noexcept {
    const uint64_t frame = current_frame_id_.load(std::memory_order_acquire);
    if (frame == 0u) return false;
    for (const auto& [k, ie] : entries_) {
        (void)k;
        if (ie.entry.valid && ie.last_used_frame == frame) {
            return true;
        }
    }
    return false;
}

bool ColorEmojiAtlasV2::tryEvictLruUnpinnedLocked(uint32_t w, uint32_t h,
                                                  uint32_t& out_x, uint32_t& out_y,
                                                  uint32_t& out_slot_w, uint32_t& out_slot_h) {
    const uint64_t frame = current_frame_id_.load(std::memory_order_acquire);
    auto best_it = entries_.end();
    uint64_t best_frame = std::numeric_limits<uint64_t>::max();
    uint64_t best_area = std::numeric_limits<uint64_t>::max();

    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        const InternalEntry& ie = it->second;
        if (!ie.entry.valid) continue;
        if (frame != 0u && ie.last_used_frame == frame) continue; // Never evict active-frame pinned entry
        if (ie.slot_w < w || ie.slot_h < h) continue;
        const uint64_t area = static_cast<uint64_t>(ie.slot_w) * static_cast<uint64_t>(ie.slot_h);
        if (ie.last_used_frame < best_frame ||
            (ie.last_used_frame == best_frame && area < best_area)) {
            best_frame = ie.last_used_frame;
            best_area = area;
            best_it = it;
        }
    }
    if (best_it == entries_.end()) return false;

    out_x = best_it->second.entry.x;
    out_y = best_it->second.entry.y;
    out_slot_w = best_it->second.slot_w;
    out_slot_h = best_it->second.slot_h;
    entries_.erase(best_it);
    return true;
}

bool ColorEmojiAtlasV2::packRectLocked(uint32_t w, uint32_t h,
                                       uint32_t& out_x, uint32_t& out_y) {
    const uint32_t pad = config_.padding;
    if (w == 0 || h == 0) return false;
    if (w > config_.width || h > config_.height) return false;
    if (pad * 2u >= config_.width || pad * 2u >= config_.height) return false;
    if (w > config_.width - pad * 2u || h > config_.height - pad * 2u) return false;

    // Wrap to next shelf if remaining width is insufficient.
    if (cursor_x_ + w + pad > config_.width) {
        cursor_x_ = pad;
        cursor_y_ += shelf_height_ + pad;
        shelf_height_ = 0;
    }

    if (cursor_y_ + h + pad > config_.height) {
        return false;  // Full page
    }

    out_x = cursor_x_;
    out_y = cursor_y_;
    cursor_x_ += w + pad;
    shelf_height_ = std::max(shelf_height_, h);
    return true;
}

bool ColorEmojiAtlasV2::find(const EmojiAtlasKey& key, EmojiAtlasEntry& out_entry) const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end() || !it->second.entry.valid) return false;
    out_entry = it->second.entry;
    return true;
}

bool ColorEmojiAtlasV2::getOrInsertPng(const EmojiAtlasKey& key,
                                       const uint8_t* png_data,
                                       size_t png_size,
                                       EmojiAtlasEntry& out_entry) {
    out_entry = EmojiAtlasEntry{};
    if (!png_data || png_size == 0 || png_size > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    // Fast path: cache hit without touching stb_image or allocating pixels_.
    {
        dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
        if (auto it = entries_.find(key); it != entries_.end() && it->second.entry.valid) {
            out_entry = it->second.entry;
            return true;
        }
    }

    // Decode PNG outside the lock so concurrent threads decode in parallel.
    int src_w = 0, src_h = 0, channels = 0;
    uint8_t* decoded = stbiLoadFromMemory(png_data, png_size, &src_w, &src_h, &channels, 4);
    if (!decoded || src_w <= 0 || src_h <= 0) {
        if (decoded) stbiImageFree(decoded);
        return false;
    }

    const uint32_t uw = static_cast<uint32_t>(src_w);
    const uint32_t uh = static_cast<uint32_t>(src_h);
    premultiplyRgba8(decoded, static_cast<size_t>(uw) * uh);

    uint32_t dst_w = uw;
    uint32_t dst_h = uh;
    std::vector<uint8_t> scaled;
    const uint8_t* upload_src = decoded;

    uint32_t cap = config_.max_glyph_dim;
    const uint32_t max_packable_w = (config_.width > config_.padding * 2u)
                                        ? (config_.width - config_.padding * 2u)
                                        : 0u;
    const uint32_t max_packable_h = (config_.height > config_.padding * 2u)
                                        ? (config_.height - config_.padding * 2u)
                                        : 0u;
    if (max_packable_w == 0 || max_packable_h == 0) {
        stbiImageFree(decoded);
        return false;
    }
    if (cap == 0 || cap > std::min(max_packable_w, max_packable_h)) {
        cap = std::min(max_packable_w, max_packable_h);
    }

    if (dst_w > cap || dst_h > cap) {
        const double scale = std::min(static_cast<double>(cap) / static_cast<double>(dst_w),
                                      static_cast<double>(cap) / static_cast<double>(dst_h));
        dst_w = std::max(1u, static_cast<uint32_t>(dst_w * scale + 0.5));
        dst_h = std::max(1u, static_cast<uint32_t>(dst_h * scale + 0.5));
        scaled = downscalePremulRgba8(decoded, uw, uh, dst_w, dst_h);
        upload_src = scaled.data();
    }

    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    const bool ok = packAndCommitPremulLocked(key, uw, uh, dst_w, dst_h, upload_src, out_entry);
    stbiImageFree(decoded);
    return ok;
}

bool ColorEmojiAtlasV2::packAndCommitPremulLocked(const EmojiAtlasKey& key,
                                                  uint32_t src_w, uint32_t src_h,
                                                  uint32_t dst_w, uint32_t dst_h,
                                                  const uint8_t* upload_src,
                                                  EmojiAtlasEntry& out_entry) {
    const uint64_t active_frame = current_frame_id_.load(std::memory_order_acquire);
    if (auto it = entries_.find(key); it != entries_.end() && it->second.entry.valid) {
        if (active_frame != 0u) it->second.last_used_frame = active_frame;
        out_entry = it->second.entry;
        return true;
    }

    if (!ensureAllocatedLocked()) {
        return false;
    }

    uint32_t px = 0, py = 0;
    uint32_t slot_w = dst_w;
    uint32_t slot_h = dst_h;
    bool reused_slot = false;
    if (!packRectLocked(dst_w, dst_h, px, py)) {
        if (hasPinnedEntriesInCurrentFrameLocked()) {
            // Active frame has pinned entries: try LRU eviction of unpinned entries only.
            if (!tryEvictLruUnpinnedLocked(dst_w, dst_h, px, py, slot_w, slot_h)) {
                return false;
            }
            reused_slot = true;
        } else {
            resetPageLocked();
            if (!packRectLocked(dst_w, dst_h, px, py)) {
                return false;
            }
        }
    }

    const size_t atlas_stride = static_cast<size_t>(config_.width) * 4u;
    if (reused_slot) {
        const size_t clear_bytes = static_cast<size_t>(slot_w) * 4u;
        for (uint32_t row = 0; row < slot_h; ++row) {
            std::memset(pixels_.data() + static_cast<size_t>(py + row) * atlas_stride +
                            static_cast<size_t>(px) * 4u,
                        0, clear_bytes);
        }
    }

    const size_t row_bytes = static_cast<size_t>(dst_w) * 4u;
    for (uint32_t row = 0; row < dst_h; ++row) {
        uint8_t* dst_ptr = pixels_.data() + static_cast<size_t>(py + row) * atlas_stride +
                           static_cast<size_t>(px) * 4u;
        const uint8_t* src_ptr = upload_src + static_cast<size_t>(row) * row_bytes;
        std::memcpy(dst_ptr, src_ptr, row_bytes);
    }

    const uint32_t dy0 = (py > 0) ? (py - 1u) : 0u;
    const uint32_t dy1 = std::min(config_.height, py + std::max(dst_h, slot_h) + 1u);
    markDirtyLocked(dy0, dy1);

    const float inv_w = 1.0f / static_cast<float>(config_.width);
    const float inv_h = 1.0f / static_cast<float>(config_.height);

    EmojiAtlasEntry entry;
    entry.x = px;
    entry.y = py;
    entry.width = dst_w;
    entry.height = dst_h;
    entry.src_width = src_w;
    entry.src_height = src_h;
    entry.u0 = static_cast<float>(px) * inv_w;
    entry.v0 = static_cast<float>(py) * inv_h;
    entry.u1 = static_cast<float>(px + dst_w) * inv_w;
    entry.v1 = static_cast<float>(py + dst_h) * inv_h;
    entry.epoch = epoch_;
    entry.valid = true;

    entries_[key] = InternalEntry{entry, slot_w, slot_h, active_frame};
    out_entry = entry;
    return true;
}

bool ColorEmojiAtlasV2::rasterizeColrV1Glyph(hb_font_t* font,
                                            uint32_t glyph_id,
                                            uint32_t ppem,
                                            uint32_t foreground_rgba8,
                                            uint32_t palette_index,
                                            uint32_t& out_width,
                                            uint32_t& out_height,
                                            std::vector<uint8_t>& out_premul_rgba) {
    out_width = 0;
    out_height = 0;
    out_premul_rgba.clear();
    if (!font) return false;
    hb_face_t* face = hb_font_get_face(font);
    if (!face || !hb_ot_color_has_paint(face) || !hb_ot_color_glyph_has_paint(face, glyph_id)) {
        return false;
    }

    const uint32_t target_px = std::clamp(ppem > 0u ? ppem : 64u, 8u, 256u);
    int x_scale = 0, y_scale = 0;
    hb_font_get_scale(font, &x_scale, &y_scale);
    const uint32_t upem = hb_face_get_upem(face);
    const float font_units_x = (x_scale > 0) ? static_cast<float>(x_scale) : static_cast<float>(upem > 0u ? upem : 1000u);
    const float font_units_y = (y_scale > 0) ? static_cast<float>(y_scale) : font_units_x;

    float min_x = 0.0f, max_x = font_units_x;
    float min_y = 0.0f, max_y = font_units_y;
    hb_glyph_extents_t ext{};
    if (hb_font_get_glyph_extents(font, glyph_id, &ext) && ext.width != 0 && ext.height != 0) {
        const float x0 = static_cast<float>(ext.x_bearing);
        const float x1 = x0 + static_cast<float>(ext.width);
        const float y0 = static_cast<float>(ext.y_bearing);
        const float y1 = y0 + static_cast<float>(ext.height);
        min_x = std::min(x0, x1);
        max_x = std::max(x0, x1);
        min_y = std::min(y0, y1);
        max_y = std::max(y0, y1);
    } else {
        hb_font_extents_t hext{};
        if (hb_font_get_h_extents(font, &hext) && hext.ascender > hext.descender) {
            min_y = static_cast<float>(hext.descender);
            max_y = static_cast<float>(hext.ascender);
        }
        const hb_position_t adv = hb_font_get_glyph_h_advance(font, glyph_id);
        if (adv > 0) max_x = static_cast<float>(adv);
    }

    const float span_x = std::max(1.0f, max_x - min_x);
    const float span_y = std::max(1.0f, max_y - min_y);
    const float scale = static_cast<float>(target_px) / std::max(span_x, span_y);
    const uint32_t w = std::clamp<uint32_t>(static_cast<uint32_t>(std::ceil(span_x * scale)) + 2u, 1u, 512u);
    const uint32_t h = std::clamp<uint32_t>(static_cast<uint32_t>(std::ceil(span_y * scale)) + 2u, 1u, 512u);

    ColrPaintState st;
    st.width = w;
    st.height = h;
    st.foreground = premulFromPackedRgba8(foreground_rgba8);
    // Map font Y-up box [min_x..max_x, min_y..max_y] into pixel Y-down [1..w-1, 1..h-1].
    Affine2D base;
    base.xx = scale;
    base.yy = -scale;
    base.dx = 1.0f - min_x * scale;
    base.dy = 1.0f + max_y * scale;
    st.transforms.push_back(base);
    st.clips.emplace_back(static_cast<size_t>(w) * h, 1.0f);
    st.groups.emplace_back(static_cast<size_t>(w) * h, RgbaF{});

    const hb_color_t hb_fg = HB_COLOR(
        static_cast<uint8_t>((foreground_rgba8 >> 8) & 0xFFu),
        static_cast<uint8_t>((foreground_rgba8 >> 16) & 0xFFu),
        static_cast<uint8_t>((foreground_rgba8 >> 24) & 0xFFu),
        static_cast<uint8_t>(foreground_rgba8 & 0xFFu));

    hb_font_paint_glyph(font, glyph_id, getColrPaintFuncs(), &st, palette_index, hb_fg);
    if (!st.painted_any) return false;

    const auto& surf = st.groups.front();
    out_premul_rgba.resize(surf.size() * 4u);
    for (size_t i = 0; i < surf.size(); ++i) {
        const RgbaF p = surf[i];
        out_premul_rgba[i * 4u + 0u] = static_cast<uint8_t>(std::clamp(std::lround(p.r * 255.0f), 0L, 255L));
        out_premul_rgba[i * 4u + 1u] = static_cast<uint8_t>(std::clamp(std::lround(p.g * 255.0f), 0L, 255L));
        out_premul_rgba[i * 4u + 2u] = static_cast<uint8_t>(std::clamp(std::lround(p.b * 255.0f), 0L, 255L));
        out_premul_rgba[i * 4u + 3u] = static_cast<uint8_t>(std::clamp(std::lround(p.a * 255.0f), 0L, 255L));
    }
    out_width = w;
    out_height = h;
    return true;
}

bool ColorEmojiAtlasV2::getOrInsertColrV1(const EmojiAtlasKey& key,
                                          hb_font_t* font,
                                          uint32_t glyph_id,
                                          uint32_t ppem,
                                          uint32_t foreground_rgba8,
                                          uint32_t palette_index,
                                          EmojiAtlasEntry& out_entry) {
    out_entry = EmojiAtlasEntry{};
    if (!font) return false;

    {
        dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
        if (auto it = entries_.find(key); it != entries_.end() && it->second.entry.valid) {
            out_entry = it->second.entry;
            return true;
        }
    }

    uint32_t uw = 0, uh = 0;
    std::vector<uint8_t> premul;
    if (!rasterizeColrV1Glyph(font, glyph_id, ppem, foreground_rgba8, palette_index, uw, uh, premul)) {
        return false;
    }

    uint32_t dst_w = uw, dst_h = uh;
    std::vector<uint8_t> scaled;
    const uint8_t* upload_src = premul.data();

    uint32_t cap = config_.max_glyph_dim;
    const uint32_t max_packable_w = (config_.width > config_.padding * 2u)
                                        ? (config_.width - config_.padding * 2u) : 0u;
    const uint32_t max_packable_h = (config_.height > config_.padding * 2u)
                                        ? (config_.height - config_.padding * 2u) : 0u;
    if (max_packable_w == 0 || max_packable_h == 0) return false;
    if (cap == 0 || cap > std::min(max_packable_w, max_packable_h)) {
        cap = std::min(max_packable_w, max_packable_h);
    }
    if (dst_w > cap || dst_h > cap) {
        const double s = std::min(static_cast<double>(cap) / static_cast<double>(dst_w),
                                  static_cast<double>(cap) / static_cast<double>(dst_h));
        dst_w = std::max(1u, static_cast<uint32_t>(dst_w * s + 0.5));
        dst_h = std::max(1u, static_cast<uint32_t>(dst_h * s + 0.5));
        scaled = downscalePremulRgba8(premul.data(), uw, uh, dst_w, dst_h);
        upload_src = scaled.data();
    }

    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    return packAndCommitPremulLocked(key, uw, uh, dst_w, dst_h, upload_src, out_entry);
}

EmojiDirtyRange ColorEmojiAtlasV2::getDirtyRange() const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    return EmojiDirtyRange{dirty_y_begin_, dirty_y_end_};
}

void ColorEmojiAtlasV2::clearDirtyRange() {
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
}

uint64_t ColorEmojiAtlasV2::dirtyGeneration() const noexcept {
    return dirty_generation_.load(std::memory_order_acquire);
}

bool ColorEmojiAtlasV2::clearDirtyRangeIfGeneration(uint64_t gen) noexcept {
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    if (dirty_generation_.load(std::memory_order_acquire) != gen) {
        return false;
    }
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
    return true;
}

void ColorEmojiAtlasV2::beginFrame(uint64_t frame_id) noexcept {
    current_frame_id_.store(frame_id, std::memory_order_release);
}

bool ColorEmojiAtlasV2::pinEntry(const EmojiAtlasKey& key) noexcept {
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end() || !it->second.entry.valid) return false;
    it->second.last_used_frame = current_frame_id_.load(std::memory_order_acquire);
    return true;
}

uint64_t ColorEmojiAtlasV2::currentFrame() const noexcept {
    return current_frame_id_.load(std::memory_order_acquire);
}

bool ColorEmojiAtlasV2::copyRows(uint32_t y_begin,
                                 uint32_t y_end,
                                 std::vector<uint8_t>& out_rgba) const {
    out_rgba.clear();
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    if (pixels_.empty() || y_begin >= y_end || y_end > config_.height) return false;
    const size_t stride = static_cast<size_t>(config_.width) * 4u;
    const size_t byte_count = static_cast<size_t>(y_end - y_begin) * stride;
    out_rgba.resize(byte_count);
    std::memcpy(out_rgba.data(), pixels_.data() + static_cast<size_t>(y_begin) * stride, byte_count);
    return true;
}

void ColorEmojiAtlasV2::release() {
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    entries_.clear();
    std::vector<uint8_t>().swap(pixels_);
    cursor_x_ = config_.padding;
    cursor_y_ = config_.padding;
    shelf_height_ = 0;
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
    ++epoch_;
    dirty_generation_.fetch_add(1u, std::memory_order_release);
}

void ColorEmojiAtlasV2::resetPage() {
    dong::UniqueLock<dong::SharedMutex> write_lock(mutex_);
    resetPageLocked();
}

bool ColorEmojiAtlasV2::isAllocated() const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    return !pixels_.empty();
}

uint64_t ColorEmojiAtlasV2::getEpoch() const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    return epoch_;
}

EmojiAtlasStats ColorEmojiAtlasV2::getStats() const {
    dong::SharedLock<dong::SharedMutex> read_lock(mutex_);
    EmojiAtlasStats st;
    st.width = config_.width;
    st.height = config_.height;
    st.entry_count = entries_.size();
    st.allocated_bytes = pixels_.capacity();
    st.epoch = epoch_;
    st.reset_count = reset_count_;
    st.allocated = !pixels_.empty();
    return st;
}

} // namespace dong::render
