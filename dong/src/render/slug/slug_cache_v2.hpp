#pragma once

#include "slug_types.hpp"
#include "../../../backends/gpu/shaders/dong_shader_types_v2.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#if defined(__wasm__) && !defined(_REENTRANT)
#ifndef DONG_WASM_SHARED_MUTEX_COMPAT_DEFINED
#define DONG_WASM_SHARED_MUTEX_COMPAT_DEFINED
namespace dong::detail {
struct SharedMutexCompat {
    void lock() noexcept {}
    bool try_lock() noexcept { return true; }
    void unlock() noexcept {}
    void lock_shared() noexcept {}
    bool try_lock_shared() noexcept { return true; }
    void unlock_shared() noexcept {}
};
} // namespace dong::detail
namespace std {
using shared_mutex = ::dong::detail::SharedMutexCompat;
template <typename Mutex>
class shared_lock {
public:
    using mutex_type = Mutex;
    shared_lock() noexcept = default;
    explicit shared_lock(Mutex& m) noexcept : m_(&m), owns_(true) { m_->lock_shared(); }
    ~shared_lock() { if (owns_ && m_) m_->unlock_shared(); }
    shared_lock(const shared_lock&) = delete;
    shared_lock& operator=(const shared_lock&) = delete;
    void lock() noexcept { if (m_ && !owns_) { m_->lock_shared(); owns_ = true; } }
    void unlock() noexcept { if (m_ && owns_) { m_->unlock_shared(); owns_ = false; } }
    bool owns_lock() const noexcept { return owns_; }
    explicit operator bool() const noexcept { return owns_; }
private:
    Mutex* m_ = nullptr;
    bool owns_ = false;
};
} // namespace std
#endif
#else
#include "../../core/dong_mutex.hpp"
#ifndef DONG_WASM_SHARED_MUTEX_COMPAT_DEFINED
#define DONG_WASM_SHARED_MUTEX_COMPAT_DEFINED
namespace dong::detail {
using SharedMutexCompat = ::dong::SharedMutex;
} // namespace dong::detail
#endif
#endif
#include <unordered_map>
#include <vector>

namespace dong::render::slug {

// IEEE-754 binary32 <-> binary16 conversion (branch-safe, UB-free, round-to-nearest-even).
uint16_t floatToHalf(float value) noexcept;
float halfToFloat(uint16_t half) noexcept;

// Curve texture texel: RGBA16_FLOAT (8 bytes/texel vs 16 bytes/texel legacy RGBA32_FLOAT).
// Texel 0: (p0.x, p0.y, p1.x, p1.y)
// Texel 1: (p2.x, p2.y, 0,    0)
struct CurveTexelFP16 {
    uint16_t h[4] = {0, 0, 0, 0};
};
static_assert(sizeof(CurveTexelFP16) == 8, "CurveTexelFP16 must be 8 bytes");

// Band texture texel: RG16_UINT (4 bytes/texel vs 16 bytes/texel legacy RGBA32_FLOAT).
// Header: u[0] = curve_count, u[1] = offset_to_curve_list
// Entry:  u[0] = curve_loc_x, u[1] = curve_loc_y
struct BandTexelU16 {
    uint16_t u[2] = {0, 0};
};
static_assert(sizeof(BandTexelU16) == 4, "BandTexelU16 must be 4 bytes");

// FreeType-free cache key using a caller-assigned font identifier.
struct GlyphKeyV2 {
    uint64_t font_id = 0;
    uint32_t glyph_id = 0;

    bool operator==(const GlyphKeyV2& o) const noexcept {
        return font_id == o.font_id && glyph_id == o.glyph_id;
    }
};

struct GlyphKeyV2Hash {
    size_t operator()(const GlyphKeyV2& k) const noexcept {
        uint64_t x = k.font_id ^ (static_cast<uint64_t>(k.glyph_id) * 0x9e3779b97f4a7c15ULL);
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdULL;
        x ^= x >> 33;
        return static_cast<size_t>(x);
    }
};

// Half-open dirty row range [begin, end). Empty when begin >= end.
struct DirtyRowRange {
    uint32_t begin = 0;
    uint32_t end = 0;

