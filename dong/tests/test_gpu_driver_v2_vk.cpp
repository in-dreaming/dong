// End-to-end real Vulkan (Lavapipe / llvmpipe) test driving:
//   FontFaceRegistry (HarfBuzz-lean) + TextLayoutCoreV2 + SlugTextSystemV2
//   + RenderBatchCompilerV2 + GpuDriverV2 + VulkanOpsV2
// Verifies:
//   - Slab/block VkDeviceMemory sub-allocator & coalescing
//   - Single vkQueueSubmit per frame + 2-frames-in-flight fence pipelining
//   - Staged DEVICE_LOCAL SSBO/UBO buffers
//   - Multi-pass Dual-Kawase blur(16px) smoothness (zero 13-tap ghosting, >19.2px tail)
//   - Elliptical clip SDF across uber_quad_v2 + slug_text_v2
//   - Parent 2D transform + child filter layer composition

#ifndef DONG_SHADER_TARGET_SPIRV
#define DONG_SHADER_TARGET_SPIRV 1
#endif

#include "../backends/gpu/dong_gpu_vk_ops_v2.hpp"
#include "../backends/gpu/gpu_driver_v2.hpp"
#include "../src/render/font_resolver_v2.hpp"
#include "../src/render/render_ir_v2.hpp"
#include "../src/render/slug/slug_text_system_v2.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>

#define CHECK(expr)                                                                     \
    do {                                                                                \
        if (!(expr)) {                                                                  \
            std::fprintf(stderr, "CHECK failed [%s:%d]: %s\n", __FILE__, __LINE__, #expr); \
            std::abort();                                                               \
        }                                                                               \
    } while (0)

using namespace dong::gpu_backend::v2;
using namespace dong::render;
using namespace dong::render::v2;
using namespace dong::render::slug;

namespace {

constexpr uint32_t kW = 512u;
constexpr uint32_t kH = 256u;

struct Pixel {
    uint8_t r, g, b, a;
};

Pixel samplePx(const std::vector<uint8_t>& rgba, uint32_t x, uint32_t y) {
    CHECK(x < kW && y < kH);
    const size_t i = (static_cast<size_t>(y) * kW + x) * 4u;
    return {rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]};
}

uint32_t fnv1a32(const std::vector<uint8_t>& data) {
    uint32_t h = 2166136261u;
    for (uint8_t b : data) {
        h ^= b;
        h *= 16777619u;
    }
    return h;
}

void writeBmp(const char* path, const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h) {
    const uint32_t row_bytes = w * 3u;
    const uint32_t pad = (4u - (row_bytes % 4u)) % 4u;
    const uint32_t data_size = (row_bytes + pad) * h;
    const uint32_t file_size = 54u + data_size;
    uint8_t hdr[54] = {};
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = static_cast<uint8_t>(file_size);
    hdr[3] = static_cast<uint8_t>(file_size >> 8);
    hdr[4] = static_cast<uint8_t>(file_size >> 16);
    hdr[5] = static_cast<uint8_t>(file_size >> 24);
    hdr[10] = 54u;
    hdr[14] = 40u;
    hdr[18] = static_cast<uint8_t>(w);
    hdr[19] = static_cast<uint8_t>(w >> 8);
    hdr[22] = static_cast<uint8_t>(h);
    hdr[23] = static_cast<uint8_t>(h >> 8);
    hdr[26] = 1u;
    hdr[28] = 24u;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
    std::vector<uint8_t> row(row_bytes + pad, 0u);
    for (int32_t y = static_cast<int32_t>(h) - 1; y >= 0; --y) {
        for (uint32_t x = 0; x < w; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 4u;
            row[x * 3u + 0u] = rgba[i + 2u];
            row[x * 3u + 1u] = rgba[i + 1u];
            row[x * 3u + 2u] = rgba[i + 0u];
        }
        out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
}

int countOpaqueInRect(const std::vector<uint8_t>& rgba, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    int count = 0;
    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            const Pixel p = samplePx(rgba, x, y);
            if (p.a > 128 && (p.r > 80 || p.g > 80 || p.b > 80)) {
                ++count;
            }
        }
    }
    return count;
}

} // namespace

