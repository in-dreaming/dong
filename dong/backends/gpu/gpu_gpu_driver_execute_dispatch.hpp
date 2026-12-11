#pragma once

#include "dong_gpu_driver.h"
#include "../../src/render/gpu_ir.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#ifdef DONG_HAS_IN_DREAMING_GPU
#include "gpu/gpu.h"
#include "gpu/rendergraph/gpu_render_graph.h"
#endif

namespace dong::gpu_backend {

class GpuGPUDriverImpl;

#ifdef DONG_HAS_IN_DREAMING_GPU

struct GpuOffscreenState {
    DongGPUTexture target = nullptr;
    GpuTextureHandle target_view{};
    uint32_t width = 0;
    uint32_t height = 0;
    bool active = false;
};

struct IsolatedLayerPlan {
    size_t begin_cmd_idx = 0;
    size_t end_cmd_idx = 0;
    int parent_index = -1; // -1 = root UIMain
    dong::render::Rect bounds{};
    float opacity = 1.0f;
    float transform[6] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    uint64_t layer_id = 0;
    bool dirty = true;
    bool reused_cache = false;
    bool valid_offscreen = false;
    uint32_t tex_width = 0;
    uint32_t tex_height = 0;
    uint32_t alloc_width = 0;
    uint32_t alloc_height = 0;
    size_t pool_slot = static_cast<size_t>(-1);
    DongGPUTexture texture = nullptr;
    GpuGraphResource graph_res = GPU_GRAPH_NULL_RESOURCE;
    std::vector<size_t> direct_children;
};

struct ScissorRect {
    int32_t min_x = 0;
    int32_t min_y = 0;
    int32_t max_x = 0;
    int32_t max_y = 0;

    bool empty() const { return max_x <= min_x || max_y <= min_y; }
};

struct GpuExecuteContext {
    GpuRenderPassEncoder pass = nullptr;
    GpuDevice device = nullptr;
    uint32_t viewport_w = 1;
    uint32_t viewport_h = 1;
    float transform[6] = {1, 0, 0, 0, 1, 0};
    std::vector<std::array<float, 6>> transform_stack;
    bool in_pass = false;
    int skip_draw_depth = 0;

    struct ClipEntry {
        // Intersected hardware scissor rect in current render-target pixel coordinates
        ScissorRect scissor{};
        // Optional shader clip (rounded corner clips, or rotated rectangular clips)
        bool has_shader_clip = false;
        dong::render::Rect shader_clip_rect{};
        float shader_clip_radius = 0.0f;
    };
    std::vector<ClipEntry> clip_stack;

    float layer_opacity = 1.0f;
    std::vector<float> layer_opacity_stack;

    const std::unordered_map<size_t, const IsolatedLayerPlan*>* planned_layers = nullptr;

    void writeViewport(float out[4]) const;
    const float* currentTransform() const;
    void pushTransform(const float m[6]);
    void popTransform();
    ScissorRect activeScissor() const;
    bool commitRenderState(GpuBufferHandle vb = {}, uint64_t vb_offset = 0) const;
    void fillClipUniform(float clip_rects[4][4], float clip_radii[4], float clip_meta[4]) const;
};

class ExecuteDispatcher {
public:
    void dispatch(GpuGPUDriverImpl& driver, GpuExecuteContext& ctx, const dong::render::GPUCommandList& list);
    void dispatchRange(GpuGPUDriverImpl& driver, GpuExecuteContext& ctx, const dong::render::GPUCommandList& list,
                       size_t start_idx, size_t end_idx);
};

void drawTextMsdf(GpuGPUDriverImpl& driver, GpuExecuteContext& ctx,
                  const dong::render::GPUCommandList& list,
                  const dong::render::TextPayload& text,
                  const dong::render::GlyphInstance* glyphs,
                  uint32_t glyph_count);

#endif

} // namespace dong::gpu_backend
