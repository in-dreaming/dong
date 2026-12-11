#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "display_list.hpp"
#include "font_resolver.hpp"
#include "frame_arena.hpp"
#include "layer_tree.hpp"
#include "../core/log.h"

namespace dong::render {

// Compact interned resource identifiers scoped to a GPUCommandList.
using FontId = uint32_t;
using ImageId = uint32_t;
constexpr FontId kInvalidFontId = UINT32_MAX;
constexpr ImageId kInvalidImageId = UINT32_MAX;

// Matches backends/gpu/shaders/uber_quad_instanced.slang instance params.x.
struct UberQuadMaterial {
    static constexpr float kSolid = 0.f;      // Solid rect
    static constexpr float kRounded = 1.f;    // Rounded rect (optional stroke in params.z)
    static constexpr float kShadow = 2.f;     // Box-shadow
    static constexpr float kGradient = 4.f;   // Multi-stop gradient (dedicated uniform pass)
    static constexpr float kNineSlice = 5.f;  // Nine-slice reserved
};

// GPU instance layout: 3 x float4 = 48 bytes, matches uber_quad_instanced.slang vertex stride.
struct UberQuadInstance {
    float rect[4]{};   // x, y, w, h
    float color[4]{};  // RGBA (straight alpha)
    float params[4]{}; // x=material, y=radius, z=stroke_width, w=blur
};
static_assert(sizeof(UberQuadInstance) == 48, "UberQuadInstance must match instanced shader stride");

// Maximum instances per UberQuadBatch (matches driver uber_instance_buffer batch cap).
constexpr uint32_t kUberQuadMaxInstancesPerBatch = 4096u;

// Backend-agnostic GPU command tags.
enum class GPUCommandType : uint8_t {
    BeginFrame,
    EndFrame,
    BeginPass,
    EndPass,

    // Draw commands
    DrawInstancedQuads,      // Solid rect quad
    DrawImageQuad,           // Image quad
    DrawNineSliceQuad,       // Nine-slice textured quad
    DrawRoundedRectQuad,     // Analytic SDF rounded rect quad
    DrawShadowQuad,          // Analytic SDF blurred shadow quad
    DrawText,                // Text glyph run (Slug or MSDF)
    DrawGradientQuad,        // Linear gradient quad
    DrawConicGradientQuad,   // Conic gradient quad
    ApplyMaskConicGradient,  // Conic gradient mask application (multiply blend)
    DrawHostView,            // Host-rendered content placeholder
    UberQuadBatch,           // Batched solid/rounded/shadow quads in GPUCommandList::uber_instance_pool

    // Clip and isolated layer commands
    PushClipRect,
    PopClip,
    BeginIsolatedLayer,
    EndIsolatedLayer,
};

// Compact 24-byte (<= 32 bytes) tagged command header.
// Zero per-command heap allocations: variable-sized payloads live contiguously
// in GPUCommandList::arena, and strings live once in font_table / image_table.
struct alignas(8) GPUCommand {
    GPUCommandType type = GPUCommandType::BeginFrame;     // 1 B
    uint8_t flags = 0;                                    // 1 B
    uint16_t aux = 0;                                     // 2 B
    uint32_t payload_offset = FrameArena::kInvalidOffset; // 4 B (arena handle or uber_instance_offset)
    uint32_t payload_count = 0;                           // 4 B (uber_instance_count, glyph_count, or 1/0)
    uint32_t resource_id = UINT32_MAX;                    // 4 B (ImageId, primary FontId, or host_view_id)
    uint64_t sort_key = 0;                                // 8 B

