#include "../src/render/text_layout_core_v2.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace dong::render;

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* expr, int line, const std::string& detail = {}) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s", line, expr);
        if (!detail.empty()) std::fprintf(stderr, " | %s", detail.c_str());
        std::fprintf(stderr, "\n");
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)
#define CHECK_NEAR(a, b, eps)                                                               \
    do {                                                                                    \
        float _a = (a);                                                                     \
        float _b = (b);                                                                     \
        bool _ok = std::fabs(_a - _b) <= (eps);                                             \
        check(_ok, #a " ~= " #b, __LINE__,                                                  \
              "actual=" + std::to_string(_a) + " expected=" + std::to_string(_b));          \
    } while (0)

struct MockShaperState {
    size_t call_count = 0;
    bool missing_unicode_ellipsis = false;
    bool use_design_units = false;
    FontHandle cjk_fallback_font = 0;
    std::vector<std::string> seen_slices;
};

uint32_t decodeOneUtf8(std::string_view s, size_t& pos) {
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 < 0x80) { ++pos; return b0; }
    if ((b0 & 0xE0) == 0xC0 && pos + 1 < s.size()) {
        uint32_t cp = ((uint32_t)(b0 & 0x1F) << 6) | (uint8_t(s[pos + 1]) & 0x3F);
        pos += 2;
        return cp;
    }
    if ((b0 & 0xF0) == 0xE0 && pos + 2 < s.size()) {
        uint32_t cp = ((uint32_t)(b0 & 0x0F) << 12) | ((uint8_t(s[pos + 1]) & 0x3F) << 6) |
                      (uint8_t(s[pos + 2]) & 0x3F);
        pos += 3;
        return cp;
    }
    if ((b0 & 0xF8) == 0xF0 && pos + 3 < s.size()) {
        uint32_t cp = ((uint32_t)(b0 & 0x07) << 18) | ((uint8_t(s[pos + 1]) & 0x3F) << 12) |
                      ((uint8_t(s[pos + 2]) & 0x3F) << 6) | (uint8_t(s[pos + 3]) & 0x3F);
        pos += 4;
        return cp;
    }
    ++pos;
    return 0xFFFDu;
}

// Deterministic monospace-like mock shaper:
// - ASCII space: 0.25 * font_size (or 250 / 1000 upem)
// - ASCII non-space: 0.5 * font_size (or 500 / 1000 upem)
// - CJK / fullwidth / ellipsis: 1.0 * font_size (or 1000 / 1000 upem)
bool mockShape(void* user_data,
               std::string_view utf8_slice,
               const FontRequestParams& params,
               std::vector<ShapedGlyphV2>& out_glyphs) {
    auto* st = static_cast<MockShaperState*>(user_data);
    ++st->call_count;
    st->seen_slices.emplace_back(utf8_slice);

    size_t pos = 0;
    while (pos < utf8_slice.size()) {
        const uint32_t cluster = static_cast<uint32_t>(pos);
        const uint32_t cp = decodeOneUtf8(utf8_slice, pos);

        ShapedGlyphV2 g;
        g.cluster = cluster;
        g.glyph_id = (st->missing_unicode_ellipsis && cp == 0x2026u) ? 0u : cp;
        const bool is_wide = (cp >= 0x2E80u);
        g.font_handle = (is_wide && st->cjk_fallback_font != 0)
            ? st->cjk_fallback_font
            : params.font_handle;

        const float adv_em = (cp == ' ') ? 0.25f : (is_wide ? 1.0f : 0.5f);
        if (st->use_design_units) {
            g.units_per_em = 1000;
            g.x_advance = adv_em * 1000.0f;
            g.x_offset = (cp == 'y') ? 50.0f : 0.0f;
            g.y_offset = (cp == 'y') ? -100.0f : 0.0f;
            g.ascender = 800.0f;
            g.descender = -200.0f;
            g.line_gap = 0.0f;
        } else {
            g.units_per_em = 0;
            g.x_advance = adv_em * params.font_size;
            g.ascender = params.font_size * 0.8f;
            g.descender = -params.font_size * 0.2f;
            g.line_gap = 0.0f;
        }
        out_glyphs.push_back(g);
    }
    return true;
}

