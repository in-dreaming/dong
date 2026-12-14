// SPDX-License-Identifier: MIT
#include "dong_drawlist_renderer.hpp"

#include "dong_filesystem_bridge.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/text_server.hpp>
#include <godot_cpp/classes/text_server_manager.hpp>
#include <godot_cpp/classes/theme_db.hpp>
#include <godot_cpp/variant/color.hpp>
#include <godot_cpp/variant/packed_color_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/rect2.hpp>
#include <godot_cpp/variant/transform2d.hpp>
#include <godot_cpp/variant/vector2.hpp>

namespace dong::godot_ext {

namespace {

constexpr const char* kRoundedRectShaderCode = R"GD(
shader_type canvas_item;
uniform vec2 box_size = vec2(100.0, 40.0);
uniform float corner_radius = 4.0;
uniform float stroke_width = 0.0;

void fragment() {
    vec2 half_size = max(box_size * 0.5, vec2(0.001));
    vec2 p = (UV - 0.5) * box_size;
    float r = clamp(corner_radius, 0.0, min(half_size.x, half_size.y));
    vec2 q = abs(p) - (half_size - vec2(r));
    float dist = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
    float aa = max(fwidth(dist), 0.75);
    float outer_alpha = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
    float alpha = outer_alpha;
    if (stroke_width > 0.0) {
        float inner_alpha = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist + stroke_width);
        alpha = clamp(outer_alpha - inner_alpha, 0.0, 1.0);
    }
    COLOR = vec4(COLOR.rgb, COLOR.a * alpha);
}
)GD";

constexpr const char* kShadowShaderCode = R"GD(
shader_type canvas_item;
uniform vec2 box_size = vec2(100.0, 40.0);
uniform float corner_radius = 4.0;
uniform float blur_radius = 8.0;

void fragment() {
    float pad = max(blur_radius * 2.0, 1.0);
    vec2 total_size = box_size + vec2(pad * 2.0);
    vec2 p = (UV - 0.5) * total_size;
    vec2 half_size = max(box_size * 0.5, vec2(0.001));
    float r = clamp(corner_radius, 0.0, min(half_size.x, half_size.y));
    vec2 q = abs(p) - (half_size - vec2(r));
    float dist = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
    float sigma = max(blur_radius * 0.6, 0.5);
    float alpha = 1.0 - smoothstep(-sigma, sigma * 2.0, dist);
    COLOR = vec4(COLOR.rgb, COLOR.a * alpha);
}
)GD";

inline godot::Color to_godot_color(const dong_color_t& c) {
    // DongDrawList colors are straight (non-premultiplied) RGBA floats in [0, 1].
    return godot::Color(
        std::clamp(c.r, 0.0f, 1.0f),
        std::clamp(c.g, 0.0f, 1.0f),
        std::clamp(c.b, 0.0f, 1.0f),
        std::clamp(c.a, 0.0f, 1.0f));
}

inline godot::Rect2 to_godot_rect(const dong_rect_t& r, float inv_scale) {
    return godot::Rect2(
        r.x * inv_scale,
        r.y * inv_scale,
        std::max(0.0f, r.width * inv_scale),
        std::max(0.0f, r.height * inv_scale));
}

godot::Color sample_gradient_stops(const dong_draw_gradient_stop_t* stops, uint32_t count, float t) {
    if (!stops || count == 0u) return godot::Color(0.0f, 0.0f, 0.0f, 0.0f);
    if (count == 1u || t <= stops[0].position) return to_godot_color(stops[0].color);
    if (t >= stops[count - 1u].position) return to_godot_color(stops[count - 1u].color);
    for (uint32_t i = 0u; i + 1u < count; ++i) {
        const float p0 = stops[i].position;
        const float p1 = stops[i + 1u].position;
        if (t >= p0 && t <= p1) {
            const float span = std::max(1e-5f, p1 - p0);
            const float f = std::clamp((t - p0) / span, 0.0f, 1.0f);
            return to_godot_color(stops[i].color).lerp(to_godot_color(stops[i + 1u].color), f);
        }
    }
    return to_godot_color(stops[count - 1u].color);
}