    uint32_t uberOffset() const noexcept { return payload_offset; }
    uint32_t uberCount() const noexcept { return payload_count; }
};
static_assert(sizeof(GPUCommand) <= 32, "GPUCommand header must be <= 32 bytes");
static_assert(sizeof(GPUCommand) == 24, "GPUCommand header layout changed unexpectedly");
static_assert(std::is_trivially_copyable_v<GPUCommand>, "GPUCommand must be trivially copyable");

// --- Trivially-copyable command payloads stored in GPUCommandList::arena ---

struct QuadPayload {
    Rect rect{};
    Color color{};
    float radius = 0.0f;
    float stroke_width = 0.0f;
    float blur = 0.0f;
};
static_assert(std::is_trivially_copyable_v<QuadPayload>, "QuadPayload must be trivially copyable");

struct ImagePayload {
    Rect rect{};
    Color color{1.0f, 1.0f, 1.0f, 1.0f};
    ImageId image_id = kInvalidImageId;
    float opacity = 1.0f;
    float position_x = 0.5f;
    float position_y = 0.5f;
    ImageFitMode fit = ImageFitMode::Fill;
    ImageSampling sampling = ImageSampling::Linear;
};
static_assert(std::is_trivially_copyable_v<ImagePayload>, "ImagePayload must be trivially copyable");

struct NineSlicePayload {
    Rect rect{};
    Color color{1.0f, 1.0f, 1.0f, 1.0f};
    ImageId image_id = kInvalidImageId;
    float opacity = 1.0f;
    ImageSampling sampling = ImageSampling::Linear;
    float slice_top = 0.0f;
    float slice_right = 0.0f;
    float slice_bottom = 0.0f;
    float slice_left = 0.0f;
    float width_top = 0.0f;
    float width_right = 0.0f;
    float width_bottom = 0.0f;
    float width_left = 0.0f;
};
static_assert(std::is_trivially_copyable_v<NineSlicePayload>, "NineSlicePayload must be trivially copyable");

struct TextPayload {
    Rect rect{};
    Color color{};
    float font_size = 16.0f;
    float baseline_x = 0.0f;
    float baseline_y = 0.0f;
    uint32_t units_per_em = 0;
    float scale_to_pixels = 1.0f;
    FontId primary_font_id = kInvalidFontId;
    uint32_t font_ids_offset = FrameArena::kInvalidOffset; // Span of FontId in arena
    uint32_t font_id_count = 0;
    uint32_t glyphs_offset = FrameArena::kInvalidOffset;   // Span of GlyphInstance in arena
    uint32_t glyph_count = 0;
    float text_shadow_offset_x = 0.0f;
    float text_shadow_offset_y = 0.0f;
    float text_shadow_blur = 0.0f;
    Color text_shadow_color{};
    uint8_t has_text_shadow = 0;
    TextRendererMode text_renderer_mode = TextRendererMode::Auto;
};
static_assert(std::is_trivially_copyable_v<TextPayload>, "TextPayload must be trivially copyable");

struct GradientPayload {
    Rect rect{};
    float radius = 0.0f;
    float angle_deg = 180.0f;  // Linear gradient angle_deg, or Conic from_angle_deg
    float center_x_px = 0.0f;  // Conic center X
    float center_y_px = 0.0f;  // Conic center Y
    float repeating = 0.0f;    // Conic repeating flag (0.0f or 1.0f)
    uint32_t stops_offset = FrameArena::kInvalidOffset; // Span of GradientColorStop in arena
    uint32_t stop_count = 0;
};
static_assert(std::is_trivially_copyable_v<GradientPayload>, "GradientPayload must be trivially copyable");

struct HostViewPayload {
    Rect rect{};
    uint32_t host_view_id = 0;
    float opacity = 1.0f;
};
static_assert(std::is_trivially_copyable_v<HostViewPayload>, "HostViewPayload must be trivially copyable");

struct ClipPayload {
    Rect rect{};
    float radius = 0.0f;
};
static_assert(std::is_trivially_copyable_v<ClipPayload>, "ClipPayload must be trivially copyable");

struct LayerPayload {
    Rect bounds{};
    float opacity = 1.0f;
    uint64_t layer_id = 0;
    float transform[6] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    float scroll[2] = {0.0f, 0.0f};
    uint8_t layer_dirty = 1;
};
static_assert(std::is_trivially_copyable_v<LayerPayload>, "LayerPayload must be trivially copyable");

struct DrawBatchRange {
    uint32_t start = 0;
    uint32_t count = 0;
    uint64_t sort_key = 0;
    GPUCommandType type = GPUCommandType::BeginFrame;
};

struct GPUCommandList {
    std::vector<GPUCommand> commands;
    FrameArena arena;

    // Interned resource string tables (one entry per unique font/image per frame).
    // Callers such as resolveImagePathsInCommandList may mutate image_table in place
    // after GPUCompiler::compile() completes.
    std::vector<std::string> font_table;
    std::vector<std::string> image_table;

    // Batched UberQuad instances for UberQuadBatch commands.
    std::vector<UberQuadInstance> uber_instance_pool;

    // Optional debug sort view (populated only when DONG_GPU_BUILD_DRAW_BATCHES=1).
    std::vector<uint32_t> sorted_draw_indices;
    std::vector<DrawBatchRange> draw_batches;

    // O(1) per-frame reset: preserves vector capacities and arena chunks.
    void reset() {
        commands.clear();
        arena.reset();
        font_table.clear();
        image_table.clear();
        font_intern_map_.clear();
        image_intern_map_.clear();
        uber_instance_pool.clear();
        sorted_draw_indices.clear();
        draw_batches.clear();
    }

    FontId internFont(std::string_view path) {
        return internTableEntry(path, font_table, font_intern_map_, kInvalidFontId);
    }

    ImageId internImage(std::string_view src) {
        return internTableEntry(src, image_table, image_intern_map_, kInvalidImageId);
    }

    const std::string& getFontPath(FontId id) const {
        static const std::string kEmpty;
        return (id < font_table.size()) ? font_table[id] : kEmpty;
    }

