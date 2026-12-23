// SPDX-License-Identifier: MIT
#include "dong_drawlist_renderer.hpp"

#include "dong_filesystem_bridge.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/text_server.hpp>
#include <godot_cpp/classes/text_server_manager.hpp>
#include <godot_cpp/classes/theme_db.hpp>
#include <godot_cpp/variant/color.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/packed_color_array.hpp>
#include <godot_cpp/variant/packed_float32_array.hpp>
#include <godot_cpp/variant/rect2.hpp>
#include <godot_cpp/variant/transform2d.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/vector4.hpp>

namespace dong::godot_ext {

namespace {

constexpr int32_t kMaxShaderStops = 16;

constexpr const char* kRoundedRectShaderCode = R"GD(
shader_type canvas_item;
uniform vec2 box_origin = vec2(0.0, 0.0);
uniform vec2 box_size = vec2(100.0, 40.0);
uniform vec4 corner_radii = vec4(0.0, 0.0, 0.0, 0.0); // TL, TR, BR, BL
uniform int is_elliptical = 0;
uniform float stroke_width = 0.0;
uniform int border_style = 0; // 0=solid, 1=dashed, 2=dotted
uniform int clip_enabled = 0;
uniform vec4 clip_rect = vec4(0.0, 0.0, 0.0, 0.0); // x, y, w, h
uniform vec4 clip_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int clip_elliptical = 0;

float sd_round_box_ex(vec2 p, vec2 b, vec4 r, int elliptical) {
    float rad = (p.x > 0.0) ? ((p.y > 0.0) ? r.z : r.y)
                            : ((p.y > 0.0) ? r.w : r.x);
    rad = clamp(rad, 0.0, min(b.x, b.y));
    if (elliptical != 0 && rad > 0.001) {
        vec2 er = clamp(vec2(rad * (b.x / max(min(b.x, b.y), 0.001)),
                             rad * (b.y / max(min(b.x, b.y), 0.001))),
                        vec2(0.001), b);
        vec2 q = abs(p) - b + er;
        vec2 qe = max(q, vec2(0.0)) / er;
        float k0 = length(qe);
        float k1 = length(qe / er);
        return (k0 < 1e-5) ? min(max(q.x, q.y), 0.0) : (k0 * (k0 - 1.0) / max(k1, 1e-5));
    }
    vec2 q = abs(p) - b + vec2(rad);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rad;
}

float eval_clip_alpha(vec2 doc_pos) {
    if (clip_enabled == 0) return 1.0;
    vec2 cb = max(clip_rect.zw * 0.5, vec2(0.001));
    vec2 cp = doc_pos - (clip_rect.xy + cb);
    float cd = sd_round_box_ex(cp, cb, clip_radii, clip_elliptical);
    float caa = max(abs(dFdx(cd)) + abs(dFdy(cd)), 0.75);
    return 1.0 - smoothstep(-caa * 0.5, caa * 0.5, cd);
}

void fragment() {
    vec2 half_size = max(box_size * 0.5, vec2(0.001));
    vec2 p = (UV - 0.5) * box_size;
    float dist = sd_round_box_ex(p, half_size, corner_radii, is_elliptical);
    float aa = max(abs(dFdx(dist)) + abs(dFdy(dist)), 0.75);
    float outer_alpha = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
    float alpha = outer_alpha;
    if (stroke_width > 0.0) {
        float inner_alpha = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist + stroke_width);
        alpha = clamp(outer_alpha - inner_alpha, 0.0, 1.0);
        if (border_style == 1 || border_style == 2) {
            bool on_vertical = (abs(p.x) / max(half_size.x, 1.0)) > (abs(p.y) / max(half_size.y, 1.0));
            float along = on_vertical ? p.y : p.x;
            float across = on_vertical ? (abs(p.x) - (half_size.x - stroke_width * 0.5))
                                       : (abs(p.y) - (half_size.y - stroke_width * 0.5));
            if (border_style == 1) {
                float period = max(stroke_width * 4.0, 6.0);
                float phase = fract((along + 1000.0) / period);
                if (phase > 0.55) alpha = 0.0;
            } else {
                float period = max(stroke_width * 2.0, 3.0);
                float local_along = (fract((along + 1000.0) / period) - 0.5) * period;
                float dot_r = max(stroke_width * 0.5, 0.5);
                float d_dot = length(vec2(local_along, across)) - dot_r;
                alpha *= 1.0 - smoothstep(-0.75, 0.75, d_dot);
            }
        }
    }
    vec2 doc_pos = box_origin + UV * box_size;
    alpha *= eval_clip_alpha(doc_pos);
    COLOR = vec4(COLOR.rgb, COLOR.a * alpha);
}
)GD";

constexpr const char* kShadowShaderCode = R"GD(
shader_type canvas_item;
uniform vec2 box_origin = vec2(0.0, 0.0);
uniform vec2 box_size = vec2(100.0, 40.0);
uniform vec2 quad_origin = vec2(0.0, 0.0);
uniform vec2 quad_size = vec2(100.0, 40.0);
uniform vec4 corner_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int is_elliptical = 0;
uniform float blur_radius = 8.0;
uniform float spread_radius = 0.0;
uniform int is_inset = 0;
uniform int clip_enabled = 0;
uniform vec4 clip_rect = vec4(0.0, 0.0, 0.0, 0.0);
uniform vec4 clip_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int clip_elliptical = 0;

float sd_round_box_ex(vec2 p, vec2 b, vec4 r, int elliptical) {
    float rad = (p.x > 0.0) ? ((p.y > 0.0) ? r.z : r.y)
                            : ((p.y > 0.0) ? r.w : r.x);
    rad = clamp(rad, 0.0, min(b.x, b.y));
    if (elliptical != 0 && rad > 0.001) {
        vec2 er = clamp(vec2(rad * (b.x / max(min(b.x, b.y), 0.001)),
                             rad * (b.y / max(min(b.x, b.y), 0.001))),
                        vec2(0.001), b);
        vec2 q = abs(p) - b + er;
        vec2 qe = max(q, vec2(0.0)) / er;
        float k0 = length(qe);
        float k1 = length(qe / er);
        return (k0 < 1e-5) ? min(max(q.x, q.y), 0.0) : (k0 * (k0 - 1.0) / max(k1, 1e-5));
    }
    vec2 q = abs(p) - b + vec2(rad);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rad;
}

float eval_clip_alpha(vec2 doc_pos) {
    if (clip_enabled == 0) return 1.0;
    vec2 cb = max(clip_rect.zw * 0.5, vec2(0.001));
    vec2 cp = doc_pos - (clip_rect.xy + cb);
    float cd = sd_round_box_ex(cp, cb, clip_radii, clip_elliptical);
    float caa = max(abs(dFdx(cd)) + abs(dFdy(cd)), 0.75);
    return 1.0 - smoothstep(-caa * 0.5, caa * 0.5, cd);
}

void fragment() {
    vec2 doc_pos = quad_origin + UV * quad_size;
    vec2 half_size = max(box_size * 0.5, vec2(0.001));
    vec2 p = doc_pos - (box_origin + half_size);
    float dist = sd_round_box_ex(p, half_size, corner_radii, is_elliptical);
    float sigma = max(blur_radius * 0.6, 0.25);
    float alpha = 0.0;
    if (is_inset != 0) {
        float inside = 1.0 - smoothstep(-0.5, 0.5, dist);
        float inner_fade = smoothstep(-sigma * 2.0, 0.0, dist + spread_radius);
        alpha = inside * inner_fade;
    } else {
        alpha = 1.0 - smoothstep(-sigma, sigma * 2.0, dist);
    }
    alpha *= eval_clip_alpha(doc_pos);
    COLOR = vec4(COLOR.rgb, COLOR.a * alpha);
}
)GD";