bool decode_image_bytes(const godot::PackedByteArray& bytes, godot::Ref<godot::Image>& out_img) {
    if (bytes.size() < 4) return false;
    godot::Ref<godot::Image> img;
    img.instantiate();

    const uint8_t* p = bytes.ptr();
    godot::Error err = godot::ERR_UNAVAILABLE;
    if (p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G') {
        err = img->load_png_from_buffer(bytes);
    } else if (p[0] == 0xFF && p[1] == 0xD8) {
        err = img->load_jpg_from_buffer(bytes);
    } else if (bytes.size() >= 12 && p[0] == 'R' && p[1] == 'I' && p[2] == 'F' && p[3] == 'F' &&
               p[8] == 'W' && p[9] == 'E' && p[10] == 'B' && p[11] == 'P') {
        err = img->load_webp_from_buffer(bytes);
    } else if (p[0] == 'B' && p[1] == 'M') {
        err = img->load_bmp_from_buffer(bytes);
    } else {
        err = img->load_png_from_buffer(bytes);
        if (err != godot::OK) err = img->load_jpg_from_buffer(bytes);
        if (err != godot::OK) err = img->load_webp_from_buffer(bytes);
    }

    if (err != godot::OK || img->is_empty()) {
        return false;
    }
    out_img = img;
    return true;
}

} // namespace

DongDrawListRenderer::~DongDrawListRenderer() {
    clear();
}

void DongDrawListRenderer::clear() {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (rs) {
        for (const godot::RID& rid : child_item_pool_) {
            if (rid.is_valid()) {
                rs->free_rid(rid);
            }
        }
    }
    child_item_pool_.clear();
    child_pool_cursor_ = 0u;
    texture_cache_.clear();
    font_cache_.clear();
    frame_materials_.clear();
    rounded_rect_shader_.unref();
    shadow_shader_.unref();
    fallback_font_.unref();
    last_command_count_ = 0u;
}

void DongDrawListRenderer::ensure_shaders() {
    if (!rounded_rect_shader_.is_valid()) {
        rounded_rect_shader_.instantiate();
        rounded_rect_shader_->set_code(kRoundedRectShaderCode);
    }
    if (!shadow_shader_.is_valid()) {
        shadow_shader_.instantiate();
        shadow_shader_->set_code(kShadowShaderCode);
    }
    if (!fallback_font_.is_valid()) {
        godot::ThemeDB* theme_db = godot::ThemeDB::get_singleton();
        if (theme_db) {
            fallback_font_ = theme_db->get_fallback_font();
        }
    }
}

godot::RID DongDrawListRenderer::acquire_child_canvas_item(godot::RID parent_rid) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return godot::RID();

    godot::RID rid;
    if (child_pool_cursor_ < child_item_pool_.size()) {
        rid = child_item_pool_[child_pool_cursor_];
        rs->canvas_item_clear(rid);
    } else {
        rid = rs->canvas_item_create();
        child_item_pool_.push_back(rid);
    }
    ++child_pool_cursor_;

    rs->canvas_item_set_parent(rid, parent_rid);
    rs->canvas_item_set_draw_index(rid, static_cast<int32_t>(child_pool_cursor_));
    rs->canvas_item_set_visible(rid, true);
    rs->canvas_item_set_clip(rid, false);
    rs->canvas_item_set_custom_rect(rid, false);
    rs->canvas_item_set_transform(rid, godot::Transform2D());
    rs->canvas_item_set_modulate(rid, godot::Color(1.0f, 1.0f, 1.0f, 1.0f));
    rs->canvas_item_set_material(rid, godot::RID());
    return rid;
}

godot::RID DongDrawListRenderer::ensure_leaf(LayerFrame& frame) {
    if (!frame.leaf.is_valid()) {
        frame.leaf = acquire_child_canvas_item(frame.container);
    }
    return frame.leaf;
}

godot::RID DongDrawListRenderer::acquire_ordered_child(LayerFrame& frame) {
    // Break the active leaf batch so any subsequent direct primitives render AFTER this child.
    frame.leaf = godot::RID();
    return acquire_child_canvas_item(frame.container);
}

void DongDrawListRenderer::release_unused_child_items(size_t used_count) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    for (size_t i = used_count; i < child_item_pool_.size(); ++i) {
        if (child_item_pool_[i].is_valid()) {
            rs->canvas_item_clear(child_item_pool_[i]);
            rs->canvas_item_set_visible(child_item_pool_[i], false);
        }
    }
}

