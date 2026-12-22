#include "font_face_registry.hpp"
#include "font_resolver_v2.hpp"
#include "slug/slug_band_builder.hpp"
#include "slug/slug_curve_encoder.hpp"
#include "slug/slug_types.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {

using dong::render::ColorGlyphInfo;
using dong::render::FontFaceEntry;
using dong::render::FontFaceMetrics;
using dong::render::FontFaceRegistry;
using dong::render::OwnedHbBlob;
using dong::render::RegistryShapedGlyph;
using dong::render::slug::BBox;
using dong::render::slug::BandBuildResult;
using dong::render::slug::CurveEncodeResult;
using dong::render::slug::QuadraticBezier;
using dong::render::slug::buildBands;
using dong::render::slug::encodeCurves;

int g_failures = 0;

#define CHECK(cond, fmt, ...)                                                      \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "[FAIL] %s:%d: " fmt "\n",                        \
                         __FILE__, __LINE__, ##__VA_ARGS__);                       \
            ++g_failures;                                                          \
        }                                                                          \
    } while (0)

const char* pickExisting(const std::vector<const char*>& candidates) {
    for (const char* p : candidates) {
        std::FILE* f = std::fopen(p, "rb");
        if (f) {
            std::fclose(f);
            return p;
        }
    }
    return nullptr;
}

void verifySlugPipeline(const FontFaceEntry& entry,
                        const char* label,
                        uint32_t codepoint,
                        bool expect_outline) {
    uint32_t gid = 0;
    CHECK(FontFaceRegistry::getNominalGlyph(entry, codepoint, gid),
          "%s: missing glyph for U+%04X", label, codepoint);
    if (gid == 0) return;

    int32_t adv = 0;
    CHECK(FontFaceRegistry::getGlyphAdvance(entry, gid, adv) && adv > 0,
          "%s: invalid advance %d for U+%04X (gid=%u)", label, adv, codepoint, gid);

    std::vector<QuadraticBezier> curves;
    BBox bbox;
    const bool has_outline = FontFaceRegistry::getGlyphOutline(entry, gid, curves, &bbox);
    CHECK(has_outline == expect_outline,
          "%s: U+%04X (gid=%u) has_outline=%d expected=%d",
          label, codepoint, gid, has_outline ? 1 : 0, expect_outline ? 1 : 0);

    if (!expect_outline) {
        CHECK(curves.empty(), "%s: expected empty curves for U+%04X", label, codepoint);
        return;
    }

    CHECK(!curves.empty(), "%s: empty curves for U+%04X", label, codepoint);
    CHECK(bbox.valid() && bbox.width() > 0.0f && bbox.height() > 0.0f,
          "%s: invalid bbox for U+%04X: [%.3f,%.3f]-[%.3f,%.3f]",
          label, codepoint, bbox.min_x, bbox.min_y, bbox.max_x, bbox.max_y);

    // Coordinates should stay finite and roughly inside normalized em-space.
    for (const auto& c : curves) {
        CHECK(std::isfinite(c.p0.x) && std::isfinite(c.p0.y) &&
              std::isfinite(c.p1.x) && std::isfinite(c.p1.y) &&
              std::isfinite(c.p2.x) && std::isfinite(c.p2.y),
              "%s: non-finite control point in U+%04X", label, codepoint);
    }

    CurveEncodeResult encoded = encodeCurves(curves);
    CHECK(encoded.texels_used > 0, "%s: zero curve texels for U+%04X", label, codepoint);
    CHECK(encoded.curve_texel_offsets.size() == curves.size(),
          "%s: curve offset count mismatch for U+%04X", label, codepoint);

    BandBuildResult bands = buildBands(curves, encoded, bbox, 0, 0);
    CHECK(bands.texels_used > 0, "%s: zero band texels for U+%04X", label, codepoint);
    CHECK(bands.hband_count >= 1 && bands.vband_count >= 1,
          "%s: invalid band counts (%u, %u) for U+%04X",
          label, bands.hband_count, bands.vband_count, codepoint);
    CHECK(std::isfinite(bands.band_scale_x) && bands.band_scale_x > 0.0f &&
          std::isfinite(bands.band_scale_y) && bands.band_scale_y > 0.0f,
          "%s: invalid band scales (%.3f, %.3f) for U+%04X",
          label, bands.band_scale_x, bands.band_scale_y, codepoint);

    std::printf("  [Slug] %-16s U+%04X gid=%5u curves=%3zu curve_texels=%3u "
                "bands=%2ux%-2u band_texels=%3u bbox=[%.2f,%.2f..%.2f,%.2f]\n",
                label, codepoint, gid, curves.size(), encoded.texels_used,
                bands.hband_count, bands.vband_count, bands.texels_used,
                bbox.min_x, bbox.min_y, bbox.max_x, bbox.max_y);
}

