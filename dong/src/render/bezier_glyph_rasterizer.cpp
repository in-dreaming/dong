#include "bezier_glyph_rasterizer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <hb-ot.h>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 2048
#include "../../third_party/gpu_texture_compress/external/stb/stb_image.h"

namespace dong::render {

namespace {

struct EdgeSeg {
    float x0, y0;
    float x1, y1;
};

struct OutlineCollector {
    std::vector<EdgeSeg> edges;
    float cur_x = 0.0f;
    float cur_y = 0.0f;
    float start_x = 0.0f;
    float start_y = 0.0f;
    bool has_contour = false;

    void addLine(float x0, float y0, float x1, float y1) {
        if (std::fabs(y1 - y0) < 1e-6f && std::fabs(x1 - x0) < 1e-6f) return;
        edges.push_back(EdgeSeg{x0, y0, x1, y1});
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
        const float q0x = 0.5f * (x0 + cx);
        const float q0y = 0.5f * (y0 + cy);
        const float q1x = 0.5f * (cx + x1);
        const float q1y = 0.5f * (cy + y1);
        const float midx = 0.5f * (q0x + q1x);
        const float midy = 0.5f * (q0y + q1y);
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
        const float x23 = 0.5f * (c2x + x1), y23 = 0.5f * (c2y + y1);
        const float x012 = 0.5f * (x01 + x12), y012 = 0.5f * (y01 + y12);
        const float x123 = 0.5f * (x12 + x23), y123 = 0.5f * (y12 + y23);
        const float x0123 = 0.5f * (x012 + x123), y0123 = 0.5f * (y012 + y123);
        flattenCubic(x0, y0, x01, y01, x012, y012, x0123, y0123, depth + 1);
        flattenCubic(x0123, y0123, x123, y123, x23, y23, x1, y1, depth + 1);
    }
};

struct DrawCtx {
    OutlineCollector* col = nullptr;
    float scale = 1.0f;
};

void hbMoveTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*, float to_x, float to_y, void*) {
    auto* ctx = static_cast<DrawCtx*>(draw_data);
    const float x = to_x * ctx->scale;
    const float y = -to_y * ctx->scale; // Y-down raster space
    ctx->col->cur_x = ctx->col->start_x = x;
    ctx->col->cur_y = ctx->col->start_y = y;
    ctx->col->has_contour = true;
}

void hbLineTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*, float to_x, float to_y, void*) {
    auto* ctx = static_cast<DrawCtx*>(draw_data);
    const float x = to_x * ctx->scale;
    const float y = -to_y * ctx->scale;
    ctx->col->addLine(ctx->col->cur_x, ctx->col->cur_y, x, y);
    ctx->col->cur_x = x;
    ctx->col->cur_y = y;
}

void hbQuadTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*,
              float cx, float cy, float to_x, float to_y, void*) {
    auto* ctx = static_cast<DrawCtx*>(draw_data);
    const float s = ctx->scale;
    const float x1 = to_x * s;
    const float y1 = -to_y * s;
    ctx->col->flattenQuad(ctx->col->cur_x, ctx->col->cur_y, cx * s, -cy * s, x1, y1);
    ctx->col->cur_x = x1;
    ctx->col->cur_y = y1;
}

void hbCubicTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*,
               float c1x, float c1y, float c2x, float c2y, float to_x, float to_y, void*) {
    auto* ctx = static_cast<DrawCtx*>(draw_data);
    const float s = ctx->scale;
    const float x1 = to_x * s;
    const float y1 = -to_y * s;
    ctx->col->flattenCubic(ctx->col->cur_x, ctx->col->cur_y,
                           c1x * s, -c1y * s, c2x * s, -c2y * s, x1, y1);
    ctx->col->cur_x = x1;
    ctx->col->cur_y = y1;
}

void hbClosePath(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*, void*) {
    auto* ctx = static_cast<DrawCtx*>(draw_data);
    if (ctx->col->has_contour) {
        ctx->col->addLine(ctx->col->cur_x, ctx->col->cur_y, ctx->col->start_x, ctx->col->start_y);
        ctx->col->cur_x = ctx->col->start_x;
        ctx->col->cur_y = ctx->col->start_y;
        ctx->col->has_contour = false;
    }
}

hb_draw_funcs_t* getDrawFuncs() noexcept {
    static hb_draw_funcs_t* funcs = []() {
        hb_draw_funcs_t* f = hb_draw_funcs_create();
        hb_draw_funcs_set_move_to_func(f, &hbMoveTo, nullptr, nullptr);
        hb_draw_funcs_set_line_to_func(f, &hbLineTo, nullptr, nullptr);
        hb_draw_funcs_set_quadratic_to_func(f, &hbQuadTo, nullptr, nullptr);
        hb_draw_funcs_set_cubic_to_func(f, &hbCubicTo, nullptr, nullptr);
        hb_draw_funcs_set_close_path_func(f, &hbClosePath, nullptr, nullptr);
        hb_draw_funcs_make_immutable(f);
        return f;
    }();
    return funcs;
}

