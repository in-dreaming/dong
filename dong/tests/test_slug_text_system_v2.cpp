#include "../src/render/font_resolver_v2.hpp"
#include "../src/render/slug/slug_text_system_v2.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace dong::render;
using namespace dong::render::slug;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond, msg)                                                                 \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg));       \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

} // namespace

int main() {
    SlugTextSystemV2 sys;
    FontResolverV2 resolver(sys.registry());
    resolver.ensureSystemFontsScanned();

    const ResolvedFont latin_rf = resolver.resolve("sans-serif", 400, false);
    const ResolvedFont cjk_rf = resolver.findFallbackForCodepoint(0x6E38u, "sans-serif", 400, false);
    const ResolvedFont emoji_rf = resolver.findFallbackForCodepoint(0x1F600u, "emoji", 400, false);

    const FontHandle h_latin = sys.registerFontFile(latin_rf.path, latin_rf.face_index);
    const FontHandle h_cjk = sys.registerFontFile(cjk_rf.path, cjk_rf.face_index);
    const FontHandle h_emoji = sys.registerFontFile(emoji_rf.path, emoji_rf.face_index);

    CHECK(h_latin != kInvalidFontHandle, "loaded system Latin font");
    CHECK(h_cjk != kInvalidFontHandle, "loaded system CJK font");
    CHECK(h_emoji != kInvalidFontHandle, "loaded system Emoji font");
    CHECK(sys.registerFontFile(latin_rf.path, latin_rf.face_index) == h_latin,
          "re-register deduplicates handle");

    sys.addFallbackFont(h_cjk);
    sys.addFallbackFont(h_emoji);

    // Multi-span English + CJK + Emoji paragraph
    InlineSpanInput spans[3]{};
    spans[0].style_run_id = 1;
    spans[0].utf8_text = "Hello Dong ";
    spans[0].font_handle = h_latin;
    spans[0].color_rgba8 = 0xFFFFFF80u; // straight white @ ~50% alpha -> premul 0x80808080
    spans[0].font_size = 24.0f;

    spans[1].style_run_id = 2;
    spans[1].utf8_text = "游戏引擎 ";
    spans[1].font_handle = h_latin; // intentionally primary Latin to exercise fallback itemization!
    spans[1].color_rgba8 = 0x3399FFFFu;
    spans[1].font_size = 24.0f;

    spans[2].style_run_id = 3;
    spans[2].utf8_text = "UI \xF0\x9F\x98\x80!"; // "UI 😀!"
    spans[2].font_handle = h_latin;
    spans[2].color_rgba8 = 0xFFFFFFFFu;
    spans[2].font_size = 24.0f;

    ParagraphStyle pstyle{};
    pstyle.white_space = WhiteSpaceMode::Normal;
    pstyle.line_height = 1.25f;
    pstyle.base_font_size_px = 24.0f;

    const uint64_t hash = hashParagraphInput(pstyle, spans, 3);
    ParagraphLayoutCache layout_cache;

    // Step 1: Taffy measureIntrinsic -> shapes ONCE
    const IntrinsicWidths iw = layout_cache.measureIntrinsic(
        hash, pstyle, spans, 3, &SlugTextSystemV2::textShaperCallback, &sys);
    CHECK(iw.min_content_width > 0.0f && iw.max_content_width >= iw.min_content_width,
          "valid intrinsic widths");
    CHECK(layout_cache.stats().shaping_passes == 1, "measureIntrinsic shaped once");

    // Step 2: Taffy getOrLayout at probe width -> MUST NOT re-shape!
    const ParagraphLayout* layout = layout_cache.getOrLayout(
        hash, 180.0f, pstyle, spans, 3, &SlugTextSystemV2::textShaperCallback, &sys);
    CHECK(layout != nullptr, "getOrLayout succeeded");
    CHECK(layout->lines.size() >= 1, "produced >= 1 line");
    CHECK(layout_cache.stats().shaping_passes == 1, "getOrLayout reused prepared shaping (shaping_passes == 1)");

    // Step 3: Painter read-only lookup -> MUST NOT shape!
    const ParagraphLayout* ro = layout_cache.findLayout(hash, 180.0f);
    CHECK(ro == layout, "findLayout hits cached layout");
    CHECK(layout_cache.stats().shaping_passes == 1, "findLayout shaped 0 times");

    // Step 4: Emit 64B Slug instances + ColorEmojiDrawV2 list (frame 1: cold Slug cache)
    std::vector<DongSlugGlyphInstanceV2> instances;
    std::vector<ColorEmojiDrawV2> emojis;
    const SlugEmitStats s1 = sys.emitGlyphInstances(*ro, 10.0f, 20.0f, 7u, instances, &emojis);

    CHECK(layout_cache.stats().shaping_passes == 1, "emitGlyphInstances shaped 0 times");
    CHECK(s1.slug_glyphs_emitted >= 14, "emitted Latin + CJK Slug glyphs");
    const bool has_cbdt_emoji = (s1.emoji_glyphs_emitted == 1);
    const bool has_colr_emoji = (s1.colr_layers_emitted >= 1);
    CHECK(has_cbdt_emoji || has_colr_emoji, "routed U+1F600 emoji to ColorEmojiDrawV2 or COLRv0 layers");
    if (has_cbdt_emoji) {
        CHECK(emojis.size() == 1 && emojis[0].clip_index == 7u && emojis[0].width > 0.0f && emojis[0].height > 0.0f,
              "valid emoji draw record");
    }
    CHECK(instances.size() == s1.slug_glyphs_emitted, "instance vector count matches stats");
    CHECK(sizeof(DongSlugGlyphInstanceV2) == 64, "instance size == 64 B");

    // Verify premultiplication of span 0 color (0xFFFFFF80 -> 0x80808080) and clip_index
    CHECK(!instances.empty(), "instances non-empty");
    if (!instances.empty()) {
        CHECK(instances[0].color_rgba8 == premultiplyRgba8(0xFFFFFF80u), "straight color premultiplied");
        CHECK(instances[0].clip_index == 7u, "clip_index forwarded");
        CHECK(std::isfinite(instances[0].rect[0]) && std::isfinite(instances[0].rect[1]) &&
                  instances[0].rect[2] > 0.0f && instances[0].rect[3] > 0.0f,
              "finite positive glyph quad bounds");
    }

    // Verify dirty row ranges populated on frame 1
    const DirtyRowRange cd1 = sys.getCurveDirtyRange();
    const DirtyRowRange bd1 = sys.getBandDirtyRange();
    CHECK(!cd1.empty() && !bd1.empty(), "dirty row ranges non-empty after cold frame");

    std::printf("  Frame 1: lines=%zu slug=%u emoji=%u skipped=%u inserts=%u curve_dirty=[%u,%u) band_dirty=[%u,%u)\n",
                ro->lines.size(), s1.slug_glyphs_emitted, s1.emoji_glyphs_emitted,
                s1.skipped_empty_glyphs, s1.cache_inserts,
                cd1.begin, cd1.end, bd1.begin, bd1.end);

    // Simulate GPU ResourceUpload clearing dirty ranges
    sys.clearDirtyRanges();
    CHECK(sys.getCurveDirtyRange().empty() && sys.getBandDirtyRange().empty(), "dirty ranges empty after clear");

    // Step 5: Frame 2 steady-state -> 0 inserts, 0 dirty rows, identical instance count!
    instances.clear();
    emojis.clear();
    const SlugEmitStats s2 = sys.emitGlyphInstances(*ro, 10.0f, 20.0f, 7u, instances, &emojis);
    CHECK(s2.slug_glyphs_emitted == s1.slug_glyphs_emitted, "frame 2 emits same Slug glyph count");
    CHECK(s2.emoji_glyphs_emitted == s1.emoji_glyphs_emitted &&
          s2.colr_layers_emitted == s1.colr_layers_emitted, "frame 2 emits same emoji count");
    CHECK(s2.cache_inserts == 0, "frame 2 has 0 Slug cache inserts");
    CHECK(sys.getCurveDirtyRange().empty() && sys.getBandDirtyRange().empty(),
          "frame 2 dirty row ranges stay EMPTY (0 GPU uploads!)");
    CHECK(layout_cache.stats().shaping_passes == 1, "total shaping_passes still == 1");

    // Also verify premultiplication helper math explicitly
    CHECK(premultiplyRgba8(0xFF008080u) == 0x80004080u, "premultiplyRgba8 accuracy");

    std::printf("SlugTextSystemV2 tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