constexpr const char* kGradientShaderCode = R"GD(
shader_type canvas_item;
uniform vec2 box_origin = vec2(0.0, 0.0);
uniform vec2 box_size = vec2(100.0, 40.0);
uniform vec4 corner_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int is_elliptical = 0;
uniform int grad_type = 0; // 0=linear, 1=radial, 2=conic
uniform int repeating = 0;
uniform float gradient_angle_rad = 0.0;
uniform vec2 grad_center = vec2(0.5, 0.5);
uniform vec2 grad_radii = vec2(0.5, 0.5);
uniform int stop_count = 2;
uniform vec4 stop_colors[16];
uniform float stop_positions[16];
uniform int clip_enabled = 0;
uniform vec4 clip_rect = vec4(0.0, 0.0, 0.0, 0.0);
uniform vec4 clip_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int clip_elliptical = 0;

float sd_round_box_ex(vec2 p, vec2 b, vec4 r, int elliptical) {
    float rad = (p.x > 0.0) ? ((p.y > 0.0) ? r.z : r.y)
                            : ((p.y > 0.0) ? r.w : r.x);
    rad = clamp(rad, 0.0, min(b.x, b.y));
    if (elliptical != 0 && rad > 0.001) {
        vec2 er = clamp(vec2(rad * (b.x / max(min(b.x, b.y), 0.001)),
                             rad * (b.y / max(min(b.x, b.y), 0.001))),
                        vec2(0.001), b);
        vec2 q = abs(p) - b + er;
        vec2 qe = max(q, vec2(0.0)) / er;
        float k0 = length(qe);
        float k1 = length(qe / er);
        return (k0 < 1e-5) ? min(max(q.x, q.y), 0.0) : (k0 * (k0 - 1.0) / max(k1, 1e-5));
    }
    vec2 q = abs(p) - b + vec2(rad);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rad;
}

float eval_clip_alpha(vec2 doc_pos) {
    if (clip_enabled == 0) return 1.0;
    vec2 cb = max(clip_rect.zw * 0.5, vec2(0.001));
    vec2 cp = doc_pos - (clip_rect.xy + cb);
    float cd = sd_round_box_ex(cp, cb, clip_radii, clip_elliptical);
    float caa = max(abs(dFdx(cd)) + abs(dFdy(cd)), 0.75);
    return 1.0 - smoothstep(-caa * 0.5, caa * 0.5, cd);
}

vec4 sample_stops(float t) {
    if (stop_count <= 0) return vec4(0.0);
    if (stop_count == 1) return stop_colors[0];
    int last_i = min(stop_count - 1, 15);
    float first_p = stop_positions[0];
    float last_p = stop_positions[last_i];
    if (repeating != 0) {
        float span = last_p - first_p;
        if (span > 1e-4) {
            float m = mod(t - first_p, span);
            if (m < 0.0) m += span;
            t = first_p + m;
        }
    }
    if (t <= first_p) return stop_colors[0];
    if (t >= last_p) return stop_colors[last_i];
    vec4 res = stop_colors[last_i];
    for (int i = 0; i < 15; ++i) {
        if (i >= last_i) break;
        float p0 = stop_positions[i];
        float p1 = stop_positions[i + 1];
        if (t >= p0 && t <= p1) {
            float f = clamp((t - p0) / max(p1 - p0, 1e-5), 0.0, 1.0);
            res = mix(stop_colors[i], stop_colors[i + 1], f);
            break;
        }
    }
    return res;
}

void fragment() {
    float t = 0.0;
    if (grad_type == 0) {
        vec2 dir = vec2(sin(gradient_angle_rad), -cos(gradient_angle_rad));
        float half_proj = 0.5 * (abs(dir.x) * box_size.x + abs(dir.y) * box_size.y);
        vec2 lp = (UV - 0.5) * box_size;
        t = (dot(lp, dir) + half_proj) / max(half_proj * 2.0, 1e-4);
    } else if (grad_type == 1) {
        vec2 d = (UV - grad_center) / max(grad_radii, vec2(1e-4));
        t = length(d);
    } else {
        vec2 d = UV - grad_center;
        float ang = atan(d.y, d.x) - (gradient_angle_rad - 1.57079632679);
        t = fract(ang / 6.28318530718);
    }
    vec4 grad = sample_stops(t);
    vec2 half_size = max(box_size * 0.5, vec2(0.001));
    vec2 p = (UV - 0.5) * box_size;
    float dist = sd_round_box_ex(p, half_size, corner_radii, is_elliptical);
    float aa = max(abs(dFdx(dist)) + abs(dFdy(dist)), 0.75);
    float mask = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
    vec2 doc_pos = box_origin + UV * box_size;
    mask *= eval_clip_alpha(doc_pos);
    COLOR = vec4(grad.rgb * COLOR.rgb, grad.a * COLOR.a * mask);
}
)GD";

constexpr const char* kImageShaderCode = R"GD(
shader_type canvas_item;
uniform vec2 box_origin = vec2(0.0, 0.0);
uniform vec2 box_size = vec2(100.0, 100.0);
uniform vec4 corner_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int is_elliptical = 0;
uniform vec4 uv_rect = vec4(0.0, 0.0, 1.0, 1.0);
uniform int clip_enabled = 0;
uniform vec4 clip_rect = vec4(0.0, 0.0, 0.0, 0.0);
uniform vec4 clip_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int clip_elliptical = 0;
uniform int has_color_matrix = 0;
uniform vec4 mtx_row0 = vec4(1.0, 0.0, 0.0, 0.0);
uniform vec4 mtx_row1 = vec4(0.0, 1.0, 0.0, 0.0);
uniform vec4 mtx_row2 = vec4(0.0, 0.0, 1.0, 0.0);
uniform vec4 mtx_offset = vec4(0.0, 0.0, 0.0, 1.0);

float sd_round_box_ex(vec2 p, vec2 b, vec4 r, int elliptical) {
    float rad = (p.x > 0.0) ? ((p.y > 0.0) ? r.z : r.y)
                            : ((p.y > 0.0) ? r.w : r.x);
    rad = clamp(rad, 0.0, min(b.x, b.y));
    if (elliptical != 0 && rad > 0.001) {
        vec2 er = clamp(vec2(rad * (b.x / max(min(b.x, b.y), 0.001)),
                             rad * (b.y / max(min(b.x, b.y), 0.001))),
                        vec2(0.001), b);
        vec2 q = abs(p) - b + er;
        vec2 qe = max(q, vec2(0.0)) / er;
        float k0 = length(qe);
        float k1 = length(qe / er);
        return (k0 < 1e-5) ? min(max(q.x, q.y), 0.0) : (k0 * (k0 - 1.0) / max(k1, 1e-5));
    }
    vec2 q = abs(p) - b + vec2(rad);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rad;
}

float eval_clip_alpha(vec2 doc_pos) {
    if (clip_enabled == 0) return 1.0;
    vec2 cb = max(clip_rect.zw * 0.5, vec2(0.001));
    vec2 cp = doc_pos - (clip_rect.xy + cb);
    float cd = sd_round_box_ex(cp, cb, clip_radii, clip_elliptical);
    float caa = max(abs(dFdx(cd)) + abs(dFdy(cd)), 0.75);
    return 1.0 - smoothstep(-caa * 0.5, caa * 0.5, cd);
}

void fragment() {
    vec2 sub_uv = mix(uv_rect.xy, uv_rect.zw, UV);
    vec4 texel = texture(TEXTURE, sub_uv);
    if (has_color_matrix != 0) {
        vec3 rgb = vec3(dot(texel, mtx_row0) + mtx_offset.x,
                        dot(texel, mtx_row1) + mtx_offset.y,
                        dot(texel, mtx_row2) + mtx_offset.z);
        texel.rgb = clamp(rgb, vec3(0.0), vec3(1.0));
        texel.a = clamp(texel.a * mtx_offset.w, 0.0, 1.0);
    }
    vec2 half_size = max(box_size * 0.5, vec2(0.001));
    vec2 p = (UV - 0.5) * box_size;
    float dist = sd_round_box_ex(p, half_size, corner_radii, is_elliptical);
    float aa = max(abs(dFdx(dist)) + abs(dFdy(dist)), 0.75);
    float mask = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
    vec2 doc_pos = box_origin + UV * box_size;
    mask *= eval_clip_alpha(doc_pos);
    COLOR = vec4(texel.rgb * COLOR.rgb, texel.a * COLOR.a * mask);
}
)GD";

