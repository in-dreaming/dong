#include "color_emoji_atlas_v2.hpp"
#include "font_face_registry.hpp"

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
using dong::render::OwnedHbBlob;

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
    std::printf("Running test_color_emoji_atlas_v2...\n");

    const char* emoji_path = "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf";
    std::error_code ec;
    if (!std::filesystem::exists(emoji_path, ec)) {
        std::fprintf(stderr, "[FAIL] Missing %s\n", emoji_path);
        return 1;
    }

    FontFaceRegistry registry;
    auto emoji_face = registry.getOrLoadFace(emoji_path, 0);
    CHECK(emoji_face != nullptr, "Failed to load %s", emoji_path);
    if (!emoji_face) return 1;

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

    // 2. Decode & pack real NotoColorEmoji PNG glyphs.
    const uint32_t codepoints[] = {0x1F600u, 0x1F680u, 0x1F525u, 0x2764u};  // 😀 🚀 🔥 ❤
    std::vector<EmojiAtlasEntry> entries;
    std::vector<std::pair<uint32_t, OwnedHbBlob>> blobs;

    for (uint32_t cp : codepoints) {
        uint32_t gid = 0;
        if (!FontFaceRegistry::getNominalGlyph(*emoji_face, cp, gid) || gid == 0) {
            continue;
        }
        OwnedHbBlob png = FontFaceRegistry::getColorGlyphPng(*emoji_face, gid, 64);
        CHECK(!png.empty(), "Expected non-empty PNG for U+%04X (gid=%u)", cp, gid);
        if (png.empty()) continue;

        EmojiAtlasEntry entry;
        const EmojiAtlasKey key{1, gid, 64};
        CHECK(atlas.getOrInsertPng(key, png.data(), png.size(), entry),
              "getOrInsertPng failed for U+%04X", cp);
        CHECK(entry.valid && entry.width > 0 && entry.height > 0, "Invalid entry dims");
        CHECK(entry.u0 >= 0.0f && entry.v0 >= 0.0f && entry.u1 <= 1.0f && entry.v1 <= 1.0f &&
              entry.u0 < entry.u1 && entry.v0 < entry.v1,
              "Invalid UVs: (%.4f,%.4f)-(%.4f,%.4f)", entry.u0, entry.v0, entry.u1, entry.v1);

        // Cache hit test must return identical entry.
        EmojiAtlasEntry cached;
        CHECK(atlas.find(key, cached) && cached.x == entry.x && cached.y == entry.y &&
              cached.epoch == entry.epoch,
              "Cache hit mismatch for U+%04X", cp);

        std::printf("  [Emoji] U+%04X gid=%5u png=%4zuB src=%ux%u packed=%ux%u@(%u,%u) uv=[%.3f,%.3f..%.3f,%.3f]\n",
                    cp, gid, png.size(), entry.src_width, entry.src_height,
                    entry.width, entry.height, entry.x, entry.y,
                    entry.u0, entry.v0, entry.u1, entry.v1);
        entries.push_back(entry);
        blobs.emplace_back(gid, std::move(png));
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
    std::printf("  [Premul] dirty=[%u,%u) (%u rows), opaque/translucent px=%zu, violations=%zu\n",
                dirty.y_begin, dirty.y_end, dirty.rowCount(), nonzero_alpha, premul_violations);

    atlas.clearDirtyRange();
    CHECK(atlas.getDirtyRange().empty(), "Dirty range must be empty after clear");

    // Re-inserting cached entry must NOT dirty rows.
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
        // 48px + 2px padding fits at most 1 per shelf (96 - 4 = 92 < 96+2) -> 1 per page!
        // With 3 emoji inserted, resets MUST trigger.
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
        std::printf("  [Evict] small 96x96 atlas: resets=%llu epoch=%llu entries=%zu\n",
                    static_cast<unsigned long long>(sst.reset_count),
                    static_cast<unsigned long long>(sst.epoch),
                    sst.entry_count);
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
        std::printf("  [MT] 4 threads x 32 concurrent PNG decode/pack calls: OK\n");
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
