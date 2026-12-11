/**
 * @file drawlist_emitter.cpp
 * @brief Translates internal GPUCommandList into the public dong_draw_cmd_t array.
 *
 * UberQuadBatch commands are expanded into individual draw commands (RECT,
 * ROUNDED_RECT, SHADOW) based on the material ID stored in each instance's
 * params[0]. All storage is owned per DrawListEmitter (per EngineView).
 */

#include "drawlist_emitter.hpp"
#include "gpu_ir.hpp"
#include "../world/decal.hpp"
#include "../world/world_overlay.hpp"

#include <cstring>
#include <utility>

namespace dong::render {

void DrawListEmitter::clear() {
    commands_.clear();
    glyph_storage_.clear();
    gradient_stop_storage_.clear();
    decal_texture_paths_.clear();
}

uint32_t DrawListEmitter::getOrRegisterImageId(const std::string& image_src) {
    if (image_src.empty()) {
        return 0;
    }
    auto it = image_ids_.find(image_src);
    if (it != image_ids_.end()) {
        return it->second;
    }
    const uint32_t id = next_image_id_++;
    image_ids_.emplace(image_src, id);
    return id;
}

void DrawListEmitter::emit(const GPUCommandList& gpu_cmds,
                           const world::DecalManager* decals,
                           const world::WorldOverlayManager* overlays) {
    clear();

    const size_t estimate =
        gpu_cmds.commands.size() +
        gpu_cmds.uber_instance_pool.size() +
        (decals ? decals->count() : 0) +
        (overlays ? overlays->count() : 0);
    commands_.reserve(estimate);

    // Track (command_index, storage_offset) so backing vectors can grow freely
    // without invalidating data pointers before final fixup.
    std::vector<std::pair<size_t, size_t>> glyph_fixups;
    std::vector<std::pair<size_t, size_t>> stop_fixups;
    std::vector<std::pair<size_t, size_t>> decal_path_fixups;

    for (const auto& cmd : gpu_cmds.commands) {
        dong_draw_cmd_t out{};
        std::memset(&out, 0, sizeof(out));

        switch (cmd.type) {
            case GPUCommandType::DrawInstancedQuads:
                out.type = DONG_DRAW_CMD_RECT;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.color = {cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a};
                commands_.push_back(out);
                break;

            case GPUCommandType::DrawRoundedRectQuad:
                out.type = DONG_DRAW_CMD_ROUNDED_RECT;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.color = {cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a};
                out.radius = cmd.radius;
                out.stroke_width = cmd.stroke_width;
                commands_.push_back(out);
                break;

            case GPUCommandType::DrawImageQuad:
                out.type = DONG_DRAW_CMD_IMAGE;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.opacity = cmd.opacity;
                out.image_id = getOrRegisterImageId(cmd.image_src);
                out.uv[0] = 0.0f;
                out.uv[1] = 0.0f;
                out.uv[2] = 1.0f;
                out.uv[3] = 1.0f;
                commands_.push_back(out);
                break;

            case GPUCommandType::DrawShadowQuad:
                out.type = DONG_DRAW_CMD_SHADOW;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.color = {cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a};
                out.radius = cmd.radius;
                out.blur = cmd.blur;
                commands_.push_back(out);
                break;

            case GPUCommandType::DrawText: {
                out.type = DONG_DRAW_CMD_TEXT;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.color = {cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a};
                out.glyph_count = static_cast<uint32_t>(cmd.glyphs.size());
                const size_t cmd_idx = commands_.size();
                if (!cmd.glyphs.empty()) {
                    const size_t glyph_offset = glyph_storage_.size();
                    glyph_storage_.reserve(glyph_offset + cmd.glyphs.size());
                    for (const auto& src : cmd.glyphs) {
                        dong_draw_glyph_t g{};
                        g.glyph_id = src.glyph_id;
                        g.pen_x_units = src.pen_x_units;
                        g.pen_y_units = src.pen_y_units;
                        g.font_path_index = src.font_path_index;
                        g._pad = 0;
                        g.units_per_em = src.units_per_em;
                        glyph_storage_.push_back(g);
                    }
                    glyph_fixups.emplace_back(cmd_idx, glyph_offset);
                }
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawGradientQuad: {
                out.type = DONG_DRAW_CMD_GRADIENT;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.radius = cmd.radius;
                out.gradient_angle = cmd.gradient_angle_deg;
                out.stop_count = static_cast<uint32_t>(cmd.gradient_stop_count);
                const size_t cmd_idx = commands_.size();
                if (cmd.gradient_stop_count > 0) {
                    const size_t stop_offset = gradient_stop_storage_.size();
                    gradient_stop_storage_.reserve(stop_offset + static_cast<size_t>(cmd.gradient_stop_count));
                    for (int i = 0; i < cmd.gradient_stop_count; ++i) {
                        dong_draw_gradient_stop_t s{};
                        s.position = cmd.gradient_stops[i].position;
                        s.color = {cmd.gradient_stops[i].color.r,
                                   cmd.gradient_stops[i].color.g,
                                   cmd.gradient_stops[i].color.b,
                                   cmd.gradient_stops[i].color.a};
                        gradient_stop_storage_.push_back(s);
                    }
                    stop_fixups.emplace_back(cmd_idx, stop_offset);
                }
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawConicGradientQuad: {
                out.type = DONG_DRAW_CMD_CONIC_GRADIENT;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.radius = cmd.radius;
                out.gradient_angle = cmd.conic_from_angle_deg;
                out.stop_count = static_cast<uint32_t>(cmd.gradient_stop_count);
                const size_t cmd_idx = commands_.size();
                if (cmd.gradient_stop_count > 0) {
                    const size_t stop_offset = gradient_stop_storage_.size();
                    gradient_stop_storage_.reserve(stop_offset + static_cast<size_t>(cmd.gradient_stop_count));
                    for (int i = 0; i < cmd.gradient_stop_count; ++i) {
                        dong_draw_gradient_stop_t s{};
                        s.position = cmd.gradient_stops[i].position;
                        s.color = {cmd.gradient_stops[i].color.r,
                                   cmd.gradient_stops[i].color.g,
                                   cmd.gradient_stops[i].color.b,
                                   cmd.gradient_stops[i].color.a};
                        gradient_stop_storage_.push_back(s);
                    }
                    stop_fixups.emplace_back(cmd_idx, stop_offset);
                }
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawHostView:
                out.type = DONG_DRAW_CMD_HOST_VIEW;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.host_view_id = cmd.host_view_id;
                out.opacity = cmd.opacity;
                commands_.push_back(out);
                break;

            case GPUCommandType::BeginIsolatedLayer:
                out.type = DONG_DRAW_CMD_LAYER_PUSH;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.opacity = cmd.layer_opacity;
                commands_.push_back(out);
                break;

            case GPUCommandType::EndIsolatedLayer:
                out.type = DONG_DRAW_CMD_LAYER_POP;
                commands_.push_back(out);
                break;

            case GPUCommandType::PushClipRect:
                out.type = DONG_DRAW_CMD_CLIP_PUSH;
                out.rect = {cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height};
                out.radius = cmd.radius;
                commands_.push_back(out);
                break;

            case GPUCommandType::PopClip:
                out.type = DONG_DRAW_CMD_CLIP_POP;
                commands_.push_back(out);
                break;

            case GPUCommandType::UberQuadBatch: {
                const uint32_t offset = cmd.uber_instance_offset;
                const uint32_t count = cmd.uber_instance_count;
                for (uint32_t i = 0; i < count; ++i) {
                    const uint32_t idx = offset + i;
                    if (idx >= gpu_cmds.uber_instance_pool.size()) break;

                    const UberQuadInstance& inst = gpu_cmds.uber_instance_pool[idx];

                    dong_draw_cmd_t uber_out{};
                    std::memset(&uber_out, 0, sizeof(uber_out));

                    uber_out.rect = {inst.rect[0], inst.rect[1], inst.rect[2], inst.rect[3]};
                    uber_out.color = {inst.color[0], inst.color[1], inst.color[2], inst.color[3]};

                    const float material = inst.params[0];
                    const float radius = inst.params[1];
                    const float stroke = inst.params[2];
                    const float blur_val = inst.params[3];

                    if (material == UberQuadMaterial::kSolid) {
                        uber_out.type = DONG_DRAW_CMD_RECT;
                    } else if (material == UberQuadMaterial::kRounded) {
                        uber_out.type = DONG_DRAW_CMD_ROUNDED_RECT;
                        uber_out.radius = radius;
                        uber_out.stroke_width = stroke;
                    } else if (material == UberQuadMaterial::kShadow) {
                        uber_out.type = DONG_DRAW_CMD_SHADOW;
                        uber_out.radius = radius;
                        uber_out.blur = blur_val;
                    } else {
                        uber_out.type = DONG_DRAW_CMD_RECT;
                    }

                    commands_.push_back(uber_out);
                }
                break;
            }

            // Skip internal frame/pass management commands
            case GPUCommandType::BeginFrame:
            case GPUCommandType::EndFrame:
            case GPUCommandType::BeginPass:
            case GPUCommandType::EndPass:
            default:
                continue;
        }
    }

    if (decals) {
        for (const auto& d : decals->getDecals()) {
            if (!d.visible) continue;
            dong_draw_cmd_t out{};
            std::memset(&out, 0, sizeof(out));
            out.type = DONG_DRAW_CMD_DECAL;
            out.color = {d.color_r, d.color_g, d.color_b, d.color_a};
            out.decal.position[0] = d.world_x;
            out.decal.position[1] = d.world_y;
            out.decal.position[2] = d.world_z;
            out.decal.direction[0] = d.dir_x;
            out.decal.direction[1] = d.dir_y;
            out.decal.direction[2] = d.dir_z;
            out.decal.size[0] = d.width;
            out.decal.size[1] = d.height;
            out.decal.depth = d.depth;
            out.decal.normal_threshold = d.normal_threshold;
            out.decal.rotation = d.rotation;
            const size_t cmd_idx = commands_.size();
            if (!d.texture_path.empty()) {
                const size_t path_idx = decal_texture_paths_.size();
                decal_texture_paths_.push_back(d.texture_path);
                decal_path_fixups.emplace_back(cmd_idx, path_idx);
            }
            commands_.push_back(out);
        }
    }

    if (overlays) {
        for (const auto& ov : overlays->getOverlays()) {
            if (!ov.visible) continue;
            dong_draw_cmd_t out{};
            std::memset(&out, 0, sizeof(out));
            out.type = DONG_DRAW_CMD_WORLD_OVERLAY;
            out.rect = {0.0f, 0.0f,
                        static_cast<float>(ov.render_width),
                        static_cast<float>(ov.render_height)};
            out.host_view_id = ov.id;
            commands_.push_back(out);
        }
    }

    // Final pointer fixup after all storage vectors have finished growing.
    for (const auto& [cmd_idx, offset] : glyph_fixups) {
        commands_[cmd_idx].glyph_data = glyph_storage_.data() + offset;
    }
    for (const auto& [cmd_idx, offset] : stop_fixups) {
        commands_[cmd_idx].stop_data = gradient_stop_storage_.data() + offset;
    }
    for (const auto& [cmd_idx, path_idx] : decal_path_fixups) {
        commands_[cmd_idx].decal.texture_path = decal_texture_paths_[path_idx].c_str();
    }
}

const dong_draw_cmd_t* DrawListEmitter::getCommands(uint32_t* out_count) const {
    if (out_count) {
        *out_count = static_cast<uint32_t>(commands_.size());
    }
    return commands_.empty() ? nullptr : commands_.data();
}

} // namespace dong::render