constexpr const char* kBackdropFilterShaderCode = R"GD(
shader_type canvas_item;
uniform sampler2D screen_tex : hint_screen_texture, filter_linear_mipmap;
uniform vec2 box_origin = vec2(0.0, 0.0);
uniform vec2 box_size = vec2(100.0, 40.0);
uniform vec4 corner_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int is_elliptical = 0;
uniform float blur_radius = 8.0;
uniform float filter_opacity = 1.0;
uniform int clip_enabled = 0;
uniform vec4 clip_rect = vec4(0.0, 0.0, 0.0, 0.0);
uniform vec4 clip_radii = vec4(0.0, 0.0, 0.0, 0.0);
uniform int clip_elliptical = 0;

float sd_round_box_ex(vec2 p, vec2 b, vec4 r, int elliptical) {
    float rad = (p.x > 0.0) ? ((p.y > 0.0) ? r.z : r.y)
                            : ((p.y > 0.0) ? r.w : r.x);
    rad = clamp(rad, 0.0, min(b.x, b.y));
    if (elliptical != 0 && rad > 0.001) {
        vec2 er = clamp(vec2(rad * (b.x / max(min(b.x, b.y), 0.001)),
                             rad * (b.y / max(min(b.x, b.y), 0.001))),
                        vec2(0.001), b);
        vec2 q = abs(p) - b + er;
        vec2 qe = max(q, vec2(0.0)) / er;
        float k0 = length(qe);
        float k1 = length(qe / er);
        return (k0 < 1e-5) ? min(max(q.x, q.y), 0.0) : (k0 * (k0 - 1.0) / max(k1, 1e-5));
    }
    vec2 q = abs(p) - b + vec2(rad);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rad;
}

float eval_clip_alpha(vec2 doc_pos) {
    if (clip_enabled == 0) return 1.0;
    vec2 cb = max(clip_rect.zw * 0.5, vec2(0.001));
    vec2 cp = doc_pos - (clip_rect.xy + cb);
    float cd = sd_round_box_ex(cp, cb, clip_radii, clip_elliptical);
    float caa = max(abs(dFdx(cd)) + abs(dFdy(cd)), 0.75);
    return 1.0 - smoothstep(-caa * 0.5, caa * 0.5, cd);
}

void fragment() {
    vec2 half_size = max(box_size * 0.5, vec2(0.001));
    vec2 p = (UV - 0.5) * box_size;
    float dist = sd_round_box_ex(p, half_size, corner_radii, is_elliptical);
    float aa = max(abs(dFdx(dist)) + abs(dFdy(dist)), 0.75);
    float mask = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
    vec2 doc_pos = box_origin + UV * box_size;
    mask *= eval_clip_alpha(doc_pos);

    vec2 px = SCREEN_PIXEL_SIZE * max(blur_radius * 0.5, 0.0);
    vec3 bg = texture(screen_tex, SCREEN_UV).rgb * 0.25;
    bg += texture(screen_tex, SCREEN_UV + vec2(px.x, 0.0)).rgb * 0.125;
    bg += texture(screen_tex, SCREEN_UV - vec2(px.x, 0.0)).rgb * 0.125;
    bg += texture(screen_tex, SCREEN_UV + vec2(0.0, px.y)).rgb * 0.125;
    bg += texture(screen_tex, SCREEN_UV - vec2(0.0, px.y)).rgb * 0.125;
    bg += texture(screen_tex, SCREEN_UV + vec2(px.x, px.y) * 0.7071).rgb * 0.0625;
    bg += texture(screen_tex, SCREEN_UV + vec2(-px.x, px.y) * 0.7071).rgb * 0.0625;
    bg += texture(screen_tex, SCREEN_UV + vec2(px.x, -px.y) * 0.7071).rgb * 0.0625;
    bg += texture(screen_tex, SCREEN_UV + vec2(-px.x, -px.y) * 0.7071).rgb * 0.0625;
    vec3 out_rgb = mix(bg, COLOR.rgb, clamp(COLOR.a, 0.0, 1.0));
    COLOR = vec4(out_rgb, clamp(filter_opacity, 0.0, 1.0) * mask);
}
)GD";

inline godot::Color to_godot_color(const DongDrawColorV2& c) {
    return godot::Color(
        std::clamp(c.r, 0.0f, 1.0f),
        std::clamp(c.g, 0.0f, 1.0f),
        std::clamp(c.b, 0.0f, 1.0f),
        std::clamp(c.a, 0.0f, 1.0f));
}

inline godot::Rect2 to_godot_rect(const DongDrawRectV2& r, float inv_scale) {
    return godot::Rect2(
        r.x * inv_scale,
        r.y * inv_scale,
        std::max(0.0f, r.width * inv_scale),
        std::max(0.0f, r.height * inv_scale));
}

inline godot::Vector4 to_godot_radii(const float radii[4], float inv_scale) {
    return godot::Vector4(
        std::max(0.0f, radii[0] * inv_scale),
        std::max(0.0f, radii[1] * inv_scale),
        std::max(0.0f, radii[2] * inv_scale),
        std::max(0.0f, radii[3] * inv_scale));
}

inline float max_radius(const float radii[4], float inv_scale) {
    return std::max({radii[0], radii[1], radii[2], radii[3], 0.0f}) * inv_scale;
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
    clip_stack_.clear();
    texture_cache_.clear();
    video_textures_.clear();
    font_cache_.clear();
    raster_glyph_cache_.clear();
    raster_scratch_.clear();

    rounded_rect_mats_.clear();
    shadow_mats_.clear();
    gradient_mats_.clear();
    image_mats_.clear();
    backdrop_mats_.clear();
    rounded_rect_mat_cursor_ = 0u;
    shadow_mat_cursor_ = 0u;
    gradient_mat_cursor_ = 0u;
    image_mat_cursor_ = 0u;
    backdrop_mat_cursor_ = 0u;

    rounded_rect_shader_.unref();
    shadow_shader_.unref();
    gradient_shader_.unref();
    image_shader_.unref();
    backdrop_filter_shader_.unref();
    additive_material_.unref();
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
    if (!gradient_shader_.is_valid()) {
        gradient_shader_.instantiate();
        gradient_shader_->set_code(kGradientShaderCode);
    }
    if (!image_shader_.is_valid()) {
        image_shader_.instantiate();
        image_shader_->set_code(kImageShaderCode);
    }
    if (!backdrop_filter_shader_.is_valid()) {
        backdrop_filter_shader_.instantiate();
        backdrop_filter_shader_->set_code(kBackdropFilterShaderCode);
    }
    if (!additive_material_.is_valid()) {
        additive_material_.instantiate();
        additive_material_->set_blend_mode(godot::CanvasItemMaterial::BLEND_MODE_ADD);
    }
    if (!fallback_font_.is_valid()) {
        if (godot::ThemeDB* theme_db = godot::ThemeDB::get_singleton()) {
            fallback_font_ = theme_db->get_fallback_font();
        }
    }
}

godot::Ref<godot::ShaderMaterial> DongDrawListRenderer::acquire_material(
    std::vector<godot::Ref<godot::ShaderMaterial>>& pool,
    size_t& cursor,
    const godot::Ref<godot::Shader>& shader
) {
    if (cursor < pool.size() && pool[cursor].is_valid()) {
        return pool[cursor++];
    }
    godot::Ref<godot::ShaderMaterial> mat;
    mat.instantiate();
    mat->set_shader(shader);
    if (cursor < pool.size()) {
        pool[cursor] = mat;
    } else {
        pool.push_back(mat);
    }
    ++cursor;
    return mat;
}

const DongDrawListRenderer::ClipState* DongDrawListRenderer::active_rounded_clip() const noexcept {
    for (auto it = clip_stack_.rbegin(); it != clip_stack_.rend(); ++it) {
        if (it->has_radii) return &(*it);
    }
    return nullptr;
}