    const std::string& getImageSrc(ImageId id) const {
        static const std::string kEmpty;
        return (id < image_table.size()) ? image_table[id] : kEmpty;
    }

    template <typename T>
    const T& payload(const GPUCommand& cmd) const {
        return arena.get<T>(cmd.payload_offset);
    }

    template <typename T>
    T& payloadMut(GPUCommand& cmd) {
        return arena.getMut<T>(cmd.payload_offset);
    }

    const GlyphInstance* glyphs(const TextPayload& text) const {
        if (text.glyph_count == 0 || text.glyphs_offset == FrameArena::kInvalidOffset) {
            return nullptr;
        }
        return arena.getSpan<GlyphInstance>(text.glyphs_offset);
    }

    const FontId* fontIds(const TextPayload& text) const {
        if (text.font_id_count == 0 || text.font_ids_offset == FrameArena::kInvalidOffset) {
            return nullptr;
        }
        return arena.getSpan<FontId>(text.font_ids_offset);
    }

    // O(1) lookup of a glyph's resolved font path from font_table.
    const std::string& resolveGlyphFont(const TextPayload& text, uint16_t font_path_index) const {
        if (const FontId* ids = fontIds(text); ids && font_path_index < text.font_id_count) {
            const FontId fid = ids[font_path_index];
            if (fid != kInvalidFontId) {
                return getFontPath(fid);
            }
        }
        return getFontPath(text.primary_font_id);
    }

    const GradientColorStop* gradientStops(const GradientPayload& grad) const {
        if (grad.stop_count == 0 || grad.stops_offset == FrameArena::kInvalidOffset) {
            return nullptr;
        }
        return arena.getSpan<GradientColorStop>(grad.stops_offset);
    }

    void markIsolatedLayerDirty(uint64_t layer_id) {
        if (layer_id == 0) {
            return;
        }
        for (auto& cmd : commands) {
            if ((cmd.type == GPUCommandType::BeginIsolatedLayer ||
                 cmd.type == GPUCommandType::EndIsolatedLayer) &&
                cmd.payload_offset != FrameArena::kInvalidOffset) {
                auto& lp = payloadMut<LayerPayload>(cmd);
                if (lp.layer_id == layer_id) {
                    lp.layer_dirty = 1;
                }
            }
        }
    }

private:
    static constexpr size_t kLinearInternThreshold = 16;

    static uint32_t internTableEntry(std::string_view sv,
                                     std::vector<std::string>& table,
                                     std::unordered_map<std::string, uint32_t>& map,
                                     uint32_t invalid_id) {
        if (sv.empty()) {
            return invalid_id;
        }
        if (table.size() <= kLinearInternThreshold) {
            for (uint32_t i = 0; i < static_cast<uint32_t>(table.size()); ++i) {
                if (table[i] == sv) {
                    return i;
                }
            }
            const uint32_t id = static_cast<uint32_t>(table.size());
            table.emplace_back(sv);
            if (table.size() > kLinearInternThreshold) {
                map.reserve(table.size() * 2);
                for (uint32_t i = 0; i < static_cast<uint32_t>(table.size()); ++i) {
                    map.emplace(table[i], i);
                }
            }
            return id;
        }
        std::string key(sv);
        auto it = map.find(key);
        if (it != map.end()) {
            return it->second;
        }
        const uint32_t id = static_cast<uint32_t>(table.size());
        table.push_back(key);
        map.emplace(std::move(key), id);
        return id;
    }

