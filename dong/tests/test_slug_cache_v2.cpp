#include "../src/render/slug/slug_cache_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>
#include <vector>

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

std::vector<QuadraticBezier> makeUnitSquareGlyph(BBox& out_bbox) {
    out_bbox = BBox{};
    std::vector<QuadraticBezier> q = {
        {{0.10f, 0.05f}, {0.50f, 0.05f}, {0.90f, 0.05f}},
        {{0.90f, 0.05f}, {0.90f, 0.45f}, {0.90f, 0.85f}},
        {{0.90f, 0.85f}, {0.50f, 0.85f}, {0.10f, 0.85f}},
        {{0.10f, 0.85f}, {0.10f, 0.45f}, {0.10f, 0.05f}},
    };
    for (const auto& c : q) {
        BBox cb = computeCurveBBox(c);
        out_bbox.expand(cb.min_x, cb.min_y);
        out_bbox.expand(cb.max_x, cb.max_y);
    }
    return q;
}

void testHalfConversion() {
    CHECK(floatToHalf(0.0f) == 0x0000u, "+0 -> 0x0000");
    CHECK(floatToHalf(-0.0f) == 0x8000u, "-0 -> 0x8000");
    CHECK(halfToFloat(0x0000u) == 0.0f, "0x0000 -> +0");
    CHECK(std::signbit(halfToFloat(0x8000u)), "0x8000 -> -0");

    // Special values
    CHECK(std::isinf(halfToFloat(floatToHalf(100000.0f))), "overflow -> +Inf");
    CHECK(std::isinf(halfToFloat(floatToHalf(-100000.0f))) &&
              std::signbit(halfToFloat(floatToHalf(-100000.0f))), "underflow -> -Inf");
    CHECK(std::isnan(halfToFloat(floatToHalf(std::numeric_limits<float>::quiet_NaN()))), "NaN preserved");
    CHECK(halfToFloat(floatToHalf(1e-6f)) >= 0.0f, "subnormal safe");
    CHECK(floatToHalf(1e-10f) == 0x0000u, "tiny -> +0");

    // Subnormal round-trip (smallest positive FP16 subnormal = 2^-24)
    const float min_sub = std::ldexp(1.0f, -24);
    CHECK(std::fabs(halfToFloat(floatToHalf(min_sub)) - min_sub) < 1e-9f, "min subnormal round-trip");

    // Accuracy < 1e-3 across [0, 1] EM space (actually <= 2^-11 = 4.88e-4).
    float max_err = 0.0f;
    for (int i = 0; i <= 10000; ++i) {
        const float v = static_cast<float>(i) / 10000.0f;
        const float rt = halfToFloat(floatToHalf(v));
        const float err = std::fabs(rt - v);
        if (err > max_err) max_err = err;
    }
    CHECK(max_err < 1e-3f, "FP16 error in [0,1] EM space < 1e-3");
    std::printf("  FP16 max error in [0,1]: %.6f\n", max_err);
}