// Analytical exact-area scanline rasterizer (non-zero winding rule, 8x vertical AA).
void rasterizeEdgesToAlpha(const std::vector<EdgeSeg>& edges,
                           int32_t x_min,
                           int32_t y_min,
                           uint32_t width,
                           uint32_t height,
                           std::vector<uint8_t>& out_alpha) {
    out_alpha.assign(static_cast<size_t>(width) * height, 0u);
    if (edges.empty() || width == 0u || height == 0u) return;

    constexpr int kSubY = 8;
    const float inv_sub = 1.0f / static_cast<float>(kSubY);
    std::vector<float> scan(width + 1u, 0.0f);
    std::vector<float> accum(width, 0.0f);

    for (uint32_t row = 0; row < height; ++row) {
        std::fill(accum.begin(), accum.end(), 0.0f);
        const float row_y0 = static_cast<float>(y_min + static_cast<int32_t>(row));

        for (int s = 0; s < kSubY; ++s) {
            const float sy = row_y0 + (static_cast<float>(s) + 0.5f) * inv_sub;
            std::fill(scan.begin(), scan.end(), 0.0f);

            for (const EdgeSeg& e : edges) {
                float y0 = e.y0;
                float y1 = e.y1;
                float x0 = e.x0;
                float x1 = e.x1;
                float dir = 1.0f;
                if (y0 > y1) {
                    std::swap(y0, y1);
                    std::swap(x0, x1);
                    dir = -1.0f;
                }
                if (sy < y0 || sy >= y1) continue;
                const float t = (sy - y0) / (y1 - y0);
                const float x = x0 + t * (x1 - x0) - static_cast<float>(x_min);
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
                accum[col] += std::min(1.0f, std::fabs(winding));
            }
        }

        uint8_t* dst_row = out_alpha.data() + static_cast<size_t>(row) * width;
        for (uint32_t col = 0; col < width; ++col) {
            const float cov = std::clamp(accum[col] * inv_sub, 0.0f, 1.0f);
            dst_row[col] = static_cast<uint8_t>(std::lround(cov * 255.0f));
        }
    }
}

void computeEdgesBounds(const std::vector<EdgeSeg>& edges,
                        float& min_x, float& min_y,
                        float& max_x, float& max_y,
                        bool& any) {
    for (const EdgeSeg& e : edges) {
        const float lx = std::min(e.x0, e.x1);
        const float rx = std::max(e.x0, e.x1);
        const float ty = std::min(e.y0, e.y1);
        const float by = std::max(e.y0, e.y1);
        if (!any) {
            min_x = lx; max_x = rx; min_y = ty; max_y = by;
            any = true;
        } else {
            min_x = std::min(min_x, lx);
            max_x = std::max(max_x, rx);
            min_y = std::min(min_y, ty);
            max_y = std::max(max_y, by);
        }
    }
}

bool tryRasterizeCbdtPng(hb_font_t* font,
                         uint32_t glyph_id,
                         float px_size,
                         float advance_x,
                         RasterizedGlyphBitmap& out) {
    hb_blob_t* png_blob = hb_ot_color_glyph_reference_png(font, glyph_id);
    if (!png_blob) return false;
    unsigned int blob_len = 0;
    const char* blob_data = hb_blob_get_data(png_blob, &blob_len);
    if (!blob_data || blob_len == 0u) {
        hb_blob_destroy(png_blob);
        return false;
    }

    int src_w = 0, src_h = 0, comp = 0;
    unsigned char* decoded = stbi_load_from_memory(
        reinterpret_cast<const unsigned char*>(blob_data),
        static_cast<int>(blob_len), &src_w, &src_h, &comp, 4);
    hb_blob_destroy(png_blob);
    if (!decoded || src_w <= 0 || src_h <= 0) {
        if (decoded) stbi_image_free(decoded);
        return false;
    }

    const uint32_t target_h = static_cast<uint32_t>(std::clamp(std::lround(px_size), 4L, 256L));
    const uint32_t target_w = std::max<uint32_t>(
        1u, static_cast<uint32_t>(std::lround(static_cast<double>(target_h) * src_w / src_h)));

    out.width = target_w;
    out.height = target_h;
    out.bearing_x = 0;
    out.bearing_y = static_cast<int32_t>(std::lround(target_h * 0.85f));
    out.advance_x = advance_x;
    out.is_rgba = true;
    out.actual_px_size = target_h;
    out.pixels.resize(static_cast<size_t>(target_w) * target_h * 4u);

    // Bilinear downsample to target_w x target_h
    for (uint32_t y = 0; y < target_h; ++y) {
        const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(src_h) / static_cast<float>(target_h) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, src_h - 1);
        const int y1 = std::clamp(y0 + 1, 0, src_h - 1);
        const float wy = std::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);
        for (uint32_t x = 0; x < target_w; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(src_w) / static_cast<float>(target_w) - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, src_w - 1);
            const int x1 = std::clamp(x0 + 1, 0, src_w - 1);
            const float wx = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);

            const unsigned char* p00 = decoded + (y0 * src_w + x0) * 4;
            const unsigned char* p10 = decoded + (y0 * src_w + x1) * 4;
            const unsigned char* p01 = decoded + (y1 * src_w + x0) * 4;
            const unsigned char* p11 = decoded + (y1 * src_w + x1) * 4;
            uint8_t* dst = out.pixels.data() + (y * target_w + x) * 4u;
            for (int c = 0; c < 4; ++c) {
                const float top = p00[c] * (1.0f - wx) + p10[c] * wx;
                const float bot = p01[c] * (1.0f - wx) + p11[c] * wx;
                dst[c] = static_cast<uint8_t>(std::clamp(std::lround(top * (1.0f - wy) + bot * wy), 0L, 255L));
            }
        }
    }

    stbi_image_free(decoded);
    return true;
}