godot::Ref<godot::ImageTexture> DongDrawListRenderer::resolve_texture(
    dong_engine_t* engine,
    uint32_t image_id
) {
    if (!engine || image_id == 0u) return godot::Ref<godot::ImageTexture>();

    dong_drawlist_texture_info_t info{};
    if (!dong_engine_get_drawlist_texture_info(engine, image_id, &info)) {
        return godot::Ref<godot::ImageTexture>();
    }
    const std::string src_path = info.source_path ? info.source_path : "";

    auto it = texture_cache_.find(image_id);
    if (it != texture_cache_.end() && it->second.texture.is_valid() &&
        it->second.source_path == src_path) {
        return it->second.texture;
    }

    if (src_path.empty()) {
        return godot::Ref<godot::ImageTexture>();
    }

    const godot::String gpath = DongFileSystemBridge::normalize_godot_path(src_path.c_str());
    godot::PackedByteArray raw;
    if (!DongFileSystemBridge::read_file_bytes(gpath, raw)) {
        return godot::Ref<godot::ImageTexture>();
    }

    godot::Ref<godot::Image> img;
    if (!decode_image_bytes(raw, img)) {
        return godot::Ref<godot::ImageTexture>();
    }

    godot::Ref<godot::ImageTexture> tex = godot::ImageTexture::create_from_image(img);
    if (!tex.is_valid()) {
        return godot::Ref<godot::ImageTexture>();
    }

    CachedTexture entry{};
    entry.width = static_cast<uint32_t>(img->get_width());
    entry.height = static_cast<uint32_t>(img->get_height());
    entry.source_path = src_path;
    entry.texture = tex;
    texture_cache_[image_id] = entry;
    return tex;
}

godot::RID DongDrawListRenderer::resolve_font_rid(dong_engine_t* engine, uint32_t font_id) {
    if (!engine || font_id == 0u) {
        return godot::RID();
    }
    const char* raw_path = dong_engine_get_drawlist_font_path(engine, font_id);
    if (!raw_path || !raw_path[0]) {
        return godot::RID();
    }
    const std::string key(raw_path);
    auto it = font_cache_.find(key);
    if (it == font_cache_.end()) {
        godot::Ref<godot::FontFile> font_file;
        const godot::String gpath = DongFileSystemBridge::normalize_godot_path(raw_path);
        godot::PackedByteArray raw_bytes;
        if (DongFileSystemBridge::read_file_bytes(gpath, raw_bytes) && !raw_bytes.is_empty()) {
            font_file.instantiate();
            font_file->set_data(raw_bytes);
        }
        it = font_cache_.emplace(key, font_file).first;
    }
    if (!it->second.is_valid()) {
        return godot::RID();
    }
    const godot::TypedArray<godot::RID> rids = it->second->get_rids();
    if (rids.is_empty()) {
        return godot::RID();
    }
    return rids[0];
}

void DongDrawListRenderer::draw_rounded_rect(
    LayerFrame& frame,
    const dong_draw_cmd_t& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 rect = to_godot_rect(cmd.rect, inv_scale);
    if (rect.size.x <= 0.0f || rect.size.y <= 0.0f) return;

    const godot::Color color = to_godot_color(cmd.color);
    const float radius = cmd.radius * inv_scale;
    const float stroke = cmd.stroke_width * inv_scale;
    if (radius <= 0.25f && stroke <= 0.0f) {
        rs->canvas_item_add_rect(ensure_leaf(frame), rect, color);
        return;
    }

    ensure_shaders();
    godot::RID child = acquire_ordered_child(frame);
    godot::Ref<godot::ShaderMaterial> mat;
    mat.instantiate();
    mat->set_shader(rounded_rect_shader_);
    mat->set_shader_parameter("box_size", rect.size);
    mat->set_shader_parameter("corner_radius", radius);
    mat->set_shader_parameter("stroke_width", stroke);
    frame_materials_.push_back(mat);

    rs->canvas_item_set_material(child, mat->get_rid());
    rs->canvas_item_add_rect(child, rect, color);
}