std::string lineGlyphText(const ParagraphLayout& layout, const ParagraphLine& line) {
    std::string out;
    for (uint32_t ri = 0; ri < line.run_count; ++ri) {
        const auto& run = layout.positioned_runs[line.run_offset + ri];
        for (uint32_t gi = 0; gi < run.glyph_count; ++gi) {
            const uint32_t cp = layout.positioned_glyphs[run.glyph_offset + gi].glyph_id;
            if (cp < 0x80u) out.push_back(static_cast<char>(cp));
            else if (cp == 0x2026u) out.append("...");
            else out.push_back('?');
        }
    }
    return out;
}

std::vector<uint32_t> lineCodepoints(const ParagraphLayout& layout, const ParagraphLine& line) {
    std::vector<uint32_t> cps;
    for (uint32_t ri = 0; ri < line.run_count; ++ri) {
        const auto& run = layout.positioned_runs[line.run_offset + ri];
        for (uint32_t gi = 0; gi < run.glyph_count; ++gi) {
            cps.push_back(layout.positioned_glyphs[run.glyph_offset + gi].glyph_id);
        }
    }
    return cps;
}

void testMultiSpanWrappingAndTransform() {
    MockShaperState st;
    ParagraphStyle style;
    style.base_font_size_px = 16.0f;
    style.line_height = 1.25f; // 20px

    InlineSpanInput spans[2];
    spans[0].style_run_id = 1;
    spans[0].utf8_text = "  hello  ";
    spans[0].font_handle = 1;
    spans[0].color_rgba8 = 0x111111FFu;
    spans[0].font_size = 16.0f;
    spans[0].text_transform = TextTransformMode::Capitalize;

    spans[1].style_run_id = 2;
    spans[1].utf8_text = "  world again";
    spans[1].font_handle = 2;
    spans[1].color_rgba8 = 0xFF0000FFu;
    spans[1].font_size = 20.0f;
    spans[1].text_transform = TextTransformMode::Uppercase;

    PreparedParagraph prep;
    CHECK(prepareParagraph(style, spans, 2, mockShape, &st, prep));
    // Leading spaces trimmed; double space across span boundary collapsed to 1 space.
    // "Hello " (5*8 + 4 = 44) + "WORLD" (5*10 = 50) + " " (5) + "AGAIN" (5*10 = 50) = 149
    CHECK_NEAR(prep.max_content_width, 149.0f, 0.01f);
    // Widest word: "WORLD" = 50, "AGAIN" = 50, "Hello" = 40 -> min = 50.
    CHECK_NEAR(prep.min_content_width, 50.0f, 0.01f);

    ParagraphLayout layout;
    layoutParagraph(prep, 100.0f, layout);
    CHECK(layout.lines.size() == 2);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "Hello WORLD");
    CHECK(lineGlyphText(layout, layout.lines[1]) == "AGAIN");
    // Line 0 has 2 distinct style runs (font 1 black, font 2 red).
    CHECK(layout.lines[0].run_count == 2);
    CHECK(layout.positioned_runs[0].color_rgba8 == 0x111111FFu);
    CHECK(layout.positioned_runs[1].color_rgba8 == 0xFF0000FFu);
    // Same baseline Y for both spans on line 0; line 0 height expanded for 20px font (ascent 16 + descent 4 = 20).
    CHECK_NEAR(layout.positioned_runs[0].baseline_y, layout.positioned_runs[1].baseline_y, 0.01f);
    CHECK(layout.lines[0].height >= 20.0f);
    CHECK_NEAR(layout.lines[1].y, layout.lines[0].height, 0.01f);
}

