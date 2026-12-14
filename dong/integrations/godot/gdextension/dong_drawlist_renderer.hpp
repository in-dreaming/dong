// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <godot_cpp/classes/font.hpp>
#include <godot_cpp/classes/image_texture.hpp>
#include <godot_cpp/classes/shader.hpp>
#include <godot_cpp/classes/shader_material.hpp>
#include <godot_cpp/variant/rid.hpp>

#include "dong.h"
#include "dong_drawlist.h"

namespace dong::godot_ext {

// Stage A Renderer: consumes `dong_drawlist_get_commands(engine, &count)` and emits
// Godot 4.3+ `RenderingServer` `CanvasItem` draw primitives with child RID stacks for
// clipping and opacity layers, cached `ImageTexture` uploads, and SDF rounded-rect/shadow shaders.
class DongDrawListRenderer {
public:
    DongDrawListRenderer() = default;
    ~DongDrawListRenderer();

    DongDrawListRenderer(const DongDrawListRenderer&) = delete;
    DongDrawListRenderer& operator=(const DongDrawListRenderer&) = delete;

    // Submit the current frame's DongDrawList onto `root_canvas_item`.
    // `inv_scale` converts Dong physical pixels back into Godot Control logical coordinates.
    void render(godot::RID root_canvas_item, dong_engine_t* engine, float inv_scale = 1.0f);

    // Release all owned RenderingServer child canvas item RIDs and cached GPU resources.
    void clear();

    uint32_t last_command_count() const { return last_command_count_; }

private:
    struct CachedTexture {
        uint32_t width = 0u;
        uint32_t height = 0u;
        std::string source_path;
        godot::Ref<godot::ImageTexture> texture;
    };

    void ensure_shaders();
    godot::RID acquire_child_canvas_item(godot::RID parent_rid);
    void release_unused_child_items(size_t used_count);
    godot::Ref<godot::ImageTexture> resolve_texture(dong_engine_t* engine, uint32_t image_id);

    void draw_rounded_rect(godot::RID canvas_item, const dong_draw_cmd_t& cmd, float inv_scale);
    void draw_shadow(godot::RID canvas_item, const dong_draw_cmd_t& cmd, float inv_scale);
    void draw_linear_gradient(godot::RID canvas_item, const dong_draw_cmd_t& cmd, float inv_scale);
    void draw_conic_gradient(godot::RID canvas_item, const dong_draw_cmd_t& cmd, float inv_scale);
    void draw_image(godot::RID canvas_item, dong_engine_t* engine, const dong_draw_cmd_t& cmd, float inv_scale);
    void draw_text(godot::RID canvas_item, const dong_draw_cmd_t& cmd, float inv_scale);

    std::vector<godot::RID> child_item_pool_;
    size_t child_pool_cursor_ = 0u;
    std::unordered_map<uint32_t, CachedTexture> texture_cache_;

    godot::Ref<godot::Shader> rounded_rect_shader_;
    godot::Ref<godot::Shader> shadow_shader_;
    std::vector<godot::Ref<godot::ShaderMaterial>> frame_materials_;
    godot::Ref<godot::Font> fallback_font_;

    uint32_t last_command_count_ = 0u;
};

} // namespace dong::godot_ext