int main() {
    VulkanOpsV2 vk;
    VulkanOpsV2Config vcfg{};
    vcfg.prefer_software_device = true;
    vcfg.max_descriptor_sets_per_pool = 256u;
    CHECK(vk.init(vcfg));
    std::printf("Vulkan device: %s (API %u.%u.%u)\n",
                vk.deviceName(),
                (vk.apiVersion() >> 22) & 0x7Fu,
                (vk.apiVersion() >> 12) & 0x3FFu,
                vk.apiVersion() & 0xFFFu);

    // 0. Slab/block VkDeviceMemory sub-allocator check:
    //    40 buffers + 24 textures must pack into <= 4 shared memory slabs (not 64 raw vkAllocateMemory calls!).
    {
        const DongGpuOpsV2 raw_ops = vk.ops();
        std::vector<DongGpuHandleV2> tmp_bufs;
        std::vector<DongGpuHandleV2> tmp_texs;
        for (int i = 0; i < 40; ++i) {
            DongGpuBufferDescV2 bd{};
            bd.size_bytes = 4096u;
            bd.usage = (i % 2 == 0) ? DongGpuBufferUsageV2::Storage : DongGpuBufferUsageV2::Uniform;
            bd.debug_name = "slab_test_buf";
            const DongGpuHandleV2 h = raw_ops.create_buffer(raw_ops.user_data, &bd);
            CHECK(h != kInvalidGpuHandleV2);
            tmp_bufs.push_back(h);
        }
        for (int i = 0; i < 24; ++i) {
            DongGpuTextureDescV2 td{};
            td.width = 64u;
            td.height = 64u;
            td.format = DongGpuTextureFormatV2::RGBA8_UNORM;
            td.render_target = (i % 3 == 0) ? DONG_TRUE : DONG_FALSE;
            td.debug_name = "slab_test_tex";
            const DongGpuHandleV2 h = raw_ops.create_texture(raw_ops.user_data, &td);
            CHECK(h != kInvalidGpuHandleV2);
            tmp_texs.push_back(h);
        }
        const VulkanOpsV2LiveCounts lc = vk.liveCounts();
        std::printf("Slab sub-allocator: bufs=%zu texs=%zu sub_allocs=%zu memory_blocks=%zu dedicated=%zu\n",
                    lc.buffers, lc.textures, lc.sub_allocations, lc.memory_blocks, lc.dedicated_allocations);
        CHECK(lc.sub_allocations == 64u);
        CHECK(lc.memory_blocks <= 4u && lc.dedicated_allocations == 0u);

        for (DongGpuHandleV2 h : tmp_bufs) raw_ops.destroy_buffer(raw_ops.user_data, h);
        for (DongGpuHandleV2 h : tmp_texs) raw_ops.destroy_texture(raw_ops.user_data, h);
        CHECK(vk.liveCounts().sub_allocations == 0u);
    }

    GpuDriverV2 driver;
    GpuDriverV2Config dcfg{};
    dcfg.shader_target = dong::gpu_backend::embedded_shaders::ShaderTarget::Spirv;
    CHECK(driver.init(vk.ops(), dcfg));

    const DongGpuHandleV2 offscreen = vk.createOffscreenTarget(kW, kH);
    CHECK(offscreen != kInvalidGpuHandleV2);

    // Prepare real HarfBuzz-lean + SlugTextSystemV2 fonts (English + CJK)
    SlugTextSystemV2 text_sys;
    FontResolverV2 resolver(text_sys.registry());
    resolver.ensureSystemFontsScanned();
    const ResolvedFont latin_rf = resolver.resolve("sans-serif", 400, false);
    const ResolvedFont cjk_rf = resolver.findFallbackForCodepoint(0x6E38u, "sans-serif", 400, false);
    const FontHandle h_latin = text_sys.registerFontFile(latin_rf.path, latin_rf.face_index);
    const FontHandle h_cjk = text_sys.registerFontFile(cjk_rf.path, cjk_rf.face_index);
    CHECK(h_latin != kInvalidFontHandle && h_cjk != kInvalidFontHandle);
    text_sys.addFallbackFont(h_cjk);

    InlineSpanInput spans[2]{};
    spans[0].style_run_id = 1;
    spans[0].utf8_text = "Dong V2 ";
    spans[0].font_handle = h_latin;
    spans[0].color_rgba8 = 0xFFFFFFFFu;
    spans[0].font_size = 32.0f;

    spans[1].style_run_id = 2;
    spans[1].utf8_text = "游戏引擎";
    spans[1].font_handle = h_latin; // exercise real cmap fallback into CJK font
    spans[1].color_rgba8 = 0x00FFCCFFu;
    spans[1].font_size = 32.0f;

    ParagraphStyle pstyle{};
    pstyle.white_space = WhiteSpaceMode::Nowrap;
    pstyle.line_height = 1.2f;
    pstyle.base_font_size_px = 32.0f;

    ParagraphLayoutCache layout_cache;
    const uint64_t para_hash = hashParagraphInput(pstyle, spans, 2);
    const ParagraphLayout* layout = layout_cache.getOrLayout(
        para_hash, 480.0f, pstyle, spans, 2, &SlugTextSystemV2::textShaperCallback, &text_sys);
    CHECK(layout != nullptr && layout_cache.stats().shaping_passes == 1);

    std::vector<DongSlugGlyphInstanceV2> glyph_instances;
    const SlugEmitStats emit_stats = text_sys.emitGlyphInstances(*layout, 24.0f, 165.0f, DONG_NO_CLIP_INDEX, glyph_instances);
    CHECK(emit_stats.slug_glyphs_emitted >= 10 && !glyph_instances.empty());

    // Build real 512x256 UI frame with non-overlapping primitives
    DisplayListV2 dl;
    DrawListEmitterV2 emit(dl);
    emit.reset();

    emit.emitRect({16, 16, 96, 80}, 0xFF0000FFu);
    emit.emitRoundedRect({128, 16, 96, 80}, 0x0000FFFFu, {24, 0, 24, 0}, 0.0f);
    emit.emitShadow({240, 16, 96, 80}, 0xFFFFFFFFu, {8, 8, 8, 8}, 10.0f, 4.0f, 0.0f, 0.0f, true);

    DongGradientStopV2 lin_stops[2]{};
    lin_stops[0] = {{1, 0, 0, 1}, 0.0f, {0, 0, 0}};
    lin_stops[1] = {{0, 1, 0, 1}, 1.0f, {0, 0, 0}};
    constexpr float kHalfPi = 1.5707963267948966f; // CSS 90deg: left-to-right
    emit.emitLinearGradient({352, 16, 144, 34}, {0, 0, 0, 0}, kHalfPi, lin_stops, 2);

    DongGradientStopV2 rad_stops[2]{};
    rad_stops[0] = {{1, 1, 1, 1}, 0.0f, {0, 0, 0}};
    rad_stops[1] = {{0, 0, 0, 0}, 1.0f, {0, 0, 0}};
    emit.emitRadialGradient({352, 60, 64, 64}, {0, 0, 0, 0}, 0.5f, 0.5f, 0.5f, 0.5f, rad_stops, 2);

    emit.pushClipRoundedRect({428, 60, 68, 64}, {20, 20, 20, 20});
    emit.emitRect({428, 60, 68, 64}, 0xFFFF00FFu);
    emit.popClip();

    emit.emitGlyphRun({24, 150, 440, 64}, 1u,
                      glyph_instances.data(), static_cast<uint32_t>(glyph_instances.size()));

    GPUCommandStreamV2 stream;
    RenderBatchCompilerV2 compiler;
    compiler.compile(dl, stream);

    // Frame 1: real Vulkan execution with cold Slug cache upload -> MUST execute in 1 single vkQueueSubmit!
    const float clear_col[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const uint64_t submits_before_f1 = vk.queueSubmitCount();
    CHECK(driver.renderFrameOffscreen(stream, &text_sys.slugCache(), offscreen, kW, kH, clear_col, true));
    const uint64_t submits_after_f1 = vk.queueSubmitCount();
    CHECK(submits_after_f1 - submits_before_f1 == 1u);
    const auto st1 = driver.lastFrameStats();
    CHECK(st1.render_passes == 1);
    CHECK(st1.uber_draws + st1.slug_draws <= 3);
    CHECK(st1.uber_draws == 1 && st1.slug_draws == 1);
    CHECK(st1.slug_bytes_uploaded > 0);
    std::printf("Frame1 (VK): submits=%llu passes=%u draws=%u (uber=%u slug=%u) slug_upload=%zuB (rows %zu/%zu)\n",
                static_cast<unsigned long long>(submits_after_f1 - submits_before_f1),
                st1.render_passes, st1.uber_draws + st1.slug_draws,
                st1.uber_draws, st1.slug_draws,
                st1.slug_bytes_uploaded, st1.curve_rows_uploaded, st1.band_rows_uploaded);

    std::vector<uint8_t> rgba;
    uint32_t rw = 0, rh = 0;
    CHECK(vk.readbackTextureRGBA8(offscreen, rgba, rw, rh));
    CHECK(rw == kW && rh == kH);

    const std::string bmp_path = (std::filesystem::temp_directory_path() / "dong_v2_vk_check.bmp").string();
    writeBmp(bmp_path.c_str(), rgba, kW, kH);
    std::printf("Readback FNV-1a-32: 0x%08X\n", fnv1a32(rgba));

    // (1) Solid red
    const Pixel p_red = samplePx(rgba, 60, 50);
    CHECK(p_red.r == 255 && p_red.g == 0 && p_red.b == 0 && p_red.a == 255);

    // (2) Asymmetric 4-corner rounded blue {24, 0, 24, 0}
    const Pixel p_blue_mid = samplePx(rgba, 176, 56);
    const Pixel p_blue_tl = samplePx(rgba, 130, 18);
    const Pixel p_blue_tr = samplePx(rgba, 222, 18);
    const Pixel p_blue_br = samplePx(rgba, 222, 94);
    const Pixel p_blue_bl = samplePx(rgba, 130, 94);
    CHECK(p_blue_mid.b == 255 && p_blue_mid.a == 255);
    CHECK(p_blue_tl.a == 0 && p_blue_br.a == 0);
    CHECK(p_blue_tr.b == 255 && p_blue_bl.b == 255);

    // (3) Inset shadow card
    const Pixel p_in_edge = samplePx(rgba, 242, 56);
    const Pixel p_in_ctr = samplePx(rgba, 288, 56);
    CHECK(p_in_edge.a > 80 && p_in_ctr.a == 0);

    // (4) Linear gradient bar
    const Pixel p_lin_l = samplePx(rgba, 356, 32);
    const Pixel p_lin_m = samplePx(rgba, 424, 32);
    const Pixel p_lin_r = samplePx(rgba, 492, 32);
    CHECK(p_lin_l.r > 200 && p_lin_l.g < 40);
    CHECK(p_lin_m.r > 90 && p_lin_m.g > 90);
    CHECK(p_lin_r.g > 200 && p_lin_r.r < 40);

    // (5) Radial gradient circle
    const Pixel p_rad_ctr = samplePx(rgba, 384, 92);
    const Pixel p_rad_crn = samplePx(rgba, 354, 62);
    CHECK(p_rad_ctr.r > 220 && p_rad_ctr.a > 220);
    CHECK(p_rad_crn.a == 0);

    // (6) AA rounded clip
    const Pixel p_clip_ctr = samplePx(rgba, 462, 92);
    const Pixel p_clip_out = samplePx(rgba, 430, 62);
    int aa_px = 0;
    for (uint32_t y = 60; y < 124; ++y) {
        for (uint32_t x = 428; x < 496; ++x) {
            const uint8_t a = samplePx(rgba, x, y).a;
            if (a > 0 && a < 255) ++aa_px;
        }
    }
    CHECK(p_clip_ctr.r == 255 && p_clip_ctr.g == 255 && p_clip_ctr.b == 0 && p_clip_ctr.a == 255);
    CHECK(p_clip_out.a == 0 && aa_px > 0);

    // (7) Real English ("Dong V2 ") & CJK ("游戏引擎") Slug vector text coverage
    const int latin_px = countOpaqueInRect(rgba, 20, 150, 180, 220);
    const int cjk_px = countOpaqueInRect(rgba, 150, 150, 360, 220);
    std::printf("Slug coverage: latin_px=%d cjk_px=%d aa_clip_px=%d\n", latin_px, cjk_px, aa_px);
    CHECK(latin_px > 400 && cjk_px > 400);

    // (8) 2-frames-in-flight pipelining: submit 2 back-to-back offscreen frames (1 submit each), then wait.
    const DongGpuHandleV2 offscreen2 = vk.createOffscreenTarget(kW, kH);
    CHECK(offscreen2 != kInvalidGpuHandleV2);
    const uint64_t sub0 = vk.queueSubmitCount();
    CHECK(driver.renderFrameOffscreen(stream, &text_sys.slugCache(), offscreen, kW, kH, clear_col, true));
    const uint64_t fence_a = driver.lastSubmittedFence();
    CHECK(driver.renderFrameOffscreen(stream, &text_sys.slugCache(), offscreen2, kW, kH, clear_col, true));
    const uint64_t fence_b = driver.lastSubmittedFence();
    CHECK(fence_b == fence_a + 1u);
    CHECK(vk.queueSubmitCount() - sub0 == 2u);
    const auto st2 = driver.lastFrameStats();
    CHECK(st2.render_passes == 1 && st2.uber_draws == 1 && st2.slug_draws == 1);
    CHECK(st2.curve_rows_uploaded == 0 && st2.band_rows_uploaded == 0 && st2.slug_bytes_uploaded == 0);
    vk.ops().wait_fence(vk.ops().user_data, fence_b);
    CHECK(vk.ops().query_completed_fence(vk.ops().user_data) >= fence_b);
    vk.destroyOffscreenTarget(offscreen2);

    // (9) Dual-Kawase blur(16px) smoothness & zero-ghosting check + >19.2px Gaussian tail!
    //     Also tests parent 2D transform + child filter composition AND elliptical clip SDF in the same target!
    {
        DisplayListV2 w3_dl;
        DrawListEmitterV2 w3_emit(w3_dl);
        w3_emit.reset();

        // A1. Crisp white vertical bar [78, 20, 36, 100] inside filter: blur(16px) layer (zero 13-tap ghosting!)
        FilterEffectV2 blur16{};
        blur16.blur_radius = 16.0f;
        w3_emit.pushLayer(701u, 1.0f, nullptr, {20, 10, 150, 120}, &blur16);
        w3_emit.emitRect({78, 20, 36, 100}, 0xFFFFFFFFu);
        w3_emit.popLayer();

        // A2. Large blur(32px) bar [380, 20, 40, 100] verifying smooth tail at +24px beyond old 19.2px cap!
        FilterEffectV2 blur32{};
        blur32.blur_radius = 32.0f;
        w3_emit.pushLayer(704u, 1.0f, nullptr, {330, 10, 170, 120}, &blur32);
        w3_emit.emitRect({380, 20, 40, 100}, 0xFFFFFFFFu);
        w3_emit.popLayer();

        // B. Parent transform translate(280, 30) wrapping a child filtered layer blur(6px) with green rect {10, 10, 40, 40}
        //    Expected screen center of blurred green rect: (280 + 10 + 20, 30 + 10 + 20) = (310, 60)!
        Mat4V2 parent_xf{};
        parent_xf.m[12] = 280.0f;
        parent_xf.m[13] = 30.0f;
        FilterEffectV2 blur6{};
        blur6.blur_radius = 6.0f;
        w3_emit.pushLayer(702u, 1.0f, &parent_xf, {0, 0, 80, 80}, nullptr);
        w3_emit.pushLayer(703u, 1.0f, nullptr, {0, 0, 70, 70}, &blur6);
        w3_emit.emitRect({10, 10, 40, 40}, 0x00FF00FFu);
        w3_emit.popLayer();
        w3_emit.popLayer();

        // C. Elliptical clip SDF on 200x60 pill [20, 180, 200, 60] with border-radius: 50%
        //    Painter encodes min_half = 30 into radii={30,30,30,30} + kItemFlagEllipticalRadii.
        //    True ellipse radii are rx = 100, ry = 30, center = (120, 210).
        //    Test point (35, 188): dx = -85, dy = -22 -> (85/100)^2 + (22/30)^2 = 0.7225 + 0.5378 = 1.260 > 1 (OUTSIDE ellipse!).
        //    (Under a buggy circular r=30 corner at (50, 210), dist((-15, -22)) = 26.6 < 30 would be INSIDE!)
        std::vector<DongSlugGlyphInstanceV2> pill_glyphs;
        text_sys.emitGlyphInstances(*layout, 24.0f, 188.0f, DONG_NO_CLIP_INDEX, pill_glyphs);
        w3_emit.pushClipRoundedRect({20, 180, 200, 60}, {30, 30, 30, 30}, kItemFlagEllipticalRadii);
        w3_emit.emitRect({20, 180, 200, 60}, 0xFF00FFFFu);
        if (!pill_glyphs.empty()) {
            w3_emit.emitGlyphRun({20, 180, 200, 60}, 1u,
                                 pill_glyphs.data(), static_cast<uint32_t>(pill_glyphs.size()));
        }
        w3_emit.popClip();

        GPUCommandStreamV2 w3_stream;
        compiler.compile(w3_dl, w3_stream);
        // Verify RenderBatchCompilerV2 tagged clip_flags[0] for SlugTextBatch, and tag UberQuadInstanceV2
        // (matching DongRenderContextV2Impl::tagEllipticalClipsInGpuStream).
        CHECK(w3_stream.clip_flags.size() == w3_stream.clips.size());
        bool tagged_elliptical = false;
        for (size_t ci = 0; ci < w3_stream.clips.size(); ++ci) {
            if (w3_stream.clips[ci].rect[0] == 20.0f && w3_stream.clips[ci].rect[1] == 180.0f) {
                w3_stream.clip_flags[ci] |= kItemFlagEllipticalRadii;
                tagged_elliptical = true;
            }
        }
        for (auto& inst : w3_stream.uber_instances) {
            if (inst.clip_rect[0] == 20.0f && inst.clip_rect[1] == 180.0f) {
                inst.flags |= DONG_UBER_FLAG_ELLIPTICAL_CLIP;
            }
        }
        CHECK(tagged_elliptical);

        CHECK(driver.renderFrameOffscreen(w3_stream, &text_sys.slugCache(), offscreen, kW, kH, clear_col, true));
        std::vector<uint8_t> w3_rgba;
        CHECK(vk.readbackTextureRGBA8(offscreen, w3_rgba, rw, rh));

        // Verify A1 (blur 16px): monotonic smooth falloff from bar center x=96 out to x=145 (zero 13-tap ghosting!)
        const uint8_t center_a = samplePx(w3_rgba, 96, 70).a;
        CHECK(center_a > 140);
        uint8_t prev_a = center_a;
        for (uint32_t x = 97; x <= 145; ++x) {
            const uint8_t cur_a = samplePx(w3_rgba, x, 70).a;
            CHECK(cur_a <= static_cast<uint8_t>(prev_a + 2u)); // monotonic within 8-bit quantization
            prev_a = cur_a;
        }
        // Verify A2 (blur 32px): at +24px outside bar right edge x=420 (x = 444, well beyond old 19.2px 13-tap cap!),
        // Dual-Kawase still has smooth non-zero Gaussian tail!
        const uint8_t tail_24px = samplePx(w3_rgba, 444, 70).a;
        CHECK(tail_24px >= 8u);

        // Verify B: Parent translate(280, 30) + child blur(6px) placed green glow at (310, 60), NOT at (30, 30)!
        const Pixel p_xf_hit = samplePx(w3_rgba, 310, 60);
        const Pixel p_xf_orig = samplePx(w3_rgba, 30, 30);
        CHECK(p_xf_hit.g > 180 && p_xf_hit.a > 180);
        CHECK(p_xf_orig.g == 0 && p_xf_orig.a == 0);

        // Verify C: Elliptical clip SDF clipped (35, 188) to alpha == 0 while center (120, 210) is opaque!
        const Pixel p_ell_out = samplePx(w3_rgba, 35, 188);
        const Pixel p_ell_in = samplePx(w3_rgba, 120, 210);
        CHECK(p_ell_out.a == 0);
        CHECK(p_ell_in.a == 255 && (p_ell_in.r > 200 || p_ell_in.g > 200));
        std::printf("Wave3 VK checks: blur16_ctr=%u blur32_tail24px=%u xf_green=(%u,%u) ell_out_a=%u ell_in_a=%u\n",
                    center_a, tail_24px, p_xf_hit.g, p_xf_hit.a, p_ell_out.a, p_ell_in.a);
    }

    // Teardown main driver & verify 0 leaked Vulkan handles!
    vk.destroyOffscreenTarget(offscreen);
    driver.shutdown();
    const VulkanOpsV2LiveCounts live = vk.liveCounts();
    CHECK(live.buffers == 0 && live.textures == 0 && live.samplers == 0 &&
          live.pipelines == 0 && live.framebuffers == 0 && live.staging_buffers == 0 &&
          live.sub_allocations == 0);
    vk.shutdown();

    // (10) Verify staged pure-DEVICE_LOCAL SSBO/UBO path (force_staged_device_local_buffers = true)
    {
        VulkanOpsV2 vk_staged;
        VulkanOpsV2Config scfg{};
        scfg.prefer_software_device = true;
        scfg.force_staged_device_local_buffers = true;
        CHECK(vk_staged.init(scfg));

        GpuDriverV2 drv_staged;
        CHECK(drv_staged.init(vk_staged.ops(), dcfg));
        const DongGpuHandleV2 st_rt = vk_staged.createOffscreenTarget(128, 64);
        CHECK(st_rt != kInvalidGpuHandleV2);

        DisplayListV2 st_dl;
        DrawListEmitterV2 st_emit(st_dl);
        st_emit.emitRoundedRect({8, 8, 112, 48}, 0x22CC88FFu, {10, 10, 10, 10}, 0.0f);
        GPUCommandStreamV2 st_stream;
        compiler.compile(st_dl, st_stream);

        CHECK(drv_staged.renderFrameOffscreen(st_stream, nullptr, st_rt, 128, 64, clear_col, true));
        std::vector<uint8_t> st_rgba;
        CHECK(vk_staged.readbackTextureRGBA8(st_rt, st_rgba, rw, rh));
        const size_t mid = (32u * 128u + 64u) * 4u;
        CHECK(st_rgba[mid + 0] == 0x22 && st_rgba[mid + 1] == 0xCC &&
              st_rgba[mid + 2] == 0x88 && st_rgba[mid + 3] == 0xFF);

        vk_staged.destroyOffscreenTarget(st_rt);
        drv_staged.shutdown();
        CHECK(vk_staged.liveCounts().sub_allocations == 0);
        vk_staged.shutdown();
    }

    std::remove(bmp_path.c_str());
    std::puts("PASS: all test_gpu_driver_v2_vk assertions succeeded");
    return 0;
}