void DongDrawListRenderer::apply_clip_uniforms(const godot::Ref<godot::ShaderMaterial>& mat,
                                               const godot::Rect2& box_rect) const {
    mat->set_shader_parameter("box_origin", box_rect.position);
    mat->set_shader_parameter("box_size", box_rect.size);
    const ClipState* clip = active_rounded_clip();
    if (clip) {
        mat->set_shader_parameter("clip_enabled", 1);
        mat->set_shader_parameter("clip_rect", godot::Vector4(
            clip->rect.position.x, clip->rect.position.y, clip->rect.size.x, clip->rect.size.y));
        mat->set_shader_parameter("clip_radii", clip->radii);
        mat->set_shader_parameter("clip_elliptical", clip->elliptical ? 1 : 0);
    } else {
        mat->set_shader_parameter("clip_enabled", 0);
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
    rs->canvas_item_set_default_texture_filter(rid, godot::RenderingServer::CANVAS_ITEM_TEXTURE_FILTER_DEFAULT);
    return rid;
}

godot::RID DongDrawListRenderer::ensure_leaf(LayerFrame& frame) {
    if (!frame.leaf.is_valid()) {
        frame.leaf = acquire_child_canvas_item(frame.container);
    }
    return frame.leaf;
}

godot::RID DongDrawListRenderer::acquire_ordered_child(LayerFrame& frame) {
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
    DongHostContextV2* host_ctx,
    uint32_t image_id
) {
    if (!host_ctx || image_id == 0u) return godot::Ref<godot::ImageTexture>();

    DongDrawTextureInfoV2 info{};
    if (!dong_host_ctx_v2_get_texture_info(host_ctx, image_id, &info)) {
        return godot::Ref<godot::ImageTexture>();
    }
    const std::string src_path = info.source_path ? info.source_path : "";

    auto it = texture_cache_.find(image_id);
    if (it != texture_cache_.end() && it->second.texture.is_valid() &&
        it->second.source_path == src_path) {
        return it->second.texture;
    }

    godot::Ref<godot::Image> img;
    if (info.rgba_pixels != nullptr && info.width > 0u && info.height > 0u &&
        info.rgba_byte_len >= info.width * info.height * 4u) {
        godot::PackedByteArray pba;
        pba.resize(static_cast<int64_t>(info.width * info.height * 4u));
        std::memcpy(pba.ptrw(), info.rgba_pixels, static_cast<size_t>(pba.size()));
        img = godot::Image::create_from_data(
            static_cast<int32_t>(info.width),
            static_cast<int32_t>(info.height),
            false,
            godot::Image::FORMAT_RGBA8,
            pba);
    } else if (!src_path.empty()) {
        const godot::String gpath = DongFileSystemBridge::normalize_godot_path(src_path.c_str());
        godot::PackedByteArray raw;
        if (DongFileSystemBridge::read_file_bytes(gpath, raw)) {
            (void)decode_image_bytes(raw, img);
        }
    }

    if (!img.is_valid() || img->is_empty()) {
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
    dong_host_ctx_v2_set_external_image_dimensions(host_ctx, image_id, entry.width, entry.height);
    return tex;
}

godot::RID DongDrawListRenderer::resolve_font_rid(DongHostContextV2* host_ctx, uint32_t font_id) {
    if (!host_ctx || font_id == 0u) {
        return godot::RID();
    }
    const char* raw_path = dong_host_ctx_v2_get_font_path(host_ctx, font_id);
    if (!raw_path || !raw_path[0] || std::strncmp(raw_path, "memory://", 9) == 0 ||
        std::strncmp(raw_path, "host://", 7) == 0) {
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
    return rids.is_empty() ? godot::RID() : godot::RID(rids[0]);
}

const DongDrawListRenderer::CachedRasterGlyph* DongDrawListRenderer::resolve_raster_glyph(
    DongHostContextV2* host_ctx,
    uint32_t font_id,
    uint32_t glyph_id,
    uint32_t px_size_bucket
) {
    if (!host_ctx || font_id == 0u) return nullptr;
    const RasterGlyphKey key{font_id, glyph_id, px_size_bucket};
    auto it = raster_glyph_cache_.find(key);
    if (it != raster_glyph_cache_.end()) {
        return it->second.texture.is_valid() ? &it->second : nullptr;
    }

    DongGlyphBitmapInfoV2 info{};
    if (raster_scratch_.size() < 65536u) {
        raster_scratch_.resize(65536u);
    }
    DongBool ok = dong_host_ctx_v2_rasterize_glyph(
        host_ctx, font_id, glyph_id, static_cast<float>(px_size_bucket),
        raster_scratch_.data(), static_cast<uint32_t>(raster_scratch_.size()), &info);
    if (!ok && info.required_bytes > raster_scratch_.size()) {
        raster_scratch_.resize(info.required_bytes);
        ok = dong_host_ctx_v2_rasterize_glyph(
            host_ctx, font_id, glyph_id, static_cast<float>(px_size_bucket),
            raster_scratch_.data(), static_cast<uint32_t>(raster_scratch_.size()), &info);
    }

    CachedRasterGlyph entry{};
    if (ok && info.width > 0u && info.height > 0u) {
        godot::PackedByteArray rgba;
        rgba.resize(static_cast<int64_t>(info.width * info.height * 4u));
        uint8_t* dst = rgba.ptrw();
        if (info.is_rgba) {
            std::memcpy(dst, raster_scratch_.data(), static_cast<size_t>(rgba.size()));
            entry.is_rgba = true;
        } else {
            const uint32_t count = info.width * info.height;
            for (uint32_t i = 0u; i < count; ++i) {
                dst[i * 4u + 0u] = 255u;
                dst[i * 4u + 1u] = 255u;
                dst[i * 4u + 2u] = 255u;
                dst[i * 4u + 3u] = raster_scratch_[i];
            }
            entry.is_rgba = false;
        }
        godot::Ref<godot::Image> img = godot::Image::create_from_data(
            static_cast<int32_t>(info.width),
            static_cast<int32_t>(info.height),
            false,
            godot::Image::FORMAT_RGBA8,
            rgba);
        if (img.is_valid()) {
            entry.texture = godot::ImageTexture::create_from_image(img);
            entry.width = info.width;
            entry.height = info.height;
            entry.bearing_x = info.bearing_x;
            entry.bearing_y = info.bearing_y;
        }
    }

    auto inserted = raster_glyph_cache_.emplace(key, std::move(entry)).first;
    return inserted->second.texture.is_valid() ? &inserted->second : nullptr;
}

void DongDrawListRenderer::draw_solid_rect(
    LayerFrame& frame,
    const DongDrawCmdV2& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 rect = to_godot_rect(cmd.rect, inv_scale);
    if (rect.size.x <= 0.0f || rect.size.y <= 0.0f) return;

    const bool additive = (cmd.flags & DONG_DRAW_V2_FLAG_ADDITIVE) != 0u;
    if (active_rounded_clip() != nullptr || additive) {
        draw_rounded_rect(frame, cmd, inv_scale);
        return;
    }
    rs->canvas_item_add_rect(ensure_leaf(frame), rect, to_godot_color(cmd.color));
}

void DongDrawListRenderer::draw_rounded_rect(
    LayerFrame& frame,
    const DongDrawCmdV2& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 rect = to_godot_rect(cmd.rect, inv_scale);
    if (rect.size.x <= 0.0f || rect.size.y <= 0.0f) return;

    const godot::Color color = to_godot_color(cmd.color);
    const float max_r = max_radius(cmd.radii, inv_scale);
    const float stroke = cmd.stroke_width * inv_scale;
    const int32_t bstyle = (cmd.flags & DONG_DRAW_V2_FLAG_BORDER_DASHED) ? 1
                         : (cmd.flags & DONG_DRAW_V2_FLAG_BORDER_DOTTED) ? 2 : 0;
    const bool additive = (cmd.flags & DONG_DRAW_V2_FLAG_ADDITIVE) != 0u;
    const bool has_rclip = active_rounded_clip() != nullptr;

    if (max_r <= 0.25f && stroke <= 0.0f && bstyle == 0 && !has_rclip && !additive) {
        rs->canvas_item_add_rect(ensure_leaf(frame), rect, color);
        return;
    }

    ensure_shaders();
    godot::RID child = acquire_ordered_child(frame);
    if (max_r <= 0.25f && stroke <= 0.0f && bstyle == 0 && !has_rclip && additive) {
        rs->canvas_item_set_material(child, additive_material_->get_rid());
        rs->canvas_item_add_rect(child, rect, color);
        return;
    }

    godot::Ref<godot::ShaderMaterial> mat =
        acquire_material(rounded_rect_mats_, rounded_rect_mat_cursor_, rounded_rect_shader_);
    apply_clip_uniforms(mat, rect);
    mat->set_shader_parameter("corner_radii", to_godot_radii(cmd.radii, inv_scale));
    mat->set_shader_parameter("is_elliptical", (cmd.flags & DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII) ? 1 : 0);
    mat->set_shader_parameter("stroke_width", stroke);
    mat->set_shader_parameter("border_style", bstyle);
    rs->canvas_item_set_material(child, mat->get_rid());
    rs->canvas_item_add_rect(child, rect, color);
}

void DongDrawListRenderer::draw_shadow(
    LayerFrame& frame,
    const DongDrawCmdV2& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 base = to_godot_rect(cmd.rect, inv_scale);
    if (base.size.x <= 0.0f || base.size.y <= 0.0f) return;

    const bool is_inset = (cmd.flags & DONG_DRAW_V2_FLAG_INSET_SHADOW) != 0u;
    const float blur = std::max(0.0f, cmd.blur * inv_scale);
    const float spread = cmd.spread * inv_scale;
    godot::Rect2 shadow_box = base;
    godot::Vector4 radii = to_godot_radii(cmd.radii, inv_scale);
    if (!is_inset) {
        shadow_box.position.x -= spread;
        shadow_box.position.y -= spread;
        shadow_box.size.x = std::max(0.0f, shadow_box.size.x + spread * 2.0f);
        shadow_box.size.y = std::max(0.0f, shadow_box.size.y + spread * 2.0f);
        if (shadow_box.size.x <= 0.0f || shadow_box.size.y <= 0.0f) return;
        radii.x = std::max(0.0f, radii.x + spread);
        radii.y = std::max(0.0f, radii.y + spread);
        radii.z = std::max(0.0f, radii.z + spread);
        radii.w = std::max(0.0f, radii.w + spread);
    }
    const float pad = is_inset ? 0.0f : std::max(blur * 2.0f, 1.0f);
    const godot::Rect2 quad(
        shadow_box.position.x - pad,
        shadow_box.position.y - pad,
        shadow_box.size.x + pad * 2.0f,
        shadow_box.size.y + pad * 2.0f);

    ensure_shaders();
    godot::RID child = acquire_ordered_child(frame);
    godot::Ref<godot::ShaderMaterial> mat =
        acquire_material(shadow_mats_, shadow_mat_cursor_, shadow_shader_);
    apply_clip_uniforms(mat, shadow_box);
    mat->set_shader_parameter("quad_origin", quad.position);
    mat->set_shader_parameter("quad_size", quad.size);
    mat->set_shader_parameter("corner_radii", radii);
    mat->set_shader_parameter("is_elliptical", (cmd.flags & DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII) ? 1 : 0);
    mat->set_shader_parameter("blur_radius", blur);
    mat->set_shader_parameter("spread_radius", is_inset ? spread : 0.0f);
    mat->set_shader_parameter("is_inset", is_inset ? 1 : 0);
    rs->canvas_item_set_material(child, mat->get_rid());
    rs->canvas_item_add_rect(child, quad, to_godot_color(cmd.color));
}

void DongDrawListRenderer::draw_gradient(
    LayerFrame& frame,
    const DongDrawListV2& list,
    const DongDrawCmdV2& cmd,
    int32_t grad_type,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 rect = to_godot_rect(cmd.rect, inv_scale);
    if (rect.size.x <= 0.0f || rect.size.y <= 0.0f) return;

    const bool has_stops = list.stops && cmd.stop_count > 0u &&
                           (cmd.stop_offset + cmd.stop_count <= list.stop_count);
    const DongDrawGradientStopV2* stops = has_stops ? (list.stops + cmd.stop_offset) : nullptr;
    const uint32_t stop_count = has_stops ? cmd.stop_count : 0u;
    if (!stops || stop_count <= 1u) {
        DongDrawCmdV2 solid = cmd;
        if (stops && stop_count == 1u) solid.color = stops[0].color;
        solid.stroke_width = 0.0f;
        draw_rounded_rect(frame, solid, inv_scale);
        return;
    }

    ensure_shaders();
    godot::PackedColorArray cols;
    godot::PackedFloat32Array poss;
    cols.resize(kMaxShaderStops);
    poss.resize(kMaxShaderStops);

    const int32_t upload_count = std::min<int32_t>(static_cast<int32_t>(stop_count), kMaxShaderStops);
    for (int32_t i = 0; i < upload_count; ++i) {
        uint32_t src_idx = static_cast<uint32_t>(i);
        if (static_cast<int32_t>(stop_count) > kMaxShaderStops) {
            src_idx = static_cast<uint32_t>(
                std::lround((static_cast<double>(i) * (stop_count - 1u)) / (kMaxShaderStops - 1)));
        }
        cols.set(i, to_godot_color(stops[src_idx].color));
        poss.set(i, stops[src_idx].position);
    }
    const godot::Color tail_c = cols[upload_count - 1];
    const float tail_p = poss[upload_count - 1];
    for (int32_t i = upload_count; i < kMaxShaderStops; ++i) {
        cols.set(i, tail_c);
        poss.set(i, tail_p);
    }

    godot::RID child = acquire_ordered_child(frame);
    godot::Ref<godot::ShaderMaterial> mat =
        acquire_material(gradient_mats_, gradient_mat_cursor_, gradient_shader_);
    apply_clip_uniforms(mat, rect);
    mat->set_shader_parameter("corner_radii", to_godot_radii(cmd.radii, inv_scale));
    mat->set_shader_parameter("is_elliptical", (cmd.flags & DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII) ? 1 : 0);
    mat->set_shader_parameter("grad_type", grad_type);
    mat->set_shader_parameter("repeating", (cmd.flags & DONG_DRAW_V2_FLAG_REPEATING) ? 1 : 0);
    mat->set_shader_parameter("gradient_angle_rad", cmd.gradient_angle * (3.14159265358979323846f / 180.0f));
    mat->set_shader_parameter("grad_center", godot::Vector2(cmd.grad_cx, cmd.grad_cy));
    mat->set_shader_parameter("grad_radii", godot::Vector2(
        std::max(1e-4f, cmd.grad_rx), std::max(1e-4f, cmd.grad_ry)));
    mat->set_shader_parameter("stop_count", upload_count);
    mat->set_shader_parameter("stop_colors", cols);
    mat->set_shader_parameter("stop_positions", poss);

    rs->canvas_item_set_material(child, mat->get_rid());
    rs->canvas_item_add_rect(child, rect, godot::Color(1.0f, 1.0f, 1.0f, std::clamp(cmd.opacity, 0.0f, 1.0f)));
}

void DongDrawListRenderer::draw_image(
    LayerFrame& frame,
    DongHostContextV2* host_ctx,
    const DongDrawCmdV2& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 dst = to_godot_rect(cmd.rect, inv_scale);
    if (dst.size.x <= 0.0f || dst.size.y <= 0.0f) return;

    godot::Ref<godot::ImageTexture> tex = resolve_texture(host_ctx, cmd.image_id);
    if (!tex.is_valid()) return;

    const float u0 = cmd.uv[0];
    const float v0 = cmd.uv[1];
    const float u1 = (cmd.uv[2] > cmd.uv[0]) ? cmd.uv[2] : 1.0f;
    const float v1 = (cmd.uv[3] > cmd.uv[1]) ? cmd.uv[3] : 1.0f;
    godot::Color tint = (cmd.color.a > 0.0f) ? to_godot_color(cmd.color) : godot::Color(1.0f, 1.0f, 1.0f, 1.0f);
    tint.a *= std::clamp(cmd.opacity, 0.0f, 1.0f);

    const bool pixelated = (cmd.flags & DONG_DRAW_V2_FLAG_PIXELATED) != 0u;
    const bool additive = (cmd.flags & DONG_DRAW_V2_FLAG_ADDITIVE) != 0u;
    const bool has_mtx = (cmd.flags & DONG_DRAW_V2_FLAG_COLOR_MATRIX) != 0u;
    const bool has_radii = max_radius(cmd.radii, inv_scale) > 0.25f;
    const bool has_rclip = active_rounded_clip() != nullptr;

    if (!pixelated && !additive && !has_mtx && !has_radii && !has_rclip) {
        const float tw = static_cast<float>(tex->get_width());
        const float th = static_cast<float>(tex->get_height());
        const godot::Rect2 src(u0 * tw, v0 * th, (u1 - u0) * tw, (v1 - v0) * th);
        rs->canvas_item_add_texture_rect_region(ensure_leaf(frame), dst, tex->get_rid(), src, tint);
        return;
    }

    ensure_shaders();
    godot::RID child = acquire_ordered_child(frame);
    if (pixelated) {
        rs->canvas_item_set_default_texture_filter(
            child, godot::RenderingServer::CANVAS_ITEM_TEXTURE_FILTER_NEAREST);
    }

    if (has_mtx || has_radii || has_rclip) {
        godot::Ref<godot::ShaderMaterial> mat =
            acquire_material(image_mats_, image_mat_cursor_, image_shader_);
        apply_clip_uniforms(mat, dst);
        mat->set_shader_parameter("corner_radii", to_godot_radii(cmd.radii, inv_scale));
        mat->set_shader_parameter("is_elliptical", (cmd.flags & DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII) ? 1 : 0);
        mat->set_shader_parameter("uv_rect", godot::Vector4(u0, v0, u1, v1));
        mat->set_shader_parameter("has_color_matrix", has_mtx ? 1 : 0);
        if (has_mtx) {
            mat->set_shader_parameter("mtx_row0", godot::Vector4(
                cmd.filter_color_mtx[0], cmd.filter_color_mtx[1], cmd.filter_color_mtx[2], cmd.filter_color_mtx[3]));
            mat->set_shader_parameter("mtx_row1", godot::Vector4(
                cmd.filter_color_mtx[4], cmd.filter_color_mtx[5], cmd.filter_color_mtx[6], cmd.filter_color_mtx[7]));
            mat->set_shader_parameter("mtx_row2", godot::Vector4(
                cmd.filter_color_mtx[8], cmd.filter_color_mtx[9], cmd.filter_color_mtx[10], cmd.filter_color_mtx[11]));
            mat->set_shader_parameter("mtx_offset", godot::Vector4(
                cmd.filter_color_mtx[12], cmd.filter_color_mtx[13], cmd.filter_color_mtx[14], cmd.filter_color_mtx[15]));
        }
        rs->canvas_item_set_material(child, mat->get_rid());
        rs->canvas_item_add_texture_rect(child, dst, tex->get_rid(), false, tint);
    } else {
        if (additive) {
            rs->canvas_item_set_material(child, additive_material_->get_rid());
        }
        const float tw = static_cast<float>(tex->get_width());
        const float th = static_cast<float>(tex->get_height());
        const godot::Rect2 src(u0 * tw, v0 * th, (u1 - u0) * tw, (v1 - v0) * th);
        rs->canvas_item_add_texture_rect_region(child, dst, tex->get_rid(), src, tint);
    }
}

void DongDrawListRenderer::set_video_texture(uint32_t video_id,
                                             const godot::Ref<godot::Texture2D>& texture) {
    if (video_id == 0u) return;
    if (texture.is_valid()) {
        video_textures_[video_id] = texture;
    } else {
        video_textures_.erase(video_id);
    }
}

void DongDrawListRenderer::remove_video_texture(uint32_t video_id) {
    video_textures_.erase(video_id);
}

void DongDrawListRenderer::clear_video_textures() {
    video_textures_.clear();
}

void DongDrawListRenderer::draw_video_frame(
    LayerFrame& frame,
    const DongDrawCmdV2& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 dst = to_godot_rect(cmd.rect, inv_scale);
    if (dst.size.x <= 0.0f || dst.size.y <= 0.0f) return;

    auto it = (cmd.video_id != 0u) ? video_textures_.find(cmd.video_id) : video_textures_.end();
    if (it == video_textures_.end() || !it->second.is_valid()) {
        // Dark placeholder when no host video texture is registered for cmd.video_id.
        DongDrawCmdV2 placeholder = cmd;
        placeholder.type = DONG_DRAW_V2_ROUNDED_RECT;
        placeholder.stroke_width = 0.0f;
        placeholder.color = DongDrawColorV2{15.0f / 255.0f, 17.0f / 255.0f, 21.0f / 255.0f,
                                            std::clamp(cmd.opacity, 0.0f, 1.0f)};
        draw_rounded_rect(frame, placeholder, inv_scale);
        return;
    }

    godot::Ref<godot::Texture2D> tex = it->second;
    const float u0 = cmd.uv[0];
    const float v0 = cmd.uv[1];
    const float u1 = (cmd.uv[2] > cmd.uv[0]) ? cmd.uv[2] : 1.0f;
    const float v1 = (cmd.uv[3] > cmd.uv[1]) ? cmd.uv[3] : 1.0f;
    godot::Color tint = (cmd.color.a > 0.0f) ? to_godot_color(cmd.color) : godot::Color(1.0f, 1.0f, 1.0f, 1.0f);
    tint.a *= std::clamp(cmd.opacity, 0.0f, 1.0f);

    const bool pixelated = (cmd.flags & DONG_DRAW_V2_FLAG_PIXELATED) != 0u;
    const bool additive = (cmd.flags & DONG_DRAW_V2_FLAG_ADDITIVE) != 0u;
    const bool has_mtx = (cmd.flags & DONG_DRAW_V2_FLAG_COLOR_MATRIX) != 0u;
    const bool has_radii = max_radius(cmd.radii, inv_scale) > 0.25f;
    const bool has_rclip = active_rounded_clip() != nullptr;

    if (!pixelated && !additive && !has_mtx && !has_radii && !has_rclip) {
        const float tw = static_cast<float>(tex->get_width());
        const float th = static_cast<float>(tex->get_height());
        const godot::Rect2 src(u0 * tw, v0 * th, (u1 - u0) * tw, (v1 - v0) * th);
        rs->canvas_item_add_texture_rect_region(ensure_leaf(frame), dst, tex->get_rid(), src, tint);
        return;
    }

    ensure_shaders();
    godot::RID child = acquire_ordered_child(frame);
    if (pixelated) {
        rs->canvas_item_set_default_texture_filter(
            child, godot::RenderingServer::CANVAS_ITEM_TEXTURE_FILTER_NEAREST);
    }

    if (has_mtx || has_radii || has_rclip) {
        godot::Ref<godot::ShaderMaterial> mat =
            acquire_material(image_mats_, image_mat_cursor_, image_shader_);
        apply_clip_uniforms(mat, dst);
        mat->set_shader_parameter("corner_radii", to_godot_radii(cmd.radii, inv_scale));
        mat->set_shader_parameter("is_elliptical", (cmd.flags & DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII) ? 1 : 0);
        mat->set_shader_parameter("uv_rect", godot::Vector4(u0, v0, u1, v1));
        mat->set_shader_parameter("has_color_matrix", has_mtx ? 1 : 0);
        if (has_mtx) {
            mat->set_shader_parameter("mtx_row0", godot::Vector4(
                cmd.filter_color_mtx[0], cmd.filter_color_mtx[1], cmd.filter_color_mtx[2], cmd.filter_color_mtx[3]));
            mat->set_shader_parameter("mtx_row1", godot::Vector4(
                cmd.filter_color_mtx[4], cmd.filter_color_mtx[5], cmd.filter_color_mtx[6], cmd.filter_color_mtx[7]));
            mat->set_shader_parameter("mtx_row2", godot::Vector4(
                cmd.filter_color_mtx[8], cmd.filter_color_mtx[9], cmd.filter_color_mtx[10], cmd.filter_color_mtx[11]));
            mat->set_shader_parameter("mtx_offset", godot::Vector4(
                cmd.filter_color_mtx[12], cmd.filter_color_mtx[13], cmd.filter_color_mtx[14], cmd.filter_color_mtx[15]));
        }
        rs->canvas_item_set_material(child, mat->get_rid());
        rs->canvas_item_add_texture_rect(child, dst, tex->get_rid(), false, tint);
    } else {
        if (additive) {
            rs->canvas_item_set_material(child, additive_material_->get_rid());
        }
        const float tw = static_cast<float>(tex->get_width());
        const float th = static_cast<float>(tex->get_height());
        const godot::Rect2 src(u0 * tw, v0 * th, (u1 - u0) * tw, (v1 - v0) * th);
        rs->canvas_item_add_texture_rect_region(child, dst, tex->get_rid(), src, tint);
    }
}

void DongDrawListRenderer::draw_nine_slice(
    LayerFrame& frame,
    DongHostContextV2* host_ctx,
    const DongDrawCmdV2& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 dst = to_godot_rect(cmd.rect, inv_scale);
    if (dst.size.x <= 0.0f || dst.size.y <= 0.0f) return;

    godot::Ref<godot::ImageTexture> tex = resolve_texture(host_ctx, cmd.image_id);
    if (!tex.is_valid()) return;

    const float tw = static_cast<float>(tex->get_width());
    const float th = static_cast<float>(tex->get_height());
    const float u0 = cmd.uv[0];
    const float v0 = cmd.uv[1];
    const float u1 = (cmd.uv[2] > cmd.uv[0]) ? cmd.uv[2] : 1.0f;
    const float v1 = (cmd.uv[3] > cmd.uv[1]) ? cmd.uv[3] : 1.0f;
    const float src_x = u0 * tw;
    const float src_y = v0 * th;
    const float src_w = std::max(1.0f, (u1 - u0) * tw);
    const float src_h = std::max(1.0f, (v1 - v0) * th);

    // nine_slice_uv / nine_slice_border order: [top, right, bottom, left].
    const float st = std::clamp(cmd.nine_slice_uv[0], 0.0f, 0.5f) * src_h;
    const float sr = std::clamp(cmd.nine_slice_uv[1], 0.0f, 0.5f) * src_w;
    const float sb = std::clamp(cmd.nine_slice_uv[2], 0.0f, 0.5f) * src_h;
    const float sl = std::clamp(cmd.nine_slice_uv[3], 0.0f, 0.5f) * src_w;

    const float dt = std::clamp(cmd.nine_slice_border[0] * inv_scale, 0.0f, dst.size.y * 0.5f);
    const float dr = std::clamp(cmd.nine_slice_border[1] * inv_scale, 0.0f, dst.size.x * 0.5f);
    const float db = std::clamp(cmd.nine_slice_border[2] * inv_scale, 0.0f, dst.size.y * 0.5f);
    const float dl = std::clamp(cmd.nine_slice_border[3] * inv_scale, 0.0f, dst.size.x * 0.5f);

    godot::Color tint = (cmd.color.a > 0.0f) ? to_godot_color(cmd.color) : godot::Color(1.0f, 1.0f, 1.0f, 1.0f);
    tint.a *= std::clamp(cmd.opacity, 0.0f, 1.0f);

    const bool pixelated = (cmd.flags & DONG_DRAW_V2_FLAG_PIXELATED) != 0u;
    godot::RID target = pixelated ? acquire_ordered_child(frame) : ensure_leaf(frame);
    if (pixelated) {
        rs->canvas_item_set_default_texture_filter(
            target, godot::RenderingServer::CANVAS_ITEM_TEXTURE_FILTER_NEAREST);
    }

    const bool uniform_margins = std::abs(sl - dl) < 0.25f && std::abs(st - dt) < 0.25f &&
                                 std::abs(sr - dr) < 0.25f && std::abs(sb - db) < 0.25f;
    if (uniform_margins) {
        rs->canvas_item_add_nine_patch(
            target,
            dst,
            godot::Rect2(src_x, src_y, src_w, src_h),
            tex->get_rid(),
            godot::Vector2(sl, st),
            godot::Vector2(sr, sb),
            godot::RenderingServer::NINE_PATCH_STRETCH,
            godot::RenderingServer::NINE_PATCH_STRETCH,
            true,
            tint);
        return;
    }

    const float sx[4] = {src_x, src_x + sl, src_x + src_w - sr, src_x + src_w};
    const float sy[4] = {src_y, src_y + st, src_y + src_h - sb, src_y + src_h};
    const float dx[4] = {dst.position.x, dst.position.x + dl, dst.position.x + dst.size.x - dr, dst.position.x + dst.size.x};
    const float dy[4] = {dst.position.y, dst.position.y + dt, dst.position.y + dst.size.y - db, dst.position.y + dst.size.y};

    for (int ry = 0; ry < 3; ++ry) {
        const float dh = dy[ry + 1] - dy[ry];
        const float sh = sy[ry + 1] - sy[ry];
        if (dh <= 0.01f || sh <= 0.01f) continue;
        for (int rx = 0; rx < 3; ++rx) {
            const float dw = dx[rx + 1] - dx[rx];
            const float sw = sx[rx + 1] - sx[rx];
            if (dw <= 0.01f || sw <= 0.01f) continue;
            rs->canvas_item_add_texture_rect_region(
                target,
                godot::Rect2(dx[rx], dy[ry], dw, dh),
                tex->get_rid(),
                godot::Rect2(sx[rx], sy[ry], sw, sh),
                tint);
        }
    }
}

void DongDrawListRenderer::draw_backdrop_filter(
    LayerFrame& frame,
    const DongDrawCmdV2& cmd,
    float inv_scale
) {
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs) return;
    const godot::Rect2 rect = to_godot_rect(cmd.rect, inv_scale);
    if (rect.size.x <= 0.0f || rect.size.y <= 0.0f) return;

    ensure_shaders();
    godot::RID child = acquire_ordered_child(frame);
    godot::Ref<godot::ShaderMaterial> mat =
        acquire_material(backdrop_mats_, backdrop_mat_cursor_, backdrop_filter_shader_);
    apply_clip_uniforms(mat, rect);
    mat->set_shader_parameter("corner_radii", to_godot_radii(cmd.radii, inv_scale));
    mat->set_shader_parameter("is_elliptical", (cmd.flags & DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII) ? 1 : 0);
    mat->set_shader_parameter("blur_radius", std::max(0.0f, cmd.filter_blur * inv_scale));
    mat->set_shader_parameter("filter_opacity", std::clamp(cmd.filter_opacity, 0.0f, 1.0f));
    rs->canvas_item_set_material(child, mat->get_rid());
    rs->canvas_item_add_rect(child, rect, to_godot_color(cmd.color));
}

void DongDrawListRenderer::draw_text(
    LayerFrame& frame,
    DongHostContextV2* host_ctx,
    const DongDrawListV2& list,
    const DongDrawCmdV2& cmd,
    float inv_scale
) {
    if (!list.glyphs || cmd.glyph_count == 0u || (cmd.glyph_offset + cmd.glyph_count > list.glyph_count)) {
        return;
    }
    const DongDrawGlyphV2* glyphs = list.glyphs + cmd.glyph_offset;
    const uint32_t glyph_count = cmd.glyph_count;

    ensure_shaders();
    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    godot::TextServerManager* tsm = godot::TextServerManager::get_singleton();
    godot::Ref<godot::TextServer> ts = tsm ? tsm->get_primary_interface() : godot::Ref<godot::TextServer>();

    godot::RID fallback_rid;
    if (fallback_font_.is_valid()) {
        const godot::TypedArray<godot::RID> font_rids = fallback_font_->get_rids();
        if (!font_rids.is_empty()) fallback_rid = font_rids[0];
    }

    const bool has_metrics = cmd.text_font_size > 0.0f;
    const float raw_font_px = has_metrics
        ? cmd.text_font_size
        : std::max(8.0f, cmd.rect.height * 0.85f);
    const float font_px = std::max(1.0f, raw_font_px * inv_scale);
    const int64_t font_px_i = std::max<int64_t>(1, static_cast<int64_t>(std::round(font_px)));
    const uint32_t px_bucket = static_cast<uint32_t>(std::clamp<int64_t>(font_px_i, 6, 256));
    const godot::Color color = to_godot_color(cmd.color);
    const float base_x = (has_metrics ? cmd.text_baseline_x : cmd.rect.x) * inv_scale;
    const float base_y = (has_metrics ? cmd.text_baseline_y : (cmd.rect.y + cmd.rect.height * 0.8f)) * inv_scale;

    const godot::RID target = ensure_leaf(frame);
    uint32_t cached_font_id = UINT32_MAX;
    godot::RID cached_font_rid;

    for (uint32_t i = 0u; i < glyph_count; ++i) {
        const DongDrawGlyphV2& g = glyphs[i];
        const float scale = (g.units_per_em > 0u)
            ? (font_px / static_cast<float>(g.units_per_em))
            : inv_scale;
        const float gx = base_x + g.pen_x * scale;
        const float gy = base_y + g.pen_y * scale;

        if (g.font_id != cached_font_id) {
            cached_font_id = g.font_id;
            cached_font_rid = resolve_font_rid(host_ctx, cached_font_id);
        }

        const bool is_color_emoji = (g.flags & DONG_GLYPH_V2_COLOR_EMOJI) != 0u;
        const bool is_host_cp = (g.flags & DONG_GLYPH_V2_HOST_CODEPOINT) != 0u;

        if (rs && (is_color_emoji || (!cached_font_rid.is_valid() && !is_host_cp))) {
            if (const CachedRasterGlyph* rg = resolve_raster_glyph(host_ctx, g.font_id, g.glyph_id, px_bucket)) {
                const godot::Rect2 dst(
                    gx + static_cast<float>(rg->bearing_x),
                    gy - static_cast<float>(rg->bearing_y),
                    static_cast<float>(rg->width),
                    static_cast<float>(rg->height));
                const godot::Color tint = rg->is_rgba
                    ? godot::Color(1.0f, 1.0f, 1.0f, color.a)
                    : color;
                rs->canvas_item_add_texture_rect(target, dst, rg->texture->get_rid(), false, tint);
                continue;
            }
        }

        if (!ts.is_valid()) continue;
        godot::RID use_rid = cached_font_rid.is_valid() ? cached_font_rid : fallback_rid;
        if (!use_rid.is_valid()) continue;
        int32_t draw_gid = static_cast<int32_t>(g.glyph_id);
        if (is_host_cp) {
            draw_gid = ts->font_get_glyph_index(use_rid, font_px_i, static_cast<int64_t>(g.glyph_id), 0);
        }
        ts->font_draw_glyph(use_rid, target, font_px_i, godot::Vector2(gx, gy), draw_gid, color);
    }
}

void DongDrawListRenderer::render(
    godot::RID root_canvas_item,
    DongHostContextV2* host_ctx,
    DongView* view,
    float inv_scale
) {
    last_command_count_ = 0u;
    child_pool_cursor_ = 0u;
    rounded_rect_mat_cursor_ = 0u;
    shadow_mat_cursor_ = 0u;
    gradient_mat_cursor_ = 0u;
    image_mat_cursor_ = 0u;
    backdrop_mat_cursor_ = 0u;
    clip_stack_.clear();

    godot::RenderingServer* rs = godot::RenderingServer::get_singleton();
    if (!rs || !root_canvas_item.is_valid() || !host_ctx || !view) {
        release_unused_child_items(0u);
        return;
    }

    DongDrawListV2 list{};
    if (dong_host_ctx_v2_get_drawlist(host_ctx, view, &list) != DONG_RESULT_OK ||
        !list.commands || list.command_count == 0u) {
        release_unused_child_items(0u);
        return;
    }

    last_command_count_ = list.command_count;

    std::vector<LayerFrame> stack;
    stack.reserve(16u);
    stack.push_back(LayerFrame{root_canvas_item, godot::RID(), false, 0u});

    for (uint32_t i = 0u; i < list.command_count; ++i) {
        const DongDrawCmdV2& cmd = list.commands[i];
        LayerFrame& top = stack.back();

        switch (cmd.type) {
            case DONG_DRAW_V2_RECT:
                draw_solid_rect(top, cmd, inv_scale);
                break;
            case DONG_DRAW_V2_ROUNDED_RECT:
                draw_rounded_rect(top, cmd, inv_scale);
                break;
            case DONG_DRAW_V2_SHADOW:
                draw_shadow(top, cmd, inv_scale);
                break;
            case DONG_DRAW_V2_LINEAR_GRADIENT:
                draw_gradient(top, list, cmd, 0, inv_scale);
                break;
            case DONG_DRAW_V2_RADIAL_GRADIENT:
                draw_gradient(top, list, cmd, 1, inv_scale);
                break;
            case DONG_DRAW_V2_CONIC_GRADIENT:
                draw_gradient(top, list, cmd, 2, inv_scale);
                break;
            case DONG_DRAW_V2_IMAGE:
                draw_image(top, host_ctx, cmd, inv_scale);
                break;
            case DONG_DRAW_V2_VIDEO_FRAME:
                draw_video_frame(top, cmd, inv_scale);
                break;
            case DONG_DRAW_V2_NINE_SLICE:
                draw_nine_slice(top, host_ctx, cmd, inv_scale);
                break;
            case DONG_DRAW_V2_BACKDROP_FILTER:
                draw_backdrop_filter(top, cmd, inv_scale);
                break;
            case DONG_DRAW_V2_TEXT:
                draw_text(top, host_ctx, list, cmd, inv_scale);
                break;
            case DONG_DRAW_V2_CLIP_PUSH: {
                const godot::Rect2 clip_rect = to_godot_rect(cmd.rect, inv_scale);
                godot::RID child = acquire_ordered_child(top);
                rs->canvas_item_set_clip(child, true);
                rs->canvas_item_set_custom_rect(child, true, clip_rect);
                ClipState cs{};
                cs.rect = clip_rect;
                cs.radii = to_godot_radii(cmd.radii, inv_scale);
                cs.elliptical = (cmd.flags & DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII) != 0u;
                cs.has_radii = max_radius(cmd.radii, inv_scale) > 0.25f;
                clip_stack_.push_back(cs);
                stack.push_back(LayerFrame{child, godot::RID(), true, clip_stack_.size()});
                break;
            }
            case DONG_DRAW_V2_CLIP_POP:
                if (stack.size() > 1u && stack.back().is_clip) {
                    stack.pop_back();
                    if (!clip_stack_.empty()) clip_stack_.pop_back();
                }
                break;
            case DONG_DRAW_V2_LAYER_PUSH: {
                godot::RID child = acquire_ordered_child(top);
                float op = std::clamp(cmd.opacity, 0.0f, 1.0f);
                if ((cmd.flags & DONG_DRAW_V2_FLAG_HAS_FILTER) != 0u) {
                    op *= std::clamp(cmd.filter_opacity, 0.0f, 1.0f);
                }
                rs->canvas_item_set_modulate(child, godot::Color(1.0f, 1.0f, 1.0f, op));
                if ((cmd.flags & DONG_DRAW_V2_FLAG_HAS_TRANSFORM) != 0u) {
                    godot::Transform2D xform(
                        godot::Vector2(cmd.transform[0], cmd.transform[1]),
                        godot::Vector2(cmd.transform[2], cmd.transform[3]),
                        godot::Vector2(cmd.transform[4] * inv_scale, cmd.transform[5] * inv_scale));
                    rs->canvas_item_set_transform(child, xform);
                }
                stack.push_back(LayerFrame{child, godot::RID(), false, clip_stack_.size()});
                break;
            }
            case DONG_DRAW_V2_LAYER_POP:
                if (stack.size() > 1u && !stack.back().is_clip) {
                    stack.pop_back();
                }
                break;
            case DONG_DRAW_V2_HOST_VIEW:
            default:
                break;
        }
    }

    release_unused_child_items(child_pool_cursor_);
}

} // namespace dong::godot_ext
