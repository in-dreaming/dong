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
    std::vector<BindingDesc> bindings;
};

struct MockTextureUpload {
    DongGpuHandleV2 tex = 0;
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    size_t row_pitch = 0;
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
    std::vector<DongGpuDrawDescV2> recorded_draws;
    std::vector<std::vector<DongGpuBindingV2>> recorded_bindings;
    std::vector<DongGpuHandleV2> pass_targets;

    void resetFrameCounters() {
        copy_pass_count = 0;
        render_pass_count = 0;
        draw_count = 0;
        tex_uploads.clear();
        recorded_draws.clear();
        recorded_bindings.clear();
        pass_targets.clear();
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
    g->textures[h] = {desc->width, desc->height, desc->format, desc->render_target};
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
    info.triangle_strip = desc->triangle_strip;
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

void mockEndCopyPass(void* ctx) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(g->in_copy_pass);
    g->in_copy_pass = false;
}

void mockBeginRenderPass(void* ctx, DongGpuHandleV2 target_rt,
                         const float clear_color[4], bool clear,
                         uint32_t width, uint32_t height) {
    auto* g = static_cast<MockGpu*>(ctx);
    CHECK(!g->in_copy_pass && !g->in_render_pass);
    CHECK(width > 0 && height > 0);
    if (clear) CHECK(clear_color != nullptr);
    g->in_render_pass = true;
    ++g->render_pass_count;
    g->pass_targets.push_back(target_rt);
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
        if (b.kind == BindingKind::ConstantBuffer || b.kind == BindingKind::Buffer) {
            auto it = g->buffers.find(b.handle);
            CHECK(it != g->buffers.end());
            CHECK(b.buffer_offset + b.buffer_size <= it->second.size);
        } else if (b.kind == BindingKind::Texture) {
            CHECK(g->textures.count(b.handle) == 1);
        } else if (b.kind == BindingKind::Sampler) {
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

} // namespace

int main() {
    MockGpu gpu;
    GpuDriverV2 driver;
    GpuDriverV2Config cfg{};
    cfg.shader_target = ShaderTarget::Spirv;
    cfg.uber_instance_ring_bytes = 4096u; // intentionally small to exercise ring growth & retirement

    CHECK(driver.init(makeMockOps(gpu), cfg));

    // 1. Verify precompiled SPIR-V bytecode & exact BindingDesc slots (0 runtime compiler).
    CHECK(gpu.pipelines.size() == 4);
    bool saw_uber = false;
    bool saw_slug = false;
    bool saw_video = false;
    bool saw_filter = false;
    for (const auto& [_, p] : gpu.pipelines) {
        CHECK(p.vs_magic == 0x07230203u && p.fs_magic == 0x07230203u);
        CHECK(p.blend_mode == DongGpuBlendModeV2::PremulAlpha);
        CHECK(p.triangle_strip);
        if (p.name == "uber_quad_v2") {
            saw_uber = true;
            CHECK(p.binding_count == 6);
            CHECK(p.bindings[0].slot == 0 && p.bindings[0].kind == BindingKind::ConstantBuffer);
            CHECK(p.bindings[1].slot == 1 && p.bindings[1].kind == BindingKind::Buffer);
            CHECK(p.bindings[2].slot == 2 && p.bindings[2].kind == BindingKind::Buffer);
            CHECK(p.bindings[3].slot == 3 && p.bindings[3].kind == BindingKind::Buffer);
            CHECK(p.bindings[4].slot == 4 && p.bindings[4].kind == BindingKind::Texture);
            CHECK(p.bindings[5].slot == 5 && p.bindings[5].kind == BindingKind::Sampler);
        } else if (p.name == "slug_text_v2") {
            saw_slug = true;
            CHECK(p.binding_count == 5);
            CHECK(p.bindings[0].slot == 0 && p.bindings[0].kind == BindingKind::ConstantBuffer);
            CHECK(p.bindings[1].slot == 1 && p.bindings[1].kind == BindingKind::Buffer);
            CHECK(p.bindings[2].slot == 2 && p.bindings[2].kind == BindingKind::Buffer);
            CHECK(p.bindings[3].slot == 3 && p.bindings[3].kind == BindingKind::Texture);
            CHECK(p.bindings[4].slot == 4 && p.bindings[4].kind == BindingKind::Texture);
        } else if (p.name == "video_yuv_v2") {
            saw_video = true;
            CHECK(p.binding_count == 6);
        } else if (p.name == "filter_blur_v2") {
            saw_filter = true;
            CHECK(p.binding_count == 3);
        }
    }
    CHECK(saw_uber && saw_slug && saw_video && saw_filter);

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
    // Verify texture formats created are RGBA16_FLOAT (curve) and RG16_UINT (band).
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
    CHECK(st3.slug_bytes_uploaded == 4096u * 8u + 4096u * 4u); // 48 KiB (< 64 KiB/frame target!)
    std::printf("Frame3 (1 new glyph): dirty_curve_rows=%zu dirty_band_rows=%zu slug_bytes=%zu\n",
                st3.curve_rows_uploaded, st3.band_rows_uploaded, st3.slug_bytes_uploaded);

    // 5. Ring-buffer growth with lagging fence -> retired buffer kept until fence completes, then reaped.
    gpu.auto_complete_fences = false;
    const uint64_t pinned_fence = gpu.completed_fence;
    gpu.resetFrameCounters();
    // Force uber ring growth beyond 4096 B (40 + 4 = 44 instances * 128 B = 5632 B > 4096 B already grew on frame 1;
    // render a second huge frame to guarantee growth while fence lags).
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

    // Advance fence past last submission -> next frame reaps retired buffers cleanly!
    gpu.completed_fence = driver.lastSubmittedFence();
    driver.reapCompleted();
    CHECK(driver.pendingRetiredBufferCount() == 0);
    CHECK(driver.lastFrameStats().retired_buffers_reaped >= 1);

    // 6. Layer offscreen RT pool + composite + offscreen frame target.
    gpu.auto_complete_fences = true;
    DisplayListV2 layer_dl;
    DrawListEmitterV2 layer_emit(layer_dl);
    layer_emit.pushLayer(99u, 0.5f, nullptr, {0, 0, 200, 100});
    layer_emit.emitRect({10, 10, 50, 50}, 0xFF0000FFu);
    layer_emit.popLayer();
    GPUCommandStreamV2 layer_stream;
    RenderBatchCompilerV2 layer_compiler;
    layer_compiler.compile(layer_dl, layer_stream);

    DongGpuTextureDescV2 off_desc{640, 480, DongGpuTextureFormatV2::RGBA8_UNORM, true, "test_offscreen"};
    DongGpuHandleV2 off_rt = mockCreateTexture(&gpu, &off_desc);
    gpu.resetFrameCounters();
    CHECK(driver.renderFrameOffscreen(layer_stream, &cache, off_rt, 640, 480));
    CHECK(driver.lastFrameStats().layer_composites == 1);
    CHECK(driver.pooledLayerRtCount() == 1);
    CHECK(gpu.pass_targets.front() == off_rt);
    // Re-render to verify RT pool reuse (count stays 1).
    CHECK(driver.renderFrameOffscreen(layer_stream, &cache, off_rt, 640, 480));
    CHECK(driver.pooledLayerRtCount() == 1);
    mockDestroyTexture(&gpu, off_rt);

    // 7. Shutdown reaps every single GPU resource (0 leaks).
    driver.shutdown();
    CHECK(gpu.buffers.empty());
    CHECK(gpu.textures.empty());
    CHECK(gpu.samplers.empty());
    CHECK(gpu.pipelines.empty());

    std::puts("PASS: all gpu_driver_v2 tests succeeded");
    return 0;
}