    std::unordered_map<std::string, FontId> font_intern_map_;
    std::unordered_map<std::string, ImageId> image_intern_map_;
};

// Compiles a DisplayList (+ optional LayerTree) into a compact GPUCommandList.
class GPUCompiler {
public:
    void compile(const DisplayList& dl, GPUCommandList& out, const LayerTree* layer_tree = nullptr) {
        DONG_LOG_DEBUG("[GPUCompiler] compile: items=%zu", dl.items.size());
        out.reset();
        out.commands.reserve(dl.items.size() + 4);

        auto find_layer_by_id = [layer_tree](uint64_t id) -> const LayerNode* {
            if (!layer_tree || !id) {
                return nullptr;
            }
            return layer_tree->findById(id);
        };

        int rect_count = 0;
        int round_rect_count = 0;
        int shadow_count_items = 0;
        int image_count = 0;
        int text_count = 0;

        std::vector<float> draw_opacity_stack;
        draw_opacity_stack.push_back(1.0f);
        std::vector<bool> layer_isolate_stack;
        std::vector<uint64_t> layer_id_stack;
        std::vector<bool> layer_dirty_stack;

        auto apply_opacity = [](const Color& base_color, float opacity) {
            Color result = base_color;
            float clamped = std::clamp(opacity, 0.0f, 1.0f);
            // Keep colors in straight-alpha space; GPU pipelines apply alpha blending
            // (and text.slang premultiplies by alpha in-shader), so premultiplying RGB
            // here would double-darken opacity < 1 elements by opacity^2.
            result.a *= clamped;
            return result;
        };

        auto current_opacity = [&draw_opacity_stack]() {
            return draw_opacity_stack.empty() ? 1.0f : draw_opacity_stack.back();
        };

        static const bool kBuildDrawBatches = (std::getenv("DONG_GPU_BUILD_DRAW_BATCHES") != nullptr);
        const bool build_draw_batches = kBuildDrawBatches;

        auto make_sort_key = [build_draw_batches](GPUCommandType type, uint32_t resource_id) -> uint64_t {
            if (!build_draw_batches) {
                return 0;
            }

            uint64_t pipeline_id = 0;
            switch (type) {
            case GPUCommandType::DrawInstancedQuads:      pipeline_id = 1; break;
            case GPUCommandType::DrawRoundedRectQuad:     pipeline_id = 2; break;
            case GPUCommandType::DrawImageQuad:           pipeline_id = 3; break;
            case GPUCommandType::DrawText:                pipeline_id = 4; break;
            case GPUCommandType::DrawShadowQuad:          pipeline_id = 5; break;
            case GPUCommandType::DrawGradientQuad:        pipeline_id = 6; break;
            case GPUCommandType::DrawConicGradientQuad:   pipeline_id = 7; break;
            case GPUCommandType::ApplyMaskConicGradient:  pipeline_id = 8; break;
            case GPUCommandType::DrawNineSliceQuad:       pipeline_id = 9; break;
            case GPUCommandType::UberQuadBatch:           pipeline_id = 10; break;
            case GPUCommandType::DrawHostView:            pipeline_id = 11; break;
            default:                                      pipeline_id = 0; break;
            }

            const uint64_t res_key = (resource_id != UINT32_MAX) ? static_cast<uint64_t>(resource_id + 1u) : 0ull;
            return (res_key << 8) | (pipeline_id & 0xffu);
        };

        bool has_mask_conic_apply = false;
        for (const auto& it : dl.items) {
            if (it.type == DisplayItemType::ApplyMaskConicGradient) {
                has_mask_conic_apply = true;
                break;
            }
        }
        const char* uber_env = std::getenv("DONG_DONT_USE_UBER_QUAD");
        const bool uber_enabled_by_env = (!uber_env || uber_env[0] == '0' || uber_env[0] == '\0');
        // Mask-general path relies on isolated-layer-local coordinates. Temporarily
        // bypass uber batching for those lists to avoid coordinate-space mismatch.
        const bool emit_uber_batches = uber_enabled_by_env && !has_mask_conic_apply;
        size_t uber_pool_batch_start = 0;

        auto flush_uber_batch = [&]() {
            if (!emit_uber_batches) {
                return;
            }
            if (out.uber_instance_pool.size() <= uber_pool_batch_start) {
                return;
            }
            GPUCommand batch{};
            batch.type = GPUCommandType::UberQuadBatch;
            batch.payload_offset = static_cast<uint32_t>(uber_pool_batch_start);
            batch.payload_count = static_cast<uint32_t>(out.uber_instance_pool.size() - uber_pool_batch_start);
            batch.sort_key = make_sort_key(batch.type, UINT32_MAX);
            out.commands.push_back(batch);
            uber_pool_batch_start = out.uber_instance_pool.size();
        };

        auto append_uber_rect = [&](const Rect& r, const Color& color, float material, float radius,
                                    float stroke, float blur) {
            if (out.uber_instance_pool.size() - uber_pool_batch_start >= kUberQuadMaxInstancesPerBatch) {
                flush_uber_batch();
            }
            UberQuadInstance inst{};
            inst.rect[0] = r.x;
            inst.rect[1] = r.y;
            inst.rect[2] = r.width;
            inst.rect[3] = r.height;
            inst.color[0] = color.r;
            inst.color[1] = color.g;
            inst.color[2] = color.b;
            inst.color[3] = color.a;
            inst.params[0] = material;
            inst.params[1] = radius;
            inst.params[2] = stroke;
            inst.params[3] = blur;
            out.uber_instance_pool.push_back(inst);
        };

        std::vector<FontId> tmp_font_ids;

        GPUCommand begin_frame{};
        begin_frame.type = GPUCommandType::BeginFrame;
        out.commands.push_back(begin_frame);

        GPUCommand begin_pass{};
        begin_pass.type = GPUCommandType::BeginPass;
        out.commands.push_back(begin_pass);

        for (const auto& item : dl.items) {
            switch (item.type) {
            case DisplayItemType::PushLayer: {
                const float clamped = std::clamp(item.layer.opacity, 0.0f, 1.0f);
                const float parent = current_opacity();
                const bool isolate = item.layer.isolate;
                const uint64_t layer_id = item.layer.id;
                const bool is_dirty = item.layer.is_dirty;

                const LayerNode* layer_node = find_layer_by_id(layer_id);

                if (isolate) {
                    flush_uber_batch();
                    LayerPayload lp{};
                    lp.bounds = item.layer.bounds;
                    lp.opacity = clamped;
                    lp.layer_id = layer_id;
                    lp.layer_dirty = is_dirty ? 1 : 0;
                    if (layer_node) {
                        for (int i = 0; i < 6; ++i) {
                            lp.transform[i] = layer_node->transform.m[i];
                        }
                        lp.scroll[0] = layer_node->scroll_x;
                        lp.scroll[1] = layer_node->scroll_y;
                    }
                    GPUCommand cmd{};
                    cmd.type = GPUCommandType::BeginIsolatedLayer;
                    cmd.payload_offset = out.arena.emplace(lp);
                    cmd.payload_count = 1;
                    out.commands.push_back(cmd);
                }
                const float next_opacity = isolate ? parent : parent * clamped;
                draw_opacity_stack.push_back(next_opacity);
                layer_isolate_stack.push_back(isolate);
                layer_id_stack.push_back(layer_id);
                layer_dirty_stack.push_back(is_dirty);
                break;
            }
            case DisplayItemType::PopLayer: {
                if (!layer_isolate_stack.empty()) {
                    const bool isolate = layer_isolate_stack.back();
                    layer_isolate_stack.pop_back();
                    uint64_t layer_id = 0;
                    bool is_dirty = true;
                    if (!layer_id_stack.empty()) {
                        layer_id = layer_id_stack.back();
                        layer_id_stack.pop_back();
                    }
                    if (!layer_dirty_stack.empty()) {
                        is_dirty = layer_dirty_stack.back();
                        layer_dirty_stack.pop_back();
                    }
                    if (draw_opacity_stack.size() > 1) {
                        draw_opacity_stack.pop_back();
                    }
                    if (isolate) {
                        flush_uber_batch();
                        LayerPayload lp{};
                        lp.layer_id = layer_id;
                        lp.layer_dirty = is_dirty ? 1 : 0;
                        const LayerNode* layer_node = find_layer_by_id(layer_id);
                        if (layer_node) {
                            for (int i = 0; i < 6; ++i) {
                                lp.transform[i] = layer_node->transform.m[i];
                            }
                            lp.scroll[0] = layer_node->scroll_x;
                            lp.scroll[1] = layer_node->scroll_y;
                        }
                        GPUCommand cmd{};
                        cmd.type = GPUCommandType::EndIsolatedLayer;
                        cmd.payload_offset = out.arena.emplace(lp);
                        cmd.payload_count = 1;
                        out.commands.push_back(cmd);
                    }
                }
                break;
            }
            case DisplayItemType::PushClipRect:
            case DisplayItemType::PushClipRoundedRect: {
                flush_uber_batch();
                ClipPayload cp{};
                cp.rect = item.clip.rect;
                cp.radius = item.clip.is_rounded ? item.clip.radius : 0.0f;
                GPUCommand cmd{};
                cmd.type = GPUCommandType::PushClipRect;
                cmd.flags = item.clip.is_rounded ? 1 : 0;
                cmd.payload_offset = out.arena.emplace(cp);
                cmd.payload_count = 1;
                out.commands.push_back(cmd);
                break;
            }
            case DisplayItemType::PopClip: {
                flush_uber_batch();
                GPUCommand cmd{};
                cmd.type = GPUCommandType::PopClip;
                out.commands.push_back(cmd);
                break;
            }
            case DisplayItemType::DrawRect: {
                const Color col = apply_opacity(item.rect.color, current_opacity());
                if (emit_uber_batches) {
                    append_uber_rect(item.rect.rect, col, UberQuadMaterial::kSolid, 0.0f, 0.0f, 0.0f);
                } else {
                    QuadPayload qp{};
                    qp.rect = item.rect.rect;
                    qp.color = col;
                    GPUCommand cmd{};
                    cmd.type = GPUCommandType::DrawInstancedQuads;
                    cmd.payload_offset = out.arena.emplace(qp);
                    cmd.payload_count = 1;
                    cmd.sort_key = make_sort_key(cmd.type, UINT32_MAX);
                    out.commands.push_back(cmd);
                }
                ++rect_count;
                break;
            }
            case DisplayItemType::DrawRoundedRect: {
                DONG_LOG_DEBUG("[DISPLAY_LIST] DrawRoundedRect: rect=(%.1f,%.1f,%.1f,%.1f) radius=%.1f",
                    item.rounded_rect.rect.x, item.rounded_rect.rect.y,
                    item.rounded_rect.rect.width, item.rounded_rect.rect.height,
                    item.rounded_rect.radius);
                const Color col = apply_opacity(item.rounded_rect.color, current_opacity());
                if (emit_uber_batches) {
                    append_uber_rect(item.rounded_rect.rect, col, UberQuadMaterial::kRounded,
                                     item.rounded_rect.radius, item.rounded_rect.stroke_width, 0.0f);
                } else {
                    QuadPayload qp{};
                    qp.rect = item.rounded_rect.rect;
                    qp.color = col;
                    qp.radius = item.rounded_rect.radius;
                    qp.stroke_width = item.rounded_rect.stroke_width;
                    GPUCommand cmd{};
                    cmd.type = GPUCommandType::DrawRoundedRectQuad;
                    cmd.payload_offset = out.arena.emplace(qp);
                    cmd.payload_count = 1;
                    cmd.sort_key = make_sort_key(cmd.type, UINT32_MAX);
                    out.commands.push_back(cmd);
                }
                ++round_rect_count;
                break;
            }
            case DisplayItemType::DrawShadow: {
                const Color col = apply_opacity(item.shadow.color, current_opacity());
                if (emit_uber_batches) {
                    append_uber_rect(item.shadow.rect, col, UberQuadMaterial::kShadow,
                                     item.shadow.radius, 0.0f, item.shadow.blur);
                } else {
                    QuadPayload qp{};
                    qp.rect = item.shadow.rect;
                    qp.color = col;
                    qp.radius = item.shadow.radius;
                    qp.blur = item.shadow.blur;
                    GPUCommand cmd{};
                    cmd.type = GPUCommandType::DrawShadowQuad;
                    cmd.payload_offset = out.arena.emplace(qp);
                    cmd.payload_count = 1;
                    cmd.sort_key = make_sort_key(cmd.type, UINT32_MAX);
                    out.commands.push_back(cmd);
                }
                ++round_rect_count;
                ++shadow_count_items;
                break;
            }
            case DisplayItemType::DrawImage: {
                flush_uber_batch();
                const ImageId img_id = out.internImage(item.image.src);
                ImagePayload ip{};
                ip.rect = item.image.rect;
                ip.color = Color{1.0f, 1.0f, 1.0f, 1.0f};
                ip.image_id = img_id;
                ip.opacity = item.image.opacity * current_opacity();
                ip.position_x = item.image.position_x;
                ip.position_y = item.image.position_y;
                ip.fit = item.image.fit;
                ip.sampling = item.image.sampling;
                GPUCommand cmd{};
                cmd.type = GPUCommandType::DrawImageQuad;
                cmd.payload_offset = out.arena.emplace(ip);
                cmd.payload_count = 1;
                cmd.resource_id = img_id;
                cmd.sort_key = make_sort_key(cmd.type, img_id);
                out.commands.push_back(cmd);
                ++image_count;
                break;
            }
            case DisplayItemType::DrawNineSlice: {
                flush_uber_batch();
                const ImageId img_id = out.internImage(item.nine_slice.src);
                NineSlicePayload np{};
                np.rect = item.nine_slice.rect;
                np.color = Color{1.0f, 1.0f, 1.0f, 1.0f};
                np.image_id = img_id;
                np.opacity = item.nine_slice.opacity * current_opacity();
                np.sampling = item.nine_slice.sampling;
                np.slice_top = item.nine_slice.slice_top;
                np.slice_right = item.nine_slice.slice_right;
                np.slice_bottom = item.nine_slice.slice_bottom;
                np.slice_left = item.nine_slice.slice_left;
                np.width_top = item.nine_slice.width_top;
                np.width_right = item.nine_slice.width_right;
                np.width_bottom = item.nine_slice.width_bottom;
                np.width_left = item.nine_slice.width_left;
                GPUCommand cmd{};
                cmd.type = GPUCommandType::DrawNineSliceQuad;
                cmd.payload_offset = out.arena.emplace(np);
                cmd.payload_count = 1;
                cmd.resource_id = img_id;
                cmd.sort_key = make_sort_key(cmd.type, img_id);
                out.commands.push_back(cmd);
                ++image_count;
                break;
            }
            case DisplayItemType::DrawGlyphRun: {
                flush_uber_batch();
                const auto& gr = item.glyph_run;
                TextPayload tp{};
                tp.rect = gr.rect;
                tp.color = apply_opacity(gr.color, current_opacity());
                tp.font_size = gr.font_size;
                tp.baseline_x = gr.baseline_x;
                tp.baseline_y = gr.baseline_y;
                tp.units_per_em = gr.units_per_em;
                tp.scale_to_pixels = gr.scale_to_pixels;

                // Pre-resolve and intern font paths once per frame into GPUCommandList::font_table.
                if (!gr.font_paths.empty()) {
                    tmp_font_ids.clear();
                    tmp_font_ids.reserve(gr.font_paths.size());
                    for (const auto& fp : gr.font_paths) {
                        tmp_font_ids.push_back(out.internFont(fp));
                    }
                    tp.font_ids_offset = out.arena.pushSpan(tmp_font_ids.data(), tmp_font_ids.size());
                    tp.font_id_count = static_cast<uint32_t>(tmp_font_ids.size());
                    tp.primary_font_id = tmp_font_ids[0];
                }
                if (tp.primary_font_id == kInvalidFontId && !gr.font_path.empty()) {
                    tp.primary_font_id = out.internFont(gr.font_path);
                }
                if (tp.primary_font_id == kInvalidFontId && !gr.font_family.empty()) {
                    const std::string resolved = resolveFontPath(gr.font_family, gr.font_weight, gr.font_style);
                    if (!resolved.empty()) {
                        tp.primary_font_id = out.internFont(resolved);
                    }
                }

                if (!gr.glyphs.empty()) {
                    tp.glyphs_offset = out.arena.pushSpan(gr.glyphs.data(), gr.glyphs.size());
                    tp.glyph_count = static_cast<uint32_t>(gr.glyphs.size());
                }

                tp.has_text_shadow = gr.has_text_shadow ? 1 : 0;
                tp.text_shadow_offset_x = gr.text_shadow_offset_x;
                tp.text_shadow_offset_y = gr.text_shadow_offset_y;
                tp.text_shadow_blur = gr.text_shadow_blur;
                tp.text_shadow_color = apply_opacity(gr.text_shadow_color, current_opacity());
                tp.text_renderer_mode = gr.text_renderer_mode;

                GPUCommand cmd{};
                cmd.type = GPUCommandType::DrawText;
                cmd.flags = static_cast<uint8_t>(gr.text_renderer_mode);
                cmd.payload_offset = out.arena.emplace(tp);
                cmd.payload_count = tp.glyph_count;
                cmd.resource_id = tp.primary_font_id;
                cmd.sort_key = make_sort_key(cmd.type, tp.primary_font_id);
                out.commands.push_back(cmd);
                ++text_count;
                break;
            }
            case DisplayItemType::DrawLinearGradient: {
                flush_uber_batch();
                GradientPayload gp{};
                gp.rect = item.gradient.rect;
                gp.radius = item.gradient.radius;
                gp.angle_deg = item.gradient.angle_deg;
                const int sc = std::clamp(item.gradient.stop_count, 0, kMaxGradientStops);
                if (sc > 0) {
                    GradientColorStop stops[kMaxGradientStops];
                    for (int i = 0; i < sc; ++i) {
                        stops[i].color = apply_opacity(item.gradient.stops[i].color, current_opacity());
                        stops[i].position = item.gradient.stops[i].position;
                    }
                    gp.stops_offset = out.arena.pushSpan(stops, static_cast<size_t>(sc));
                    gp.stop_count = static_cast<uint32_t>(sc);
                }
                GPUCommand cmd{};
                cmd.type = GPUCommandType::DrawGradientQuad;
                cmd.aux = static_cast<uint16_t>(sc);
                cmd.payload_offset = out.arena.emplace(gp);
                cmd.payload_count = 1;
                cmd.sort_key = make_sort_key(cmd.type, UINT32_MAX);
                out.commands.push_back(cmd);
                break;
            }
            case DisplayItemType::DrawConicGradient:
            case DisplayItemType::ApplyMaskConicGradient: {
                flush_uber_batch();
                const bool is_mask = (item.type == DisplayItemType::ApplyMaskConicGradient);
                GradientPayload gp{};
                gp.rect = item.conic_gradient.rect;
                gp.radius = item.conic_gradient.radius;
                gp.angle_deg = item.conic_gradient.from_angle_deg;
                gp.center_x_px = item.conic_gradient.center_x_px;
                gp.center_y_px = item.conic_gradient.center_y_px;
                gp.repeating = item.conic_gradient.repeating ? 1.0f : 0.0f;
                const int sc = std::clamp(item.conic_gradient.stop_count, 0, kMaxGradientStops);
                if (sc > 0) {
                    GradientColorStop stops[kMaxGradientStops];
                    for (int i = 0; i < sc; ++i) {
                        stops[i].color = apply_opacity(item.conic_gradient.stops[i].color, current_opacity());
                        stops[i].position = item.conic_gradient.stops[i].position;
                    }
                    gp.stops_offset = out.arena.pushSpan(stops, static_cast<size_t>(sc));
                    gp.stop_count = static_cast<uint32_t>(sc);
                }
                GPUCommand cmd{};
                cmd.type = is_mask ? GPUCommandType::ApplyMaskConicGradient
                                   : GPUCommandType::DrawConicGradientQuad;
                cmd.flags = is_mask ? 1 : 0;
                cmd.aux = static_cast<uint16_t>(sc);
                cmd.payload_offset = out.arena.emplace(gp);
                cmd.payload_count = 1;
                cmd.sort_key = make_sort_key(cmd.type, UINT32_MAX);
                out.commands.push_back(cmd);
                break;
            }
            case DisplayItemType::DrawHostView: {
                flush_uber_batch();
                HostViewPayload hp{};
                hp.rect = item.host_view.rect;
                hp.host_view_id = item.host_view.host_view_id;
                hp.opacity = item.host_view.opacity * current_opacity();
                GPUCommand cmd{};
                cmd.type = GPUCommandType::DrawHostView;
                cmd.payload_offset = out.arena.emplace(hp);
                cmd.payload_count = 1;
                cmd.resource_id = hp.host_view_id;
                cmd.sort_key = make_sort_key(cmd.type, hp.host_view_id);
                out.commands.push_back(cmd);
                break;
            }
            default:
                break;
            }
        }

        flush_uber_batch();

        GPUCommand end_pass{};
        end_pass.type = GPUCommandType::EndPass;
        out.commands.push_back(end_pass);

        GPUCommand end_frame{};
        end_frame.type = GPUCommandType::EndFrame;
        out.commands.push_back(end_frame);

        if (build_draw_batches) {
            for (uint32_t i = 0; i < static_cast<uint32_t>(out.commands.size()); ++i) {
                switch (out.commands[i].type) {
                case GPUCommandType::DrawInstancedQuads:
                case GPUCommandType::DrawRoundedRectQuad:
                case GPUCommandType::DrawShadowQuad:
                case GPUCommandType::DrawImageQuad:
                case GPUCommandType::DrawNineSliceQuad:
                case GPUCommandType::DrawText:
                case GPUCommandType::DrawGradientQuad:
                case GPUCommandType::DrawConicGradientQuad:
                case GPUCommandType::ApplyMaskConicGradient:
                case GPUCommandType::DrawHostView:
                case GPUCommandType::UberQuadBatch:
                    out.sorted_draw_indices.push_back(i);
                    break;
                default:
                    break;
                }
            }

            std::sort(out.sorted_draw_indices.begin(), out.sorted_draw_indices.end(),
                      [&out](uint32_t a, uint32_t b) {
                          const GPUCommand& ca = out.commands[a];
                          const GPUCommand& cb = out.commands[b];
                          if (ca.sort_key < cb.sort_key) return true;
                          if (ca.sort_key > cb.sort_key) return false;
                          return a < b;
                      });

            if (!out.sorted_draw_indices.empty()) {
                DrawBatchRange current{};
                const uint32_t first_index = out.sorted_draw_indices[0];
                current.start = 0;
                current.count = 1;
                current.sort_key = out.commands[first_index].sort_key;
                current.type = out.commands[first_index].type;

                for (uint32_t i = 1; i < static_cast<uint32_t>(out.sorted_draw_indices.size()); ++i) {
                    const uint32_t cmd_index = out.sorted_draw_indices[i];
                    const GPUCommand& cmd = out.commands[cmd_index];
                    if (cmd.sort_key == current.sort_key && cmd.type == current.type) {
                        ++current.count;
                    } else {
                        out.draw_batches.push_back(current);
                        current.start = i;
                        current.count = 1;
                        current.sort_key = cmd.sort_key;
                        current.type = cmd.type;
                    }
                }
                out.draw_batches.push_back(current);
            }
        }

        int shadow_count_cmds = 0, gradient_count = 0, clip_count = 0, layer_count = 0;
        for (const auto& c : out.commands) {
            if (c.type == GPUCommandType::DrawShadowQuad) {
                ++shadow_count_cmds;
            } else if (c.type == GPUCommandType::DrawGradientQuad ||
                       c.type == GPUCommandType::DrawConicGradientQuad ||
                       c.type == GPUCommandType::ApplyMaskConicGradient) {
                ++gradient_count;
            } else if (c.type == GPUCommandType::PushClipRect) {
                ++clip_count;
            } else if (c.type == GPUCommandType::BeginIsolatedLayer) {
                ++layer_count;
            }
        }

        const int shadow_total = shadow_count_cmds + shadow_count_items;
        DONG_LOG_INFO("[GPUCompiler] rect=%d round=%d shadow=%d gradient=%d image=%d text=%d clip=%d layer=%d -> %zu cmds, %zu batches (arena=%zu B, fonts=%zu, imgs=%zu)",
                      rect_count,
                      round_rect_count,
                      shadow_total,
                      gradient_count,
                      image_count,
                      text_count,
                      clip_count,
                      layer_count,
                      out.commands.size(),
                      out.draw_batches.size(),
                      out.arena.bytesUsed(),
                      out.font_table.size(),
                      out.image_table.size());
    }
};

} // namespace dong::render
