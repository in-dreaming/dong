#include "color_emoji_atlas_v2.hpp"
#include "font_face_registry.hpp"
#include "font_resolver_v2.hpp"
#include "slug/slug_text_system_v2.hpp"
#include "text_layout_core_v2.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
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

void beU16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
}
void beS16(std::vector<uint8_t>& b, int16_t v) { beU16(b, static_cast<uint16_t>(v)); }
void beU24(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
}
void beU32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
}
void patchU24(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off + 0] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    b[off + 2] = static_cast<uint8_t>(v & 0xFFu);
}
void patchU32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off + 0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    b[off + 1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    b[off + 2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    b[off + 3] = static_cast<uint8_t>(v & 0xFFu);
}

// Build a minimal valid in-memory OpenType TTF containing a genuine COLRv1 table
// (NO COLRv0 layers, NO CBDT PNGs):
//   gid 1 (U+1F600): PaintGlyph(PaintSolid(Red))
//   gid 2 (U+1F601): PaintGlyph(PaintLinearGradient(Red -> Blue))
//   gid 3 (U+1F602): PaintGlyph(PaintRadialGradient(Red -> Blue))
//   gid 4 (U+1F603): PaintGlyph(PaintSweepGradient(Red -> Blue))
std::vector<uint8_t> buildSyntheticColrV1Ttf() {
    auto makeSquareGlyph = [](int16_t x0, int16_t y0, int16_t x1, int16_t y1) {
        std::vector<uint8_t> g;
        beS16(g, 1); // numberOfContours
        beS16(g, x0); beS16(g, y0); beS16(g, x1); beS16(g, y1);
        beU16(g, 3); // endPtsOfContours[0]
        beU16(g, 0); // instructionLength
        // 4 on-curve points: (x0,y0) -> (x1,y0) -> (x1,y1) -> (x0,y1)
        g.insert(g.end(), {1, 1, 1, 1});
        // x deltas (i16)
        beS16(g, x0);
        beS16(g, static_cast<int16_t>(x1 - x0));
        beS16(g, 0);
        beS16(g, static_cast<int16_t>(x0 - x1));
        // y deltas (i16)
        beS16(g, y0);
        beS16(g, 0);
        beS16(g, static_cast<int16_t>(y1 - y0));
        beS16(g, 0);
        if ((g.size() & 1u) != 0u) g.push_back(0);
        return g;
    };

    const std::vector<uint8_t> sq = makeSquareGlyph(100, 100, 900, 900);
    std::vector<uint8_t> glyf;
    std::vector<uint32_t> loca_offs;
    loca_offs.push_back(0); // gid 0 empty
    for (int i = 1; i <= 4; ++i) {
        loca_offs.push_back(static_cast<uint32_t>(glyf.size()));
        glyf.insert(glyf.end(), sq.begin(), sq.end());
    }
    loca_offs.push_back(static_cast<uint32_t>(glyf.size()));

    std::vector<uint8_t> loca; // long format (indexToLocFormat=1)
    for (uint32_t o : loca_offs) beU32(loca, o);

    std::vector<uint8_t> head(54, 0);
    auto setHeadU16 = [&](size_t o, uint16_t v) { head[o] = static_cast<uint8_t>(v >> 8); head[o + 1] = static_cast<uint8_t>(v & 0xFFu); };
    auto setHeadS16 = [&](size_t o, int16_t v) { setHeadU16(o, static_cast<uint16_t>(v)); };
    auto setHeadU32 = [&](size_t o, uint32_t v) {
        head[o] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        head[o + 1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        head[o + 2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        head[o + 3] = static_cast<uint8_t>(v & 0xFFu);
    };
    setHeadU32(0, 0x00010000u);
    setHeadU32(12, 0x5F0F3CF5u);
    setHeadU16(18, 1000u);
    setHeadS16(36, 100); setHeadS16(38, 100); setHeadS16(40, 900); setHeadS16(42, 900);
    setHeadS16(50, 1); // long loca

    std::vector<uint8_t> hhea;
    beU32(hhea, 0x00010000u);
    beS16(hhea, 900); beS16(hhea, -100); beS16(hhea, 0);
    beU16(hhea, 1000);
    beS16(hhea, 100); beS16(hhea, 100); beS16(hhea, 900);
    beS16(hhea, 1); beS16(hhea, 0); beS16(hhea, 0);
    beS16(hhea, 0); beS16(hhea, 0); beS16(hhea, 0); beS16(hhea, 0);
    beS16(hhea, 0);
    beU16(hhea, 5); // numOfLongHorMetrics

    std::vector<uint8_t> hmtx;
    for (int i = 0; i < 5; ++i) { beU16(hmtx, 1000); beS16(hmtx, i == 0 ? 0 : 100); }

    std::vector<uint8_t> maxp;
    beU32(maxp, 0x00010000u);
    beU16(maxp, 5);
    for (int i = 0; i < 13; ++i) beU16(maxp, 16);

    std::vector<uint8_t> post(32, 0);
    patchU32(post, 0, 0x00030000u);

    // cmap format 12: U+1F600..U+1F603 -> gid 1..4
    std::vector<uint8_t> cmap;
    beU16(cmap, 0); beU16(cmap, 1);
    beU16(cmap, 3); beU16(cmap, 10); beU32(cmap, 12);
    beU16(cmap, 12); beU16(cmap, 0); beU32(cmap, 28); beU32(cmap, 0); beU32(cmap, 1);
    beU32(cmap, 0x1F600u); beU32(cmap, 0x1F603u); beU32(cmap, 1u);

    // CPAL v0: 0 = Red, 1 = Green, 2 = Blue (BGRA)
    std::vector<uint8_t> cpal;
    beU16(cpal, 0); beU16(cpal, 3); beU16(cpal, 1); beU16(cpal, 3); beU32(cpal, 14);
    beU16(cpal, 0);
    cpal.insert(cpal.end(), {0, 0, 255, 255});   // 0: Red
    cpal.insert(cpal.end(), {0, 255, 0, 255});   // 1: Green
    cpal.insert(cpal.end(), {255, 0, 0, 255});   // 2: Blue

    // COLRv1 table
    std::vector<uint8_t> colr(34, 0);
    colr[0] = 0; colr[1] = 1; // version = 1
    const uint32_t base_list_off = 34u;
    patchU32(colr, 14, base_list_off);

    // BaseGlyphList: 4 records (gid 1..4)
    beU32(colr, 4);
    size_t rec_offs[4];
    for (int i = 0; i < 4; ++i) {
        beU16(colr, static_cast<uint16_t>(i + 1));
        rec_offs[i] = colr.size();
        beU32(colr, 0);
    }

    auto appendColorLine = [&](uint16_t p0, uint16_t p1) {
        const uint32_t off = static_cast<uint32_t>(colr.size());
        colr.push_back(0); // extend = PAD
        beU16(colr, 2);    // numStops = 2
        beS16(colr, 0); beU16(colr, p0); beS16(colr, 16384);
        beS16(colr, 16384); beU16(colr, p1); beS16(colr, 16384);
        return off;
    };

    // PaintGlyph wrappers (format 10) for gid 1..4
    size_t paint_glyph_start[4];
    for (int i = 0; i < 4; ++i) {
        paint_glyph_start[i] = colr.size();
        patchU32(colr, rec_offs[i], static_cast<uint32_t>(paint_glyph_start[i] - base_list_off));
        colr.push_back(10); // PaintGlyph
        beU24(colr, 0);
        beU16(colr, static_cast<uint16_t>(i + 1));
    }

    // 1. Solid Red
    const size_t p_solid = colr.size();
    patchU24(colr, paint_glyph_start[0] + 1, static_cast<uint32_t>(p_solid - paint_glyph_start[0]));
    colr.push_back(2); beU16(colr, 0); beS16(colr, 16384);

    // 2. Linear Gradient (left=Red, right=Blue)
    const size_t p_lin = colr.size();
    patchU24(colr, paint_glyph_start[1] + 1, static_cast<uint32_t>(p_lin - paint_glyph_start[1]));
    colr.push_back(4); // PaintLinearGradient
    beU24(colr, 0);
    beS16(colr, 100); beS16(colr, 500); // p0
    beS16(colr, 900); beS16(colr, 500); // p1
    beS16(colr, 100); beS16(colr, 900); // p2
    const uint32_t cl_lin = appendColorLine(0, 2);
    patchU24(colr, p_lin + 1, static_cast<uint32_t>(cl_lin - p_lin));

    // 3. Radial Gradient (center=Red, outer=Blue)
    const size_t p_rad = colr.size();
    patchU24(colr, paint_glyph_start[2] + 1, static_cast<uint32_t>(p_rad - paint_glyph_start[2]));
    colr.push_back(6); // PaintRadialGradient
    beU24(colr, 0);
    beS16(colr, 500); beS16(colr, 500); beU16(colr, 0);
    beS16(colr, 500); beS16(colr, 500); beU16(colr, 400);
    const uint32_t cl_rad = appendColorLine(0, 2);
    patchU24(colr, p_rad + 1, static_cast<uint32_t>(cl_rad - p_rad));

    // 4. Sweep Gradient (Red -> Green)
    const size_t p_swp = colr.size();
    patchU24(colr, paint_glyph_start[3] + 1, static_cast<uint32_t>(p_swp - paint_glyph_start[3]));
    colr.push_back(8); // PaintSweepGradient
    beU24(colr, 0);
    beS16(colr, 500); beS16(colr, 500);
    beS16(colr, 0); beS16(colr, 16384);
    const uint32_t cl_swp = appendColorLine(0, 1);
    patchU24(colr, p_swp + 1, static_cast<uint32_t>(cl_swp - p_swp));

    // ClipList (format 1) for crisp bounds
    const uint32_t clip_list_off = static_cast<uint32_t>(colr.size());
    patchU32(colr, 22, clip_list_off);
    colr.push_back(1);
    beU32(colr, 1);
    beU16(colr, 1); beU16(colr, 4); beU24(colr, 12); // offset from clip_list_off (1 + 4 + 7 = 12)
    colr.push_back(1);
    beS16(colr, 100); beS16(colr, 100); beS16(colr, 900); beS16(colr, 900);

    // Assemble SFNT sorted by tag
    struct Table { const char tag[5]; std::vector<uint8_t> data; };
    std::vector<Table> tables = {
        {"COLR", std::move(colr)},
        {"CPAL", std::move(cpal)},
        {"cmap", std::move(cmap)},
        {"glyf", std::move(glyf)},
        {"head", std::move(head)},
        {"hhea", std::move(hhea)},
        {"hmtx", std::move(hmtx)},
        {"loca", std::move(loca)},
        {"maxp", std::move(maxp)},
        {"post", std::move(post)},
    };
    std::vector<uint8_t> sfnt;
    beU32(sfnt, 0x00010000u);
    beU16(sfnt, static_cast<uint16_t>(tables.size()));
    beU16(sfnt, 128); beU16(sfnt, 3); beU16(sfnt, 32);
    const size_t dir_off = sfnt.size();
    sfnt.resize(dir_off + tables.size() * 16u, 0);
    for (size_t i = 0; i < tables.size(); ++i) {
        const uint32_t toff = static_cast<uint32_t>(sfnt.size());
        const uint32_t tlen = static_cast<uint32_t>(tables[i].data.size());
        sfnt.insert(sfnt.end(), tables[i].data.begin(), tables[i].data.end());
        while ((sfnt.size() & 3u) != 0u) sfnt.push_back(0);
        const size_t rec = dir_off + i * 16u;
        sfnt[rec + 0] = static_cast<uint8_t>(tables[i].tag[0]);
        sfnt[rec + 1] = static_cast<uint8_t>(tables[i].tag[1]);
        sfnt[rec + 2] = static_cast<uint8_t>(tables[i].tag[2]);
        sfnt[rec + 3] = static_cast<uint8_t>(tables[i].tag[3]);
        patchU32(sfnt, rec + 8, toff);
        patchU32(sfnt, rec + 12, tlen);
    }
    return sfnt;
}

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

    // 5. Synthetic COLRv1 paint-tree rasterization test (solid, linear, radial, sweep gradients).
    {
        const std::vector<uint8_t> ttf = buildSyntheticColrV1Ttf();
        const std::string vkey = "mem://synthetic_colrv1.ttf";
        CHECK(text_system.registry().registerMemoryBlob(vkey, ttf.data(), ttf.size()) == 1,
              "Failed to register synthetic COLRv1 TTF");
        auto colr_face = text_system.registry().getOrLoadFace(vkey, 0);
        CHECK(colr_face != nullptr, "Failed to load synthetic COLRv1 face");
        if (colr_face) {
            CHECK(colr_face->metrics().has_color_paint, "Expected has_color_paint == true");
            CHECK(!colr_face->metrics().has_color_layers, "Synthetic font must have no COLRv0 layers");
            CHECK(!colr_face->metrics().has_color_png, "Synthetic font must have no CBDT PNGs");

            const FontHandle ch = text_system.registerFace(colr_face);
            auto checkTile = [&](uint32_t gid, const char* label, bool expect_gradient) {
                const EmojiAtlasKey k{ch, gid, 64};
                EmojiAtlasEntry e{};
                CHECK(emoji_atlas.getOrInsertColrV1(k, colr_face->hbFont(), gid, 64, 0xFFFFFFFFu, 0, e),
                      "COLRv1 rasterize failed for %s (gid=%u)", label, gid);
                CHECK(e.valid && e.width > 10 && e.height > 10, "Invalid COLRv1 tile for %s", label);
                std::vector<uint8_t> rows;
                CHECK(emoji_atlas.copyRows(e.y, e.y + e.height, rows), "copyRows failed for %s", label);
                const size_t stride = static_cast<size_t>(emoji_atlas.getStats().width) * 4u;
                const uint32_t cx = e.x + e.width / 2;
                const uint32_t cy = e.y + e.height / 2;
                const uint32_t lx = e.x + e.width / 5;
                const uint32_t rx = e.x + (e.width * 4) / 5;
                const uint32_t ty = e.y + e.height / 5;
                auto px = [&](uint32_t x, uint32_t y, int c) -> uint8_t {
                    return rows[static_cast<size_t>(y - e.y) * stride + static_cast<size_t>(x) * 4u + c];
                };
                CHECK(px(cx, cy, 3) == 255, "%s center alpha must be opaque (got %u)", label, px(cx, cy, 3));
                if (!expect_gradient) {
                    CHECK(px(cx, cy, 0) > 250 && px(cx, cy, 2) < 5, "%s must be solid red", label);
                } else {
                    const int diff_lr = std::abs(int(px(lx, cy, 0)) - int(px(rx, cy, 0))) +
                                        std::abs(int(px(lx, cy, 1)) - int(px(rx, cy, 1))) +
                                        std::abs(int(px(lx, cy, 2)) - int(px(rx, cy, 2)));
                    const int diff_ce = std::abs(int(px(cx, cy, 0)) - int(px(lx, ty, 0))) +
                                        std::abs(int(px(cx, cy, 1)) - int(px(lx, ty, 1))) +
                                        std::abs(int(px(cx, cy, 2)) - int(px(lx, ty, 2)));
                    CHECK(diff_lr > 50 || diff_ce > 50,
                          "%s expected gradient variation (diff_lr=%d diff_ce=%d)", label, diff_lr, diff_ce);
                }
                std::printf("  [COLRv1] %s: %ux%u center=(%u,%u,%u,%u) left=(%u,%u,%u,%u) right=(%u,%u,%u,%u)\n",
                            label, e.width, e.height,
                            px(cx, cy, 0), px(cx, cy, 1), px(cx, cy, 2), px(cx, cy, 3),
                            px(lx, cy, 0), px(lx, cy, 1), px(lx, cy, 2), px(lx, cy, 3),
                            px(rx, cy, 0), px(rx, cy, 1), px(rx, cy, 2), px(rx, cy, 3));
            };
            checkTile(1, "solid", false);
            checkTile(2, "linear_grad", true);
            checkTile(3, "radial_grad", true);
            checkTile(4, "sweep_grad", true);
        }
    }

    // 6. End-to-end RTL Arabic multi-line wrapping with HarfBuzz shaping + logical-order line break.
    {
        const ResolvedFont arab_rf = resolver.findFallbackForCodepoint(0x0645u, "Arial, sans-serif", 400, false);
        if (arab_rf.valid()) {
            const FontHandle ah = text_system.registerFontFile(arab_rf.path, arab_rf.face_index);
            CHECK(ah != dong::render::kInvalidFontHandle, "Failed to register Arabic font");
            ParagraphStyle rstyle;
            rstyle.base_font_size_px = 20.0f;
            rstyle.line_height = 1.3f;
            rstyle.direction = dong::render::TextDirectionMode::Auto;

            // "مرحبا بالعالم الجميل اليوم" (4 Arabic words)
            InlineSpanInput rsp;
            rsp.style_run_id = 1;
            rsp.font_handle = ah;
            rsp.font_size = 20.0f;
            rsp.color_rgba8 = 0xFFFFFFFFu;
            rsp.utf8_text = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 \xD8\xA8\xD8\xA7\xD9\x84\xD8\xB9\xD8\xA7\xD9\x84\xD9\x85 \xD8\xA7\xD9\x84\xD8\xAC\xD9\x85\xD9\x8A\xD9\x84 \xD8\xA7\xD9\x84\xD9\x8A\xD9\x88\xD9\x85";

            const uint64_t rhash = hashParagraphInput(rstyle, &rsp, 1);
            const IntrinsicWidths riw = layout_cache.measureIntrinsic(
                rhash, rstyle, &rsp, 1, SlugTextSystemV2::textShaperCallback, &text_system);
            const ParagraphLayout* rl = layout_cache.getOrLayout(
                rhash, riw.max_content_width * 0.58f, rstyle, &rsp, 1,
                SlugTextSystemV2::textShaperCallback, &text_system);
            CHECK(rl && rl->base_bidi_level == 1u && rl->lines.size() >= 2,
                  "Expected multi-line RTL Arabic paragraph (lines=%zu base_lv=%u)",
                  rl ? rl->lines.size() : 0, rl ? rl->base_bidi_level : 99u);
            if (rl && rl->lines.size() >= 2) {
                // Verify start of sentence (low byte clusters) is on line 0, continuation (high clusters) on line 1!
                uint32_t min_c0 = 9999u, max_c0 = 0u, min_c1 = 9999u;
                for (uint32_t ri = 0; ri < rl->lines[0].run_count; ++ri) {
                    const auto& run = rl->positioned_runs[rl->lines[0].run_offset + ri];
                    for (uint32_t gi = 0; gi < run.glyph_count; ++gi) {
                        const uint32_t cl = rl->positioned_glyphs[run.glyph_offset + gi].cluster;
                        if (cl < min_c0) min_c0 = cl;
                        if (cl > max_c0) max_c0 = cl;
                    }
                }
                for (uint32_t ri = 0; ri < rl->lines[1].run_count; ++ri) {
                    const auto& run = rl->positioned_runs[rl->lines[1].run_offset + ri];
                    for (uint32_t gi = 0; gi < run.glyph_count; ++gi) {
                        const uint32_t cl = rl->positioned_glyphs[run.glyph_offset + gi].cluster;
                        if (cl < min_c1) min_c1 = cl;
                    }
                }
                CHECK(min_c0 == 0u && max_c0 < min_c1,
                      "Arabic line 0 must hold sentence start (c0=[%u..%u], c1_min=%u)",
                      min_c0, max_c0, min_c1);
                std::printf("  [ArabicRTL] lines=%zu line0_clusters=[%u..%u] line1_min=%u\n",
                            rl->lines.size(), min_c0, max_c0, min_c1);
            }
        }
    }

    // 7. Variable font distinct Slug cache entries per CSS font-weight.
    {
        std::error_code ec;
        if (std::filesystem::exists("C:/Windows/Fonts/SegUIVar.ttf", ec) && !ec) {
            const FontHandle vh = text_system.registerFontFile("C:/Windows/Fonts/SegUIVar.ttf", 0);
            if (vh != dong::render::kInvalidFontHandle) {
                ParagraphStyle vstyle;
                vstyle.base_font_size_px = 24.0f;
                InlineSpanInput vspans[2];
                vspans[0].style_run_id = 1;
                vspans[0].font_handle = vh;
                vspans[0].font_size = 24.0f;
                vspans[0].font_weight = 300;
                vspans[0].utf8_text = "A";
                vspans[1].style_run_id = 2;
                vspans[1].font_handle = vh;
                vspans[1].font_size = 24.0f;
                vspans[1].font_weight = 800;
                vspans[1].utf8_text = "A";
                const uint64_t vhash = hashParagraphInput(vstyle, vspans, 2);
                const ParagraphLayout* vl = layout_cache.getOrLayout(
                    vhash, 200.0f, vstyle, vspans, 2,
                    SlugTextSystemV2::textShaperCallback, &text_system);
                std::vector<DongSlugGlyphInstanceV2> vinst;
                const SlugEmitStats ves = text_system.emitGlyphInstances(
                    *vl, 0.0f, 0.0f, DONG_NO_CLIP_INDEX, vinst, nullptr, false);
                CHECK(ves.cache_inserts >= 2,
                      "Variable font wght=300 and wght=800 must insert distinct Slug cache entries (got %u)",
                      ves.cache_inserts);
                std::printf("  [VarSlug] inserts=%u instances=%zu\n", ves.cache_inserts, vinst.size());
            }
        }
    }

    if (g_failures == 0) {
        std::printf("PASS: test_v2_text_stack (0 failures)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_v2_text_stack (%d failures)\n", g_failures);
    return 1;
}