void DongDrawListRenderer::draw_shadow(
    LayerFrame& frame,
    const dong_draw_cmd_t& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 base = to_godot_rect(cmd.rect, inv_scale);
    if (base.size.x <= 0.0f || base.size.y <= 0.0f) return;

    const float blur = std::max(0.5f, cmd.blur * inv_scale);
    const float pad = blur * 2.0f;
    const godot::Rect2 expanded(
        base.position.x - pad,
        base.position.y - pad,
        base.size.x + pad * 2.0f,
        base.size.y + pad * 2.0f);

    ensure_shaders();
    godot::RID child = acquire_ordered_child(frame);
    godot::Ref<godot::ShaderMaterial> mat;
    mat.instantiate();
    mat->set_shader(shadow_shader_);
    mat->set_shader_parameter("box_size", base.size);
    mat->set_shader_parameter("corner_radius", cmd.radius * inv_scale);
    mat->set_shader_parameter("blur_radius", blur);
    frame_materials_.push_back(mat);

    rs->canvas_item_set_material(child, mat->get_rid());
    rs->canvas_item_add_rect(child, expanded, to_godot_color(cmd.color));
}

void DongDrawListRenderer::draw_linear_gradient(
    LayerFrame& frame,
    const dong_draw_cmd_t& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    uint32_t stop_count = 0u;
    const dong_draw_gradient_stop_t* stops = dong_draw_cmd_get_gradient_stops(&cmd, &stop_count);
    const godot::Rect2 rect = to_godot_rect(cmd.rect, inv_scale);
    if (rect.size.x <= 0.0f || rect.size.y <= 0.0f) return;

    const float radius = cmd.radius * inv_scale;
    if (!stops || stop_count == 0u || stop_count == 1u) {
        dong_draw_cmd_t solid = cmd;
        if (stops && stop_count == 1u) {
            solid.color = stops[0].color;
        }
        solid.stroke_width = 0.0f;
        draw_rounded_rect(frame, solid, inv_scale);
        return;
    }

    // CSS linear-gradient angle convention: 0 deg = up (0, -1), 90 deg = right (1, 0), 180 deg = down (0, 1).
    const float rad = cmd.gradient_angle * (3.14159265358979323846f / 180.0f);
    const godot::Vector2 dir(std::sin(rad), -std::cos(rad));
    const godot::Vector2 center = rect.position + rect.size * 0.5f;
    const float half_proj =
        0.5f * (std::abs(dir.x) * rect.size.x + std::abs(dir.y) * rect.size.y);
    const float denom = std::max(1e-4f, half_proj * 2.0f);

    const uint32_t grid = std::clamp<uint32_t>(stop_count * 4u, 8u, 32u);
    godot::PackedVector2Array pts;
    godot::PackedVector2Array uvs;
    godot::PackedColorArray cols;
    godot::PackedInt32Array indices;
    const int64_t vert_count = static_cast<int64_t>((grid + 1u) * (grid + 1u));
    pts.resize(vert_count);
    uvs.resize(vert_count);
    cols.resize(vert_count);

    for (uint32_t iy = 0u; iy <= grid; ++iy) {
        const float fy = static_cast<float>(iy) / static_cast<float>(grid);
        for (uint32_t ix = 0u; ix <= grid; ++ix) {
            const float fx = static_cast<float>(ix) / static_cast<float>(grid);
            const godot::Vector2 p(rect.position.x + fx * rect.size.x,
                                   rect.position.y + fy * rect.size.y);
            const float proj = (p - center).dot(dir) + half_proj;
            const float t = std::clamp(proj / denom, 0.0f, 1.0f);
            const int64_t idx = static_cast<int64_t>(iy * (grid + 1u) + ix);
            pts.set(idx, p);
            uvs.set(idx, godot::Vector2(fx, fy));
            cols.set(idx, sample_gradient_stops(stops, stop_count, t));
        }
    }

    indices.resize(static_cast<int64_t>(grid * grid * 6u));
    int64_t wi = 0;
    for (uint32_t iy = 0u; iy < grid; ++iy) {
        for (uint32_t ix = 0u; ix < grid; ++ix) {
            const int32_t v00 = static_cast<int32_t>(iy * (grid + 1u) + ix);
            const int32_t v10 = v00 + 1;
            const int32_t v01 = v00 + static_cast<int32_t>(grid + 1u);
            const int32_t v11 = v01 + 1;
            indices.set(wi++, v00);
            indices.set(wi++, v10);
            indices.set(wi++, v11);
            indices.set(wi++, v00);
            indices.set(wi++, v11);
            indices.set(wi++, v01);
        }
    }

    godot::RID target;
    if (radius > 0.25f) {
        ensure_shaders();
        target = acquire_ordered_child(frame);
        godot::Ref<godot::ShaderMaterial> mat;
        mat.instantiate();
        mat->set_shader(rounded_rect_shader_);
        mat->set_shader_parameter("box_size", rect.size);
        mat->set_shader_parameter("corner_radius", radius);
        mat->set_shader_parameter("stroke_width", 0.0f);
        frame_materials_.push_back(mat);
        rs->canvas_item_set_material(target, mat->get_rid());
    } else {
        target = ensure_leaf(frame);
    }

    rs->canvas_item_add_triangle_array(target, indices, pts, cols, uvs);
}