void testCjkAndWordBreakAndOverflowWrap() {
    MockShaperState st;
    st.cjk_fallback_font = 99;
    ParagraphStyle style;
    style.base_font_size_px = 10.0f;
    style.line_height = 1.0f;

    InlineSpanInput sp;
    sp.font_handle = 1;
    sp.font_size = 10.0f;
    sp.utf8_text = "中文测试。好";

    // Normal CJK: wraps between ideographs, keeps '。' attached to '试' (no-line-start!).
    PreparedParagraph prep;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    ParagraphLayout layout;
    layoutParagraph(prep, 35.0f, layout); // 3 fullwidth chars = 30px
    CHECK(layout.lines.size() == 2);
    auto l0 = lineCodepoints(layout, layout.lines[0]);
    auto l1 = lineCodepoints(layout, layout.lines[1]);
    CHECK(l0.size() == 3); // 中 文 测
    CHECK(l1.size() == 3); // 试 。 好 (proves '。' stayed attached to '试'!)
    // Verify font fallback handle recorded on CJK run.
    CHECK(layout.positioned_runs[0].font_handle == 99);

    // KeepAll prevents CJK breaking.
    style.word_break = WordBreakMode::KeepAll;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 35.0f, layout);
    CHECK(layout.lines.size() == 1);
    CHECK_NEAR(prep.min_content_width, 60.0f, 0.01f);

    // BreakAll breaks Latin words.
    style.word_break = WordBreakMode::BreakAll;
    sp.utf8_text = "ABCDEFGH"; // each char 5px
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 16.0f, layout); // 3 chars per line
    CHECK(layout.lines.size() == 3);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "ABC");
    CHECK(lineGlyphText(layout, layout.lines[1]) == "DEF");
    CHECK(lineGlyphText(layout, layout.lines[2]) == "GH");
    CHECK_NEAR(prep.min_content_width, 5.0f, 0.01f);

    // OverflowWrap::BreakWord keeps min_content at full word, wraps when overflowing empty line.
    style.word_break = WordBreakMode::Normal;
    style.overflow_wrap = OverflowWrapMode::BreakWord;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    CHECK_NEAR(prep.min_content_width, 40.0f, 0.01f);
    layoutParagraph(prep, 16.0f, layout);
    CHECK(layout.lines.size() == 3);

    // OverflowWrap::Anywhere shrinks min_content to 1 cluster.
    style.overflow_wrap = OverflowWrapMode::Anywhere;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    CHECK_NEAR(prep.min_content_width, 5.0f, 0.01f);
}

void testWhiteSpaceModesAndTabs() {
    MockShaperState st;
    ParagraphStyle style;
    style.base_font_size_px = 10.0f;
    style.line_height = 1.0f;
    style.tab_size = 4.0f; // 4 * 2.5px = 10px tab stop

    InlineSpanInput sp;
    sp.font_handle = 1;
    sp.font_size = 10.0f;
    PreparedParagraph prep;
    ParagraphLayout layout;

    // Nowrap: single line even when overflowing.
    style.white_space = WhiteSpaceMode::Nowrap;
    sp.utf8_text = "aa bb\r\ncc";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 15.0f, layout);
    CHECK(layout.lines.size() == 1);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "aa bb cc");

    // Pre: preserves spaces, tabs, newlines; no soft wrap.
    style.white_space = WhiteSpaceMode::Pre;
    sp.utf8_text = "a\tb\n  c\n";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 20.0f, layout);
    CHECK(layout.lines.size() == 3); // "a\tb", "  c", trailing blank line after '\n'
    CHECK(layout.lines[0].run_count == 2);
    CHECK_NEAR(layout.positioned_runs[1].baseline_x, 10.0f, 0.01f); // 'b' snapped to 10px tab stop
    CHECK(lineGlyphText(layout, layout.lines[1]) == "  c");

    // PreWrap: preserves newlines & spaces, wraps long lines.
    style.white_space = WhiteSpaceMode::PreWrap;
    sp.utf8_text = "aa bb cc\ndd";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 26.0f, layout); // "aa bb" = 22.5, "aa bb cc" = 35
    CHECK(layout.lines.size() == 3);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "aa bb");
    CHECK(lineGlyphText(layout, layout.lines[1]) == "cc");
    CHECK(lineGlyphText(layout, layout.lines[2]) == "dd");

    // PreLine: collapses spaces, preserves newlines, wraps.
    style.white_space = WhiteSpaceMode::PreLine;
    sp.utf8_text = "  a   b \n  c  d  ";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 100.0f, layout);
    CHECK(layout.lines.size() == 2);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "a b");
    CHECK(lineGlyphText(layout, layout.lines[1]) == "c d");

    // BreakSpaces: preserves trailing spaces (does NOT hang/trim them) and breaks after every space.
    style.white_space = WhiteSpaceMode::BreakSpaces;
    sp.utf8_text = "aa    "; // 2*5 + 4*2.5 = 20px
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 16.0f, layout); // fits "aa  " (15px), wraps last 2 spaces!
    CHECK(layout.lines.size() == 2);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "aa  ");
    CHECK(lineGlyphText(layout, layout.lines[1]) == "  ");
}

