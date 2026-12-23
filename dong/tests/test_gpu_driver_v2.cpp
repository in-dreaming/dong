#include "../include/dong_gpu_wgpu_ops_v2.h"
#include "../backends/gpu/dong_gpu_wgpu_ops_v2.hpp"
#include "../backends/gpu/gpu_driver_v2.hpp"
#include "../src/render/render_ir_v2.hpp"
#include "../src/render/slug/slug_cache_v2.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#define CHECK(expr)                                                                     \
    do {                                                                                \
        if (!(expr)) {                                                                  \
            std::fprintf(stderr, "CHECK failed [%s:%d]: %s\n", __FILE__, __LINE__, #expr); \
            std::abort();                                                               \
        }                                                                               \
    } while (0)

using namespace dong::gpu_backend::v2;
using namespace dong::gpu_backend::embedded_shaders;
using namespace dong::render::v2;
using namespace dong::render::slug;

namespace {

struct MockPipelineInfo {
    std::string name;
    size_t binding_count = 0;
    DongGpuBlendModeV2 blend_mode = DongGpuBlendModeV2::PremulAlpha;
    bool triangle_strip = false;
    uint32_t vs_magic = 0;
    uint32_t fs_magic = 0;
    std::vector<DongGpuShaderBindingDescV2> bindings;
};

struct MockTextureUpload {
    DongGpuHandleV2 tex = 0;
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    size_t row_pitch = 0;
};

struct MockTextureCopy {
    DongGpuHandleV2 src_tex = 0;
    uint32_t src_x = 0;
    uint32_t src_y = 0;
    DongGpuHandleV2 dst_tex = 0;
    uint32_t dst_x = 0;
    uint32_t dst_y = 0;
    uint32_t w = 0;
    uint32_t h = 0;
};

struct MockBufferInfo {
    size_t size = 0;
    DongGpuBufferUsageV2 usage = DongGpuBufferUsageV2::Storage;
};

struct MockTextureInfo {
    uint32_t w = 0;
    uint32_t h = 0;
    DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM;
    bool render_target = false;
};

struct MockGpu {
    uint64_t next_handle = 1;
    uint64_t next_fence = 1;
    uint64_t completed_fence = 0;
    bool auto_complete_fences = true;

    std::unordered_map<DongGpuHandleV2, MockBufferInfo> buffers;
    std::unordered_map<DongGpuHandleV2, MockTextureInfo> textures;
    std::unordered_map<DongGpuHandleV2, DongGpuSamplerFilterV2> samplers;
    std::unordered_map<DongGpuHandleV2, MockPipelineInfo> pipelines;

    bool in_copy_pass = false;
    bool in_render_pass = false;
    uint32_t copy_pass_count = 0;
    uint32_t render_pass_count = 0;
    uint32_t draw_count = 0;
    uint32_t destroy_buffer_count = 0;
    uint32_t destroy_texture_count = 0;

    std::vector<MockTextureUpload> tex_uploads;
    std::vector<MockTextureCopy> tex_copies;
    std::vector<DongGpuDrawDescV2> recorded_draws;
    std::vector<std::vector<DongGpuBindingV2>> recorded_bindings;
    std::vector<DongGpuHandleV2> pass_targets;
    std::vector<std::pair<uint32_t, uint32_t>> pass_sizes;

    void resetFrameCounters() {
        copy_pass_count = 0;
        render_pass_count = 0;
        draw_count = 0;
        tex_uploads.clear();
        tex_copies.clear();
        recorded_draws.clear();
        recorded_bindings.clear();
        pass_targets.clear();
        pass_sizes.clear();
    }
};

DongGpuHandleV2 mockCreateBuffer(void* ctx, const DongGpuBufferDescV2* desc) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(desc && desc->size_bytes > 0);
    DongGpuHandleV2 h = g->next_handle++;
    g->buffers[h] = {desc->size_bytes, desc->usage};
    return h;
}

void mockDestroyBuffer(void* ctx, DongGpuHandleV2 buf) {
    auto* g = static_cast<MockGpu*>(ctx);
    auto it = g->buffers.find(buf);
    CHECK(it != g->buffers.end());
    g->buffers.erase(it);
    ++g->destroy_buffer_count;
}

DongGpuHandleV2 mockCreateTexture(void* ctx, const DongGpuTextureDescV2* desc) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(desc && desc->width > 0 && desc->height > 0);
    DongGpuHandleV2 h = g->next_handle++;
    g->textures[h] = {desc->width, desc->height, desc->format, desc->render_target != DONG_FALSE};
    return h;
}

void mockDestroyTexture(void* ctx, DongGpuHandleV2 tex) {
    auto* g = static_cast<MockGpu*>(ctx);
    auto it = g->textures.find(tex);
    CHECK(it != g->textures.end());
    g->textures.erase(it);
    ++g->destroy_texture_count;
}

DongGpuHandleV2 mockCreateSampler(void* ctx, DongGpuSamplerFilterV2 filter) {
    auto* g = static_cast<MockGpu*>(ctx);
    DongGpuHandleV2 h = g->next_handle++;
    g->samplers[h] = filter;
    return h;
}

void mockDestroySampler(void* ctx, DongGpuHandleV2 sampler) {
    auto* g = static_cast<MockGpu*>(ctx);
    auto it = g->samplers.find(sampler);
    CHECK(it != g->samplers.end());
    g->samplers.erase(it);
}

DongGpuHandleV2 mockCreatePipeline(void* ctx, const DongGpuPipelineDescV2* desc) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(desc && desc->vs_code.data && desc->vs_code.size >= 4);
    CHECK(desc->fs_code.data && desc->fs_code.size >= 4);
    CHECK(desc->bindings && desc->binding_count > 0);
    MockPipelineInfo info{};
    info.name = desc->name ? desc->name : "";
    info.binding_count = desc->binding_count;
    info.blend_mode = desc->blend_mode;
    info.triangle_strip = (desc->triangle_strip != DONG_FALSE);
    std::memcpy(&info.vs_magic, desc->vs_code.data, 4);
    std::memcpy(&info.fs_magic, desc->fs_code.data, 4);
    info.bindings.assign(desc->bindings, desc->bindings + desc->binding_count);
    DongGpuHandleV2 h = g->next_handle++;
    g->pipelines[h] = std::move(info);
    return h;
}