void DongDrawListRenderer::draw_conic_gradient(
    LayerFrame& frame,
    const dong_draw_cmd_t& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    uint32_t stop_count = 0u;
    const dong_draw_gradient_stop_t* stops = dong_draw_cmd_get_gradient_stops(&cmd, &stop_count);
    const godot::Rect2 rect = to_godot_rect(cmd.rect, inv_scale);
    if (rect.size.x <= 0.0f || rect.size.y <= 0.0f) return;
    if (!stops || stop_count == 0u || stop_count == 1u) {
        dong_draw_cmd_t solid = cmd;
        if (stops && stop_count == 1u) {
            solid.color = stops[0].color;
        }
        solid.stroke_width = 0.0f;
        draw_rounded_rect(frame, solid, inv_scale);
        return;
    }

    // Clip conic fan to rect via an ordered child canvas item.
    godot::RID clipped = acquire_ordered_child(frame);
    rs->canvas_item_set_clip(clipped, true);
    rs->canvas_item_set_custom_rect(clipped, true, rect);

    const float radius = cmd.radius * inv_scale;
    if (radius > 0.25f) {
        ensure_shaders();
        godot::Ref<godot::ShaderMaterial> mat;
        mat.instantiate();
        mat->set_shader(rounded_rect_shader_);
        mat->set_shader_parameter("box_size", rect.size);
        mat->set_shader_parameter("corner_radius", radius);
        mat->set_shader_parameter("stroke_width", 0.0f);
        frame_materials_.push_back(mat);
        rs->canvas_item_set_material(clipped, mat->get_rid());
    }

    const godot::Vector2 center = rect.position + rect.size * 0.5f;
    const float rad_max = std::hypot(rect.size.x, rect.size.y);
    const uint32_t slices = 64u;
    const float start_rad = (cmd.gradient_angle - 90.0f) * (3.14159265358979323846f / 180.0f);
    const float inv_w = 1.0f / std::max(1e-4f, rect.size.x);
    const float inv_h = 1.0f / std::max(1e-4f, rect.size.y);

    // Use 3 distinct vertices per slice so the center apex carries each slice's own angular color.
    godot::PackedVector2Array pts;
    godot::PackedVector2Array uvs;
    godot::PackedColorArray cols;
    godot::PackedInt32Array indices;
    const int64_t vert_count = static_cast<int64_t>(slices * 3u);
    pts.resize(vert_count);
    uvs.resize(vert_count);
    cols.resize(vert_count);
    indices.resize(vert_count);

    for (uint32_t i = 0u; i < slices; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(slices);
        const float t1 = static_cast<float>(i + 1u) / static_cast<float>(slices);
        const float t_mid = 0.5f * (t0 + t1);
        const float a0 = start_rad + t0 * 6.28318530717958647692f;
        const float a1 = start_rad + t1 * 6.28318530717958647692f;

        const godot::Vector2 p1 = center + godot::Vector2(std::cos(a0), std::sin(a0)) * rad_max;
        const godot::Vector2 p2 = center + godot::Vector2(std::cos(a1), std::sin(a1)) * rad_max;

        const int64_t base = static_cast<int64_t>(i * 3u);
        pts.set(base + 0, center);
        pts.set(base + 1, p1);
        pts.set(base + 2, p2);

        uvs.set(base + 0, godot::Vector2(0.5f, 0.5f));
        uvs.set(base + 1, godot::Vector2((p1.x - rect.position.x) * inv_w, (p1.y - rect.position.y) * inv_h));
        uvs.set(base + 2, godot::Vector2((p2.x - rect.position.x) * inv_w, (p2.y - rect.position.y) * inv_h));

        cols.set(base + 0, sample_gradient_stops(stops, stop_count, t_mid));
        cols.set(base + 1, sample_gradient_stops(stops, stop_count, t0));
        cols.set(base + 2, sample_gradient_stops(stops, stop_count, t1));

        indices.set(base + 0, static_cast<int32_t>(base + 0));
        indices.set(base + 1, static_cast<int32_t>(base + 1));
        indices.set(base + 2, static_cast<int32_t>(base + 2));
    }

    rs->canvas_item_add_triangle_array(clipped, indices, pts, cols, uvs);
}