void testAlignmentAndJustify() {
    MockShaperState st;
    ParagraphStyle style;
    style.base_font_size_px = 10.0f;
    style.line_height = 1.0f;

    InlineSpanInput sp;
    sp.font_handle = 1;
    sp.font_size = 10.0f;
    sp.utf8_text = "aa bb cc dd"; // 11 chars: 8*5 + 3*2.5 = 47.5

    PreparedParagraph prep;
    ParagraphLayout layout;

    style.text_align = TextAlignMode::Center;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 100.0f, layout);
    CHECK_NEAR(layout.lines[0].x, (100.0f - 47.5f) * 0.5f, 0.01f);

    style.text_align = TextAlignMode::Right;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 100.0f, layout);
    CHECK_NEAR(layout.lines[0].x, 52.5f, 0.01f);

    // Justify: line 0 ("aa bb" = 22.5 in 30px -> +7.5 on 1 space gap -> width 30),
    // last line ("cc dd" = 22.5) stays left-aligned!
    style.text_align = TextAlignMode::Justify;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 30.0f, layout);
    CHECK(layout.lines.size() == 2);
    CHECK_NEAR(layout.lines[0].width, 30.0f, 0.01f);
    CHECK_NEAR(layout.lines[1].width, 22.5f, 0.01f);
    CHECK_NEAR(layout.lines[1].x, 0.0f, 0.01f);

    // Text-indent applies only to line 0.
    style.text_align = TextAlignMode::Left;
    style.text_indent_px = 10.0f;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 35.0f, layout);
    CHECK_NEAR(layout.lines[0].x, 10.0f, 0.01f);
    CHECK_NEAR(layout.lines[1].x, 0.0f, 0.01f);
}

void testEllipsisAndLineClamp() {
    MockShaperState st;
    ParagraphStyle style;
    style.base_font_size_px = 10.0f;
    style.line_height = 1.0f;
    style.white_space = WhiteSpaceMode::Nowrap;
    style.text_overflow = TextOverflowMode::Ellipsis;
    style.ellipsis_color_rgba8 = 0x888888FFu;

    InlineSpanInput sp;
    sp.font_handle = 1;
    sp.font_size = 10.0f;
    sp.utf8_text = "HelloWorld"; // 50px

    PreparedParagraph prep;
    ParagraphLayout layout;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 35.0f, layout); // U+2026 = 5px (0.5em in mockShape), budget = 30px -> 6 chars ("HelloW") + ellipsis
    CHECK(layout.truncated);
    CHECK(layout.lines.size() == 1);
    CHECK(layout.lines[0].truncated_with_ellipsis);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "HelloW...");
    CHECK(layout.positioned_runs.back().is_ellipsis);
    CHECK(layout.positioned_runs.back().color_rgba8 == 0x888888FFu);

    // Missing U+2026 glyph falls back to "..." (15px -> budget 20px -> 4 chars "Hell").
    st.missing_unicode_ellipsis = true;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 35.0f, layout);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "Hell...");
    st.missing_unicode_ellipsis = false;

    // Multi-line line-clamp = 2.
    style.white_space = WhiteSpaceMode::Normal;
    style.line_clamp = 2;
    sp.utf8_text = "aa bb cc dd ee";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 25.0f, layout);
    CHECK(layout.truncated);
    CHECK(layout.lines.size() == 2);
    CHECK(layout.lines[1].truncated_with_ellipsis);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "aa bb");

    // Exact 2 lines with line_clamp = 2 should NOT truncate.
    sp.utf8_text = "aa bb cc dd";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 25.0f, layout);
    CHECK(!layout.truncated);
    CHECK(layout.lines.size() == 2);
    CHECK(!layout.lines[1].truncated_with_ellipsis);
}

