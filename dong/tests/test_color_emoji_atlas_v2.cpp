#include "color_emoji_atlas_v2.hpp"
#include "font_face_registry.hpp"
#include "font_resolver_v2.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <vector>

namespace {

using dong::render::ColorEmojiAtlasV2;
using dong::render::EmojiAtlasConfig;
using dong::render::EmojiAtlasEntry;
using dong::render::EmojiAtlasKey;
using dong::render::EmojiAtlasStats;
using dong::render::EmojiDirtyRange;
using dong::render::FontFaceRegistry;
using dong::render::FontResolverV2;
using dong::render::OwnedHbBlob;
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

uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c ^= data[i];
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1u)) : (c >> 1u);
        }
    }
    return c ^ 0xFFFFFFFFu;
}

uint32_t adler32Calc(const uint8_t* data, size_t len) {
    uint32_t s1 = 1u, s2 = 0u;
    for (size_t i = 0; i < len; ++i) {
        s1 = (s1 + data[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16u) | s1;
}

void pushBE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void pushChunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len) {
    pushBE32(out, static_cast<uint32_t>(len));
    const size_t tstart = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0) out.insert(out.end(), data, data + len);
    const uint32_t crc = crc32Update(0u, out.data() + tstart, 4u + len);
    pushBE32(out, crc);
}

// Build a valid RGBA8 PNG in memory for platforms whose system emoji font uses COLR instead of CBDT PNG.
std::vector<uint8_t> buildSyntheticEmojiPng(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b) {
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(h) * (1u + static_cast<size_t>(w) * 4u));
    const float cx = (static_cast<float>(w) - 1.0f) * 0.5f;
    const float cy = (static_cast<float>(h) - 1.0f) * 0.5f;
    const float rad = std::min(cx, cy) * 0.9f;
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0u); // filter None
        for (uint32_t x = 0; x < w; ++x) {
            const float dx = static_cast<float>(x) - cx;
            const float dy = static_cast<float>(y) - cy;
            const float d = std::sqrt(dx * dx + dy * dy);
            const uint8_t a = (d <= rad) ? static_cast<uint8_t>(std::min(255.0f, 128.0f + 127.0f * (1.0f - d / rad))) : 0u;
            raw.push_back(r);
            raw.push_back(g);
            raw.push_back(b);
            raw.push_back(a);
        }
    }

    // Wrap raw in uncompressed zlib stream.
    std::vector<uint8_t> zlib;
    zlib.push_back(0x78u);
    zlib.push_back(0x01u);
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t chunk = std::min<size_t>(65535u, raw.size() - pos);
        const bool last = (pos + chunk == raw.size());
        zlib.push_back(last ? 0x01u : 0x00u);
        const uint16_t len16 = static_cast<uint16_t>(chunk);
        const uint16_t nlen16 = static_cast<uint16_t>(~len16);
        zlib.push_back(static_cast<uint8_t>(len16 & 0xFFu));
        zlib.push_back(static_cast<uint8_t>((len16 >> 8u) & 0xFFu));
        zlib.push_back(static_cast<uint8_t>(nlen16 & 0xFFu));
        zlib.push_back(static_cast<uint8_t>((nlen16 >> 8u) & 0xFFu));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos),
                    raw.begin() + static_cast<std::ptrdiff_t>(pos + chunk));
        pos += chunk;
    }
    pushBE32(zlib, adler32Calc(raw.data(), raw.size()));

    std::vector<uint8_t> png = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
    std::vector<uint8_t> ihdr;
    pushBE32(ihdr, w);
    pushBE32(ihdr, h);
    ihdr.push_back(8u); // bit depth
    ihdr.push_back(6u); // RGBA
    ihdr.push_back(0u);
    ihdr.push_back(0u);
    ihdr.push_back(0u);
    pushChunk(png, "IHDR", ihdr.data(), ihdr.size());
    pushChunk(png, "IDAT", zlib.data(), zlib.size());
    pushChunk(png, "IEND", nullptr, 0u);
    return png;
}

} // namespace