void testRoundTripAndShaderDecoding() {
    SlugCacheConfig cfg{};
    cfg.curve_width = 4096;
    cfg.curve_max_rows = 4;
    cfg.curve_block_rows = 2;
    cfg.band_width = 4096;
    cfg.band_max_rows = 4;
    cfg.band_block_rows = 2;
    SlugCacheV2 cache(cfg);

    BBox bbox;
    auto curves = makeUnitSquareGlyph(bbox);

    GlyphEntryV2 empty_entry{};
    CHECK(!cache.insertGlyph(1, 0, {}, bbox, empty_entry), "empty glyph rejected");
    CHECK(!cache.getGlyph(1, 0, empty_entry), "no tombstone stored for empty glyph");

    GlyphEntryV2 entry{};
    CHECK(cache.insertGlyph(42, 65, curves, bbox, entry), "insert glyph A");
    CHECK(entry.curve_count == 4, "4 curves");
    CHECK(entry.curve_texels_used == 5, "4 connected curves share endpoints -> 5 texels");
    CHECK(entry.hband_count >= 1 && entry.vband_count >= 1, "valid band counts");
    CHECK(entry.epoch == 1, "initial epoch == 1");

    // Verify dirty row ranges before clear
    auto cd = cache.getCurveDirtyRange();
    auto bd = cache.getBandDirtyRange();
    CHECK(!cd.empty() && cd.begin == 0 && cd.end == 1, "curve dirty row [0,1)");
    CHECK(!bd.empty() && bd.begin == 0 && bd.end == 1, "band dirty row [0,1)");

    // Copy out row 0 and simulate exact slug_text_v2.slang decoding.
    std::vector<CurveTexelFP16> curve_row(cfg.curve_width);
    std::vector<BandTexelU16> band_row(cfg.band_width);
    CHECK(cache.copyCurveRows(0, 1, curve_row.data(), curve_row.size()) == cfg.curve_width, "copy curve row");
    CHECK(cache.copyBandRows(0, 1, band_row.data(), band_row.size()) == cfg.band_width, "copy band row");

    DongSlugGlyphInstanceV2 inst = buildGlyphInstanceV2(
        entry, 10.0f, 20.0f, 40.0f, 40.0f,
        bbox.min_x, bbox.max_y, bbox.max_x, bbox.min_y,
        0xFF8040FFu, 3u, 1u);
    CHECK(sizeof(inst) == 64, "DongSlugGlyphInstanceV2 == 64 bytes");
    CHECK(inst.color_rgba8 == 0xFF8040FFu && inst.clip_index == 3u, "color & clip_index preserved");

    // Decode packed fields exactly like slug_text_v2.slang vsMain/fsMain.
    const int locX = static_cast<int>(inst.packed_glyph_loc & 0xFFFFu);
    const int locY = static_cast<int>((inst.packed_glyph_loc >> 16) & 0xFFFFu);
    const int vbandMax = static_cast<int>(inst.packed_band_max & 0xFFFFu);
    const int hbandMaxAndFlags = static_cast<int>((inst.packed_band_max >> 16) & 0xFFFFu);
    const uint32_t flags = static_cast<uint32_t>(hbandMaxAndFlags) >> 8;
    const int hbandMax = hbandMaxAndFlags & 0xFF;

    CHECK(locX == entry.band_loc_x && locY == entry.band_loc_y, "band loc decode matches");
    CHECK(vbandMax == entry.vband_count - 1 && hbandMax == entry.hband_count - 1, "band max decode matches");
    CHECK(flags == 1u, "flags decode matches");

    // Sample midpoint inside glyph -> band lookup -> curve fetch matches original EM control points.
    const float em_x = (bbox.min_x + bbox.max_x) * 0.5f;
    const float em_y = (bbox.min_y + bbox.max_y) * 0.5f;
    const int bx = std::clamp(static_cast<int>(em_x * inst.band_transform[0] + inst.band_transform[2]), 0, vbandMax);
    const int by = std::clamp(static_cast<int>(em_y * inst.band_transform[1] + inst.band_transform[3]), 0, hbandMax);

    const BandTexelU16 hhdr = band_row[locX + by];
    const BandTexelU16 vhdr = band_row[locX + hbandMax + 1 + bx];
    CHECK(hhdr.u[0] > 0 || vhdr.u[0] > 0, "at least one band has curves");

    for (uint16_t ci = 0; ci < hhdr.u[0]; ++ci) {
        const BandTexelU16 cloc = band_row[locX + hhdr.u[1] + ci];
        CHECK(static_cast<uint32_t>(cloc.u[0]) + 1u < cfg.curve_width, "curveLoc.x + 1 stays in bounds");
        CHECK(cloc.u[1] == 0, "curve row == 0");
        const CurveTexelFP16 t0 = curve_row[cloc.u[0]];
        const CurveTexelFP16 t1 = curve_row[cloc.u[0] + 1];
        const float p0x = halfToFloat(t0.h[0]);
        const float p0y = halfToFloat(t0.h[1]);
        const float p2x = halfToFloat(t1.h[0]);
        const float p2y = halfToFloat(t1.h[1]);
        CHECK(p0x >= bbox.min_x - 1e-3f && p0x <= bbox.max_x + 1e-3f, "p0.x in bbox");
        CHECK(p0y >= bbox.min_y - 1e-3f && p0y <= bbox.max_y + 1e-3f, "p0.y in bbox");
        CHECK(p2x >= bbox.min_x - 1e-3f && p2x <= bbox.max_x + 1e-3f, "p2.x in bbox");
        CHECK(p2y >= bbox.min_y - 1e-3f && p2y <= bbox.max_y + 1e-3f, "p2.y in bbox");
    }

    cache.clearDirtyRanges();
    CHECK(cache.getCurveDirtyRange().empty() && cache.getBandDirtyRange().empty(), "dirty ranges cleared");

    // Re-insert existing glyph stays clean (0 dirty rows).
    GlyphEntryV2 cached{};
    CHECK(cache.insertGlyph(42, 65, curves, bbox, cached), "duplicate insert hits cache");
    CHECK(cache.getCurveDirtyRange().empty() && cache.getBandDirtyRange().empty(), "cache hit marks nothing dirty");
}