void testAtomicBoxesAndVerticalAlign() {
    MockShaperState st;
    ParagraphStyle style;
    style.base_font_size_px = 16.0f;
    style.line_height = 1.25f; // 20px strut

    InlineSpanInput spans[4];
    spans[0].font_handle = 1;
    spans[0].font_size = 16.0f;
    spans[0].utf8_text = "Hi";

    spans[1].is_atomic_box = true;
    spans[1].box_id = 42;
    spans[1].box_width_px = 32.0f;
    spans[1].box_height_px = 40.0f;
    spans[1].vertical_align = VerticalAlignMode::Top;

    spans[2].is_atomic_box = true;
    spans[2].box_id = 43;
    spans[2].box_width_px = 12.0f;
    spans[2].box_height_px = 10.0f;
    spans[2].vertical_align = VerticalAlignMode::Bottom;

    spans[3].font_handle = 1;
    spans[3].font_size = 16.0f;
    spans[3].utf8_text = "2";
    spans[3].vertical_align = VerticalAlignMode::Super;

    PreparedParagraph prep;
    ParagraphLayout layout;
    CHECK(prepareParagraph(style, spans, 4, mockShape, &st, prep));
    layoutParagraph(prep, 200.0f, layout);
    CHECK(layout.lines.size() == 1);
    CHECK(layout.lines[0].box_count == 2);
    CHECK_NEAR(layout.lines[0].height, 40.0f, 0.01f);
    // Box 42 pinned to top (y == 0), box 43 pinned to bottom (y + height == 40).
    CHECK_NEAR(layout.positioned_boxes[0].y, 0.0f, 0.01f);
    CHECK_NEAR(layout.positioned_boxes[1].y + layout.positioned_boxes[1].height, 40.0f, 0.01f);
    // Super glyph baseline is higher (smaller Y) than normal text baseline.
    CHECK(layout.positioned_runs[1].baseline_y < layout.positioned_runs[0].baseline_y);
}

void testDesignUnitScalingAndSpacing() {
    MockShaperState st;
    st.use_design_units = true;
    ParagraphStyle style;
    style.base_font_size_px = 20.0f;
    style.line_height = 24.0f;
    style.line_height_is_px = true;

    InlineSpanInput sp;
    sp.font_handle = 7;
    sp.font_size = 20.0f;
    sp.letter_spacing_px = 2.0f;
    sp.word_spacing_px = 3.0f;
    sp.utf8_text = "ay b";

    PreparedParagraph prep;
    ParagraphLayout layout;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 200.0f, layout);
    CHECK(layout.lines.size() == 1);
    CHECK_NEAR(layout.lines[0].height, 24.0f, 0.01f);
    // 'a' = 10 + 2 = 12, 'y' = 10 + 2 = 12, ' ' = 5 + 2 + 3 = 10, 'b' = 10 + 2 = 12 -> total 46.
    CHECK_NEAR(layout.lines[0].width, 46.0f, 0.01f);
    // 'y' has x_offset=+50du (+1px), y_offset=-100du (-2px Y-up -> +2px Y-down!).
    const auto& py = layout.positioned_glyphs[1];
    CHECK_NEAR(py.x, 12.0f + 1.0f, 0.01f);
    CHECK_NEAR(py.y, layout.positioned_runs[0].baseline_y + 2.0f, 0.01f);
}

void testCacheShapeOnceInvariant() {
    MockShaperState st;
    ParagraphStyle style;
    style.base_font_size_px = 16.0f;
    InlineSpanInput sp;
    sp.font_handle = 1;
    sp.font_size = 16.0f;
    sp.utf8_text = "One two three four five";

    const uint64_t hash = hashParagraphInput(style, &sp, 1);
    ParagraphLayoutCache cache;

    // 1. Taffy queries min/max intrinsic widths.
    IntrinsicWidths iw = cache.measureIntrinsic(hash, style, &sp, 1, mockShape, &st);
    CHECK(iw.min_content_width > 0.0f && iw.max_content_width > iw.min_content_width);
    CHECK(cache.stats().shaping_passes == 1);
    CHECK(st.call_count == 1);

    // 2. Taffy probes width 120, then finalizes width 80, then repeats 80.005 (quantized hit!).
    const ParagraphLayout* l120 = cache.getOrLayout(hash, 120.0f, style, &sp, 1, mockShape, &st);
    const ParagraphLayout* l80a = cache.getOrLayout(hash, 80.0f, style, &sp, 1, mockShape, &st);
    const ParagraphLayout* l80b = cache.getOrLayout(hash, 80.005f, style, &sp, 1, mockShape, &st);
    CHECK(l120 && l80a && l80a == l80b);
    CHECK(l80a->lines.size() > l120->lines.size());
    CHECK(cache.stats().shaping_passes == 1);
    CHECK(st.call_count == 1);
    CHECK(cache.stats().layout_passes == 2);
    CHECK(cache.stats().layout_cache_hits == 1);

    // 3. Painter read-only lookup: 0 shaping passes, 0 layout passes.
    const ParagraphLayout* painted = cache.findLayout(hash, 80.0f);
    CHECK(painted == l80a);
    CHECK(cache.findLayout(hash, 999.0f) == nullptr);
    CHECK(cache.stats().shaping_passes == 1);
    CHECK(st.call_count == 1);

    // 4. Invalidate dirty paragraph -> next call re-shapes once.
    cache.invalidate(hash);
    CHECK(cache.findLayout(hash, 80.0f) == nullptr);
    const ParagraphLayout* l80c = cache.getOrLayout(hash, 80.0f, style, &sp, 1, mockShape, &st);
    CHECK(l80c != nullptr);
    CHECK(cache.stats().shaping_passes == 2);
    CHECK(st.call_count == 2);

    // Hash changes when text or style changes.
    InlineSpanInput sp2 = sp;
    sp2.utf8_text = "One two three four six";
    CHECK(hashParagraphInput(style, &sp2, 1) != hash);

    // Empty paragraph safety.
    InlineSpanInput empty;
    const uint64_t eh = hashParagraphInput(style, &empty, 1);
    const ParagraphLayout* el = cache.getOrLayout(eh, 100.0f, style, &empty, 1, mockShape, &st);
    CHECK(el && el->lines.empty() && el->content_height == 0.0f);
}

