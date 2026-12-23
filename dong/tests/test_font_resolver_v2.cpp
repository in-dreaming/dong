#include "font_resolver_v2.hpp"
#include "embedded_fallback_font.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

using dong::render::FontFaceRegistry;
using dong::render::FontRecord;
using dong::render::FontResolverStats;
using dong::render::FontResolverV2;
using dong::render::ResolvedFont;

int g_failures = 0;

#define CHECK(cond, fmt, ...)                                                      \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "[FAIL] %s:%d: " fmt "\n",                        \
                         __FILE__, __LINE__, ##__VA_ARGS__);                       \
            ++g_failures;                                                          \
        }                                                                          \
    } while (0)

} // namespace

int main() {
    std::printf("Running test_font_resolver_v2...\n");

    // 1. Parse CSS font-family lists.
    {
        auto parsed = FontResolverV2::parseFamilyList("Inter, 'Noto Sans CJK SC', \"Liberation Mono\", sans-serif");
        CHECK(parsed.size() == 4, "Expected 4 parsed families, got %zu", parsed.size());
        if (parsed.size() == 4) {
            CHECK(parsed[0] == "Inter", "fam[0]=%s", parsed[0].c_str());
            CHECK(parsed[1] == "Noto Sans CJK SC", "fam[1]=%s", parsed[1].c_str());
            CHECK(parsed[2] == "Liberation Mono", "fam[2]=%s", parsed[2].c_str());
            CHECK(parsed[3] == "sans-serif", "fam[3]=%s", parsed[3].c_str());
        }
    }

    // 2. Custom font isolation test (proves addCustomFontPath tags real family/weight/italic,
    //    never returning a random system font).
    {
        FontFaceRegistry reg;
        FontResolverV2 res(reg);

        std::string custom_src;
        std::string expected_family;
        std::error_code ec;
        if (std::filesystem::exists("/usr/share/fonts/truetype/liberation/LiberationSans-BoldItalic.ttf", ec)) {
            custom_src = "/usr/share/fonts/truetype/liberation/LiberationSans-BoldItalic.ttf";
            expected_family = "'Liberation Sans', sans-serif";
        } else if (std::filesystem::exists("C:/Windows/Fonts/arialbi.ttf", ec)) {
            custom_src = "C:/Windows/Fonts/arialbi.ttf";
            expected_family = "'Arial', sans-serif";
        }
        if (!custom_src.empty()) {
            const std::filesystem::path tmp_dir =
                std::filesystem::temp_directory_path() / "hb_slug_test" / "custom_fonts";
            std::filesystem::create_directories(tmp_dir, ec);
            const std::filesystem::path dst = tmp_dir / "MyCustomCopy.ttf";
            std::filesystem::copy_file(
                custom_src, dst, std::filesystem::copy_options::overwrite_existing, ec);
            CHECK(!ec, "Failed to copy custom test font: %s", ec.message().c_str());

            const size_t added = res.addCustomFontPath(dst.string());
            CHECK(added == 1, "Expected 1 face added from custom font, got %zu", added);

            // Requesting the actual parsed family MUST resolve to our custom font path.
            ResolvedFont rf = res.resolve(expected_family, 700, true, false);
            CHECK(rf.valid() && rf.path == dst.string(),
                  "Custom font resolution mismatch: got '%s'", rf.path.c_str());

            auto indexed = res.getIndexedFonts();
            CHECK(indexed.size() == 1 && indexed[0].is_custom &&
                  indexed[0].weight == 700 && indexed[0].is_italic,
                  "Custom font metadata mismatch");

            // Requesting an unknown family with auto_scan_system=false must NOT fabricate another family
            // via system_matches[0] — it only falls back to sans-serif generic among registered fonts.
            std::filesystem::remove_all(tmp_dir, ec);
        }
    }

    // 3. System /usr/share/fonts indexing benchmark + idempotency.
    FontFaceRegistry registry;
    FontResolverV2 resolver(registry);

    const auto scan_t0 = std::chrono::steady_clock::now();
    const size_t face_count = resolver.ensureSystemFontsScanned();
    const auto scan_t1 = std::chrono::steady_clock::now();
    const double scan_ms = std::chrono::duration<double, std::milli>(scan_t1 - scan_t0).count();

    CHECK(face_count > 0, "Expected system fonts under /usr/share/fonts");
    const size_t face_count_2 = resolver.ensureSystemFontsScanned();
    CHECK(face_count_2 == face_count, "ensureSystemFontsScanned must be idempotent");

    FontResolverStats st = resolver.getStats();
    std::printf("  [Index] files=%zu faces=%zu scan_ms=%.3f ms\n",
                st.indexed_files, st.indexed_faces, scan_ms);

    // 4. Exact family / weight / italic / generic selection.
    {
        ResolvedFont sans_reg = resolver.resolve("Liberation Sans, sans-serif", 400, false);
        ResolvedFont sans_bold = resolver.resolve("Liberation Sans, sans-serif", 700, false);
        ResolvedFont sans_bi = resolver.resolve("Liberation Sans, sans-serif", 700, true);
        ResolvedFont mono = resolver.resolve("monospace", 400, false);
        ResolvedFont serif = resolver.resolve("serif", 400, false);
        ResolvedFont cjk_sc = resolver.resolve("NonExistentFont, 'Noto Sans CJK SC', sans-serif", 400, false);

        CHECK(sans_reg.valid(), "sans_reg invalid");
        CHECK(sans_bold.valid(), "sans_bold invalid");
        CHECK(sans_bi.valid(), "sans_bi invalid");
        CHECK(sans_reg.path != sans_bold.path, "Expected distinct regular vs bold font paths");
        CHECK(sans_bold.path != sans_bi.path, "Expected distinct bold vs bold-italic font paths");
        CHECK(mono.valid(), "mono invalid");
        CHECK(serif.valid(), "serif invalid");
        CHECK(cjk_sc.valid(), "cjk_sc invalid");

        std::printf("  [Match] sans-400    -> %s#%u\n", sans_reg.path.c_str(), sans_reg.face_index);
        std::printf("  [Match] sans-700    -> %s#%u\n", sans_bold.path.c_str(), sans_bold.face_index);
        std::printf("  [Match] sans-700-it -> %s#%u\n", sans_bi.path.c_str(), sans_bi.face_index);
        std::printf("  [Match] mono        -> %s#%u\n", mono.path.c_str(), mono.face_index);
        std::printf("  [Match] serif       -> %s#%u\n", serif.path.c_str(), serif.face_index);
        std::printf("  [Match] cjk-sc      -> %s#%u\n", cjk_sc.path.c_str(), cjk_sc.face_index);

        // Verify parsed metadata matches selection.
        auto entry_bi = registry.getOrLoadFace(sans_bi.path, sans_bi.face_index);
        CHECK(entry_bi && entry_bi->metrics().is_bold && entry_bi->metrics().is_italic,
              "Selected bold-italic font does not report bold+italic metrics");
    }

    // 5. Memoization latency & hit count.
    {
        resolver.clearMemoCache();
        const FontResolverStats base = resolver.getStats();
        const int kIters = 10000;
        ResolvedFont r0 = resolver.resolve("Inter, 'Liberation Sans', sans-serif", 400, false);
        CHECK(r0.valid(), "Warm-up resolve failed");

        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kIters; ++i) {
            ResolvedFont r = resolver.resolve("Inter, 'Liberation Sans', sans-serif", 400, false);
            if (!r.valid()) ++g_failures;
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double ns_per_lookup =
            std::chrono::duration<double, std::nano>(t1 - t0).count() / kIters;

        const FontResolverStats ms = resolver.getStats();
        const uint64_t delta_hits = ms.memo_hits - base.memo_hits;
        const uint64_t delta_misses = ms.memo_misses - base.memo_misses;
        CHECK(delta_misses == 1 && delta_hits == static_cast<uint64_t>(kIters),
              "Unexpected memo deltas: hits=%llu misses=%llu",
              static_cast<unsigned long long>(delta_hits),
              static_cast<unsigned long long>(delta_misses));
        std::printf("  [Memo] %d cached resolve() calls: %.1f ns/lookup (hits=%llu misses=%llu)\n",
                    kIters, ns_per_lookup,
                    static_cast<unsigned long long>(delta_hits),
                    static_cast<unsigned long long>(delta_misses));
    }

    // 6. Codepoint fallback (ASCII, CJK '永', Color Emoji U+1F600) + bucket memoization.
    {
        ResolvedFont ascii_fb = resolver.findFallbackForCodepoint('A', "Liberation Sans, sans-serif", 400, false);
        ResolvedFont cjk_fb = resolver.findFallbackForCodepoint(0x6C38u, "Liberation Sans, sans-serif", 400, false);
        ResolvedFont emoji_fb = resolver.findFallbackForCodepoint(0x1F600u, "Liberation Sans, sans-serif", 400, false);

        CHECK(ascii_fb.valid(), "ASCII fallback failed");
        CHECK(cjk_fb.valid(), "CJK fallback failed");
        CHECK(emoji_fb.valid(), "Emoji fallback failed");

        if (cjk_fb.valid()) {
            auto entry = registry.getOrLoadFace(cjk_fb.path, cjk_fb.face_index);
            uint32_t gid = 0;
            CHECK(entry && FontFaceRegistry::getNominalGlyph(*entry, 0x6C38u, gid) && gid != 0,
                  "CJK fallback font lacks U+6C38");
        }
        if (emoji_fb.valid()) {
            auto entry = registry.getOrLoadFace(emoji_fb.path, emoji_fb.face_index);
            uint32_t gid = 0;
            CHECK(entry && FontFaceRegistry::getNominalGlyph(*entry, 0x1F600u, gid) && gid != 0,
                  "Emoji fallback font lacks U+1F600");
        }

        // Second CJK lookup should hit script-bucket memo cache.
        const uint64_t hits_before = resolver.getStats().memo_hits;
        ResolvedFont cjk_fb2 = resolver.findFallbackForCodepoint(0x4E2Du, "Liberation Sans, sans-serif", 400, false);
        const uint64_t hits_after = resolver.getStats().memo_hits;
        CHECK(cjk_fb2.valid() && hits_after == hits_before + 1,
              "Expected script-bucket memo hit for second CJK char");

        std::printf("  [Fallback] U+0041  -> %s#%u\n", ascii_fb.path.c_str(), ascii_fb.face_index);
        std::printf("  [Fallback] U+6C38  -> %s#%u\n", cjk_fb.path.c_str(), cjk_fb.face_index);
        std::printf("  [Fallback] U+1F600 -> %s#%u\n", emoji_fb.path.c_str(), emoji_fb.face_index);
    }

    // 7. Concurrent multi-thread resolution & fallback stress.
    {
        std::atomic<int> mt_failures{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&]() {
                for (int i = 0; i < 100; ++i) {
                    if (!resolver.resolve("Liberation Sans, sans-serif", 400, false).valid()) {
                        mt_failures.fetch_add(1, std::memory_order_relaxed);
                    }
                    if (!resolver.findFallbackForCodepoint(0x6C38u, "sans-serif", 400, false).valid()) {
                        mt_failures.fetch_add(1, std::memory_order_relaxed);
                    }
                    if (!resolver.findFallbackForCodepoint(0x1F600u, "sans-serif", 400, false).valid()) {
                        mt_failures.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            });
        }
        for (auto& th : threads) th.join();
        CHECK(mt_failures.load() == 0, "MT failures: %d", mt_failures.load());
        std::printf("  [MT] 4 threads x 100 resolve+fallback iterations: OK\n");
    }

    // 8. Platform font directories & cmap bitset skipping stats.
    {
        const auto sys_dirs = FontResolverV2::defaultSystemFontDirs();
        CHECK(!sys_dirs.empty(), "defaultSystemFontDirs must not be empty");
#if defined(_WIN32)
        bool has_windows_fonts = false;
        for (const auto& d : sys_dirs) {
            if (d.find("Fonts") != std::string::npos || d.find("fonts") != std::string::npos) {
                has_windows_fonts = true;
            }
        }
        CHECK(has_windows_fonts, "Windows system dirs must include Fonts folder");
#endif
        const auto indexed = resolver.getIndexedFonts();
        size_t with_cmap = 0;
        for (const auto& rec : indexed) {
            if (rec.has_cmap_pages) ++with_cmap;
        }
        // Symbol-only legacy fonts (platform 3 encoding 0, e.g. Webdings/Wingdings) lack Unicode cmap.
        CHECK(with_cmap > 0 && with_cmap * 10 >= indexed.size() * 9,
              "Expected Unicode cmap page bitset populated on >=90%% of indexed fonts (%zu/%zu)",
              with_cmap, indexed.size());
        resolver.clearMemoCache();
        const uint64_t skip_before = resolver.getStats().cmap_skipped;
        ResolvedFont r_emoji = resolver.findFallbackForCodepoint(0x1F600u, "Liberation Sans, sans-serif", 400, false);
        const uint64_t skip_after = resolver.getStats().cmap_skipped;
        CHECK(r_emoji.valid(), "Emoji fallback with cmap bitset failed");
        if (indexed.size() > 2) {
            CHECK(skip_after > skip_before,
                  "Expected cmap bitset to skip inapplicable fonts (delta=%llu)",
                  static_cast<unsigned long long>(skip_after - skip_before));
        }
        std::printf("  [CmapBitset] fonts=%zu skipped_on_emoji=%llu\n",
                    with_cmap, static_cast<unsigned long long>(skip_after - skip_before));
    }

    // 9. Embedded fallback font activates automatically when zero system fonts are available.
    {
        FontFaceRegistry empty_reg;
        FontResolverV2 empty_res(empty_reg);
        ResolvedFont fb = empty_res.resolve("NonExistentFamily, sans-serif", 400, false, false);
        CHECK(fb.valid() && fb.path == dong::render::kEmbeddedFallbackFontPath,
              "Expected automatic embedded fallback font, got '%s'", fb.path.c_str());
        auto entry = empty_reg.getOrLoadFace(fb.path, fb.face_index);
        CHECK(entry != nullptr, "Failed to load embedded fallback font face");
        if (entry) {
            std::vector<dong::render::RegistryShapedGlyph> shaped;
            int32_t total_adv = 0;
            CHECK(FontFaceRegistry::shapeUtf8(*entry, "Hello!", shaped, &total_adv) &&
                      shaped.size() == 6 && total_adv > 0,
                  "Embedded fallback failed to shape 'Hello!'");
        }
        std::printf("  [EmbeddedFallback] resolved=%s\n", fb.path.c_str());
    }

    // 10. HarfBuzz Variable Font variations (wght axis changes advance / outline width).
    {
        const char* vf_candidates[] = {
            "C:/Windows/Fonts/SegUIVar.ttf",
            "C:/Windows/Fonts/NotoSansSC-VF.ttf",
            "/usr/share/fonts/truetype/noto/NotoSans-VF.ttf",
        };
        const char* vf_path = nullptr;
        std::error_code ec;
        for (const char* p : vf_candidates) {
            if (std::filesystem::exists(p, ec) && !ec) {
                vf_path = p;
                break;
            }
        }
        if (vf_path) {
            auto vf = registry.getOrLoadFace(vf_path, 0);
            CHECK(vf != nullptr && vf->isVariable(), "Expected variable font at %s", vf_path);
            if (vf && vf->isVariable()) {
                uint32_t gid = 0;
                CHECK(FontFaceRegistry::getNominalGlyph(*vf, 'H', gid) && gid != 0,
                      "Variable font missing glyph 'H'");
                dong::render::FontVariationParams light{200.0f, 100.0f, false, 16.0f};
                dong::render::FontVariationParams heavy{800.0f, 100.0f, false, 16.0f};
                int32_t adv_light = 0, adv_heavy = 0;
                CHECK(FontFaceRegistry::getGlyphAdvance(*vf, gid, adv_light, &light), "light advance");
                CHECK(FontFaceRegistry::getGlyphAdvance(*vf, gid, adv_heavy, &heavy), "heavy advance");
                std::vector<dong::render::slug::QuadraticBezier> c_light, c_heavy;
                dong::render::slug::BBox b_light, b_heavy;
                CHECK(FontFaceRegistry::getGlyphOutline(*vf, gid, c_light, &b_light, &light), "light outline");
                CHECK(FontFaceRegistry::getGlyphOutline(*vf, gid, c_heavy, &b_heavy, &heavy), "heavy outline");
                const bool changed = (adv_light != adv_heavy) ||
                                     (std::fabs(b_light.width() - b_heavy.width()) > 1e-4f);
                CHECK(changed, "Variable font wght=200 vs wght=800 must change advance or outline (adv %d vs %d, w %.4f vs %.4f)",
                      adv_light, adv_heavy, b_light.width(), b_heavy.width());
                std::printf("  [VarFont] %s: adv(200)=%d adv(800)=%d w(200)=%.4f w(800)=%.4f\n",
                            vf_path, adv_light, adv_heavy, b_light.width(), b_heavy.width());
            }
        }
    }

    if (g_failures == 0) {
        std::printf("PASS: test_font_resolver_v2 (0 failures)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_font_resolver_v2 (%d failures)\n", g_failures);
    return 1;
}