bool tryRasterizeColrV0(hb_font_t* font,
                        uint32_t glyph_id,
                        float scale,
                        uint32_t clamped_px,
                        float advance_x,
                        RasterizedGlyphBitmap& out) {
    hb_face_t* face = hb_font_get_face(font);
    if (!face || !hb_ot_color_has_layers(face)) return false;

    const unsigned int layer_count = hb_ot_color_glyph_get_layers(face, glyph_id, 0, nullptr, nullptr);
    if (layer_count == 0u) return false;

    std::vector<hb_ot_color_layer_t> layers(layer_count);
    unsigned int fetched = layer_count;
    hb_ot_color_glyph_get_layers(face, glyph_id, 0, &fetched, layers.data());
    if (fetched == 0u) return false;

    std::vector<hb_color_t> palette;
    if (hb_ot_color_has_palettes(face)) {
        const unsigned int color_count = hb_ot_color_palette_get_colors(face, 0, 0, nullptr, nullptr);
        palette.resize(color_count);
        unsigned int p_fetched = color_count;
        hb_ot_color_palette_get_colors(face, 0, 0, &p_fetched, palette.data());
    }

    struct LayerOutlines {
        OutlineCollector col;
        uint8_t r = 255, g = 255, b = 255, a = 255;
    };
    std::vector<LayerOutlines> built(fetched);
    float min_x = 0.0f, min_y = 0.0f, max_x = 0.0f, max_y = 0.0f;
    bool any = false;
    hb_draw_funcs_t* dfuncs = getDrawFuncs();

    for (unsigned int i = 0; i < fetched; ++i) {
        DrawCtx dctx{&built[i].col, scale};
        hb_font_draw_glyph(font, layers[i].glyph, dfuncs, &dctx);
        computeEdgesBounds(built[i].col.edges, min_x, min_y, max_x, max_y, any);
        const uint32_t ci = layers[i].color_index;
        if (ci != 0xFFFFu && ci < palette.size()) {
            const hb_color_t c = palette[ci];
            built[i].r = hb_color_get_red(c);
            built[i].g = hb_color_get_green(c);
            built[i].b = hb_color_get_blue(c);
            built[i].a = hb_color_get_alpha(c);
        }
    }
    if (!any) return false;

    const int32_t ix0 = static_cast<int32_t>(std::floor(min_x)) - 1;
    const int32_t iy0 = static_cast<int32_t>(std::floor(min_y)) - 1;
    const int32_t ix1 = static_cast<int32_t>(std::ceil(max_x)) + 1;
    const int32_t iy1 = static_cast<int32_t>(std::ceil(max_y)) + 1;
    const uint32_t w = static_cast<uint32_t>(std::clamp(ix1 - ix0, 1, 512));
    const uint32_t h = static_cast<uint32_t>(std::clamp(iy1 - iy0, 1, 512));

    out.width = w;
    out.height = h;
    out.bearing_x = ix0;
    out.bearing_y = -iy0;
    out.advance_x = advance_x;
    out.is_rgba = true;
    out.actual_px_size = clamped_px;
    out.pixels.assign(static_cast<size_t>(w) * h * 4u, 0u);

    std::vector<uint8_t> mask;
    for (const auto& layer : built) {
        if (layer.col.edges.empty()) continue;
        rasterizeEdgesToAlpha(layer.col.edges, ix0, iy0, w, h, mask);
        const float sr = static_cast<float>(layer.r) / 255.0f;
        const float sg = static_cast<float>(layer.g) / 255.0f;
        const float sb = static_cast<float>(layer.b) / 255.0f;
        const float sa_base = static_cast<float>(layer.a) / 255.0f;

        for (size_t px = 0; px < mask.size(); ++px) {
            if (mask[px] == 0u) continue;
            const float sa = sa_base * (static_cast<float>(mask[px]) / 255.0f);
            uint8_t* dst = out.pixels.data() + px * 4u;
            const float da = static_cast<float>(dst[3]) / 255.0f;
            const float out_a = sa + da * (1.0f - sa);
            if (out_a > 1e-5f) {
                const float dr = static_cast<float>(dst[0]) / 255.0f;
                const float dg = static_cast<float>(dst[1]) / 255.0f;
                const float db = static_cast<float>(dst[2]) / 255.0f;
                const float out_r = (sr * sa + dr * da * (1.0f - sa)) / out_a;
                const float out_g = (sg * sa + dg * da * (1.0f - sa)) / out_a;
                const float out_b = (sb * sa + db * da * (1.0f - sa)) / out_a;
                dst[0] = static_cast<uint8_t>(std::clamp(std::lround(out_r * 255.0f), 0L, 255L));
                dst[1] = static_cast<uint8_t>(std::clamp(std::lround(out_g * 255.0f), 0L, 255L));
                dst[2] = static_cast<uint8_t>(std::clamp(std::lround(out_b * 255.0f), 0L, 255L));
                dst[3] = static_cast<uint8_t>(std::clamp(std::lround(out_a * 255.0f), 0L, 255L));
            }
        }
    }
    return true;
}

} // namespace