void testBidiMultiLineRtlAndMixed() {
    MockShaperState st;
    ParagraphStyle style;
    style.base_font_size_px = 10.0f;
    style.line_height = 1.0f;
    style.direction = TextDirectionMode::Auto;

    // 1. Multi-line Hebrew RTL sentence:
    // Logical words: "אבג דהו זחט יכל" (each Hebrew char = 5px, space = 2.5px; 2 words + space = 32.5px).
    InlineSpanInput sp;
    sp.font_handle = 1;
    sp.font_size = 10.0f;
    sp.utf8_text = "\xD7\x90\xD7\x91\xD7\x92 \xD7\x93\xD7\x94\xD7\x95 \xD7\x96\xD7\x97\xD7\x98 \xD7\x99\xD7\x9B\xD7\x9C";

    PreparedParagraph prep;
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    CHECK(prep.base_bidi_level == 1u);

    ParagraphLayout layout;
    layoutParagraph(prep, 35.0f, layout);
    CHECK(layout.base_bidi_level == 1u);
    CHECK(layout.lines.size() == 2);
    CHECK(layout.lines[0].base_bidi_level == 1u);
    CHECK(layout.lines[1].base_bidi_level == 1u);

    // Line 1 logical: "אבג דהו" -> visual L-to-R: "והד גבא"
    auto l0 = lineCodepoints(layout, layout.lines[0]);
    std::vector<uint32_t> exp0 = {0x05D5, 0x05D4, 0x05D3, ' ', 0x05D2, 0x05D1, 0x05D0};
    CHECK(l0 == exp0);
    // Line 2 logical: "זחט יכל" -> visual L-to-R: "לכי טחז"
    auto l1 = lineCodepoints(layout, layout.lines[1]);
    std::vector<uint32_t> exp1 = {0x05DC, 0x05DB, 0x05D9, ' ', 0x05D8, 0x05D7, 0x05D6};
    CHECK(l1 == exp1);

    // 2. Mixed English + Hebrew inside LTR paragraph: "Hi שלום end"
    // Visual L-to-R: "Hi םולש end"
    sp.utf8_text = "Hi \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D end";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    CHECK(prep.base_bidi_level == 0u);
    layoutParagraph(prep, 200.0f, layout);
    auto lm = lineCodepoints(layout, layout.lines[0]);
    std::vector<uint32_t> expm = {'H', 'i', ' ', 0x05DD, 0x05D5, 0x05DC, 0x05E9, ' ', 'e', 'n', 'd'};
    CHECK(lm == expm);

    // 3. RTL paragraph with embedded English word and digits: "שלום Hello 123 עולם"
    // Per UAX #9 W7+N1: EN after L resolves to L, so "Hello 123" stays LTR together!
    // Visual L-to-R: "םלוע Hello 123 םולש"
    sp.utf8_text = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D Hello 123 \xD7\xA2\xD7\x95\xD7\x9C\xD7\x9D";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    CHECK(prep.base_bidi_level == 1u);
    layoutParagraph(prep, 300.0f, layout);
    auto lr = lineCodepoints(layout, layout.lines[0]);
    std::vector<uint32_t> expr = {
        0x05DD, 0x05DC, 0x05D5, 0x05E2, ' ',
        'H', 'e', 'l', 'l', 'o', ' ',
        '1', '2', '3', ' ',
        0x05DD, 0x05D5, 0x05DC, 0x05E9
    };
    CHECK(lr == expr);

    // 4. Start/End alignment honors RTL base direction.
    style.text_align = TextAlignMode::Start;
    sp.utf8_text = "\xD7\x90\xD7\x91\xD7\x92"; // 15px in 100px -> right-aligned at x = 85
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 100.0f, layout);
    CHECK_NEAR(layout.lines[0].x, 85.0f, 0.01f);

    // 5. Explicit isolate U+2067 (RLI) ... U+2069 (PDI) inside forced LTR paragraph.
    style.direction = TextDirectionMode::Ltr;
    style.text_align = TextAlignMode::Left;
    sp.utf8_text = "A \xE2\x81\xA7\xD7\x90\xD7\x91\xE2\x81\xA9 B";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 200.0f, layout);
    auto li = lineCodepoints(layout, layout.lines[0]);
    std::vector<uint32_t> expi = {'A', ' ', 0x05D1, 0x05D0, ' ', 'B'};
    CHECK(li == expi);

    // 6. Visual-order (descending-cluster) RTL shaper (matching raw HarfBuzz HB_DIRECTION_RTL
    //    as returned by HostDrawListContextV2::textShaperCallback): shapePiece must normalize
    //    to logical ascending cluster order once so wrapping & L2 reversal do not double-reverse.
    auto visualRtlMockShape = [](void* ud, std::string_view slice, const FontRequestParams& params,
                                 std::vector<ShapedGlyphV2>& out_glyphs) -> bool {
        if (!mockShape(ud, slice, params, out_glyphs)) return false;
        if (params.is_rtl && out_glyphs.size() > 1u) {
            std::vector<ShapedGlyphV2> rev;
            rev.reserve(out_glyphs.size());
            size_t end = out_glyphs.size();
            while (end > 0u) {
                size_t start = end - 1u;
                const uint32_t cl = out_glyphs[start].cluster;
                while (start > 0u && out_glyphs[start - 1u].cluster == cl) --start;
                for (size_t k = start; k < end; ++k) rev.push_back(out_glyphs[k]);
                end = start;
            }
            out_glyphs.swap(rev);
        }
        return true;
    };
    style.direction = TextDirectionMode::Auto;
    sp.utf8_text = "\xD7\x90\xD7\x91\xD7\x92 \xD7\x93\xD7\x94\xD7\x95 \xD7\x96\xD7\x97\xD7\x98 \xD7\x99\xD7\x9B\xD7\x9C";
    CHECK(prepareParagraph(style, &sp, 1, visualRtlMockShape, &st, prep));
    layoutParagraph(prep, 35.0f, layout);
    CHECK(layout.lines.size() == 2);
    CHECK(lineCodepoints(layout, layout.lines[0]) == exp0);
    CHECK(lineCodepoints(layout, layout.lines[1]) == exp1);
}