void mockDestroyPipeline(void* ctx, DongGpuHandleV2 pipe) {
    auto* g = static_cast<MockGpu*>(ctx);
    auto it = g->pipelines.find(pipe);
    CHECK(it != g->pipelines.end());
    g->pipelines.erase(it);
}

void mockBeginCopyPass(void* ctx) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(!g->in_copy_pass && !g->in_render_pass);
    g->in_copy_pass = true;
    ++g->copy_pass_count;
}

void mockUploadBufferRegion(void* ctx, DongGpuHandleV2 buf, size_t dst_offset,
                            const void* data, size_t size_bytes) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(g->in_copy_pass);
    CHECK(data && size_bytes > 0);
    auto it = g->buffers.find(buf);
    CHECK(it != g->buffers.end());
    CHECK(dst_offset + size_bytes <= it->second.size);
}

void mockUploadTextureSubrect(void* ctx, DongGpuHandleV2 tex,
                              uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                              const void* data, size_t row_pitch_bytes) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(g->in_copy_pass);
    CHECK(data && w > 0 && h > 0 && row_pitch_bytes > 0);
    auto it = g->textures.find(tex);
    CHECK(it != g->textures.end());
    CHECK(x + w <= it->second.w && y + h <= it->second.h);
    g->tex_uploads.push_back({tex, x, y, w, h, row_pitch_bytes});
}

void mockCopyTextureSubrect(void* ctx,
                            DongGpuHandleV2 src_tex, uint32_t src_x, uint32_t src_y,
                            DongGpuHandleV2 dst_tex, uint32_t dst_x, uint32_t dst_y,
                            uint32_t w, uint32_t h) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(g->in_copy_pass);
    CHECK(w > 0 && h > 0);
    if (src_tex != 0) {
        auto sit = g->textures.find(src_tex);
        CHECK(sit != g->textures.end());
        CHECK(src_x + w <= sit->second.w && src_y + h <= sit->second.h);
    }
    auto dit = g->textures.find(dst_tex);
    CHECK(dit != g->textures.end());
    CHECK(dst_x + w <= dit->second.w && dst_y + h <= dit->second.h);
    g->tex_copies.push_back({src_tex, src_x, src_y, dst_tex, dst_x, dst_y, w, h});
}

void mockEndCopyPass(void* ctx) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(g->in_copy_pass);
    g->in_copy_pass = false;
}

void mockBeginRenderPass(void* ctx, DongGpuHandleV2 target_rt,
                         const float clear_color[4], DongBool clear,
                         uint32_t width, uint32_t height) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(!g->in_copy_pass && !g->in_render_pass);
    CHECK(width > 0 && height > 0);
    if (clear != DONG_FALSE) CHECK(clear_color != nullptr);
    g->in_render_pass = true;
    ++g->render_pass_count;
    g->pass_targets.push_back(target_rt);
    g->pass_sizes.emplace_back(width, height);
}

void mockSetScissor(void* ctx, const DongGpuScissorV2*) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(g->in_render_pass);
}

void mockDrawInstanced(void* ctx, const DongGpuDrawDescV2* desc) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(g->in_render_pass);
    CHECK(desc && desc->vertex_count == 4 && desc->instance_count > 0);
    CHECK(g->pipelines.count(desc->pipeline) == 1);
    for (size_t i = 0; i < desc->binding_count; ++i) {
        const auto& b = desc->bindings[i];
        if (b.kind == DONG_GPU_BINDING_KIND_CONSTANT_BUFFER ||
            b.kind == DONG_GPU_BINDING_KIND_BUFFER) {
            auto it = g->buffers.find(b.handle);
            CHECK(it != g->buffers.end());
            CHECK(b.buffer_offset + b.buffer_size <= it->second.size);
        } else if (b.kind == DONG_GPU_BINDING_KIND_TEXTURE) {
            CHECK(g->textures.count(b.handle) == 1);
        } else if (b.kind == DONG_GPU_BINDING_KIND_SAMPLER) {
            CHECK(g->samplers.count(b.handle) == 1);
        }
    }
    g->recorded_bindings.emplace_back(desc->bindings, desc->bindings + desc->binding_count);
    DongGpuDrawDescV2 copy = *desc;
    copy.bindings = g->recorded_bindings.back().data();
    g->recorded_draws.push_back(copy);
    ++g->draw_count;
}

void mockEndRenderPass(void* ctx) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(g->in_render_pass);
    g->in_render_pass = false;
}

uint64_t mockSubmitAndSignal(void* ctx) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(!g->in_copy_pass && !g->in_render_pass);
    const uint64_t f = g->next_fence++;
    if (g->auto_complete_fences) {
        g->completed_fence = f;
    }
    return f;
}

uint64_t mockQueryCompletedFence(void* ctx) {
    return static_cast<MockGpu*>(ctx)->completed_fence;
}

void mockWaitFence(void* ctx, uint64_t fence_value) {
    auto* g = static_cast<MockGpu*>(ctx);
    if (fence_value > g->completed_fence) {
        g->completed_fence = fence_value;
    }
}

