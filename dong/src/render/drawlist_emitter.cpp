/**
 * @file drawlist_emitter.cpp
 * @brief Translates internal compact GPUCommandList into the public dong_draw_cmd_t array.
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

void DrawListEmitter::resetTextures() {
    image_ids_.clear();
    texture_records_.clear();
}

uint32_t DrawListEmitter::getOrRegisterImageId(const std::string& image_src) {
    if (image_src.empty()) {
        return 0;
    }
    auto it = image_ids_.find(image_src);
    if (it != image_ids_.end()) {
        return it->second;
    }
    texture_records_.push_back(TextureRecord{image_src, 0, 0, nullptr});
    const uint32_t id = static_cast<uint32_t>(texture_records_.size());
    image_ids_.emplace(image_src, id);
    return id;
}

bool DrawListEmitter::getTextureInfo(uint32_t image_id, dong_drawlist_texture_info_t* out_info) const {
    if (!out_info || image_id == 0 || image_id > texture_records_.size()) {
        return false;
    }
    const TextureRecord& rec = texture_records_[image_id - 1];
    std::memset(out_info, 0, sizeof(*out_info));
    out_info->image_id = image_id;
    out_info->width = rec.width;
    out_info->height = rec.height;
    out_info->source_path = rec.source_path.c_str();
    out_info->native_handle = rec.native_handle;
    return true;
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
            case GPUCommandType::DrawInstancedQuads: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<QuadPayload>(cmd);
                out.type = DONG_DRAW_CMD_RECT;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawRoundedRectQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<QuadPayload>(cmd);
                out.type = DONG_DRAW_CMD_ROUNDED_RECT;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                out.radius = p.radius;
                out.stroke_width = p.stroke_width;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawImageQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<ImagePayload>(cmd);
                out.type = DONG_DRAW_CMD_IMAGE;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.opacity = p.opacity;
                out.image_id = getOrRegisterImageId(gpu_cmds.getImageSrc(p.image_id));
                out.uv[0] = 0.0f;
                out.uv[1] = 0.0f;
                out.uv[2] = 1.0f;
                out.uv[3] = 1.0f;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawShadowQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<QuadPayload>(cmd);
                out.type = DONG_DRAW_CMD_SHADOW;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                out.radius = p.radius;
                out.blur = p.blur;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawText: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<TextPayload>(cmd);
                const GlyphInstance* src_glyphs = gpu_cmds.glyphs(p);
                out.type = DONG_DRAW_CMD_TEXT;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.color = {p.color.r, p.color.g, p.color.b, p.color.a};
                out.glyph_count = src_glyphs ? p.glyph_count : 0u;
                const size_t cmd_idx = commands_.size();
                if (src_glyphs && p.glyph_count > 0) {
                    const size_t glyph_offset = glyph_storage_.size();
                    glyph_storage_.reserve(glyph_offset + p.glyph_count);
                    for (uint32_t i = 0; i < p.glyph_count; ++i) {
                        const auto& src = src_glyphs[i];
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
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<GradientPayload>(cmd);
                const GradientColorStop* src_stops = gpu_cmds.gradientStops(p);
                out.type = DONG_DRAW_CMD_GRADIENT;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.radius = p.radius;
                out.gradient_angle = p.angle_deg;
                out.stop_count = src_stops ? p.stop_count : 0u;
                const size_t cmd_idx = commands_.size();
                if (src_stops && p.stop_count > 0) {
                    const size_t stop_offset = gradient_stop_storage_.size();
                    gradient_stop_storage_.reserve(stop_offset + p.stop_count);
                    for (uint32_t i = 0; i < p.stop_count; ++i) {
                        dong_draw_gradient_stop_t s{};
                        s.position = src_stops[i].position;
                        s.color = {src_stops[i].color.r,
                                   src_stops[i].color.g,
                                   src_stops[i].color.b,
                                   src_stops[i].color.a};
                        gradient_stop_storage_.push_back(s);
                    }
                    stop_fixups.emplace_back(cmd_idx, stop_offset);
                }
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawConicGradientQuad: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<GradientPayload>(cmd);
                const GradientColorStop* src_stops = gpu_cmds.gradientStops(p);
                out.type = DONG_DRAW_CMD_CONIC_GRADIENT;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.radius = p.radius;
                out.gradient_angle = p.angle_deg;
                out.stop_count = src_stops ? p.stop_count : 0u;
                const size_t cmd_idx = commands_.size();
                if (src_stops && p.stop_count > 0) {
                    const size_t stop_offset = gradient_stop_storage_.size();
                    gradient_stop_storage_.reserve(stop_offset + p.stop_count);
                    for (uint32_t i = 0; i < p.stop_count; ++i) {
                        dong_draw_gradient_stop_t s{};
                        s.position = src_stops[i].position;
                        s.color = {src_stops[i].color.r,
                                   src_stops[i].color.g,
                                   src_stops[i].color.b,
                                   src_stops[i].color.a};
                        gradient_stop_storage_.push_back(s);
                    }
                    stop_fixups.emplace_back(cmd_idx, stop_offset);
                }
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::DrawHostView: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<HostViewPayload>(cmd);
                out.type = DONG_DRAW_CMD_HOST_VIEW;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.host_view_id = p.host_view_id;
                out.opacity = p.opacity;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::BeginIsolatedLayer: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<LayerPayload>(cmd);
                out.type = DONG_DRAW_CMD_LAYER_PUSH;
                out.rect = {p.bounds.x, p.bounds.y, p.bounds.width, p.bounds.height};
                out.opacity = p.opacity;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::EndIsolatedLayer:
                out.type = DONG_DRAW_CMD_LAYER_POP;
                commands_.push_back(out);
                break;

            case GPUCommandType::PushClipRect: {
                if (cmd.payload_offset == FrameArena::kInvalidOffset) break;
                const auto& p = gpu_cmds.payload<ClipPayload>(cmd);
                out.type = DONG_DRAW_CMD_CLIP_PUSH;
                out.rect = {p.rect.x, p.rect.y, p.rect.width, p.rect.height};
                out.radius = p.radius;
                commands_.push_back(out);
                break;
            }

            case GPUCommandType::PopClip:
                out.type = DONG_DRAW_CMD_CLIP_POP;
                commands_.push_back(out);
                break;

            case GPUCommandType::UberQuadBatch: {
                const uint32_t offset = cmd.uberOffset();
                const uint32_t count = cmd.uberCount();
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