void testInvisibleCharsSoftHyphenAndCaseAndSea() {
    MockShaperState st;
    ParagraphStyle style;
    style.base_font_size_px = 10.0f;
    style.line_height = 1.0f;

    InlineSpanInput sp;
    sp.font_handle = 1;
    sp.font_size = 10.0f;
    PreparedParagraph prep;
    ParagraphLayout layout;

    // 1. ZWSP (U+200B): breaks cleanly with 0 width and no visible glyph.
    sp.utf8_text = "AAAA\xE2\x80\x8B" "BBBB"; // 20px + 20px
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 25.0f, layout);
    CHECK(layout.lines.size() == 2);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "AAAA");
    CHECK(lineGlyphText(layout, layout.lines[1]) == "BBBB");

    // 2. Word Joiner (U+2060) and BOM (U+FEFF): suppress break opportunities.
    sp.utf8_text = "AA-\xE2\x81\xA0" "BB";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 16.0f, layout);
    CHECK(layout.lines.size() == 1);
    sp.utf8_text = "AA-\xEF\xBB\xBF" "BB";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 16.0f, layout);
    CHECK(layout.lines.size() == 1);

    // 3. Soft hyphen (U+00AD): invisible when unbroken; synthesizes '-' when broken!
    sp.utf8_text = "super\xC2\xAD" "cali";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    // Fits on one line (9 * 5 = 45px <= 100px): NO hyphen emitted!
    layoutParagraph(prep, 100.0f, layout);
    CHECK(layout.lines.size() == 1);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "supercali");
    // Wraps at 32px ("super" = 25px + '-' = 5px = 30px <= 32px): visible '-' synthesized!
    layoutParagraph(prep, 32.0f, layout);
    CHECK(layout.lines.size() == 2);
    CHECK(lineGlyphText(layout, layout.lines[0]) == "super-");
    CHECK(lineGlyphText(layout, layout.lines[1]) == "cali");

    // 4. Full Unicode basic case upper/lower: Latin Extended, Greek, Cyrillic.
    sp.text_transform = TextTransformMode::Uppercase;
    sp.utf8_text = "\xC4\x81\xC5\x82\xC5\xBE \xCE\xB1\xCF\x8E\xCF\x82 \xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82\xD1\x91"; // āłž αώς приветё
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 400.0f, layout);
    auto up = lineCodepoints(layout, layout.lines[0]);
    std::vector<uint32_t> exp_up = {
        0x0100, 0x0141, 0x017D, ' ',
        0x0391, 0x038F, 0x03A3, ' ',
        0x041F, 0x0420, 0x0418, 0x0412, 0x0415, 0x0422, 0x0401
    };
    CHECK(up == exp_up);

    sp.text_transform = TextTransformMode::Lowercase;
    sp.utf8_text = "\xC4\x80\xC5\x81\xC5\xBD \xCE\x91\xCE\x8F \xD0\x9F\xD0\xA0\xD0\x98\xD0\x92\xD0\x95\xD0\xA2\xD0\x81";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    layoutParagraph(prep, 400.0f, layout);
    auto lo = lineCodepoints(layout, layout.lines[0]);
    std::vector<uint32_t> exp_lo = {
        0x0101, 0x0142, 0x017E, ' ',
        0x03B1, 0x03CE, ' ',
        0x043F, 0x0440, 0x0438, 0x0432, 0x0435, 0x0442, 0x0451
    };
    CHECK(lo == exp_lo);

    // 5. Thai cluster line-break opportunities:
    // "กิขุคง" -> U+0E01, U+0E34 (mark!), U+0E02, U+0E38 (mark!), U+0E04, U+0E07
    // Must NEVER split combining mark (U+0E34 / U+0E38) from its base consonant!
    sp.text_transform = TextTransformMode::None;
    sp.utf8_text = "\xE0\xB8\x81\xE0\xB8\xB4\xE0\xB8\x82\xE0\xB8\xB8\xE0\xB8\x84\xE0\xB8\x87";
    CHECK(prepareParagraph(style, &sp, 1, mockShape, &st, prep));
    // Each codepoint is 5px (mockShape); width 16px fits 3 cps -> wraps at syllable boundaries:
    // Line 0: "กิ" (10px), Line 1: "ขุค" (15px), Line 2: "ง" (5px) — NEVER splits combining marks!
    layoutParagraph(prep, 16.0f, layout);
    CHECK(layout.lines.size() == 3);
    auto tl0 = lineCodepoints(layout, layout.lines[0]);
    auto tl1 = lineCodepoints(layout, layout.lines[1]);
    auto tl2 = lineCodepoints(layout, layout.lines[2]);
    CHECK(tl0.size() == 2 && tl0[0] == 0x0E01 && tl0[1] == 0x0E34);
    CHECK(tl1.size() == 3 && tl1[0] == 0x0E02 && tl1[1] == 0x0E38 && tl1[2] == 0x0E04);
    CHECK(tl2.size() == 1 && tl2[0] == 0x0E07);
}

} // namespace

int main() {
    testMultiSpanWrappingAndTransform();
    testCjkAndWordBreakAndOverflowWrap();
    testWhiteSpaceModesAndTabs();
    testAlignmentAndJustify();
    testEllipsisAndLineClamp();
    testAtomicBoxesAndVerticalAlign();
    testDesignUnitScalingAndSpacing();
    testCacheShapeOnceInvariant();
    testBidiMultiLineRtlAndMixed();
    testInvisibleCharsSoftHyphenAndCaseAndSea();

    std::printf("text_layout_core_v2 tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