void testDirtyCoalescingAndEviction() {
    // Use tiny 16x2 curve texture (2 blocks x 1 row) so eviction happens cleanly in <10 glyphs.
    SlugCacheConfig cfg{};
    cfg.curve_width = 16;
    cfg.curve_max_rows = 2;
    cfg.curve_block_rows = 1;
    cfg.band_width = 64;
    cfg.band_max_rows = 4;
    cfg.band_block_rows = 1;
    SlugCacheV2 cache(cfg);

    BBox bbox;
    auto curves = makeUnitSquareGlyph(bbox); // 5 curve texels -> 3 glyphs/row (15 <= 16)

    GlyphEntryV2 e1{}, e2{}, e3{}, e4{}, e5{}, e6{}, e7{};
    CHECK(cache.insertGlyph(1, 1, curves, bbox, e1), "insert g1");
    CHECK(cache.insertGlyph(1, 2, curves, bbox, e2), "insert g2");
    CHECK(cache.insertGlyph(1, 3, curves, bbox, e3), "insert g3 (fills block 0)");
    CHECK(cache.getCurveDirtyRange().begin == 0 && cache.getCurveDirtyRange().end == 1, "dirty [0,1)");

    CHECK(cache.insertGlyph(1, 4, curves, bbox, e4), "insert g4 (spills to block 1)");
    CHECK(cache.insertGlyph(1, 5, curves, bbox, e5), "insert g5");
    CHECK(cache.insertGlyph(1, 6, curves, bbox, e6), "insert g6 (fills block 1)");
    CHECK(cache.getCurveDirtyRange().begin == 0 && cache.getCurveDirtyRange().end == 2, "dirty coalesced [0,2)");
    CHECK(cache.epoch() == 1, "no eviction yet");

    // Touch g1 so block 0 becomes MORE recently used than block 1 -> block 1 must be evicted!
    GlyphEntryV2 tmp{};
    CHECK(cache.getGlyph(1, 1, tmp), "touch g1 in block 0");

    cache.clearDirtyRanges();
    CHECK(cache.insertGlyph(1, 7, curves, bbox, e7), "insert g7 triggers LRU block eviction");
    auto st = cache.stats();
    CHECK(st.evictions == 1, "exactly 1 eviction");
    CHECK(st.epoch == 2, "epoch bumped to 2");
    CHECK(e7.epoch == 2, "new glyph stamped with epoch 2");
    CHECK(cache.getGlyph(1, 1, tmp), "g1 (LRU-protected block 0) retained");
    CHECK(!cache.getGlyph(1, 4, tmp), "g4 (oldest block 1) evicted");
    CHECK(cache.getCurveDirtyRange().begin == 1 && cache.getCurveDirtyRange().end == 2,
          "only evicted/reused row [1,2) marked dirty");

    // Re-inserting evicted glyph succeeds cleanly.
    CHECK(cache.insertGlyph(1, 4, curves, bbox, tmp), "re-insert evicted g4 succeeds");
    CHECK(tmp.epoch == 2, "re-inserted g4 gets new epoch");

    // Oversized glyph rejected without tombstone.
    std::vector<QuadraticBezier> huge;
    for (int i = 0; i < 20; ++i) {
        huge.push_back({{0.0f, 0.0f}, {0.5f, 0.5f}, {1.0f, 0.0f}});
    }
    CHECK(!cache.insertGlyph(1, 999, huge, bbox, tmp), "oversized glyph rejected");
    CHECK(!cache.getGlyph(1, 999, tmp), "no tombstone for oversized glyph");

    // Concurrent read/write stress test.
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&, t]() {
            GlyphEntryV2 local{};
            for (uint32_t g = 10; g < 40; ++g) {
                cache.insertGlyph(static_cast<uint64_t>(t + 2), g, curves, bbox, local);
                cache.getGlyph(static_cast<uint64_t>(t + 2), g, local);
            }
        });
    }
    for (auto& w : workers) w.join();
    CHECK(cache.stats().cached_glyphs > 0, "concurrent stress leaves valid cache");
}