DongGpuOpsV2 makeMockOps(MockGpu& g) {
    DongGpuOpsV2 ops{};
    ops.user_data = &g;
    ops.create_buffer = mockCreateBuffer;
    ops.destroy_buffer = mockDestroyBuffer;
    ops.create_texture = mockCreateTexture;
    ops.destroy_texture = mockDestroyTexture;
    ops.create_sampler = mockCreateSampler;
    ops.destroy_sampler = mockDestroySampler;
    ops.create_pipeline = mockCreatePipeline;
    ops.destroy_pipeline = mockDestroyPipeline;
    ops.begin_copy_pass = mockBeginCopyPass;
    ops.upload_buffer_region = mockUploadBufferRegion;
    ops.upload_texture_subrect = mockUploadTextureSubrect;
    ops.copy_texture_subrect = mockCopyTextureSubrect;
    ops.end_copy_pass = mockEndCopyPass;
    ops.begin_render_pass = mockBeginRenderPass;
    ops.set_scissor = mockSetScissor;
    ops.draw_instanced = mockDrawInstanced;
    ops.end_render_pass = mockEndRenderPass;
    ops.submit_and_signal = mockSubmitAndSignal;
    ops.query_completed_fence = mockQueryCompletedFence;
    ops.wait_fence = mockWaitFence;
    return ops;
}

void insertSampleGlyph(SlugCacheV2& cache, uint32_t glyph_id, GlyphEntryV2& out_entry) {
    std::vector<QuadraticBezier> curves;
    curves.push_back({{0.0f, 0.0f}, {0.5f, 0.8f}, {1.0f, 0.0f}});
    curves.push_back({{1.0f, 0.0f}, {0.5f, -0.1f}, {0.0f, 0.0f}});
    BBox box{0.0f, -0.1f, 1.0f, 0.8f};
    const bool ok = cache.insertGlyph(1u, glyph_id, curves, box, out_entry);
    CHECK(ok);
}

void buildGameUi2Stream(const GlyphEntryV2& glyph, DisplayListV2& dl, GPUCommandStreamV2& stream) {
    dl.reset();
    DrawListEmitterV2 emitter(dl);
    emitter.reset();

    // 22 solid rects (non-overlapping top/left grid)
    for (int i = 0; i < 22; ++i) {
        const float x = static_cast<float>((i % 11) * 90);
        const float y = static_cast<float>((i / 11) * 40);
        emitter.emitRect({x, y, 80.0f, 32.0f}, 0x334455FFu);
    }
    // 18 rounded rects (non-overlapping rows below)
    for (int i = 0; i < 18; ++i) {
        const float x = static_cast<float>((i % 9) * 110);
        const float y = 100.0f + static_cast<float>((i / 9) * 44);
        emitter.emitRoundedRect({x, y, 100.0f, 36.0f}, 0x2266AAFFu, {6, 6, 6, 6}, 0.0f);
    }
    // 28 non-overlapping text runs
    for (int i = 0; i < 28; ++i) {
        const float x = static_cast<float>((i % 7) * 140);
        const float y = 210.0f + static_cast<float>((i / 7) * 28);
        DongSlugGlyphInstanceV2 g[2] = {
            buildGlyphInstanceV2(glyph, x, y, 12.0f, 16.0f, 0.0f, 0.8f, 1.0f, -0.1f, 0xFFFFFFFFu),
            buildGlyphInstanceV2(glyph, x + 14.0f, y, 12.0f, 16.0f, 0.0f, 0.8f, 1.0f, -0.1f, 0xFFFFFFFFu),
        };
        emitter.emitGlyphRun({x, y, 28.0f, 16.0f}, 1u, g, 2u);
    }
    // 4 overlapping modal badges drawn on top of everything
    for (int i = 0; i < 4; ++i) {
        emitter.emitRoundedRect({120.0f + i * 24.0f, 10.0f, 40.0f, 20.0f}, 0xFF4444FFu, {4, 4, 4, 4}, 0.0f);
    }

    RenderBatchCompilerV2 compiler;
    compiler.compile(dl, stream);
}

uint32_t countFilterDraws(const MockGpu& gpu, DongGpuHandleV2 filter_pipe) {
    uint32_t n = 0;
    for (const auto& d : gpu.recorded_draws) {
        if (d.pipeline == filter_pipe) ++n;
    }
    return n;
}

} // namespace

