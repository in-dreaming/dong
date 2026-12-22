// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <godot_cpp/classes/font.hpp>
#include <godot_cpp/classes/font_file.hpp>
#include <godot_cpp/classes/image_texture.hpp>
#include <godot_cpp/classes/shader.hpp>
#include <godot_cpp/classes/shader_material.hpp>
#include <godot_cpp/variant/rid.hpp>

#include "dong_drawlist_v2.h"

namespace dong::godot_ext {

// Dong v2 DrawList Renderer for Godot 4.3+ (`RenderingServer` / `CanvasItem`):
// Consumes `DongDrawListV2` (ABI v2) and renders:
//   - Per-corner 4-radii SDF rounded rectangles & solid/dashed/dotted borders
//   - Outer and inset blurred box shadows
//   - Linear, radial, and conic gradients (with repeating support and 4-corner clip)
//   - Zero-redecode RGBA8 & `res://` cached `ImageTexture` quads
//   - TextServer glyph runs + HarfBuzz-lean analytical Bezier / COLRv0 / CBDT glyph fallback
//   - Ordered clip stacks, opacity modulation, and 2D affine transforms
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

    uint32_t last_command_count() const { return last_command_count_; }

private:
    struct LayerFrame {
        godot::RID container;
        godot::RID leaf;
        bool is_clip = false;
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

    void ensure_shaders();
    godot::RID acquire_child_canvas_item(godot::RID parent_rid);
    godot::RID ensure_leaf(LayerFrame& frame);
    godot::RID acquire_ordered_child(LayerFrame& frame);
    void release_unused_child_items(size_t used_count);

    godot::Ref<godot::ImageTexture> resolve_texture(DongHostContextV2* host_ctx, uint32_t image_id);
    godot::RID resolve_font_rid(DongHostContextV2* host_ctx, uint32_t font_id);
    const CachedRasterGlyph* resolve_raster_glyph(DongHostContextV2* host_ctx,
                                                  uint32_t font_id,
                                                  uint32_t glyph_id,
                                                  uint32_t px_size_bucket);

    void draw_rounded_rect(LayerFrame& frame, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_shadow(LayerFrame& frame, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_linear_gradient(LayerFrame& frame, const DongDrawListV2& list, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_radial_gradient(LayerFrame& frame, const DongDrawListV2& list, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_conic_gradient(LayerFrame& frame, const DongDrawListV2& list, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_image(LayerFrame& frame, DongHostContextV2* host_ctx, const DongDrawCmdV2& cmd, float inv_scale);
    void draw_text(LayerFrame& frame, DongHostContextV2* host_ctx, const DongDrawListV2& list, const DongDrawCmdV2& cmd, float inv_scale);

    std::vector<godot::RID> child_item_pool_;
    size_t child_pool_cursor_ = 0u;
    std::unordered_map<uint32_t, CachedTexture> texture_cache_;
    std::unordered_map<std::string, godot::Ref<godot::FontFile>> font_cache_;
    std::unordered_map<uint64_t, CachedRasterGlyph> raster_glyph_cache_;
    std::vector<uint8_t> raster_scratch_;

    godot::Ref<godot::Shader> rounded_rect_shader_;
    godot::Ref<godot::Shader> shadow_shader_;
    std::vector<godot::Ref<godot::ShaderMaterial>> frame_materials_;
    godot::Ref<godot::Font> fallback_font_;

    uint32_t last_command_count_ = 0u;
};

} // namespace dong::godot_ext