void DongDrawListRenderer::draw_image(
    LayerFrame& frame,
    dong_engine_t* engine,
    const dong_draw_cmd_t& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 dst = to_godot_rect(cmd.rect, inv_scale);
    if (dst.size.x <= 0.0f || dst.size.y <= 0.0f) return;

    godot::Ref<godot::ImageTexture> tex = resolve_texture(engine, cmd.image_id);
    if (!tex.is_valid()) {
        return;
    }

    const float tw = static_cast<float>(tex->get_width());
    const float th = static_cast<float>(tex->get_height());
    const float u0 = cmd.uv[0];
    const float v0 = cmd.uv[1];
    const float u1 = (cmd.uv[2] > cmd.uv[0]) ? cmd.uv[2] : 1.0f;
    const float v1 = (cmd.uv[3] > cmd.uv[1]) ? cmd.uv[3] : 1.0f;
    const godot::Rect2 src(u0 * tw, v0 * th, (u1 - u0) * tw, (v1 - v0) * th);
    godot::Color tint = (cmd.color.a > 0.0f) ? to_godot_color(cmd.color) : godot::Color(1.0f, 1.0f, 1.0f, 1.0f);
    tint.a *= std::clamp(cmd.opacity, 0.0f, 1.0f);
    rs->canvas_item_add_texture_rect_region(ensure_leaf(frame), dst, tex->get_rid(), src, tint);
}

void DongDrawListRenderer::draw_text(
    LayerFrame& frame,
    dong_engine_t* engine,
    const dong_draw_cmd_t& cmd,
    float inv_scale
) {
    uint32_t glyph_count = 0u;
    const dong_draw_glyph_t* glyphs = dong_draw_cmd_get_glyphs(&cmd, &glyph_count);
    if (!glyphs || glyph_count == 0u) return;

    ensure_shaders();
    godot::TextServerManager* tsm = godot::TextServerManager::get_singleton();
    if (!tsm) return;
    godot::Ref<godot::TextServer> ts = tsm->get_primary_interface();
    if (!ts.is_valid()) return;

    godot::RID fallback_rid;
    if (fallback_font_.is_valid()) {
        const godot::TypedArray<godot::RID> font_rids = fallback_font_->get_rids();
        if (!font_rids.is_empty()) {
            fallback_rid = font_rids[0];
        }
    }

    const bool has_metrics = cmd.text_font_size > 0.0f;
    const float raw_font_px = has_metrics
        ? cmd.text_font_size
        : std::max(8.0f, cmd.rect.height * 0.85f);
    const float font_px = std::max(1.0f, raw_font_px * inv_scale);
    const int64_t font_px_i = std::max<int64_t>(1, static_cast<int64_t>(std::round(font_px)));
    const godot::Color color = to_godot_color(cmd.color);
    const float base_x = (has_metrics ? cmd.text_baseline_x : cmd.rect.x) * inv_scale;
    const float base_y = (has_metrics ? cmd.text_baseline_y : (cmd.rect.y + cmd.rect.height * 0.8f)) * inv_scale;

    const godot::RID target = ensure_leaf(frame);
    uint32_t cached_font_id = UINT32_MAX;
    godot::RID cached_font_rid;

    for (uint32_t i = 0u; i < glyph_count; ++i) {
        const dong_draw_glyph_t& g = glyphs[i];
        if (g.font_path_index != cached_font_id) {
            cached_font_id = g.font_path_index;
            cached_font_rid = resolve_font_rid(engine, cached_font_id);
            if (!cached_font_rid.is_valid()) {
                cached_font_rid = fallback_rid;
            }
        }
        if (!cached_font_rid.is_valid()) continue;

        const float scale = (g.units_per_em > 0u)
            ? (font_px / static_cast<float>(g.units_per_em))
            : inv_scale;
        const godot::Vector2 pos(base_x + g.pen_x_units * scale, base_y + g.pen_y_units * scale);
        ts->font_draw_glyph(cached_font_rid, target, font_px_i, pos, static_cast<int32_t>(g.glyph_id), color);
    }
}

