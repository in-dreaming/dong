// End-to-end real Vulkan (llvmpipe) test driving:
//   FontFaceRegistry (HarfBuzz-lean) + TextLayoutCoreV2 + SlugTextSystemV2
//   + RenderBatchCompilerV2 + GpuDriverV2 + VulkanOpsV2
// Zero SDL3, zero FreeType, zero msdfgen, zero slang-compiler, zero dxcompiler.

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
    CHECK(vk.init({true, 256u}));
    std::printf("Vulkan device: %s (API %u.%u.%u)\n",
                vk.deviceName(),
                (vk.apiVersion() >> 22) & 0x7Fu,
                (vk.apiVersion() >> 12) & 0x3FFu,
                vk.apiVersion() & 0xFFFu);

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
    spans[1].font_handle = h_latin; // exercise real cmap fallback into NotoSansCJK SC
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

    // Build real 512x256 UI frame with non-overlapping primitives:
    //   1. Solid red rect          [16,  16, 96, 80]
    //   2. 4-corner rounded blue   [128, 16, 96, 80] radii={24,0,24,0}
    //   3. Inset box-shadow card   [240, 16, 96, 80]
    //   4. Linear gradient bar     [352, 16, 144, 34] (red -> green)
    //   5. Radial gradient circle  [352, 60, 64, 64]
    //   6. AA rounded-clipped rect [428, 60, 68, 64] clip radii={20,20,20,20}
    //   7. Real English + CJK Slug vector text [24, 150, 440, 64]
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

    // Frame 1: real Vulkan execution with cold Slug cache upload.
    const float clear_col[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    CHECK(driver.renderFrameOffscreen(stream, &text_sys.slugCache(), offscreen, kW, kH, clear_col, true));
    const auto st1 = driver.lastFrameStats();
    CHECK(st1.render_passes == 1);
    CHECK(st1.uber_draws + st1.slug_draws <= 3);
    CHECK(st1.uber_draws == 1 && st1.slug_draws == 1);
    CHECK(st1.slug_bytes_uploaded > 0);
    std::printf("Frame1 (VK): passes=%u draws=%u (uber=%u slug=%u) slug_upload=%zuB (rows %zu/%zu)\n",
                st1.render_passes, st1.uber_draws + st1.slug_draws,
                st1.uber_draws, st1.slug_draws,
                st1.slug_bytes_uploaded, st1.curve_rows_uploaded, st1.band_rows_uploaded);

    std::vector<uint8_t> rgba;
    uint32_t rw = 0, rh = 0;
    CHECK(vk.readbackTextureRGBA8(offscreen, rgba, rw, rh));
    CHECK(rw == kW && rh == kH);

    // Save optional BMP & compute checksum, then verify pixels.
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

    // Verify clean Frame 2 uploads 0 Slug bytes and keeps 1 pass / 2 draws.
    CHECK(driver.renderFrameOffscreen(stream, &text_sys.slugCache(), offscreen, kW, kH, clear_col, true));
    const auto st2 = driver.lastFrameStats();
    CHECK(st2.render_passes == 1 && st2.uber_draws == 1 && st2.slug_draws == 1);
    CHECK(st2.curve_rows_uploaded == 0 && st2.band_rows_uploaded == 0 && st2.slug_bytes_uploaded == 0);
    std::printf("Frame2 (clean): passes=%u draws=%u slug_upload=%zuB\n",
                st2.render_passes, st2.uber_draws + st2.slug_draws, st2.slug_bytes_uploaded);

    // Teardown & leak check: 0 live Vulkan handles!
    vk.destroyOffscreenTarget(offscreen);
    driver.shutdown();
    const VulkanOpsV2LiveCounts live = vk.liveCounts();
    CHECK(live.buffers == 0 && live.textures == 0 && live.samplers == 0 &&
           live.pipelines == 0 && live.framebuffers == 0 && live.staging_buffers == 0);
    vk.shutdown();

    std::remove(bmp_path.c_str());
    std::puts("PASS: all test_gpu_driver_v2_vk assertions succeeded");
    return 0;
}