int main() {
    std::printf("Running test_color_emoji_atlas_v2...\n");

    FontFaceRegistry registry;
    FontResolverV2 resolver(registry);
    resolver.ensureSystemFontsScanned();

    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> blobs;
    const uint32_t codepoints[] = {0x1F600u, 0x1F680u, 0x1F525u, 0x2764u};

    const ResolvedFont emoji_rf = resolver.findFallbackForCodepoint(0x1F600u, "emoji", 400, false);
    if (emoji_rf.valid()) {
        if (auto emoji_face = registry.getOrLoadFace(emoji_rf.path, emoji_rf.face_index)) {
            if (emoji_face->metrics().has_color_png) {
                for (uint32_t cp : codepoints) {
                    uint32_t gid = 0;
                    if (!FontFaceRegistry::getNominalGlyph(*emoji_face, cp, gid) || gid == 0) continue;
                    OwnedHbBlob png = FontFaceRegistry::getColorGlyphPng(*emoji_face, gid, 64);
                    if (!png.empty()) {
                        blobs.emplace_back(gid, std::vector<uint8_t>(png.data(), png.data() + png.size()));
                    }
                }
            }
        }
    }

    if (blobs.size() < 3) {
        std::printf("  [Info] System emoji font uses vector COLR; exercising ColorEmojiAtlasV2 with synthetic 48x48 RGBA8 PNGs\n");
        blobs.clear();
        blobs.emplace_back(101u, buildSyntheticEmojiPng(48, 48, 255, 210, 40));
        blobs.emplace_back(102u, buildSyntheticEmojiPng(48, 48, 240, 80, 60));
        blobs.emplace_back(103u, buildSyntheticEmojiPng(48, 48, 80, 180, 255));
        blobs.emplace_back(104u, buildSyntheticEmojiPng(48, 48, 120, 230, 110));
    }

    // 1. Lazy allocation: 0 B before first emoji!
    ColorEmojiAtlasV2 atlas;
    CHECK(!atlas.isAllocated(), "Atlas must NOT allocate on construction");
    CHECK(atlas.getStats().allocated_bytes == 0, "Expected 0 allocated bytes before first insert");
    CHECK(atlas.getDirtyRange().empty(), "Expected empty dirty range before first insert");

    // Bad input must also keep atlas unallocated.
    EmojiAtlasEntry dummy;
    const uint8_t garbage[4] = {1, 2, 3, 4};
    CHECK(!atlas.getOrInsertPng(EmojiAtlasKey{1, 999, 64}, garbage, sizeof(garbage), dummy),
          "Invalid PNG must fail");
    CHECK(!atlas.isAllocated(), "Failed PNG decode must NOT allocate staging page");

    // 2. Decode & pack emoji PNG glyphs.
    std::vector<EmojiAtlasEntry> entries;
    for (const auto& [gid, png] : blobs) {
        EmojiAtlasEntry entry;
        const EmojiAtlasKey key{1, gid, 64};
        CHECK(atlas.getOrInsertPng(key, png.data(), png.size(), entry),
              "getOrInsertPng failed for gid=%u", gid);
        CHECK(entry.valid && entry.width > 0 && entry.height > 0, "Invalid entry dims");
        CHECK(entry.u0 >= 0.0f && entry.v0 >= 0.0f && entry.u1 <= 1.0f && entry.v1 <= 1.0f &&
              entry.u0 < entry.u1 && entry.v0 < entry.v1,
              "Invalid UVs: (%.4f,%.4f)-(%.4f,%.4f)", entry.u0, entry.v0, entry.u1, entry.v1);

        EmojiAtlasEntry cached;
        CHECK(atlas.find(key, cached) && cached.x == entry.x && cached.y == entry.y &&
              cached.epoch == entry.epoch,
              "Cache hit mismatch for gid=%u", gid);
        entries.push_back(entry);
    }
    CHECK(entries.size() >= 3, "Expected at least 3 emoji decoded");
    CHECK(atlas.isAllocated(), "Atlas must be allocated after inserting emojis");
    CHECK(atlas.getStats().allocated_bytes == 1024u * 1024u * 4u,
          "Expected 4 MiB default staging page, got %zu", atlas.getStats().allocated_bytes);

    // 3. Verify premultiplied RGBA8 invariant (R,G,B <= A for every pixel) and dirty rows.
    const EmojiDirtyRange dirty = atlas.getDirtyRange();
    CHECK(!dirty.empty() && dirty.y_end <= 1024u, "Expected valid dirty range");
    std::vector<uint8_t> rows;
    CHECK(atlas.copyRows(dirty.y_begin, dirty.y_end, rows), "copyRows failed");
    size_t nonzero_alpha = 0;
    size_t premul_violations = 0;
    for (size_t i = 0; i + 3 < rows.size(); i += 4) {
        const uint8_t r = rows[i], g = rows[i + 1], b = rows[i + 2], a = rows[i + 3];
        if (a > 0) ++nonzero_alpha;
        if (r > a || g > a || b > a) ++premul_violations;
    }
    CHECK(nonzero_alpha > 100, "Expected visible emoji pixels, got %zu", nonzero_alpha);
    CHECK(premul_violations == 0, "Found %zu premultiplied alpha violations", premul_violations);

    atlas.clearDirtyRange();
    CHECK(atlas.getDirtyRange().empty(), "Dirty range must be empty after clear");

    EmojiAtlasEntry rehit;
    CHECK(atlas.getOrInsertPng(EmojiAtlasKey{1, blobs[0].first, 64},
                               blobs[0].second.data(), blobs[0].second.size(), rehit),
          "Repeat insert failed");
    CHECK(atlas.getDirtyRange().empty(), "Cache hit must leave dirty range empty");

    // 4. Small atlas capacity full-reset eviction test.
    {
        EmojiAtlasConfig small_cfg;
        small_cfg.width = 96;
        small_cfg.height = 96;
        small_cfg.padding = 2;
        small_cfg.max_glyph_dim = 48;

        ColorEmojiAtlasV2 small_atlas(small_cfg);
        const uint64_t epoch0 = small_atlas.getEpoch();
        EmojiAtlasEntry e0, e1, e2;
        CHECK(small_atlas.getOrInsertPng({1, blobs[0].first, 64}, blobs[0].second.data(), blobs[0].second.size(), e0),
              "small e0 failed");
        CHECK(small_atlas.getOrInsertPng({1, blobs[1].first, 64}, blobs[1].second.data(), blobs[1].second.size(), e1),
              "small e1 failed");
        CHECK(small_atlas.getOrInsertPng({1, blobs[2].first, 64}, blobs[2].second.data(), blobs[2].second.size(), e2),
              "small e2 failed");

        const EmojiAtlasStats sst = small_atlas.getStats();
        CHECK(sst.reset_count >= 1 && sst.epoch > epoch0,
              "Expected full-page reset on overflow (resets=%llu, epoch=%llu->%llu)",
              static_cast<unsigned long long>(sst.reset_count),
              static_cast<unsigned long long>(epoch0),
              static_cast<unsigned long long>(sst.epoch));
        CHECK(e2.epoch == sst.epoch, "Latest entry epoch must match current page epoch");
    }

    // 5. Concurrent insert/read stress + release back to 0 bytes.
    {
        std::atomic<int> mt_fail{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t]() {
                for (int i = 0; i < 32; ++i) {
                    const auto& [gid, blob] = blobs[static_cast<size_t>((i + t) % blobs.size())];
                    EmojiAtlasEntry e;
                    if (!atlas.getOrInsertPng({2, gid, 64}, blob.data(), blob.size(), e) || !e.valid) {
                        mt_fail.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            });
        }
        for (auto& th : threads) th.join();
        CHECK(mt_fail.load() == 0, "MT failures: %d", mt_fail.load());
    }

    atlas.release();
    CHECK(!atlas.isAllocated() && atlas.getStats().allocated_bytes == 0,
          "release() must free staging buffer back to 0 bytes");

    if (g_failures == 0) {
        std::printf("PASS: test_color_emoji_atlas_v2 (0 failures)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_color_emoji_atlas_v2 (%d failures)\n", g_failures);
    return 1;
}
