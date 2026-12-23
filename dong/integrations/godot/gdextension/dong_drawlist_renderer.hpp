// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <godot_cpp/classes/canvas_item_material.hpp>
#include <godot_cpp/classes/font.hpp>
#include <godot_cpp/classes/font_file.hpp>
#include <godot_cpp/classes/image_texture.hpp>
#include <godot_cpp/classes/shader.hpp>
#include <godot_cpp/classes/shader_material.hpp>
#include <godot_cpp/classes/texture2d.hpp>
#include <godot_cpp/variant/rect2.hpp>
#include <godot_cpp/variant/rid.hpp>
#include <godot_cpp/variant/vector4.hpp>

#include "dong_drawlist_v2.h"

namespace dong::godot_ext {

// Dong v2 DrawList Renderer for Godot 4.3+ (`RenderingServer` / `CanvasItem`):
// Consumes `DongDrawListV2` (ABI v3) and renders:
//   - Per-corner 4-radii SDF rounded rectangles (circular & elliptical) & solid/dashed/circular-dotted borders
//   - Outer and inset blurred box shadows
//   - GPU fragment-shader linear, radial, and conic gradients (zero CPU mesh tessellation)
//   - Zero-redecode RGBA8 & `res://` cached `ImageTexture` quads (rounded clip, pixelated, additive, color matrix)
//   - 9-slice border images (`DONG_DRAW_V2_NINE_SLICE`), video frame textures (`DONG_DRAW_V2_VIDEO_FRAME`),
//     and screen-space frosted backdrop filter (`DONG_DRAW_V2_BACKDROP_FILTER`)
//   - TextServer glyph runs + HarfBuzz-lean analytical Bezier / COLRv0 / CBDT glyph fallback (full 32-bit font IDs)
//   - Pooled `ShaderMaterial`s, analytical rounded clip stack, opacity & filter_opacity modulation, 2D transforms
class DongDrawListRenderer {
public:
    DongDrawListRenderer() = default;
    ~DongDrawListRenderer();

    DongDrawListRenderer(const DongDrawListRenderer&) = delete;
    DongDrawListRenderer& operator=(const DongDrawListRenderer&) = delete;

    void render(godot::RID root_canvas_item,
                DongHostContextV2* host_ctx,
                DongView* view,
                float inv_scale = 1.0f);

    void clear();

    void set_video_texture(uint32_t video_id, const godot::Ref<godot::Texture2D>& texture);
    void remove_video_texture(uint32_t video_id);
    void clear_video_textures();

    uint32_t last_command_count() const { return last_command_count_; }

private:
    struct ClipState {
        godot::Rect2 rect;
        godot::Vector4 radii = godot::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
        bool elliptical = false;
        bool has_radii = false;
    };

    struct LayerFrame {
        godot::RID container;
        godot::RID leaf;
        bool is_clip = false;
        size_t clip_depth = 0u;
    };

    struct CachedTexture {
        uint32_t width = 0u;
        uint32_t height = 0u;
        std::string source_path;
        godot::Ref<godot::ImageTexture> texture;
    };

    struct CachedRasterGlyph {
        godot::Ref<godot::ImageTexture> texture;
        uint32_t width = 0u;
        uint32_t height = 0u;
        int32_t bearing_x = 0;
        int32_t bearing_y = 0;
        bool is_rgba = false;
    };

    struct RasterGlyphKey {
        uint32_t font_id = 0u;
        uint32_t glyph_id = 0u;
        uint32_t px_bucket = 0u;

        bool operator==(const RasterGlyphKey& o) const noexcept {
            return font_id == o.font_id && glyph_id == o.glyph_id && px_bucket == o.px_bucket;
        }
    };

    struct RasterGlyphKeyHash {
        size_t operator()(const RasterGlyphKey& k) const noexcept {
            size_t h = static_cast<size_t>(k.font_id);
            h ^= static_cast<size_t>(k.glyph_id) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            h ^= static_cast<size_t>(k.px_bucket) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };

    void ensure_shaders();
    godot::RID acquire_child_canvas_item(godot::RID parent_rid);
    godot::RID ensure_leaf(LayerFrame& frame);
    godot::RID acquire_ordered_child(LayerFrame& frame);
    void release_unused_child_items(size_t used_count);

    godot::Ref<godot::ShaderMaterial> acquire_material(
        std::vector<godot::Ref<godot::ShaderMaterial>>& pool,
        size_t& cursor,
        const godot::Ref<godot::Shader>& shader);
    const ClipState* active_rounded_clip() const noexcept;
    void apply_clip_uniforms(const godot::Ref<godot::ShaderMaterial>& mat,
                             const godot::Rect2& box_rect) const;

    godot::Ref<godot::ImageTexture> resolve_texture(DongHostContextV2* host_ctx, uint32_t image_id);
    godot::RID resolve_font_rid(DongHostContextV2* host_ctx, uint32_t font_id);
    const CachedRasterGlyph* resolve_raster_glyph(DongHostContextV2* host_ctx,
                                                  uint32_t font_id,
                                                  uint32_t glyph_id,
                                                  uint32_t px_size_bucket);

    void draw_solid_rect(LayerFrame& frame, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_rounded_rect(LayerFrame& frame, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_shadow(LayerFrame& frame, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_gradient(LayerFrame& frame,
                       const DongDrawListV2& list,
                       const DongDrawCmdV2& cmd,
                       int32_t grad_type,
                       float inv_scale);
    void draw_image(LayerFrame& frame, DongHostContextV2* host_ctx, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_video_frame(LayerFrame& frame, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_nine_slice(LayerFrame& frame, DongHostContextV2* host_ctx, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_backdrop_filter(LayerFrame& frame, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_text(LayerFrame& frame, DongHostContextV2* host_ctx, const DongDrawListV2& list, const DongDrawCmdV2& cmd, float inv_scale);

    std::vector<godot::RID> child_item_pool_;
    size_t child_pool_cursor_ = 0u;
    std::vector<ClipState> clip_stack_;

    std::unordered_map<uint32_t, CachedTexture> texture_cache_;
    std::unordered_map<uint32_t, godot::Ref<godot::Texture2D>> video_textures_;
    std::unordered_map<std::string, godot::Ref<godot::FontFile>> font_cache_;
    std::unordered_map<RasterGlyphKey, CachedRasterGlyph, RasterGlyphKeyHash> raster_glyph_cache_;
    std::vector<uint8_t> raster_scratch_;

    godot::Ref<godot::Shader> rounded_rect_shader_;
    godot::Ref<godot::Shader> shadow_shader_;
    godot::Ref<godot::Shader> gradient_shader_;
    godot::Ref<godot::Shader> image_shader_;
    godot::Ref<godot::Shader> backdrop_filter_shader_;
    godot::Ref<godot::CanvasItemMaterial> additive_material_;

    std::vector<godot::Ref<godot::ShaderMaterial>> rounded_rect_mats_;
    std::vector<godot::Ref<godot::ShaderMaterial>> shadow_mats_;
    std::vector<godot::Ref<godot::ShaderMaterial>> gradient_mats_;
    std::vector<godot::Ref<godot::ShaderMaterial>> image_mats_;
    std::vector<godot::Ref<godot::ShaderMaterial>> backdrop_mats_;
    size_t rounded_rect_mat_cursor_ = 0u;
    size_t shadow_mat_cursor_ = 0u;
    size_t gradient_mat_cursor_ = 0u;
    size_t image_mat_cursor_ = 0u;
    size_t backdrop_mat_cursor_ = 0u;

    godot::Ref<godot::Font> fallback_font_;
    uint32_t last_command_count_ = 0u;
};

} // namespace dong::godot_ext