int main() {
    MockGpu gpu;
    GpuDriverV2 driver;
    GpuDriverV2Config cfg{};
    cfg.shader_target = ShaderTarget::Spirv;
    cfg.uber_instance_ring_bytes = 4096u; // intentionally small to exercise ring growth & retirement
    cfg.max_pooled_layer_rts = 4u;
    cfg.layer_rt_idle_frames_before_evict = 4u;

    CHECK(driver.init(makeMockOps(gpu), cfg));

    // 1. Verify precompiled SPIR-V bytecode & exact DongGpuShaderBindingDescV2 slots (0 runtime compiler).
    CHECK(gpu.pipelines.size() == 4);
    bool saw_uber = false;
    bool saw_slug = false;
    bool saw_video = false;
    bool saw_filter = false;
    DongGpuHandleV2 filter_pipe_handle = kInvalidGpuHandleV2;
    for (const auto& [h, p] : gpu.pipelines) {
        CHECK(p.vs_magic == 0x07230203u && p.fs_magic == 0x07230203u);
        CHECK(p.blend_mode == DongGpuBlendModeV2::PremulAlpha);
        CHECK(p.triangle_strip);
        if (p.name == "uber_quad_v2") {
            saw_uber = true;
            CHECK(p.binding_count == 6);
            CHECK(p.bindings[0].slot == 0 && p.bindings[0].kind == DONG_GPU_BINDING_KIND_CONSTANT_BUFFER);
            CHECK(p.bindings[1].slot == 1 && p.bindings[1].kind == DONG_GPU_BINDING_KIND_BUFFER);
            CHECK(p.bindings[2].slot == 2 && p.bindings[2].kind == DONG_GPU_BINDING_KIND_BUFFER);
            CHECK(p.bindings[3].slot == 3 && p.bindings[3].kind == DONG_GPU_BINDING_KIND_BUFFER);
            CHECK(p.bindings[4].slot == 4 && p.bindings[4].kind == DONG_GPU_BINDING_KIND_TEXTURE);
            CHECK(p.bindings[5].slot == 5 && p.bindings[5].kind == DONG_GPU_BINDING_KIND_SAMPLER);
        } else if (p.name == "slug_text_v2") {
            saw_slug = true;
            CHECK(p.binding_count == 5);
            CHECK(p.bindings[0].slot == 0 && p.bindings[0].kind == DONG_GPU_BINDING_KIND_CONSTANT_BUFFER);
            CHECK(p.bindings[1].slot == 1 && p.bindings[1].kind == DONG_GPU_BINDING_KIND_BUFFER);
            CHECK(p.bindings[2].slot == 2 && p.bindings[2].kind == DONG_GPU_BINDING_KIND_BUFFER);
            CHECK(p.bindings[3].slot == 3 && p.bindings[3].kind == DONG_GPU_BINDING_KIND_TEXTURE);
            CHECK(p.bindings[4].slot == 4 && p.bindings[4].kind == DONG_GPU_BINDING_KIND_TEXTURE);
        } else if (p.name == "video_yuv_v2") {
            saw_video = true;
            CHECK(p.binding_count == 6);
        } else if (p.name == "filter_blur_v2") {
            saw_filter = true;
            filter_pipe_handle = h;
            CHECK(p.binding_count == 3);
        }
    }
    CHECK(saw_uber && saw_slug && saw_video && saw_filter && filter_pipe_handle != kInvalidGpuHandleV2);

    // 2. SlugCacheV2 + game_ui2 single render pass & <= 3 instanced draws.
    SlugCacheConfig scfg{};
    scfg.curve_max_rows = 256;
    scfg.band_max_rows = 256;
    scfg.curve_block_rows = 64;
    scfg.band_block_rows = 64;
    SlugCacheV2 cache(scfg);

    GlyphEntryV2 g0{};
    insertSampleGlyph(cache, 65u, g0);

    DisplayListV2 dl;
    GPUCommandStreamV2 stream;
    buildGameUi2Stream(g0, dl, stream);

    gpu.resetFrameCounters();
    CHECK(driver.renderFrame(stream, &cache, 1280, 720));
    const auto st1 = driver.lastFrameStats();
    CHECK(st1.copy_passes == 1);
    CHECK(st1.render_passes == 1);
    CHECK(st1.uber_draws + st1.slug_draws <= 3);
    CHECK(gpu.render_pass_count == 1);
    CHECK(gpu.draw_count <= 3);
    CHECK(st1.curve_rows_uploaded == cache.curveAllocatedRows() &&
          st1.band_rows_uploaded == cache.bandAllocatedRows());
    CHECK(st1.slug_bytes_uploaded > 0);
    bool saw_curve_fp16 = false, saw_band_rg16u = false;
    for (const auto& [_, t] : gpu.textures) {
        if (t.format == DongGpuTextureFormatV2::RGBA16_FLOAT) saw_curve_fp16 = true;
        if (t.format == DongGpuTextureFormatV2::RG16_UINT) saw_band_rg16u = true;
    }
    CHECK(saw_curve_fp16 && saw_band_rg16u);
    std::printf("Frame1 (game_ui2): passes=%u draws=%u (uber=%u slug=%u) rows=%zu/%zu slug_bytes=%zu ring_grows=%u\n",
                st1.render_passes, gpu.draw_count, st1.uber_draws, st1.slug_draws,
                st1.curve_rows_uploaded, st1.band_rows_uploaded,
                st1.slug_bytes_uploaded, st1.ring_grows);

    // 3. Clean repeat frame: 0 Slug texture bytes uploaded!
    gpu.resetFrameCounters();
    CHECK(driver.renderFrame(stream, &cache, 1280, 720));
    const auto st2 = driver.lastFrameStats();
    CHECK(st2.curve_rows_uploaded == 0 && st2.band_rows_uploaded == 0);
    CHECK(st2.slug_bytes_uploaded == 0);
    CHECK(gpu.tex_uploads.empty());
    CHECK(st2.render_passes == 1);
    CHECK(st2.uber_draws + st2.slug_draws <= 3);

    // 4. Insert 1 new glyph inside existing block -> uploads ONLY dirty row(s)!
    GlyphEntryV2 g1{};
    insertSampleGlyph(cache, 66u, g1);
    const uint32_t expected_curve_rows = cache.getCurveDirtyRange().rowCount();
    const uint32_t expected_band_rows = cache.getBandDirtyRange().rowCount();
    CHECK(expected_curve_rows == 1 && expected_band_rows == 1);
    gpu.resetFrameCounters();
    CHECK(driver.renderFrame(stream, &cache, 1280, 720));
    const auto st3 = driver.lastFrameStats();
    CHECK(st3.curve_rows_uploaded == 1 && st3.band_rows_uploaded == 1);
    CHECK(st3.slug_bytes_uploaded == 4096u * 8u + 4096u * 4u);
    std::printf("Frame3 (1 new glyph): dirty_curve_rows=%zu dirty_band_rows=%zu slug_bytes=%zu\n",
                st3.curve_rows_uploaded, st3.band_rows_uploaded, st3.slug_bytes_uploaded);

    // 5. Ring-buffer growth with lagging fence -> retired buffer kept until fence completes, then reaped.
    gpu.auto_complete_fences = false;
    const uint64_t pinned_fence = gpu.completed_fence;
    gpu.resetFrameCounters();
    DisplayListV2 big_dl;
    DrawListEmitterV2 big_emit(big_dl);
    for (int i = 0; i < 160; ++i) {
        big_emit.emitRect({static_cast<float>(i), 0.0f, 10.0f, 10.0f}, 0xFFFFFFFFu);
    }
    GPUCommandStreamV2 big_stream;
    RenderBatchCompilerV2 big_compiler;
    big_compiler.compile(big_dl, big_stream);
    CHECK(driver.renderFrame(big_stream, &cache, 1280, 720));
    CHECK(driver.lastFrameStats().ring_grows >= 1);
    CHECK(driver.pendingRetiredBufferCount() >= 1);
    CHECK(gpu.completed_fence == pinned_fence);

    gpu.completed_fence = driver.lastSubmittedFence();
    driver.reapCompleted();
    CHECK(driver.pendingRetiredBufferCount() == 0);
    CHECK(driver.lastFrameStats().retired_buffers_reaped >= 1);

    // 6. Tight element-bounds offscreen layer RT (NOT full viewport!) + empty layer culling.
    gpu.auto_complete_fences = true;
    DisplayListV2 layer_dl;
    DrawListEmitterV2 layer_emit(layer_dl);
    layer_emit.pushLayer(99u, 0.5f, nullptr, {120, 80, 200, 100});
    layer_emit.emitRect({130, 90, 50, 50}, 0xFF0000FFu);
    layer_emit.popLayer();
    // Empty layer with 0 draws must be culled cleanly without allocating an RT!
    layer_emit.pushLayer(100u, 0.5f, nullptr, {400, 200, 300, 300});
    layer_emit.popLayer();
    GPUCommandStreamV2 layer_stream;
    RenderBatchCompilerV2 layer_compiler;
    layer_compiler.compile(layer_dl, layer_stream);

    DongGpuTextureDescV2 off_desc{};
    off_desc.width = 1280;
    off_desc.height = 720;
    off_desc.format = DongGpuTextureFormatV2::RGBA8_UNORM;
    off_desc.render_target = DONG_TRUE;
    off_desc.debug_name = "test_offscreen_1280x720";
    DongGpuHandleV2 off_rt = mockCreateTexture(&gpu, &off_desc);
    gpu.resetFrameCounters();
    CHECK(driver.renderFrameOffscreen(layer_stream, &cache, off_rt, 1280, 720));
    CHECK(driver.lastFrameStats().layer_composites == 1);
    CHECK(driver.pooledLayerRtCount() == 1);
    CHECK(gpu.pass_targets.front() == off_rt);
    // Find the offscreen layer pass size -> must be tight (<= 224x128), NOT 1280x720!
    bool found_tight_layer_pass = false;
    for (size_t i = 0; i < gpu.pass_targets.size(); ++i) {
        if (gpu.pass_targets[i] != off_rt) {
            const auto [pw, ph] = gpu.pass_sizes[i];
            CHECK(pw <= 224u && ph <= 128u);
            found_tight_layer_pass = true;
        }
    }
    CHECK(found_tight_layer_pass);
    // Re-render to verify RT pool reuse (count stays 1).
    CHECK(driver.renderFrameOffscreen(layer_stream, &cache, off_rt, 1280, 720));
    CHECK(driver.pooledLayerRtCount() == 1);

    // 7. Bounded LRU eviction on layer_rt_pool_ across 20 distinct layer sizes (simulating resizes).
    uint32_t total_evicted = 0;
    for (int step = 0; step < 20; ++step) {
        DisplayListV2 r_dl;
        DrawListEmitterV2 r_emit(r_dl);
        const float w = 80.0f + static_cast<float>(step * 20);
        const float h = 60.0f + static_cast<float>(step * 18);
        r_emit.pushLayer(200u + static_cast<uint64_t>(step), 0.75f, nullptr, {16.0f, 16.0f, w, h});
        r_emit.emitRect({16.0f, 16.0f, w, h}, 0x00FF88FFu);
        r_emit.popLayer();
        GPUCommandStreamV2 r_stream;
        layer_compiler.compile(r_dl, r_stream);
        CHECK(driver.renderFrameOffscreen(r_stream, &cache, off_rt, 1280, 720));
        total_evicted += driver.lastFrameStats().layer_rts_evicted;
        CHECK(driver.pooledLayerRtCount() <= cfg.max_pooled_layer_rts);
    }
    CHECK(total_evicted >= 15u);
    std::printf("Layer RT pool LRU: pooled=%zu (cap=%zu) bytes=%zu total_evicted=%u\n",
                driver.pooledLayerRtCount(), cfg.max_pooled_layer_rts,
                driver.pooledLayerRtBytes(), total_evicted);

    // 8. backdrop-filter tight subrect copy (zero full-viewport 1280x720 copy for 60x40 widget!).
    {
        DisplayListV2 bf_dl;
        DrawListEmitterV2 bf_emit(bf_dl);
        bf_emit.emitRect({0, 0, 1280, 720}, 0x223344FFu);
        FilterEffectV2 bf{};
        bf.blur_radius = 8.0f;
        bf_emit.emitBackdropFilter({300, 200, 60, 40}, bf, {8, 8, 8, 8});
        GPUCommandStreamV2 bf_stream;
        layer_compiler.compile(bf_dl, bf_stream);

        gpu.resetFrameCounters();
        CHECK(driver.renderFrameOffscreen(bf_stream, &cache, off_rt, 1280, 720));
        CHECK(gpu.tex_copies.size() == 1);
        const MockTextureCopy& tc = gpu.tex_copies[0];
        CHECK(tc.src_tex == off_rt);
        CHECK(tc.w <= 144u && tc.h <= 128u);
        CHECK(tc.src_x > 250u && tc.src_y > 150u);
        const uint32_t kawase_draws = countFilterDraws(gpu, filter_pipe_handle);
        CHECK(kawase_draws >= 4u); // Dual-Kawase downsample + upsample pyramid for blur(8px) > 4px
        std::printf("Backdrop subrect copy: src=(%u,%u) size=%ux%u (viewport 1280x720) kawase_draws=%u\n",
                    tc.src_x, tc.src_y, tc.w, tc.h, kawase_draws);
    }

    // 9. Dual-Kawase (blur=16px) vs 13-tap Gaussian (blur=3px) vs Color-Matrix-Only (blur=0px).
    {
        auto runFilterMode = [&](float blur_px, bool color_mat) -> uint32_t {
            DisplayListV2 f_dl;
            DrawListEmitterV2 f_emit(f_dl);
            FilterEffectV2 fe{};
            fe.blur_radius = blur_px;
            fe.has_color_matrix = color_mat;
            if (color_mat) {
                fe.color_row0[0] = 0.5f;
            }
            f_emit.pushLayer(500u, 1.0f, nullptr, {40, 40, 120, 90}, &fe);
            f_emit.emitRect({50, 50, 80, 60}, 0xFFFFFFFFu);
            f_emit.popLayer();
            GPUCommandStreamV2 f_stream;
            layer_compiler.compile(f_dl, f_stream);
            gpu.resetFrameCounters();
            CHECK(driver.renderFrameOffscreen(f_stream, &cache, off_rt, 1280, 720));
            return countFilterDraws(gpu, filter_pipe_handle);
        };

        const uint32_t draws_cm_only = runFilterMode(0.0f, true);
        const uint32_t draws_gauss_3px = runFilterMode(3.0f, false);
        const uint32_t draws_kawase_16px = runFilterMode(16.0f, false);
        CHECK(draws_cm_only == 1u);
        CHECK(draws_gauss_3px == 2u);
        CHECK(draws_kawase_16px == 8u); // 4 downsample + 4 upsample passes for sigma=8 (L=4)
        std::printf("Filter pass modes: cm_only=%u gauss_3px=%u kawase_16px=%u\n",
                    draws_cm_only, draws_gauss_3px, draws_kawase_16px);
    }

    mockDestroyTexture(&gpu, off_rt);

    // 10. Shutdown reaps every single GPU resource (0 leaks).
    driver.shutdown();
    CHECK(gpu.buffers.empty());
    CHECK(gpu.textures.empty());
    CHECK(gpu.samplers.empty());
    CHECK(gpu.pipelines.empty());

    // 11. WebGpuOpsV2 (dong_gpu_wgpu_ops_v2.h) deferred resource retirement + lagged completed_serial.
    {
        struct FakeWgpuState {
            uintptr_t next_id = 0x1000u;
            size_t live_buffers = 0;
            size_t live_textures = 0;
            size_t live_views = 0;
            size_t live_encoders = 0;
            size_t live_passes = 0;
            size_t live_cmds = 0;
            size_t released_buffers = 0;
            size_t released_textures = 0;
            size_t released_views = 0;
            size_t ext_release_callbacks = 0;
            uint64_t last_ext_handle = 0;
            uint64_t explicit_completed_serial = 0;
            uint64_t last_waited_serial = 0;
        } st;

        auto makeProcTable = [](FakeWgpuState& s, bool with_query_serial) {
            DongWgpuProcTableV2 p{};
            p.user_data = &s;
            p.device_create_buffer = +[](DongWgpuDevice, uint64_t, DongWgpuBufferUsageFlags, const char*) -> DongWgpuBuffer {
                static uintptr_t seq = 0x2000u;
                return reinterpret_cast<DongWgpuBuffer>(seq++);
            };
            // Use user_data-aware static bridge via thread_local pointer for exact accounting.
            return p;
        };
        (void)makeProcTable;

        static FakeWgpuState* tls_st = nullptr;
        tls_st = &st;

        DongWgpuProcTableV2 procs{};
        procs.user_data = &st;
        procs.device_create_buffer = +[](DongWgpuDevice, uint64_t, DongWgpuBufferUsageFlags, const char*) -> DongWgpuBuffer {
            ++tls_st->live_buffers;
            return reinterpret_cast<DongWgpuBuffer>(tls_st->next_id++);
        };
        procs.buffer_release = +[](DongWgpuBuffer) {
            CHECK(tls_st->live_buffers > 0);
            --tls_st->live_buffers;
            ++tls_st->released_buffers;
        };
        procs.device_create_texture = +[](DongWgpuDevice, const DongWgpuTextureDescV2*) -> DongWgpuTexture {
            ++tls_st->live_textures;
            return reinterpret_cast<DongWgpuTexture>(tls_st->next_id++);
        };
        procs.texture_create_view = +[](DongWgpuTexture, DongWgpuTextureFormat, uint32_t, uint32_t) -> DongWgpuTextureView {
            ++tls_st->live_views;
            return reinterpret_cast<DongWgpuTextureView>(tls_st->next_id++);
        };
        procs.texture_view_release = +[](DongWgpuTextureView) {
            CHECK(tls_st->live_views > 0);
            --tls_st->live_views;
            ++tls_st->released_views;
        };
        procs.texture_release = +[](DongWgpuTexture) {
            CHECK(tls_st->live_textures > 0);
            --tls_st->live_textures;
            ++tls_st->released_textures;
        };
        procs.device_create_sampler = +[](DongWgpuDevice, DongBool) -> DongWgpuSampler {
            return reinterpret_cast<DongWgpuSampler>(tls_st->next_id++);
        };
        procs.sampler_release = +[](DongWgpuSampler) {};
        procs.device_create_wgsl_module = +[](DongWgpuDevice, const char*, const char*) -> DongWgpuShaderModule {
            return reinterpret_cast<DongWgpuShaderModule>(tls_st->next_id++);
        };
        procs.shader_module_release = +[](DongWgpuShaderModule) {};
        procs.device_create_bind_group_layout = +[](DongWgpuDevice, const DongWgpuBindGroupLayoutEntryV2*, size_t) -> DongWgpuBindGroupLayout {
            return reinterpret_cast<DongWgpuBindGroupLayout>(tls_st->next_id++);
        };
        procs.bind_group_layout_release = +[](DongWgpuBindGroupLayout) {};
        procs.device_create_pipeline_layout = +[](DongWgpuDevice, DongWgpuBindGroupLayout) -> DongWgpuPipelineLayout {
            return reinterpret_cast<DongWgpuPipelineLayout>(tls_st->next_id++);
        };
        procs.pipeline_layout_release = +[](DongWgpuPipelineLayout) {};
        procs.device_create_render_pipeline = +[](DongWgpuDevice, const DongWgpuRenderPipelineDescV2*) -> DongWgpuRenderPipeline {
            return reinterpret_cast<DongWgpuRenderPipeline>(tls_st->next_id++);
        };
        procs.render_pipeline_release = +[](DongWgpuRenderPipeline) {};
        procs.device_create_bind_group = +[](DongWgpuDevice, DongWgpuBindGroupLayout, const DongWgpuBindGroupEntryV2*, size_t) -> DongWgpuBindGroup {
            return reinterpret_cast<DongWgpuBindGroup>(tls_st->next_id++);
        };
        procs.bind_group_release = +[](DongWgpuBindGroup) {};
        procs.queue_write_buffer = +[](DongWgpuQueue, DongWgpuBuffer, uint64_t, const void*, size_t) {};
        procs.queue_write_texture = +[](DongWgpuQueue, DongWgpuTexture, uint32_t, uint32_t, uint32_t, uint32_t, const void*, size_t, size_t) {};
        procs.device_create_command_encoder = +[](DongWgpuDevice) -> DongWgpuCommandEncoder {
            ++tls_st->live_encoders;
            return reinterpret_cast<DongWgpuCommandEncoder>(tls_st->next_id++);
        };
        procs.encoder_begin_render_pass = +[](DongWgpuCommandEncoder, DongWgpuTextureView, const float[4], DongBool) -> DongWgpuRenderPassEncoder {
            ++tls_st->live_passes;
            return reinterpret_cast<DongWgpuRenderPassEncoder>(tls_st->next_id++);
        };
        procs.render_pass_set_pipeline = +[](DongWgpuRenderPassEncoder, DongWgpuRenderPipeline) {};
        procs.render_pass_set_bind_group = +[](DongWgpuRenderPassEncoder, uint32_t, DongWgpuBindGroup) {};
        procs.render_pass_set_viewport = +[](DongWgpuRenderPassEncoder, float, float, float, float) {};
        procs.render_pass_set_scissor = +[](DongWgpuRenderPassEncoder, uint32_t, uint32_t, uint32_t, uint32_t) {};
        procs.render_pass_draw = +[](DongWgpuRenderPassEncoder, uint32_t, uint32_t, uint32_t, uint32_t) {};
        procs.render_pass_end = +[](DongWgpuRenderPassEncoder) {};
        procs.render_pass_release = +[](DongWgpuRenderPassEncoder) {
            CHECK(tls_st->live_passes > 0);
            --tls_st->live_passes;
        };
        procs.encoder_finish = +[](DongWgpuCommandEncoder) -> DongWgpuCommandBuffer {
            ++tls_st->live_cmds;
            return reinterpret_cast<DongWgpuCommandBuffer>(tls_st->next_id++);
        };
        procs.command_encoder_release = +[](DongWgpuCommandEncoder) {
            CHECK(tls_st->live_encoders > 0);
            --tls_st->live_encoders;
        };
        procs.queue_submit = +[](DongWgpuQueue, DongWgpuCommandBuffer) {};
        procs.command_buffer_release = +[](DongWgpuCommandBuffer) {
            CHECK(tls_st->live_cmds > 0);
            --tls_st->live_cmds;
        };
        procs.wait_work_serial = +[](void* ud, DongWgpuQueue, uint64_t serial) {
            static_cast<FakeWgpuState*>(ud)->last_waited_serial = serial;
        };

        auto extReleaseCb = +[](void* ud, uint64_t native_handle) {
            auto* s = static_cast<FakeWgpuState*>(ud);
            ++s->ext_release_callbacks;
            s->last_ext_handle = native_handle;
        };

        const auto fake_dev = reinterpret_cast<DongWgpuDevice>(static_cast<uintptr_t>(1u));
        const auto fake_queue = reinterpret_cast<DongWgpuQueue>(static_cast<uintptr_t>(2u));

        // 11a. query_completed_work_serial == NULL: lag completed_serial by 1 submission until wait_fence / next submit.
        {
            WebGpuOpsV2 wgpu;
            CHECK(wgpu.init(fake_dev, fake_queue, procs));
            const DongGpuOpsV2 wops = wgpu.ops();
            const DongGpuHandleV2 rt = wgpu.createOffscreenTarget(64, 64);
            CHECK(rt != DONG_INVALID_GPU_HANDLE_V2);

            DongGpuBufferDescV2 bdesc{64u, DONG_GPU_BUFFER_USAGE_STORAGE, "b1"};
            const DongGpuHandleV2 b1 = wops.create_buffer(wops.user_data, &bdesc);
            DongGpuTextureDescV2 tdesc{16u, 16u, DongGpuTextureFormatV2::RGBA8_UNORM, DONG_FALSE, DONG_FALSE, "t1"};
            const DongGpuHandleV2 t1 = wops.create_texture(wops.user_data, &tdesc);

            DongGpuExternalTextureDescV2 edesc{};
            edesc.struct_size = sizeof(DongGpuExternalTextureDescV2);
            edesc.kind = DONG_GPU_EXT_TEX_WGPU_TEX;
            edesc.format = DongGpuTextureFormatV2::RGBA8_UNORM;
            edesc.width = 32u;
            edesc.height = 32u;
            edesc.native_handle = 0xCAFE01u;
            edesc.release_callback = extReleaseCb;
            edesc.release_user_data = &st;
            const DongGpuHandleV2 ext1 = wops.import_external_texture(wops.user_data, &edesc);
            CHECK(b1 != 0u && t1 != 0u && ext1 != 0u);

            // Open active_encoder for serial #1 and destroy resources mid-recording (retire_tag == next_serial == 1).
            static constexpr float kClear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            wops.begin_render_pass(wops.user_data, rt, kClear, DONG_TRUE, 64, 64);
            wops.destroy_buffer(wops.user_data, b1);
            wops.destroy_texture(wops.user_data, t1);
            wops.release_external_texture(wops.user_data, ext1);

            CHECK(st.released_buffers == 0u);
            CHECK(st.released_textures == 0u);
            CHECK(st.ext_release_callbacks == 0u);
            CHECK(wgpu.liveCounts().deferred_buffers == 1u);
            CHECK(wgpu.liveCounts().deferred_textures == 2u);

            wops.end_render_pass(wops.user_data);
            const uint64_t s1 = wops.submit_and_signal(wops.user_data);
            CHECK(s1 == 1u);
            // Lagged by 1 submission (1 > 1 ? 0 : 0) -> completed_serial MUST be 0, NOT 1!
            CHECK(wops.query_completed_fence(wops.user_data) == 0u);
            CHECK(st.released_buffers == 0u);
            CHECK(st.released_textures == 0u);
            CHECK(st.ext_release_callbacks == 0u);

            // Destroying b2 right after submit #1 (no active_encoder -> retire_tag == submitted_serial == 1) also defers!
            const DongGpuHandleV2 b2 = wops.create_buffer(wops.user_data, &bdesc);
            wops.destroy_buffer(wops.user_data, b2);
            CHECK(st.released_buffers == 0u);
            CHECK(wgpu.liveCounts().deferred_buffers == 2u);

            // Submission #2 advances lagged completed_serial to (2 - 1) == 1 -> pumps all retire_tag == 1 items!
            wops.begin_render_pass(wops.user_data, rt, kClear, DONG_TRUE, 64, 64);
            wops.end_render_pass(wops.user_data);
            const uint64_t s2 = wops.submit_and_signal(wops.user_data);
            CHECK(s2 == 2u);
            CHECK(wops.query_completed_fence(wops.user_data) == 1u);
            CHECK(st.released_buffers == 2u);
            CHECK(st.released_textures == 1u);
            CHECK(st.ext_release_callbacks == 1u && st.last_ext_handle == 0xCAFE01u);
            CHECK(wgpu.liveCounts().deferred_buffers == 0u);
            CHECK(wgpu.liveCounts().deferred_textures == 0u);

            // Resource retired at serial #2 stays alive until explicit wait_fence(2).
            const DongGpuHandleV2 b3 = wops.create_buffer(wops.user_data, &bdesc);
            wops.destroy_buffer(wops.user_data, b3);
            CHECK(wgpu.liveCounts().deferred_buffers == 1u);
            wops.wait_fence(wops.user_data, s2);
            CHECK(st.last_waited_serial == 2u);
            CHECK(wops.query_completed_fence(wops.user_data) == 2u);
            CHECK(wgpu.liveCounts().deferred_buffers == 0u);
            CHECK(st.released_buffers == 3u);

            wgpu.destroyOffscreenTarget(rt);
            wgpu.shutdown();
            CHECK(st.live_buffers == 0u && st.live_textures == 0u && st.live_views == 0u);
        }

        // 11b. Explicit query_completed_work_serial + unconditional pump in dong_wgpu_adapter_v2_destroy.
        {
            procs.query_completed_work_serial = +[](void* ud, DongWgpuQueue) -> uint64_t {
                return static_cast<FakeWgpuState*>(ud)->explicit_completed_serial;
            };
            st.explicit_completed_serial = 0u;
            st.ext_release_callbacks = 0u;

            DongWgpuAdapterV2* raw_adapter = dong_wgpu_adapter_v2_create(fake_dev, fake_queue, &procs);
            CHECK(raw_adapter != nullptr);
            const DongGpuOpsV2 wops = dong_wgpu_adapter_v2_get_ops(raw_adapter);

            DongGpuTextureDescV2 rtdesc{32u, 32u, DongGpuTextureFormatV2::RGBA8_UNORM, DONG_TRUE, DONG_FALSE, "rt2"};
            const DongGpuHandleV2 rt2 = wops.create_texture(wops.user_data, &rtdesc);
            DongGpuExternalTextureDescV2 edesc{};
            edesc.struct_size = sizeof(DongGpuExternalTextureDescV2);
            edesc.kind = DONG_GPU_EXT_TEX_WGPU_TEX;
            edesc.format = DongGpuTextureFormatV2::RGBA8_UNORM;
            edesc.width = 16u;
            edesc.height = 16u;
            edesc.native_handle = 0xCAFE02u;
            edesc.release_callback = extReleaseCb;
            edesc.release_user_data = &st;
            const DongGpuHandleV2 ext2 = wops.import_external_texture(wops.user_data, &edesc);

            static constexpr float kClear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            wops.begin_render_pass(wops.user_data, rt2, kClear, DONG_TRUE, 32, 32);
            wops.end_render_pass(wops.user_data);
            const uint64_t s1 = wops.submit_and_signal(wops.user_data);
            CHECK(s1 == 1u);
            CHECK(dong_wgpu_adapter_v2_submit_count(raw_adapter) == 1u);

            wops.release_external_texture(wops.user_data, ext2);
            wops.destroy_texture(wops.user_data, rt2);
            CHECK(st.ext_release_callbacks == 0u);

            // Destroy adapter while explicit_completed_serial is still 0 -> must wait & unconditionally retire all!
            dong_wgpu_adapter_v2_destroy(raw_adapter);
            CHECK(st.ext_release_callbacks == 1u && st.last_ext_handle == 0xCAFE02u);
            CHECK(st.live_buffers == 0u && st.live_textures == 0u && st.live_views == 0u);
        }
        tls_st = nullptr;
    }

    std::puts("PASS: all gpu_driver_v2 tests succeeded");
    return 0;
}