    bool empty() const noexcept { return begin >= end; }
    uint32_t rowCount() const noexcept { return empty() ? 0u : (end - begin); }
    void merge(uint32_t row_begin, uint32_t row_end) noexcept {
        if (row_begin >= row_end) return;
        if (empty()) {
            begin = row_begin;
            end = row_end;
        } else {
            if (row_begin < begin) begin = row_begin;
            if (row_end > end) end = row_end;
        }
    }
};

// Value-copied metadata for a cached glyph (safe across concurrent eviction).
struct GlyphEntryV2 {
    BBox bbox;
    uint16_t band_loc_x = 0;
    uint16_t band_loc_y = 0;
    uint16_t hband_count = 0;
    uint16_t vband_count = 0;
    float band_scale_x = 0.0f;
    float band_scale_y = 0.0f;
    uint32_t curve_count = 0;
    uint32_t curve_texels_used = 0;
    uint32_t band_texels_used = 0;
    uint32_t curve_block = 0;
    uint32_t band_block = 0;
    uint64_t epoch = 0;
};

struct SlugCacheConfig {
    // Texture widths are locked to 4096 by kLogBandTextureWidth=12 in slug_text_v2.slang / buildBands.
    uint32_t curve_width = kMaxCurveTextureWidth;
    uint32_t curve_max_rows = kMaxCurveTextureHeight;
    uint32_t curve_hard_max_rows = 8192;
    uint32_t curve_block_rows = 64;

    uint32_t band_width = kMaxBandTextureWidth;
    uint32_t band_max_rows = kMaxBandTextureHeight;
    uint32_t band_hard_max_rows = 16384;
    uint32_t band_block_rows = 64;
};

struct SlugCacheStats {
    uint32_t cached_glyphs = 0;
    uint32_t curve_rows_allocated = 0;
    uint32_t band_rows_allocated = 0;
    uint32_t curve_max_rows = 0;
    uint32_t band_max_rows = 0;
    uint32_t curve_blocks_used = 0;
    uint32_t band_blocks_used = 0;
    uint64_t evictions = 0;
    uint64_t growths = 0;
    uint64_t epoch = 1;
    size_t curve_bytes_allocated = 0;
    size_t band_bytes_allocated = 0;
};

// Builds a 64-byte DongSlugGlyphInstanceV2 matching slug_text_v2.slang exactly.
//   rect:  logical screen-space quad bounds (x, y, w, h)
//   em_x0/y_top/x1/y_bottom: EM coordinates mapped to local (0,0)..(1,1).
//   color_rgba8: premultiplied 0xRRGGBBAA (matching dong_dom_abi.h).
DongSlugGlyphInstanceV2 buildGlyphInstanceV2(const GlyphEntryV2& entry,
                                             float rect_x, float rect_y, float rect_w, float rect_h,
                                             float em_x0, float em_y_top, float em_x1, float em_y_bottom,
                                             uint32_t color_rgba8,
                                             uint32_t clip_index = DONG_NO_CLIP_INDEX,
                                             uint8_t flags = 0) noexcept;

// Thread-safe Slug v2 glyph cache (FreeType-free):
//   - RGBA16_FLOAT curve texture (8 B/texel)
//   - RG16_UINT band texture (4 B/texel)
//   - Incremental dirty row ranges for partial GPU uploads
//   - LRU row-block eviction + cache epoch bump (never caches invalid tombstones)
//   - SharedMutexCompat: concurrent reads, exclusive lock only on insert/evict/clear
class SlugCacheV2 {
public:
    explicit SlugCacheV2(const SlugCacheConfig& config = {});
    ~SlugCacheV2() = default;

    SlugCacheV2(const SlugCacheV2&) = delete;
    SlugCacheV2& operator=(const SlugCacheV2&) = delete;

    // Frame-pinning guard: blocks accessed or inserted during current_frame_ are never
    // evicted mid-frame; if all blocks are pinned, the pool grows dynamically up to the
    // GPU texture cap (curve_hard_max_rows=8192 / band_hard_max_rows=16384).
    void beginFrame() noexcept;
    void beginFrame(uint64_t frame_id) noexcept;
    uint64_t currentFrame() const noexcept;

    // Lookup a cached glyph by value. Safe under concurrent eviction.
    bool getGlyph(uint64_t font_id, uint32_t glyph_id, GlyphEntryV2& out_entry) const;

    // Insert (or return existing) glyph from pre-extracted quadratic Beziers
    // (e.g. from hb_font_draw_glyph). Returns false for empty/degenerate outlines
    // or outlines exceeding a single block's capacity (never stores a tombstone).
    bool insertGlyph(uint64_t font_id, uint32_t glyph_id,
                     const std::vector<QuadraticBezier>& curves,
                     const BBox& bbox,
                     GlyphEntryV2& out_entry);

