#include "../src/render/image_atlas_v2.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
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

// Minimal 24-bit uncompressed BMP generator (top-down height < 0).
std::vector<uint8_t> makeBmp24(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b) {
    const uint32_t row_stride = ((w * 3u + 3u) / 4u) * 4u;
    const uint32_t pixel_bytes = row_stride * h;
    const uint32_t file_size = 54u + pixel_bytes;
    std::vector<uint8_t> buf(file_size, 0u);
    auto put16 = [&](size_t off, uint16_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFFu);
        buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    };
    auto put32 = [&](size_t off, uint32_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFFu);
        buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    };
    buf[0] = 'B';
    buf[1] = 'M';
    put32(2, file_size);
    put32(10, 54u);
    put32(14, 40u);
    put32(18, w);
    put32(22, static_cast<uint32_t>(-static_cast<int32_t>(h)));
    put16(26, 1u);
    put16(28, 24u);
    put32(34, pixel_bytes);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const size_t off = 54u + static_cast<size_t>(y) * row_stride + static_cast<size_t>(x) * 3u;
            buf[off + 0] = b;
            buf[off + 1] = g;
            buf[off + 2] = r;
        }
    }
    return buf;
}

// Minimal 32-bit uncompressed BGRA TGA generator (top-left origin).
std::vector<uint8_t> makeTga32(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    std::vector<uint8_t> buf(18u + static_cast<size_t>(w) * h * 4u, 0u);
    buf[2] = 2u; // Uncompressed true-color
    buf[12] = static_cast<uint8_t>(w & 0xFFu);
    buf[13] = static_cast<uint8_t>((w >> 8) & 0xFFu);
    buf[14] = static_cast<uint8_t>(h & 0xFFu);
    buf[15] = static_cast<uint8_t>((h >> 8) & 0xFFu);
    buf[16] = 32u;
    buf[17] = 0x28u; // Top-left origin + 8-bit alpha
    for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
        const size_t off = 18u + i * 4u;
        buf[off + 0] = b;
        buf[off + 1] = g;
        buf[off + 2] = r;
        buf[off + 3] = a;
    }
    return buf;
}