void printMetrics(const char* label, const FontFaceMetrics& m) {
    std::printf("  [Metrics] %-18s upem=%u asc=%.0f desc=%.0f gap=%.0f lh=%.0f "
                "cap=%.0f xh=%.0f w=%.0f wd=%.1f slant=%.1f bold=%d italic=%d "
                "os2=%d typo=%d colr=%d png=%d\n",
                label, m.units_per_em, m.ascender, m.descender, m.line_gap, m.line_height,
                m.cap_height, m.x_height, m.weight, m.width, m.slant_angle,
                m.is_bold ? 1 : 0, m.is_italic ? 1 : 0,
                m.has_os2 ? 1 : 0, m.use_typo_metrics ? 1 : 0,
                m.has_color_layers ? 1 : 0, m.has_color_png ? 1 : 0);
}

} // namespace

int main() {
    std::printf("Running test_hb_slug...\n");

    FontFaceRegistry probe_reg;
    dong::render::FontResolverV2 resolver(probe_reg);
    resolver.ensureSystemFontsScanned();

    const dong::render::ResolvedFont latin_rf = resolver.resolve("sans-serif", 400, false);
    const dong::render::ResolvedFont bi_rf = resolver.resolve("sans-serif", 700, true);
    const dong::render::ResolvedFont cjk_rf = resolver.findFallbackForCodepoint(0x6C38u, "sans-serif", 400, false);
    const dong::render::ResolvedFont emoji_rf = resolver.findFallbackForCodepoint(0x1F600u, "emoji", 400, false);

    const std::string latin_owned = latin_rf.path;
    const char* latin_path = latin_owned.empty() ? nullptr : latin_owned.c_str();
    const uint32_t latin_idx = latin_rf.face_index;
    CHECK(latin_path != nullptr, "No system Latin TTF font found");
    if (!latin_path) return 1;

    const std::string bi_owned = bi_rf.path;
    const char* bold_italic_path = bi_owned.empty() ? nullptr : bi_owned.c_str();
    const uint32_t bi_idx = bi_rf.face_index;

    const char* otf_path = pickExisting({
        "/usr/share/fonts/opentype/tlwg/Loma.otf",
        "/usr/share/fonts/opentype/unifont/unifont.otf",
        "C:/Windows/Fonts/msyh.ttc",
    });

    const std::string cjk_owned = cjk_rf.path;
    const char* cjk_path = cjk_owned.empty() ? nullptr : cjk_owned.c_str();
    const uint32_t cjk_idx = cjk_rf.face_index;

    const std::string emoji_owned = emoji_rf.path;
    const char* emoji_path = emoji_owned.empty() ? nullptr : emoji_owned.c_str();
    const uint32_t emoji_idx = emoji_rf.face_index;

    FontFaceRegistry registry;

    // 1. Negative lookup tests.
    CHECK(registry.getOrLoadFace("/nonexistent/does_not_exist.ttf", 0) == nullptr,
          "Expected nullptr for nonexistent font");
    CHECK(registry.faceCount() == 0 && registry.blobCount() == 0,
          "Failed load must not populate cache");

    // 2. Load Latin TTF and check metrics + caching + RAII.
    auto latin = registry.getOrLoadFace(latin_path, latin_idx);
    CHECK(latin != nullptr, "Failed to load Latin TTF: %s", latin_path);
    if (!latin) return 1;

    auto latin_again = registry.getOrLoadFace(latin_path, latin_idx);
    CHECK(latin.get() == latin_again.get(), "Expected cache hit returning same FontFaceEntry");
    CHECK(registry.faceCount() == 1 && registry.blobCount() == 1,
          "Expected 1 face & 1 blob, got %zu & %zu", registry.faceCount(), registry.blobCount());

    CHECK(registry.getOrLoadFace(latin_path, 99) == nullptr,
          "Out-of-range face index must fail");

    FontFaceMetrics lm;
    CHECK(FontFaceRegistry::getMetrics(*latin, lm), "getMetrics failed for Latin TTF");
    printMetrics("Latin-TTF", lm);
    CHECK(lm.units_per_em > 0, "units_per_em must be > 0");
    CHECK(lm.ascender > 0.0f && lm.descender < 0.0f, "Invalid asc/desc");
    CHECK(lm.line_height >= lm.ascender - lm.descender, "Invalid line_height");
    CHECK(lm.weight >= 300.0f && lm.weight <= 500.0f, "Unexpected regular weight %.1f", lm.weight);
    CHECK(!lm.is_italic && !lm.is_bold, "Regular font should not be bold/italic");

    // 3. Bold-Italic OS/2 check.
    if (bold_italic_path) {
        auto bi = registry.getOrLoadFace(bold_italic_path, bi_idx);
        CHECK(bi != nullptr, "Failed to load BoldItalic TTF: %s", bold_italic_path);
        if (bi) {
            FontFaceMetrics bim;
            CHECK(FontFaceRegistry::getMetrics(*bi, bim), "getMetrics failed for BoldItalic");
            printMetrics("BoldItalic-TTF", bim);
            CHECK(bim.weight >= 600.0f, "Expected bold weight >= 600, got %.1f", bim.weight);
            CHECK(bim.is_bold, "Expected is_bold=true");
            CHECK(bim.is_italic, "Expected is_italic=true");
            CHECK(bim.slant_angle < 0.0f, "Expected negative slant_angle, got %.1f", bim.slant_angle);
        }
    }

    // 4. Shaping ASCII + UTF-8 with Latin TTF.
    {
        std::vector<RegistryShapedGlyph> glyphs;
        int32_t total_adv = 0;
        const std::string ascii = "Hello, Dong! AV To fi";
        CHECK(FontFaceRegistry::shapeUtf8(*latin, ascii, glyphs, &total_adv, "en"),
              "shapeUtf8 ASCII failed");
        CHECK(!glyphs.empty() && total_adv > 0, "ASCII shaping produced empty/zero advance");
        std::printf("  [Shape] Latin ASCII '%s' -> %zu glyphs, total_adv=%d units\n",
                    ascii.c_str(), glyphs.size(), total_adv);

        const std::string utf8 = "Caf\xC3\xA9 \xE2\x80\x94 na\xC3\xAFve \xE2\x86\x92 \xE2\x82\xAC" "100";
        CHECK(FontFaceRegistry::shapeUtf8(*latin, utf8, glyphs, &total_adv, "en"),
              "shapeUtf8 UTF-8 failed");
        CHECK(!glyphs.empty() && total_adv > 0, "UTF-8 shaping produced empty/zero advance");
        std::printf("  [Shape] Latin UTF-8 '%s' -> %zu glyphs, total_adv=%d units\n",
                    utf8.c_str(), glyphs.size(), total_adv);

        // Verify empty string handling.
        CHECK(FontFaceRegistry::shapeUtf8(*latin, "", glyphs, &total_adv),
              "shapeUtf8 empty failed");
        CHECK(glyphs.empty() && total_adv == 0, "Empty string must produce 0 glyphs");
    }

    // 5. Slug pipeline on Latin TTF (quadratic glyf + space).
    verifySlugPipeline(*latin, "Latin-TTF", 'A', true);
    verifySlugPipeline(*latin, "Latin-TTF", 'g', true);
    verifySlugPipeline(*latin, "Latin-TTF", 'S', true);
    verifySlugPipeline(*latin, "Latin-TTF", ' ', false);

    // 6. OTF (CFF cubic) test.
    if (otf_path) {
        auto otf = registry.getOrLoadFace(otf_path, 0);
        CHECK(otf != nullptr, "Failed to load OTF: %s", otf_path);
        if (otf) {
            FontFaceMetrics om;
            CHECK(FontFaceRegistry::getMetrics(*otf, om), "getMetrics failed for OTF");
            printMetrics("OTF-CFF", om);
            verifySlugPipeline(*otf, "OTF-CFF", 'S', true);
            verifySlugPipeline(*otf, "OTF-CFF", 'e', true);
            std::vector<RegistryShapedGlyph> glyphs;
            int32_t adv = 0;
            CHECK(FontFaceRegistry::shapeUtf8(*otf, "OpenType CFF", glyphs, &adv),
                  "OTF shaping failed");
            CHECK(!glyphs.empty() && adv > 0, "OTF shaping produced empty/zero advance");
            std::printf("  [Shape] OTF-CFF 'OpenType CFF' -> %zu glyphs, total_adv=%d units\n",
                        glyphs.size(), adv);
        }
    } else {
        std::printf("  [SKIP] No OTF font found\n");
    }

    // 7. CJK TTC test (multi-face single-mmap sharing + CFF/glyf outline + shaping).
    if (cjk_path) {
        const uint32_t nfaces = FontFaceRegistry::getFaceCountInFile(cjk_path);
        std::printf("  [TTC] %s contains %u face(s)\n", cjk_path, nfaces);
        CHECK(nfaces >= 1, "TTC face count must be >= 1");

        const size_t blobs_before = registry.blobCount();
        auto cjk0 = registry.getOrLoadFace(cjk_path, cjk_idx);
        CHECK(cjk0 != nullptr, "Failed to load CJK face %u: %s", cjk_idx, cjk_path);
        if (nfaces > 1) {
            const uint32_t other_idx = (cjk_idx == 0) ? 1u : 0u;
            auto cjk1 = registry.getOrLoadFace(cjk_path, other_idx);
            CHECK(cjk1 != nullptr, "Failed to load CJK face %u: %s", other_idx, cjk_path);
            CHECK(registry.blobCount() <= blobs_before + 1,
                  "Multiple TTC faces must share ONE mmap blob (expected <= %zu, got %zu)",
                  blobs_before + 1, registry.blobCount());
        }

        if (cjk0) {
            FontFaceMetrics cm;
            CHECK(FontFaceRegistry::getMetrics(*cjk0, cm), "getMetrics failed for CJK");
            printMetrics("CJK", cm);

            std::vector<RegistryShapedGlyph> glyphs;
            int32_t total_adv = 0;
            const std::string cjk_text =
                "\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C\xEF\xBC\x8C"
                "\xE6\xB8\xB8\xE6\x88\x8FUI\xE5\xBC\x95\xE6\x93\x8E"; // 你好世界，游戏UI引擎
            CHECK(FontFaceRegistry::shapeUtf8(*cjk0, cjk_text, glyphs, &total_adv, "zh-Hans"),
                  "CJK shaping failed");
            CHECK(!glyphs.empty() && total_adv > 0, "CJK shaping produced empty/zero advance");
            std::printf("  [Shape] CJK '%s' -> %zu glyphs, total_adv=%d units\n",
                        cjk_text.c_str(), glyphs.size(), total_adv);

            verifySlugPipeline(*cjk0, "CJK", 0x6C38u, true);  // 永
            verifySlugPipeline(*cjk0, "CJK", 0x4E2Du, true);  // 中
        }
    } else {
        std::printf("  [SKIP] No CJK font found\n");
    }

    // 8. Color Emoji (CBDT/sbix PNG) test.
    if (emoji_path) {
        auto emoji = registry.getOrLoadFace(emoji_path, emoji_idx);
        CHECK(emoji != nullptr, "Failed to load Emoji font: %s", emoji_path);
        if (emoji) {
            FontFaceMetrics em;
            CHECK(FontFaceRegistry::getMetrics(*emoji, em), "getMetrics failed for Emoji");
            printMetrics("ColorEmoji", em);
            CHECK(em.has_color_png || em.has_color_layers,
                  "Expected NotoColorEmoji to advertise color PNG or COLR layers");

            uint32_t gid = 0;
            if (FontFaceRegistry::getNominalGlyph(*emoji, 0x1F600u, gid) && gid != 0) {
                ColorGlyphInfo info = FontFaceRegistry::detectColorGlyph(*emoji, gid, 64);
                CHECK(info.has_png || info.has_layers,
                      "Expected U+1F600 (gid=%u) to be detected as color glyph", gid);
                if (info.has_png) {
                    OwnedHbBlob png = FontFaceRegistry::getColorGlyphPng(*emoji, gid, 64);
                    CHECK(png.size() >= 8, "Emoji PNG blob too small: %zu", png.size());
                    if (png.size() >= 8) {
                        const uint8_t* d = png.data();
                        CHECK(d[0] == 0x89 && d[1] == 0x50 && d[2] == 0x4E && d[3] == 0x47,
                              "Emoji PNG magic mismatch: %02X %02X %02X %02X",
                              d[0], d[1], d[2], d[3]);
                    }
                    std::printf("  [Emoji] U+1F600 gid=%u PNG blob=%zu bytes (valid PNG signature)\n",
                                gid, png.size());
                } else {
                    std::printf("  [Emoji] U+1F600 gid=%u COLRv0 layers=%u\n",
                                gid, info.layer_count);
                }
            } else {
                std::printf("  [SKIP] U+1F600 not present in %s\n", emoji_path);
            }
        }
    } else {
        std::printf("  [SKIP] No color emoji font found\n");
    }

    // 9. Multi-threaded concurrency test (shared immutable hb_font_t + thread-local hb_buffer_t).
    {
        std::atomic<int> ok_threads{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t]() {
                auto face = registry.getOrLoadFace(latin_path, latin_idx);
                if (!face) return;
                std::vector<RegistryShapedGlyph> glyphs;
                std::vector<QuadraticBezier> curves;
                BBox bbox;
                for (int i = 0; i < 64; ++i) {
                    int32_t adv = 0;
                    if (!FontFaceRegistry::shapeUtf8(*face, "Thread-safe Slug shaping!", glyphs, &adv) ||
                        glyphs.empty() || adv <= 0) {
                        return;
                    }
                    uint32_t gid = 0;
                    if (!FontFaceRegistry::getNominalGlyph(*face, static_cast<uint32_t>('A' + ((i + t) % 26)), gid)) {
                        return;
                    }
                    if (!FontFaceRegistry::getGlyphOutline(*face, gid, curves, &bbox) || curves.empty()) {
                        return;
                    }
                    CurveEncodeResult enc = encodeCurves(curves);
                    BandBuildResult bnd = buildBands(curves, enc, bbox, 0, 0);
                    if (enc.texels_used == 0 || bnd.texels_used == 0) return;
                }
                ok_threads.fetch_add(1, std::memory_order_relaxed);
            });
        }
        for (auto& th : threads) th.join();
        CHECK(ok_threads.load() == 4, "Expected 4/4 threads OK, got %d", ok_threads.load());
        std::printf("  [MT] 4 threads x 64 shape+outline+encode+band iterations: %d/4 OK\n",
                    ok_threads.load());
    }

    // 10. Eviction & clear() with live external shared_ptr.
    CHECK(registry.evictFace(latin_path, latin_idx), "evictFace should return true");
    CHECK(registry.findFace(latin_path, latin_idx) == nullptr, "Evicted face should not be found");
    registry.clear();
    CHECK(registry.faceCount() == 0 && registry.blobCount() == 0,
          "Registry must be empty after clear()");
    // Live shared_ptr must remain valid after clear().
    std::vector<RegistryShapedGlyph> post_clear_glyphs;
    CHECK(FontFaceRegistry::shapeUtf8(*latin, "Still alive", post_clear_glyphs),
          "Live shared_ptr failed after registry.clear()");
    latin.reset();
    latin_again.reset();

    if (g_failures == 0) {
        std::printf("PASS: test_hb_slug (0 failures)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_hb_slug (%d failures)\n", g_failures);
    return 1;
}
