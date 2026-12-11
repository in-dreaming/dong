#include "script_host_overlay.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "../render/overlay_draw.hpp"
#include "script_host_scene.hpp"

namespace dong::script {

ScriptHostOverlay::ScriptHostOverlay(dong::render::OverlayDraw* overlay)
    : overlay_(overlay) {}

void ScriptHostOverlay::clearOverlay() {
    if (overlay_) {
        overlay_->clear();
    }
}

void ScriptHostOverlay::drawRectFast(float x, float y, float w, float h, float radius,
                                     uint32_t rgba, float stroke_width) {
    if (!overlay_) {
        return;
    }
    const render::Color color = unpackRgbaColor(rgba);
    if (radius > 0.01f || stroke_width > 0.01f) {
        overlay_->addRoundedRect({x, y, w, h}, color, radius, stroke_width);
    } else {
        overlay_->addRect({x, y, w, h}, color);
    }
}

void ScriptHostOverlay::drawCircleFast(float cx, float cy, float r, uint32_t rgba,
                                       float stroke_width) {
    if (!overlay_) {
        return;
    }
    overlay_->addCircle(cx, cy, r, unpackRgbaColor(rgba), stroke_width);
}

void ScriptHostOverlay::renderTextFast(float x, float y, float font_size, uint32_t rgba,
                                       std::string_view text,
                                       std::string_view font_family,
                                       std::string_view font_weight,
                                       std::string_view font_style) {
    if (!overlay_ || text.empty()) {
        return;
    }
    if (font_size <= 0.0f) {
        font_size = 16.0f;
    }

    render::TextShapeRequest req;
    req.text.assign(text.data(), text.size());
    req.font_family.assign(font_family.data(), font_family.size());
    req.font_weight.assign(font_weight.data(), font_weight.size());
    req.font_style.assign(font_style.data(), font_style.size());
    req.font_size = font_size;

    render::ShapedText shaped;
    if (!shaper_.shape(req, shaped) || shaped.glyphs.empty()) {
        return;
    }

    render::DrawGlyphRunData run;
    run.color = unpackRgbaColor(rgba);
    run.font_size = font_size;
    run.font_family = std::move(req.font_family);
    run.font_weight = std::move(req.font_weight);
    run.font_style = std::move(req.font_style);
    run.font_paths = shaped.font_paths;
    run.font_path = shaped.font_path;
    run.units_per_em = shaped.units_per_em;
    run.scale_to_pixels = shaped.scale_to_pixels;

    const float ascent = shaped.ascent_units * shaped.scale_to_pixels;
    const float baseline_y = y + ascent;
    const float inv_scale = run.scale_to_pixels > 0.0f ? (1.0f / run.scale_to_pixels) : 1.0f;
    const float origin_x_units = x * inv_scale;
    const float origin_y_units = baseline_y * inv_scale;

    run.glyphs.reserve(shaped.glyphs.size());
    for (const auto& sg : shaped.glyphs) {
        render::GlyphInstance gi;
        gi.glyph_id = sg.glyph_id;
        gi.pen_x_units = sg.pen_x_units + origin_x_units;
        gi.pen_y_units = sg.pen_y_units + origin_y_units;
        gi.font_path_index = sg.font_path_index;
        gi.units_per_em = sg.units_per_em;
        run.glyphs.push_back(gi);
    }

    const float text_width = shaped.width_units * shaped.scale_to_pixels;
    const float text_height = ascent + std::abs(shaped.descent_units * shaped.scale_to_pixels);
    run.rect = {x, y, text_width, text_height};
    overlay_->addGlyphRun(std::move(run));
}

OverlayTextMetrics ScriptHostOverlay::measureTextFast(std::string_view text,
                                                      float font_size,
                                                      float max_width,
                                                      std::string_view font_family,
                                                      std::string_view font_weight,
                                                      std::string_view font_style) {
    OverlayTextMetrics result;
    if (text.empty()) {
        return result;
    }
    if (font_size <= 0.0f) {
        font_size = 16.0f;
    }

    if (max_width <= 0.0f) {
        render::TextShapeRequest req;
        req.text.assign(text.data(), text.size());
        req.font_family.assign(font_family.data(), font_family.size());
        req.font_weight.assign(font_weight.data(), font_weight.size());
        req.font_style.assign(font_style.data(), font_style.size());
        req.font_size = font_size;

        render::ShapedText shaped;
        if (shaper_.shape(req, shaped)) {
            result.width = shaped.width_units * shaped.scale_to_pixels;
            const float h_bounds = (shaped.ascent_units + std::abs(shaped.descent_units)) * shaped.scale_to_pixels;
            const float h_line = shaped.line_height_units * shaped.scale_to_pixels;
            result.height = std::max(h_bounds, h_line);
            if (result.height <= 0.0f) {
                result.height = font_size;
            }
        }
        return result;
    }

    const std::string text_str(text);
    const std::string fam_str(font_family);
    const std::string wgt_str(font_weight);
    const std::string sty_str(font_style);
    auto prepared = layout_core_.prepare(text_str, fam_str, wgt_str, sty_str, font_size, 0.0f);
    render::TextCursor cursor{};
    float max_line_w = 0.0f;
    int line_count = 0;
    while (!cursor.at_end(prepared)) {
        render::LayoutLine line;
        if (!layout_core_.layoutNextLine(prepared, cursor, max_width, line)) {
            break;
        }
        max_line_w = std::max(max_line_w, line.width);
        ++line_count;
    }
    result.width = max_line_w;
    result.height = static_cast<float>(line_count) * prepared.line_height_px;
    return result;
}

} // namespace dong::script