bool readFile(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

void testLazyStandaloneAndFormats() {
    ImageAtlasConfig cfg;
    cfg.width = 256;
    cfg.height = 256;
    cfg.padding = 1;
    cfg.oversize_threshold = 128;
    ImageAtlasV2 atlas(cfg);

    // 1. Zero allocation before first atlas-packed insert.
    CHECK(!atlas.isAllocated());
    CHECK(atlas.getStats().allocated_bytes == 0);

    // Invalid payload keeps atlas unallocated.
    const uint8_t junk[] = {1, 2, 3, 4, 5};
    ImageInfo info{};
    CHECK(!atlas.getOrInsertEncoded("bad", junk, sizeof(junk), info));
    CHECK(!atlas.isAllocated());
    CHECK(atlas.getStats().allocated_bytes == 0);

    // External handle registration keeps atlas unallocated.
    ImageInfo ext_info{};
    CHECK(atlas.registerExternal("video://0", 1280, 720, 777u, true, ext_info));
    CHECK(ext_info.storage == ImageStorageKind::External);
    CHECK(ext_info.external_id == 777u);
    CHECK(!atlas.isAllocated());

    // 2. Real bg.png (oversized -> bypasses atlas, single-pass decode!).
    std::filesystem::path bg_path = "examples/data/images/bg.png";
    if (!std::filesystem::exists(bg_path)) bg_path = "dong/examples/data/images/bg.png";
    std::vector<uint8_t> bg_bytes;
    CHECK(readFile(bg_path, bg_bytes));
    std::vector<uint8_t> bg_rgba;
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(atlas.getOrInsertEncoded("bg.png", bg_bytes.data(), bg_bytes.size(), info, &bg_rgba));
    const double bg_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(info.storage == ImageStorageKind::Standalone);
    CHECK(info.width > cfg.oversize_threshold || info.height > cfg.oversize_threshold);
    CHECK(bg_rgba.size() == static_cast<size_t>(info.width) * info.height * 4u);
    CHECK(info.u0 == 0.0f && info.v0 == 0.0f && info.u1 == 1.0f && info.v1 == 1.0f);
    CHECK(!atlas.isAllocated()); // Still 0 B atlas CPU page!
    std::printf("  bg.png: %ux%u (%zu B file -> standalone %zu B rgba) decoded in %.2f ms\n",
                info.width, info.height, bg_bytes.size(), bg_rgba.size(), bg_ms);

    // Repeated lookup + getInfo MUST NOT decode a second time!
    ImageInfo info2{};
    CHECK(atlas.getOrInsertEncoded("bg.png", bg_bytes.data(), bg_bytes.size(), info2));
    CHECK(info2.handle == info.handle);
    CHECK(atlas.getInfo(info.handle, info2));
    CHECK(info2.width == info.width && info2.height == info.height);
    CHECK(atlas.getStats().decode_count == 1u);

    // 3. Synthetic BMP (opaque) triggers lazy allocation of 256x256x4 = 262,144 B.
    const auto bmp = makeBmp24(16, 12, 200, 100, 50);
    ImageInfo bmp_info{};
    CHECK(atlas.getOrInsertEncoded("icon.bmp", bmp.data(), bmp.size(), bmp_info));
    CHECK(atlas.isAllocated());
    CHECK(atlas.getStats().allocated_bytes == 256u * 256u * 4u);
    CHECK(bmp_info.storage == ImageStorageKind::Atlas);
    CHECK(bmp_info.atlas_x == 1u && bmp_info.atlas_y == 1u);
    auto dirty = atlas.getDirtyRange();
    CHECK(dirty.y_begin == 0u && dirty.y_end == 14u); // 12 + 2*1 gutter

    // 4. Synthetic TGA (semi-transparent) tests premultiplied RGBA8 & gutter isolation.
    const auto tga = makeTga32(10, 10, 200, 100, 50, 128);
    ImageInfo tga_info{};
    CHECK(atlas.getOrInsertEncoded("glow.tga", tga.data(), tga.size(), tga_info));
    CHECK(tga_info.storage == ImageStorageKind::Atlas);
    CHECK(tga_info.atlas_x == 19u && tga_info.atlas_y == 1u); // after 1+16+1 + 1 gutter

    std::vector<uint8_t> rows;
    CHECK(atlas.copyRows(0, 14, rows));
    const size_t stride = 256u * 4u;
    // Check BMP interior pixel.
    const size_t bmp_px = static_cast<size_t>(bmp_info.atlas_y) * stride + static_cast<size_t>(bmp_info.atlas_x) * 4u;
    CHECK(rows[bmp_px + 0] == 200 && rows[bmp_px + 1] == 100 && rows[bmp_px + 2] == 50 && rows[bmp_px + 3] == 255);
    // Check TGA premultiplied pixel: (200*128+127)/255 = 100, (100*128+127)/255 = 50, (50*128+127)/255 = 25.
    const size_t tga_px = static_cast<size_t>(tga_info.atlas_y) * stride + static_cast<size_t>(tga_info.atlas_x) * 4u;
    CHECK(rows[tga_px + 0] == 100 && rows[tga_px + 1] == 50 && rows[tga_px + 2] == 25 && rows[tga_px + 3] == 128);
    // Check 1px zeroed gutter ring around TGA.
    const size_t gutter_left = static_cast<size_t>(tga_info.atlas_y) * stride + static_cast<size_t>(tga_info.atlas_x - 1) * 4u;
    const size_t gutter_top = static_cast<size_t>(tga_info.atlas_y - 1) * stride + static_cast<size_t>(tga_info.atlas_x) * 4u;
    CHECK(rows[gutter_left + 3] == 0u);
    CHECK(rows[gutter_top + 3] == 0u);

    // Dirty clear + cache hit leaves dirty range empty.
    atlas.clearDirtyRange();
    CHECK(atlas.getDirtyRange().empty());
    CHECK(atlas.getOrInsertEncoded("glow.tga", tga.data(), tga.size(), tga_info));
    CHECK(atlas.getDirtyRange().empty());
    CHECK(atlas.getStats().decode_count == 3u); // bg + bmp + tga only

    // Explicit eviction invalidates old handle.
    const ImageHandle old_bmp = bmp_info.handle;
    CHECK(atlas.evict(old_bmp));
    CHECK(!atlas.isValid(old_bmp));
    CHECK(!atlas.evict(old_bmp));

    // release() frees back to 0 B.
    atlas.release();
    CHECK(!atlas.isAllocated());
    CHECK(atlas.getStats().allocated_bytes == 0);
}

void testOverflowResetAndConcurrency() {
    ImageAtlasConfig cfg;
    cfg.width = 64;
    cfg.height = 64;
    cfg.padding = 1;
    cfg.oversize_threshold = 48;
    ImageAtlasV2 atlas(cfg);

    ImageInfo ext{};
    CHECK(atlas.registerExternal("ext", 16, 16, 99u, true, ext));

    const auto big_bmp = makeBmp24(30, 30, 10, 20, 30); // cell = 32x32 (4 fit in 64x64)
    ImageInfo handles[5]{};
    for (int i = 0; i < 5; ++i) {
        CHECK(atlas.getOrInsertEncoded("tile_" + std::to_string(i),
                                       big_bmp.data(), big_bmp.size(), handles[i]));
    }
    // 5th tile triggers atlas page reset!
    CHECK(atlas.getStats().reset_count == 1u);
    CHECK(atlas.getEpoch() == 2u);
    CHECK(!atlas.isValid(handles[0].handle)); // evicted
    CHECK(atlas.isValid(handles[4].handle));  // newly packed
    CHECK(atlas.isValid(ext.handle));         // external survives atlas reset!

    // Concurrent race on identical + distinct keys.
    ImageAtlasV2 mt_atlas;
    std::vector<std::thread> threads;
    const auto small_tga = makeTga32(8, 8, 255, 0, 128, 200);
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t]() {
            for (int i = 0; i < 20; ++i) {
                ImageInfo out{};
                const std::string shared_k = "shared_" + std::to_string(i % 5);
                mt_atlas.getOrInsertEncoded(shared_k, small_tga.data(), small_tga.size(), out);
                const std::string own_k = "t" + std::to_string(t) + "_" + std::to_string(i);
                mt_atlas.getOrInsertRawRgba(own_k, 4, 4, small_tga.data(), false, out);
            }
        });
    }
    for (auto& th : threads) th.join();
    CHECK(mt_atlas.getStats().atlas_entry_count == 85u); // 5 shared + 4*20 own
    CHECK(mt_atlas.isAllocated());
}

} // namespace

int main() {
    testLazyStandaloneAndFormats();
    testOverflowResetAndConcurrency();

    std::printf("image_atlas_v2 tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