void testFramePinningAndDynamicGrowth() {
    SlugCacheConfig cfg{};
    cfg.curve_width = 16;
    cfg.curve_max_rows = 2;
    cfg.curve_hard_max_rows = 8;
    cfg.curve_block_rows = 1;
    cfg.band_width = 64;
    cfg.band_max_rows = 2;
    cfg.band_hard_max_rows = 8;
    cfg.band_block_rows = 1;
    SlugCacheV2 cache(cfg);

    BBox bbox;
    auto curves = makeUnitSquareGlyph(bbox); // 5 curve texels -> 3 glyphs/row

    // Pin blocks in frame 1; filling beyond initial 2 rows must GROW instead of evicting!
    cache.beginFrame(1);
    CHECK(cache.currentFrame() == 1, "currentFrame == 1");
    for (uint32_t g = 1; g <= 8; ++g) {
        GlyphEntryV2 e{};
        CHECK(cache.insertGlyph(10, g, curves, bbox, e), "frame 1 insert succeeds without failure");
    }
    const SlugCacheStats st1 = cache.stats();
    CHECK(st1.evictions == 0, "frame-pinned blocks MUST NOT be evicted mid-frame");
    CHECK(st1.growths > 0, "pool dynamically grew when all blocks were pinned");
    CHECK(st1.curve_max_rows > 2, "curve_max_rows grew dynamically");
    CHECK(st1.cached_glyphs == 8, "all 8 active-frame glyphs retained");

    // Verify texel integrity of earliest glyph g1 after dynamic growth.
    GlyphEntryV2 g1{};
    CHECK(cache.getGlyph(10, 1, g1), "g1 still cached");
    std::vector<CurveTexelFP16> row0(cfg.curve_width);
    CHECK(cache.copyCurveRows(0, 1, row0.data(), row0.size()) == cfg.curve_width, "copy row0");
    CHECK(std::fabs(halfToFloat(row0[0].h[0]) - 0.10f) < 1e-3f, "g1 curve texels intact after growth");

    // Advance to frame 2: touch only g1 (pins block 0 in frame 2); other blocks are now evictable.
    cache.beginFrame(2);
    CHECK(cache.getGlyph(10, 1, g1), "pin g1 block in frame 2");
    for (uint32_t g = 20; g <= 40; ++g) {
        GlyphEntryV2 e{};
        (void)cache.insertGlyph(10, g, curves, bbox, e);
    }
    CHECK(cache.getGlyph(10, 1, g1), "frame-2 pinned g1 survives eviction pressure");
    CHECK(cache.stats().evictions > 0, "unpinned frame-1 blocks evicted in frame 2");

    // Multi-row single-glyph span test on full 4096-wide cache (curves > 4096 texels & bands > 4096 texels).
    SlugCacheConfig big_cfg{};
    big_cfg.curve_width = 4096;
    big_cfg.curve_max_rows = 64;
    big_cfg.curve_block_rows = 64;
    big_cfg.band_width = 4096;
    big_cfg.band_max_rows = 64;
    big_cfg.band_block_rows = 64;
    SlugCacheV2 big_cache(big_cfg);

    // 2500 disconnected curves -> 5000 curve texels (> 4096 single row!).
    std::vector<QuadraticBezier> many_curves;
    BBox big_bbox;
    for (int i = 0; i < 2500; ++i) {
        const float x0 = 0.01f + static_cast<float>(i % 50) * 0.018f;
        const float y0 = 0.01f + static_cast<float>(i / 50) * 0.018f;
        QuadraticBezier q{{x0, y0}, {x0 + 0.005f, y0 + 0.010f}, {x0 + 0.010f, y0 + 0.002f}};
        BBox cb = computeCurveBBox(q);
        big_bbox.expand(cb.min_x, cb.min_y);
        big_bbox.expand(cb.max_x, cb.max_y);
        many_curves.push_back(q);
    }
    GlyphEntryV2 big_entry{};
    CHECK(big_cache.insertGlyph(99, 1, many_curves, big_bbox, big_entry),
          "multi-row single glyph (>4096 curve texels) inserts cleanly");
    CHECK(big_entry.curve_texels_used >= 5000, "curve_texels_used reflects full span");
}

} // namespace

int main() {
    testHalfConversion();
    testRoundTripAndShaderDecoding();
    testDirtyCoalescingAndEviction();
    testFramePinningAndDynamicGrowth();
    std::printf("SlugCacheV2 tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
