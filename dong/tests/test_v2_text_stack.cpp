#include "color_emoji_atlas_v2.hpp"
#include "font_face_registry.hpp"
#include "font_resolver_v2.hpp"
#include "slug/slug_text_system_v2.hpp"
#include "text_layout_core_v2.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace {

using dong::render::ColorEmojiAtlasV2;
using dong::render::EmojiAtlasEntry;
using dong::render::EmojiAtlasKey;
using dong::render::EmojiDirtyRange;
using dong::render::FontFaceRegistry;
using dong::render::FontHandle;
using dong::render::FontResolverV2;
using dong::render::InlineSpanInput;
using dong::render::IntrinsicWidths;
using dong::render::OwnedHbBlob;
using dong::render::ParagraphLayout;
using dong::render::ParagraphLayoutCache;
using dong::render::ParagraphStyle;
using dong::render::ResolvedFont;
using dong::render::hashParagraphInput;
using dong::render::slug::ColorEmojiDrawV2;
using dong::render::slug::DirtyRowRange;
using dong::render::slug::SlugEmitStats;
using dong::render::slug::SlugTextSystemV2;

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
    std::printf("Running test_v2_text_stack...\n");

    SlugTextSystemV2 text_system;
    FontResolverV2 resolver(text_system.registry());
    ParagraphLayoutCache layout_cache;
    ColorEmojiAtlasV2 emoji_atlas;

    // Confirm lazy 0 B allocation before any color emoji is emitted.
    CHECK(!emoji_atlas.isAllocated() && emoji_atlas.getStats().allocated_bytes == 0,
          "Emoji atlas must start unallocated (0 B)");

    // 1. Auto-resolve English (sans-serif), CJK ('Noto Sans CJK SC'), and Emoji (U+1F600).
    const size_t faces = resolver.ensureSystemFontsScanned();
    CHECK(faces > 0, "Expected system fonts indexed");

    const ResolvedFont latin_rf = resolver.resolve("sans-serif", 400, false);
    const ResolvedFont cjk_rf = resolver.findFallbackForCodepoint(0x6E38u, "sans-serif", 400, false);
    const ResolvedFont emoji_rf = resolver.findFallbackForCodepoint(0x1F600u, "emoji", 400, false);

    CHECK(latin_rf.valid(), "Failed to resolve sans-serif");
    CHECK(cjk_rf.valid(), "Failed to resolve Noto Sans CJK SC");
    CHECK(emoji_rf.valid(), "Failed to resolve emoji fallback for U+1F600");

    const FontHandle latin_h = text_system.registerFontFile(latin_rf.path, latin_rf.face_index);
    const FontHandle cjk_h = text_system.registerFontFile(cjk_rf.path, cjk_rf.face_index);
    const FontHandle emoji_h = text_system.registerFontFile(emoji_rf.path, emoji_rf.face_index);
    CHECK(latin_h != dong::render::kInvalidFontHandle &&
          cjk_h != dong::render::kInvalidFontHandle &&
          emoji_h != dong::render::kInvalidFontHandle,
          "Failed to register resolved font handles");

    // Register CJK + Emoji as automatic fallbacks for the primary Latin font.
    text_system.addFallbackFont(cjk_h);
    text_system.addFallbackFont(emoji_h);

    std::printf("  [Resolve] latin=%s#%u cjk=%s#%u emoji=%s#%u\n",
                latin_rf.path.c_str(), latin_rf.face_index,
                cjk_rf.path.c_str(), cjk_rf.face_index,
                emoji_rf.path.c_str(), emoji_rf.face_index);

    // 2. Multi-span English + CJK + Emoji paragraph (single shaping pass across
    //    measureIntrinsic -> getOrLayout -> findLayout -> emitGlyphInstances).
    ParagraphStyle pstyle;
    pstyle.base_font_size_px = 24.0f;
    pstyle.line_height = 1.35f;
    pstyle.fallback_font_handle = latin_h;

    const std::string mixed_utf8 =
        "Dong v2 \xE6\xB8\xB8\xE6\x88\x8F UI "
        "\xF0\x9F\x98\x80!";  // "Dong v2 游戏 UI 😀!"

    InlineSpanInput spans[2];
    spans[0].style_run_id = 1;
    spans[0].utf8_text = mixed_utf8;
    spans[0].font_handle = latin_h;
    spans[0].color_rgba8 = 0xFFFFFFFFu;
    spans[0].font_size = 24.0f;
    spans[0].lang = "en";

    spans[1].style_run_id = 2;
    spans[1].utf8_text = " \xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95"; // " 中文测试"
    spans[1].font_handle = cjk_h;
    spans[1].color_rgba8 = 0xFFCC4480u;  // semi-transparent amber (straight RGBA)
    spans[1].font_size = 20.0f;
    spans[1].lang = "zh-Hans";

    const uint64_t hash = hashParagraphInput(pstyle, spans, 2);
    const IntrinsicWidths iw = layout_cache.measureIntrinsic(
        hash, pstyle, spans, 2, SlugTextSystemV2::textShaperCallback, &text_system);
    CHECK(iw.max_content_width > iw.min_content_width && iw.max_content_width > 50.0f,
          "Invalid intrinsic widths: min=%.2f max=%.2f", iw.min_content_width, iw.max_content_width);
    CHECK(layout_cache.stats().shaping_passes == 1,
          "Expected shaping_passes==1 after measureIntrinsic, got %zu",
          layout_cache.stats().shaping_passes);

    const float wrap_width = iw.max_content_width * 0.65f;
    const ParagraphLayout* layout = layout_cache.getOrLayout(
        hash, wrap_width, pstyle, spans, 2, SlugTextSystemV2::textShaperCallback, &text_system);
    CHECK(layout != nullptr && layout->lines.size() >= 2,
          "Expected wrapped paragraph with >= 2 lines, got %zu",
          layout ? layout->lines.size() : 0);
    CHECK(layout_cache.stats().shaping_passes == 1,
          "Expected shaping_passes==1 after getOrLayout (reuse PreparedParagraph!), got %zu",
          layout_cache.stats().shaping_passes);

    // 3. Frame 1: read-only findLayout -> Slug emit -> ColorEmojiAtlasV2 pack.
    const ParagraphLayout* found = layout_cache.findLayout(hash, wrap_width);
    CHECK(found == layout, "findLayout must return cached ParagraphLayout");

    std::vector<DongSlugGlyphInstanceV2> slug_instances;
    std::vector<ColorEmojiDrawV2> emoji_draws;
    const SlugEmitStats emit1 = text_system.emitGlyphInstances(
        *found, 16.0f, 32.0f, DONG_NO_CLIP_INDEX, slug_instances, &emoji_draws, false);

    CHECK(emit1.slug_glyphs_emitted > 8 && slug_instances.size() == emit1.slug_glyphs_emitted,
          "Expected >8 Slug glyph instances, got %u", emit1.slug_glyphs_emitted);
    const bool uses_cbdt = (emit1.emoji_glyphs_emitted == 1 && emoji_draws.size() == 1);
    const bool uses_colr = (emit1.colr_layers_emitted >= 1);
    CHECK(uses_cbdt || uses_colr,
          "Expected U+1F600 routed to CBDT emoji draw or COLRv0 layers (emoji=%u colr=%u)",
          emit1.emoji_glyphs_emitted, emit1.colr_layers_emitted);

    const DirtyRowRange curve_dirty1 = text_system.getCurveDirtyRange();
    const DirtyRowRange band_dirty1 = text_system.getBandDirtyRange();
    CHECK(!curve_dirty1.empty() && !band_dirty1.empty(),
          "Expected non-empty Slug dirty row ranges on Frame 1");

    size_t emoji_packed = 0;
    for (const auto& ed : emoji_draws) {
        auto face = text_system.resolveFace(ed.font_handle);
        CHECK(face != nullptr, "Failed to resolve emoji FontFaceEntry");
        if (!face) continue;
        OwnedHbBlob png = FontFaceRegistry::getColorGlyphPng(*face, ed.glyph_id, ed.ppem);
        CHECK(!png.empty(), "Expected non-empty PNG for emoji gid=%u", ed.glyph_id);
        if (png.empty()) continue;

        EmojiAtlasEntry entry;
        const EmojiAtlasKey key{ed.font_handle, ed.glyph_id, static_cast<uint16_t>(ed.ppem)};
        CHECK(emoji_atlas.getOrInsertPng(key, png.data(), png.size(), entry),
              "ColorEmojiAtlasV2 insert failed");
        CHECK(entry.valid && entry.u0 < entry.u1 && entry.v0 < entry.v1,
              "Invalid emoji atlas UVs");
        ++emoji_packed;
        std::printf("  [Emoji] gid=%u ppem=%u png=%zuB atlas=(%u,%u %ux%u) uv=[%.3f,%.3f..%.3f,%.3f]\n",
                    ed.glyph_id, ed.ppem, png.size(),
                    entry.x, entry.y, entry.width, entry.height,
                    entry.u0, entry.v0, entry.u1, entry.v1);
    }
    if (uses_cbdt) {
        CHECK(emoji_packed == 1 && emoji_atlas.isAllocated(), "Expected 1 emoji packed lazily");
        const EmojiDirtyRange emoji_dirty1 = emoji_atlas.getDirtyRange();
        CHECK(!emoji_dirty1.empty(), "Expected non-empty Emoji dirty row range on Frame 1");
    } else {
        // COLRv0 vector emoji renders purely through Slug curves -> ColorEmojiAtlas stays 0 B!
        CHECK(!emoji_atlas.isAllocated(), "COLRv0 emoji must keep ColorEmojiAtlas unallocated (0 B)");
    }

    const EmojiDirtyRange emoji_dirty1 = emoji_atlas.getDirtyRange();

    std::printf("  [Frame1] lines=%zu shaping_passes=%zu slug=%u emoji=%u "
                "curve_dirty=[%u,%u) band_dirty=[%u,%u) emoji_dirty=[%u,%u)\n",
                found->lines.size(), layout_cache.stats().shaping_passes,
                emit1.slug_glyphs_emitted, emit1.emoji_glyphs_emitted,
                curve_dirty1.begin, curve_dirty1.end,
                band_dirty1.begin, band_dirty1.end,
                emoji_dirty1.y_begin, emoji_dirty1.y_end);

    // Clear dirty ranges after simulated Frame 1 GPU upload.
    text_system.clearDirtyRanges();
    emoji_atlas.clearDirtyRange();

    // 4. Frame 2 steady state: 0 shaping passes, 0 Slug dirty rows, 0 Emoji dirty rows!
    const size_t shaping_before = layout_cache.stats().shaping_passes;
    const ParagraphLayout* found2 = layout_cache.findLayout(hash, wrap_width);
    CHECK(found2 == layout, "Frame 2 findLayout cache miss");

    slug_instances.clear();
    emoji_draws.clear();
    const SlugEmitStats emit2 = text_system.emitGlyphInstances(
        *found2, 16.0f, 32.0f, DONG_NO_CLIP_INDEX, slug_instances, &emoji_draws, false);
    CHECK(emit2.cache_inserts == 0, "Expected 0 Slug cache inserts on Frame 2, got %u",
          emit2.cache_inserts);

    for (const auto& ed : emoji_draws) {
        EmojiAtlasEntry entry;
        const EmojiAtlasKey key{ed.font_handle, ed.glyph_id, static_cast<uint16_t>(ed.ppem)};
        CHECK(emoji_atlas.find(key, entry) && entry.valid,
              "Frame 2 emoji atlas cache miss for gid=%u", ed.glyph_id);
    }

    CHECK(layout_cache.stats().shaping_passes == shaping_before,
          "Frame 2 must perform 0 shaping passes");
    CHECK(text_system.getCurveDirtyRange().empty() && text_system.getBandDirtyRange().empty(),
          "Frame 2 must have 0 Slug dirty rows");
    CHECK(emoji_atlas.getDirtyRange().empty(),
          "Frame 2 must have 0 Emoji dirty rows");

    std::printf("  [Frame2] shaping_delta=%zu slug_inserts=%u "
                "curve_dirty=%u band_dirty=%u emoji_dirty=%u\n",
                layout_cache.stats().shaping_passes - shaping_before,
                emit2.cache_inserts,
                text_system.getCurveDirtyRange().rowCount(),
                text_system.getBandDirtyRange().rowCount(),
                emoji_atlas.getDirtyRange().rowCount());

    emoji_atlas.release();
    CHECK(!emoji_atlas.isAllocated(), "Emoji atlas must release back to 0 B");

    if (g_failures == 0) {
        std::printf("PASS: test_v2_text_stack (0 failures)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_v2_text_stack (%d failures)\n", g_failures);
    return 1;
}