    // Atomic snapshot of Slug dirty state + allocated backing rows for GPU upload.
    struct SlugDirtySnapshot {
        uint32_t curve_allocated_rows = 0;
        uint32_t band_allocated_rows = 0;
        DirtyRowRange curve_dirty{};
        DirtyRowRange band_dirty{};
        uint64_t curve_dirty_gen = 0;
        uint64_t band_dirty_gen = 0;
        uint64_t epoch = 1;
    };

    // Dirty row intervals accumulated since the last clearDirtyRanges().
    DirtyRowRange getCurveDirtyRange() const;
    DirtyRowRange getBandDirtyRange() const;
    void clearDirtyRanges();

    // Atomically snapshot backing row counts, dirty ranges, and copy dirty (or full) rows under one lock.
    // Call commitUploadedDirty(snap, uploaded_curve, uploaded_band) only after GPU upload succeeds.
    SlugDirtySnapshot snapshotAndCopyDirty(uint32_t uploaded_curve_w, uint32_t uploaded_curve_h,
                                           uint32_t uploaded_band_w, uint32_t uploaded_band_h,
                                           std::vector<CurveTexelFP16>& out_curve,
                                           bool& out_curve_full,
                                           std::vector<BandTexelU16>& out_band,
                                           bool& out_band_full) const;
    void commitUploadedDirty(const SlugDirtySnapshot& snap, bool curve_ok, bool band_ok);

    // CPU backing texture dimensions and read access for GPU upload.
    uint32_t curveWidth() const noexcept { return cfg_.curve_width; }
    uint32_t curveAllocatedRows() const;
    uint32_t bandWidth() const noexcept { return cfg_.band_width; }
    uint32_t bandAllocatedRows() const;

    // Thread-safe snapshot copy of a row range [row_begin, row_end) into caller buffer.
    size_t copyCurveRows(uint32_t row_begin, uint32_t row_end, CurveTexelFP16* dst, size_t dst_count) const;
    size_t copyBandRows(uint32_t row_begin, uint32_t row_end, BandTexelU16* dst, size_t dst_count) const;

    uint64_t epoch() const;
    SlugCacheStats stats() const;
    void clear();

private:
    struct BlockState {
        uint32_t start_row = 0;
        uint32_t row_count = 0;
        uint32_t write_x = 0;
        uint32_t write_y = 0; // relative to start_row
        bool in_use = false;
        std::atomic<uint64_t> last_use{0};
        std::atomic<uint64_t> pinned_frame{0};
    };

    struct BlockPool {
        uint32_t width = 0;
        uint32_t max_rows = 0;
        uint32_t hard_max_rows = 0;
        uint32_t block_rows = 0;
        uint32_t allocated_rows = 0;
        uint32_t active_block = 0;
        std::vector<std::unique_ptr<BlockState>> blocks;
        DirtyRowRange dirty;
        uint64_t dirty_gen = 0;

        bool allocateContiguous(uint32_t texels_needed,
                                uint32_t& out_block,
                                uint32_t& out_x,
                                uint32_t& out_y);
        bool allocateRows(uint32_t rows_needed,
                          uint32_t& out_block,
                          uint32_t& out_start_row);
        bool pickEvictionVictim(uint64_t current_frame, uint32_t& out_victim) const;
        bool grow();
        void resetBlock(uint32_t block_idx);
    };

    void ensureCurveRows(uint32_t rows_needed);
    void ensureBandRows(uint32_t rows_needed);
    void evictCurveBlock(uint32_t block_idx);
    void evictBandBlock(uint32_t block_idx);
    bool allocateCurveWithEviction(uint32_t texels_needed, uint32_t& out_block, uint32_t& out_x, uint32_t& out_y);
    bool allocateCurveRowsWithEviction(uint32_t rows_needed, uint32_t& out_block, uint32_t& out_start_row);
    bool allocateBandWithEviction(uint32_t texels_needed, uint32_t& out_block, uint32_t& out_x, uint32_t& out_y);
    bool allocateBandRowsWithEviction(uint32_t rows_needed, uint32_t& out_block, uint32_t& out_start_row);

    SlugCacheConfig cfg_;
    mutable dong::detail::SharedMutexCompat mutex_;
    mutable std::atomic<uint64_t> access_clock_{1};
    std::atomic<uint64_t> current_frame_{0};

    std::unordered_map<GlyphKeyV2, GlyphEntryV2, GlyphKeyV2Hash> entries_;
    std::vector<CurveTexelFP16> curve_texels_;
    std::vector<BandTexelU16> band_texels_;

    BlockPool curve_pool_;
    BlockPool band_pool_;

    uint64_t epoch_ = 1;
    uint64_t evictions_ = 0;
    uint64_t growths_ = 0;
};

} // namespace dong::render::slug
