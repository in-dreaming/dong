#include "../include/dong_dom_abi.h"
#include "../include/dong_script_v2.h"
#include "../include/dong_view_v2.h"
#include "../src/dom/atom_table.hpp"
#include "../src/dom/css/style_v2.hpp"
#include "../src/dom/dom_arena.hpp"
#include "../src/dom/html/mini_html_parser.hpp"
#include "../src/dom/html/mini_html_sink.hpp"
#include "../src/render/font_face_registry.hpp"
#include "../src/render/font_resolver_v2.hpp"
#include "../src/render/stb_image_impl.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* expr, int line, const char* msg = nullptr) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        if (msg) {
            std::fprintf(stderr, "[FAIL] line %d: %s (%s)\n", line, expr, msg);
        } else {
            std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        }
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_MSG(cond, msg) check((cond), #cond, __LINE__, (msg))

// Deterministic SplitMix64 PRNG.
struct Rng {
    uint64_t state = 0xD0A9F0221337BEEFULL;

    uint64_t nextU64() noexcept {
        uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    uint32_t range(uint32_t n) noexcept {
        return n ? static_cast<uint32_t>(nextU64() % n) : 0u;
    }

    void fillBytes(std::vector<uint8_t>& buf) noexcept {
        for (uint8_t& b : buf) {
            b = static_cast<uint8_t>(nextU64() & 0xFFu);
        }
    }
};

void putBe16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
    if (off + 2u > b.size()) return;
    b[off + 0] = static_cast<uint8_t>(v >> 8);
    b[off + 1] = static_cast<uint8_t>(v & 0xFFu);
}

void putBe32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    if (off + 4u > b.size()) return;
    b[off + 0] = static_cast<uint8_t>(v >> 24);
    b[off + 1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    b[off + 2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    b[off + 3] = static_cast<uint8_t>(v & 0xFFu);
}

// ============================================================================
// 1. MiniHtmlParser adversarial fuzzing
// ============================================================================
void fuzzMiniHtmlParser(Rng& rng) {
    std::printf("  [1] Fuzzing MiniHtmlParser (depth>512, entities, null bytes, invalid UTF-8)...\n");
    auto parseOne = [](std::string_view html) {
        dong::dom::DOMArena arena;
        dong::dom::MiniHtmlToArenaSink sink(arena);
        dong::dom::MiniHtmlParser parser;
        const auto res = parser.parse(html, sink);
        return res.ok;
    };

    // Deep nesting (> 512) for divs and tables.
    std::string deep_div;
    deep_div.reserve(10000);
    for (int i = 0; i < 1200; ++i) deep_div += "<div>";
    deep_div += "deep";
    for (int i = 0; i < 1200; ++i) deep_div += "</div>";
    CHECK(parseOne(deep_div));

    std::string deep_tbl;
    for (int i = 0; i < 700; ++i) deep_tbl += "<table><tr><td>";
    deep_tbl += "cell";
    CHECK(parseOne(deep_tbl));

    // Entities, nulls, unclosed rawtext/comments, invalid UTF-8.
    const std::string crafted[] = {
        "<!doctype html><html><script>var x = '<div';",
        "<!doctype html><html><style>body{color:red",
        "<!-- unclosed comment ---->",
        "<a href=\"x&amp;&;&#;&#x;&#xFFFFFFFFFFFFFFFF;&#0;&#xD800;&#99999999;&notanentity;\"><b></a></b>",
        std::string("<d\0v id=\"a\0b\">te\0st<!--\0--></d\0v>", 34),
        std::string("\xFF\xFE\xC0\xAF\xE0\x80\x80\xF8\x88\x80\x80\x80<div>\xED\xA0\x80</div>", 27),
        "<select><option><optgroup><table><caption><colgroup><col><tr><td>",
        "<<<>>><<///>>><<<<",
    };
    for (const std::string& s : crafted) {
        CHECK(parseOne(s));
    }

    static const char* kTokens[] = {
        "<div>", "</div>", "<span>", "</span>", "<table>", "<tr>", "<td>", "<style>", "</style>",
        "<script>", "</script>", "<!--", "-->", "&#x10FFFF;", "&#xFFFFFF;", "&#-1;", "&amp",
        " id='a'", " class=\"b\"", " />", "<", ">", "\xFF", "\xC0", "\0", "txt",
    };
    constexpr uint32_t kNumTok = static_cast<uint32_t>(sizeof(kTokens) / sizeof(kTokens[0]));
    for (int iter = 0; iter < 400; ++iter) {
        std::string buf;
        const uint32_t pieces = 4u + rng.range(48u);
        for (uint32_t p = 0; p < pieces; ++p) {
            const char* tok = kTokens[rng.range(kNumTok)];
            if (tok[0] == '\0') buf.push_back('\0');
            else buf.append(tok);
        }
        (void)parseOne(buf);
    }
}

// ============================================================================
// 2. StyleSheetV2 adversarial fuzzing
// ============================================================================
void fuzzStyleSheetV2(Rng& rng) {
    std::printf("  [2] Fuzzing StyleSheetV2 (cyclic var, calc bomb, malformed selectors/at-rules)...\n");
    dong::dom::DOMArena arena;
    dong::dom::AtomTable& atoms = arena.atoms();
    const DongNodeHandle root = arena.createElement(static_cast<DongAtomId>(dong::dom::BuiltinAtom::Div));
    const DongNodeHandle child = arena.createElement(static_cast<DongAtomId>(dong::dom::BuiltinAtom::Span));
    (void)arena.setAttr(child, static_cast<DongAtomId>(dong::dom::BuiltinAtom::Id), "target");
    (void)arena.appendChild(root, child);

    auto runCss = [&](std::string_view css) {
        dong::dom::StyleSheetV2 sheet;
        sheet.parse(css, atoms);
        dong::dom::ComputedStyleCore st{};
        sheet.computeCascade(arena, child, {}, atoms, st);
    };

    // Cyclic custom properties & exponential expansion bomb.
    runCss(":root{--a:var(--b);--b:var(--a);--self:var(--self,var(--self));}"
           "#target{width:var(--a,10px);color:var(--self,#f00);background:var(--b);}");
    std::string var_bomb = ":root{--v0:1px;";
    for (int i = 1; i <= 24; ++i) {
        var_bomb += "--v" + std::to_string(i) + ":var(--v" + std::to_string(i - 1) + ") var(--v" +
                    std::to_string(i - 1) + ");";
    }
    var_bomb += "} #target{padding:var(--v24);width:var(--v20);}";
    runCss(var_bomb);

    // Deeply nested calc() and malformed math.
    std::string deep_calc = "#target{width:";
    for (int i = 0; i < 200; ++i) deep_calc += "calc(";
    deep_calc += "1px";
    for (int i = 0; i < 200; ++i) deep_calc += "+1px)";
    deep_calc += ";height:calc(10px / 0);margin:calc(1e38px * 1e38);padding:calc((((1px;}";
    runCss(deep_calc);

    // Deeply nested :not()/:is() and malformed selectors/at-rules.
    std::string deep_not;
    for (int i = 0; i < 80; ++i) deep_not += ":not(";
    deep_not += "div";
    for (int i = 0; i < 80; ++i) deep_not += ")";
    deep_not += "{color:#fff;}";
    runCss(deep_not);

    const std::string crafted[] = {
        ":is(,,,){color:red;} div >>> [attr=\"unclosed{width:1px;}",
        "#target:nth-child(999999999999999999n+-999999999){display:none;}",
        "@media ((({#target{opacity:0.5;}} @media not all and (min-width:calc(1px)){",
        "@keyframes { from { transform: matrix(nan, inf, -inf, 0, 0, 0); } }",
        "#target{background:linear-gradient(,,,);border-image:url(\"unclosed;filter:blur(999999999px);}",
        "@font-face{src:url(data:font/ttf;base64,!!!!);font-family:\"unclosed}",
        std::string("#target{content:\"a\0b\";}", 23),
    };
    for (const std::string& css : crafted) runCss(css);

    static const char* kCssToks[] = {
        "#target", "div", ":not(", ":is(", ":where(", ":nth-child(2n+1)", "var(--a,", "calc(",
        "linear-gradient(", "conic-gradient(", "border-image:", "transform:", "filter:blur(",
        "@media (", "@keyframes k{", "{", "}", "(", ")", ":", ";", ",", "\"", "/*", "*/", "99999px",
        "100%", "-1em", "red", "url(", "!important", "\0",
    };
    constexpr uint32_t kNumTok = static_cast<uint32_t>(sizeof(kCssToks) / sizeof(kCssToks[0]));
    for (int iter = 0; iter < 400; ++iter) {
        std::string css;
        const uint32_t pieces = 4u + rng.range(40u);
        for (uint32_t p = 0; p < pieces; ++p) {
            const char* tok = kCssToks[rng.range(kNumTok)];
            if (tok[0] == '\0') css.push_back('\0');
            else css.append(tok);
        }
        runCss(css);
    }
    CHECK(true);
}

// ============================================================================
// 3. FontResolverV2 adversarial OpenType fuzzing
// ============================================================================
void fuzzFontResolverV2(Rng& rng) {
    std::printf("  [3] Fuzzing FontResolverV2 (corrupt/truncated sfnt/cmap/head/fvar)...\n");
    dong::render::FontFaceRegistry registry;
    dong::render::FontResolverV2 resolver(registry);

    auto feed = [&](const std::vector<uint8_t>& buf) {
        (void)resolver.addCustomFontMemory("FuzzFont", buf.data(), buf.size(), 400u, false);
    };

    // Corrupt SFNT headers: absurd numTables, bad offsets, corrupt cmap/head/fvar/OS2/name.
    const uint32_t magics[] = {0x00010000u, 0x4F54544Fu /*OTTO*/, 0x74746366u /*ttcf*/};
    for (uint32_t m : magics) {
        std::vector<uint8_t> buf(64, 0u);
        putBe32(buf, 0, m);
        putBe16(buf, 4, 0xFFFFu); // huge numTables
        feed(buf);

        std::vector<uint8_t> tiny(12, 0u);
        putBe32(tiny, 0, m);
        putBe16(tiny, 4, 10u);
        feed(tiny);
    }

    // Crafted table directory with corrupt head/cmap/fvar/name/OS/2.
    {
        std::vector<uint8_t> otf(256, 0u);
        putBe32(otf, 0, 0x00010000u);
        putBe16(otf, 4, 5u);
        const uint32_t tags[5] = {0x68656164u, 0x636D6170u, 0x66766172u, 0x6E616D65u, 0x4F532F32u};
        for (size_t i = 0; i < 5u; ++i) {
            const size_t rec = 12u + i * 16u;
            putBe32(otf, rec + 0, tags[i]);
            putBe32(otf, rec + 8, 100u + static_cast<uint32_t>(i) * 20u);
            putBe32(otf, rec + 12, 128u); // deliberately overlapping / past end
        }
        // Corrupt cmap format 4 with huge segCountX2 at offset 120.
        putBe16(otf, 120, 0u);
        putBe16(otf, 122, 1u);
        putBe16(otf, 128, 12u); // subtable offset
        putBe16(otf, 132, 4u);  // format 4
        putBe16(otf, 138, 0xFFFEu); // absurd segCountX2
        // Corrupt fvar header at offset 140.
        putBe16(otf, 140, 1u);
        putBe16(otf, 144, 0xFFFFu); // axesArrayOffset
        putBe16(otf, 148, 0xFFFFu); // axisCount
        putBe16(otf, 150, 0u);      // axisSize=0
        feed(otf);
    }

    for (int i = 0; i < 200; ++i) {
        const size_t sz = 1u + rng.range(512u);
        std::vector<uint8_t> buf(sz);
        rng.fillBytes(buf);
        if (sz >= 4u) putBe32(buf, 0, magics[rng.range(3u)]);
        feed(buf);
    }

    (void)resolver.resolve("FuzzFont, sans-serif", 700u, true, false);
    (void)resolver.findFallbackForCodepoint(0x0041u, "FuzzFont", 400u, false, false);
    CHECK(true);
}

// ============================================================================
// 4. stb_image_impl adversarial image header fuzzing
// ============================================================================
void fuzzStbImage(Rng& rng) {
    std::printf("  [4] Fuzzing stb_image_impl (corrupt PNG/JPEG/BMP/GIF, absurd dims)...\n");
    auto feed = [](const std::vector<uint8_t>& buf) {
        int w = 0, h = 0, ch = 0;
        (void)dong::render::stbiInfoFromMemory(buf.data(), buf.size(), &w, &h, &ch);
        uint8_t* px = dong::render::stbiLoadFromMemory(buf.data(), buf.size(), &w, &h, &ch, 4);
        if (px) dong::render::stbiImageFree(px);
    };

    // Corrupt PNG with absurd dimensions (0x7FFFFFFF x 0x7FFFFFFF).
    {
        std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n',
                                    0, 0, 0, 13, 'I', 'H', 'D', 'R',
                                    0x7F, 0xFF, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF, 0xFF,
                                    8, 6, 0, 0, 0, 0, 0, 0, 0};
        feed(png);
    }
    // Corrupt BMP with INT32_MIN height and absurd width.
    {
        std::vector<uint8_t> bmp(54, 0u);
        bmp[0] = 'B';
        bmp[1] = 'M';
        bmp[10] = 54u;
        bmp[14] = 40u;
        bmp[18] = 0xFF; bmp[19] = 0xFF; bmp[20] = 0x00; bmp[21] = 0x00;
        bmp[22] = 0x00; bmp[23] = 0x00; bmp[24] = 0x00; bmp[25] = 0x80; // INT32_MIN
        bmp[26] = 1u;
        bmp[28] = 32u;
        feed(bmp);
    }
    // Corrupt JPEG with SOF0 huge dimensions.
    {
        std::vector<uint8_t> jpg = {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x11, 0x08,
                                    0xFF, 0xFF, 0xFF, 0xFF, 0x03, 0x01, 0x11, 0x00,
                                    0x02, 0x11, 0x00, 0x03, 0x11, 0x00, 0xFF, 0xD9};
        feed(jpg);
    }
    // Corrupt GIF with absurd logical screen dimensions.
    {
        std::vector<uint8_t> gif = {'G', 'I', 'F', '8', '9', 'a', 0xFF, 0xFF, 0xFF, 0xFF, 0xF7, 0, 0};
        feed(gif);
    }

    const uint8_t sigs[4][4] = {
        {0x89, 'P', 'N', 'G'},
        {0xFF, 0xD8, 0xFF, 0xE0},
        {'B', 'M', 0x36, 0x00},
        {'G', 'I', 'F', '8'},
    };
    for (int i = 0; i < 300; ++i) {
        const size_t sz = 1u + rng.range(256u);
        std::vector<uint8_t> buf(sz);
        rng.fillBytes(buf);
        if (sz >= 4u) std::memcpy(buf.data(), sigs[rng.range(4u)], 4u);
        feed(buf);
    }
    CHECK(true);
}

// ============================================================================
// 5. TsfgScriptEngineV2 public C ABI bytecode/.tpak fuzzing
// ============================================================================
void fuzzTsfgScriptEngine(Rng& rng) {
    std::printf("  [5] Fuzzing DongScriptEngineV2 (truncated/tampered .tbc & .tpak)...\n");
    DongView* view = dong_view_v2_create(128, 128);
    CHECK(view != nullptr);
    DongScriptEngineV2* eng = dong_script_v2_create(view, "fuzz");
    if (!eng) {
        // When built with -Dtsfg=false, stub returns NULL cleanly.
        std::printf("      (tsfg disabled in build; stub returned NULL cleanly)\n");
        dong_view_v2_destroy(view);
        return;
    }

    auto tryBadBytecode = [&](const char* name, const std::vector<uint8_t>& bytes) {
        const DongResult r = dong_script_v2_load_bytecode(
            eng, name, bytes.empty() ? nullptr : bytes.data(), bytes.size());
        CHECK(r != DONG_RESULT_OK);
        char err_buf[256]{};
        size_t err_len = 0u;
        (void)dong_script_v2_get_last_error(eng, err_buf, sizeof(err_buf), &err_len);
        dong_script_v2_clear_last_error(eng);
        size_t cleared_len = 99u;
        (void)dong_script_v2_get_last_error(eng, err_buf, sizeof(err_buf), &cleared_len);
        CHECK(cleared_len == 0u);
    };

    tryBadBytecode("empty", {});
    tryBadBytecode("short_magic", {'T', 'B', 'C'});
    tryBadBytecode("tbc_hdr_absurd",
                   {'T', 'B', 'C', '1', 0xFF, 0xFF, 0xFF, 0xFF,
                    0xFF, 0xFF, 0xFF, 0xFF, 0xDE, 0xAD, 0xBE, 0xEF});
    tryBadBytecode("tsfg_magic_bad_len",
                   {'T', 'S', 'F', 'G', 0x01, 0x00, 0x00, 0x00,
                    0xFF, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF, 0xFF, 0x7F});

    for (int i = 0; i < 150; ++i) {
        const size_t sz = rng.range(192u);
        std::vector<uint8_t> buf(sz);
        rng.fillBytes(buf);
        if (sz >= 4u && (i % 3 == 0)) {
            buf[0] = 'T'; buf[1] = 'B'; buf[2] = 'C'; buf[3] = static_cast<uint8_t>(i & 0xFF);
        }
        tryBadBytecode("fuzz_mod", buf);
        if (i % 5 == 0) {
            const DongResult hr = dong_script_v2_hot_reload_bytecode(
                eng, "fuzz_mod", buf.empty() ? nullptr : buf.data(), buf.size());
            if (hr == DONG_RESULT_OK) {
                CHECK(dong_script_v2_has_pending_hot_reload(eng) == DONG_TRUE);
                DongTsfgHotReloadStatsV2 stats{};
                const DongResult cr = dong_script_v2_commit_pending_hot_reload(eng, &stats);
                CHECK(cr != DONG_RESULT_OK || stats.failed_modules > 0u);
                CHECK(stats.committed_modules == 0u);
            }
            dong_script_v2_clear_last_error(eng);
        }
        if (i % 10 == 0) {
            uint64_t epoch = 0u;
            const DongResult mr = dong_script_v2_mount_tpak(
                eng, buf.empty() ? nullptr : buf.data(), buf.size(), &epoch);
            CHECK(mr != DONG_RESULT_OK);
            dong_script_v2_clear_last_error(eng);
        }
    }

    dong_script_v2_destroy(eng);
    dong_view_v2_destroy(view);
}

} // namespace

int main() {
    std::printf("Running test_fuzz_resilience_v2...\n");
    const auto t0 = std::chrono::steady_clock::now();
    Rng rng{};

    fuzzMiniHtmlParser(rng);
    fuzzStyleSheetV2(rng);
    fuzzFontResolverV2(rng);
    fuzzStbImage(rng);
    fuzzTsfgScriptEngine(rng);

    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    std::printf("  Elapsed: %lld ms\n", static_cast<long long>(elapsed_ms));
    CHECK_MSG(elapsed_ms < 5000, "fuzz suite must complete in < 5 seconds");

    if (g_failures == 0) {
        std::printf("PASS: test_fuzz_resilience_v2 (%d checks, 0 failures, %lld ms)\n",
                    g_checks, static_cast<long long>(elapsed_ms));
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_fuzz_resilience_v2 (%d/%d failures)\n", g_failures, g_checks);
    return 1;
}