void DongDrawListRenderer::render(
    godot::RID root_canvas_item,
    dong_engine_t* engine,
    float inv_scale
) {
    last_command_count_ = 0u;
    child_pool_cursor_ = 0u;
    frame_materials_.clear();

    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs || !root_canvas_item.is_valid() || !engine) {
        release_unused_child_items(0u);
        return;
    }

    uint32_t cmd_count = 0u;
    const dong_draw_cmd_t* cmds = dong_drawlist_get_commands(engine, &cmd_count);
    last_command_count_ = cmd_count;
    if (!cmds || cmd_count == 0u) {
        release_unused_child_items(0u);
        return;
    }

    std::vector<LayerFrame> stack;
    stack.reserve(16u);
    stack.push_back(LayerFrame{root_canvas_item, godot::RID(), false});

    for (uint32_t i = 0u; i < cmd_count; ++i) {
        const dong_draw_cmd_t& cmd = cmds[i];
        LayerFrame& top = stack.back();

        switch (cmd.type) {
            case DONG_DRAW_CMD_RECT: {
                const godot::Rect2 rect = to_godot_rect(cmd.rect, inv_scale);
                if (rect.size.x > 0.0f && rect.size.y > 0.0f) {
                    rs->canvas_item_add_rect(ensure_leaf(top), rect, to_godot_color(cmd.color));
                }
                break;
            }
            case DONG_DRAW_CMD_ROUNDED_RECT:
                draw_rounded_rect(top, cmd, inv_scale);
                break;
            case DONG_DRAW_CMD_SHADOW:
                draw_shadow(top, cmd, inv_scale);
                break;
            case DONG_DRAW_CMD_GRADIENT:
                draw_linear_gradient(top, cmd, inv_scale);
                break;
            case DONG_DRAW_CMD_CONIC_GRADIENT:
                draw_conic_gradient(top, cmd, inv_scale);
                break;
            case DONG_DRAW_CMD_IMAGE:
                draw_image(top, engine, cmd, inv_scale);
                break;
            case DONG_DRAW_CMD_TEXT:
                draw_text(top, engine, cmd, inv_scale);
                break;
            case DONG_DRAW_CMD_CLIP_PUSH: {
                const godot::Rect2 clip_rect = to_godot_rect(cmd.rect, inv_scale);
                godot::RID child = acquire_ordered_child(top);
                rs->canvas_item_set_clip(child, true);
                rs->canvas_item_set_custom_rect(child, true, clip_rect);
                stack.push_back(LayerFrame{child, godot::RID(), true});
                break;
            }
            case DONG_DRAW_CMD_CLIP_POP:
                if (stack.size() > 1u && stack.back().is_clip) {
                    stack.pop_back();
                }
                break;
            case DONG_DRAW_CMD_LAYER_PUSH: {
                godot::RID child = acquire_ordered_child(top);
                const float op = std::clamp(cmd.opacity, 0.0f, 1.0f);
                rs->canvas_item_set_modulate(child, godot::Color(1.0f, 1.0f, 1.0f, op));
                stack.push_back(LayerFrame{child, godot::RID(), false});
                break;
            }
            case DONG_DRAW_CMD_LAYER_POP:
                if (stack.size() > 1u && !stack.back().is_clip) {
                    stack.pop_back();
                }
                break;
            case DONG_DRAW_CMD_HOST_VIEW:
            case DONG_DRAW_CMD_DECAL:
            case DONG_DRAW_CMD_WORLD_TEXT:
            case DONG_DRAW_CMD_WORLD_OVERLAY:
            default:
                break;
        }
    }

    release_unused_child_items(child_pool_cursor_);
}

} // namespace dong::godot_ext