bool rasterizeGlyphWithHarfBuzz(hb_font_t* font,
                                uint32_t glyph_id,
                                float px_size,
                                RasterizedGlyphBitmap& out_bitmap) {
    out_bitmap = {};
    if (!font) return false;

    const float clamped_f = std::clamp(px_size, 4.0f, 256.0f);
    const uint32_t clamped_px = static_cast<uint32_t>(std::lround(clamped_f));

    int x_scale = 0, y_scale = 0;
    hb_font_get_scale(font, &x_scale, &y_scale);
    hb_face_t* face = hb_font_get_face(font);
    const uint32_t upem = face ? hb_face_get_upem(face) : 1000u;
    const float font_units = (x_scale > 0) ? static_cast<float>(x_scale) : static_cast<float>(upem > 0u ? upem : 1000u);
    const float scale = clamped_f / font_units;
    const float adv_x = static_cast<float>(hb_font_get_glyph_h_advance(font, glyph_id)) * scale;

    // 1. Try COLRv0 multi-layer color glyph
    if (tryRasterizeColrV0(font, glyph_id, scale, clamped_px, adv_x, out_bitmap)) {
        return true;
    }

    // 2. Try CBDT/CBLC embedded PNG color emoji
    if (tryRasterizeCbdtPng(font, glyph_id, clamped_f, adv_x, out_bitmap)) {
        return true;
    }

    // 3. Vector outline rasterization via HarfBuzz hb_font_draw_glyph
    OutlineCollector col;
    DrawCtx dctx{&col, scale};
    hb_font_draw_glyph(font, glyph_id, getDrawFuncs(), &dctx);
    if (col.edges.empty()) {
        // Space or invisible glyph: valid empty bitmap with advance
        out_bitmap.advance_x = adv_x;
        out_bitmap.actual_px_size = clamped_px;
        return true;
    }

    float min_x = 0.0f, min_y = 0.0f, max_x = 0.0f, max_y = 0.0f;
    bool any = false;
    computeEdgesBounds(col.edges, min_x, min_y, max_x, max_y, any);
    if (!any) {
        out_bitmap.advance_x = adv_x;
        out_bitmap.actual_px_size = clamped_px;
        return true;
    }

    const int32_t ix0 = static_cast<int32_t>(std::floor(min_x)) - 1;
    const int32_t iy0 = static_cast<int32_t>(std::floor(min_y)) - 1;
    const int32_t ix1 = static_cast<int32_t>(std::ceil(max_x)) + 1;
    const int32_t iy1 = static_cast<int32_t>(std::ceil(max_y)) + 1;
    const uint32_t w = static_cast<uint32_t>(std::clamp(ix1 - ix0, 1, 512));
    const uint32_t h = static_cast<uint32_t>(std::clamp(iy1 - iy0, 1, 512));

    out_bitmap.width = w;
    out_bitmap.height = h;
    out_bitmap.bearing_x = ix0;
    out_bitmap.bearing_y = -iy0;
    out_bitmap.advance_x = adv_x;
    out_bitmap.is_rgba = false;
    out_bitmap.actual_px_size = clamped_px;
    rasterizeEdgesToAlpha(col.edges, ix0, iy0, w, h, out_bitmap.pixels);
    return true;
}

} // namespace dong::render
