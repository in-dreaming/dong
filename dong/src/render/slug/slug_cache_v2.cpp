#include "slug_cache_v2.hpp"
#include "slug_band_builder.hpp"
#include "slug_curve_encoder.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace dong::render::slug {

namespace {

uint32_t floatBits(float f) noexcept {
    uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

float bitsFloat(uint32_t u) noexcept {
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

} // namespace

// Deterministic IEEE-754 binary32 -> binary16 (round-to-nearest-even).
uint16_t floatToHalf(float value) noexcept {
    const uint32_t f = floatBits(value);
    const uint32_t sign = (f >> 16) & 0x8000u;
    const int32_t exp = static_cast<int32_t>((f >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = f & 0x007FFFFFu;

    // NaN or Inf
    if (((f >> 23) & 0xFFu) == 0xFFu) {
        if (mant != 0) {
            // Preserve quiet NaN payload marker.
            return static_cast<uint16_t>(sign | 0x7E00u | (mant >> 13));
        }
        return static_cast<uint16_t>(sign | 0x7C00u);
    }

    // Overflow -> Inf
    if (exp >= 31) {
        return static_cast<uint16_t>(sign | 0x7C00u);
    }

    // Subnormal or underflow to zero
    if (exp <= 0) {
        if (exp < -10) {
            return static_cast<uint16_t>(sign);
        }
        mant |= 0x00800000u;
        const uint32_t shift = static_cast<uint32_t>(14 - exp); // [14..24]
        const uint32_t half_mant = mant >> shift;
        const uint32_t rem = mant & ((1u << shift) - 1u);
        const uint32_t halfway = 1u << (shift - 1u);
        const uint32_t round_up = (rem > halfway) || (rem == halfway && (half_mant & 1u) != 0u);
        return static_cast<uint16_t>(sign | (half_mant + round_up));
    }

    // Normalized float16 with round-to-nearest-even.
    const uint32_t half_mant = mant >> 13;
    const uint32_t rem = mant & 0x1FFFu;
    const uint32_t round_up = (rem > 0x1000u) || (rem == 0x1000u && (half_mant & 1u) != 0u);
    uint32_t out = sign | (static_cast<uint32_t>(exp) << 10) | half_mant;
    out += round_up;
    // Note: if half_mant was 0x3FF and rounded up, carry increments exp cleanly (and 31 -> Inf 0x7C00).
    return static_cast<uint16_t>(out);
}

// Deterministic IEEE-754 binary16 -> binary32.
float halfToFloat(uint16_t h) noexcept {
    const uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16;
    uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x03FFu;

    if (exp == 0) {
        if (mant == 0) {
            return bitsFloat(sign);
        }
        // Normalize subnormal.
        exp = 1;
        while ((mant & 0x0400u) == 0u) {
            mant <<= 1;
            --exp;
        }
        mant &= 0x03FFu;
        const uint32_t f_exp = exp + (127 - 15);
        return bitsFloat(sign | (f_exp << 23) | (mant << 13));
    }

    if (exp == 31) {
        if (mant == 0) {
            return bitsFloat(sign | 0x7F800000u);
        }
        return bitsFloat(sign | 0x7FC00000u | (mant << 13));
    }

    const uint32_t f_exp = exp + (127 - 15);
    return bitsFloat(sign | (f_exp << 23) | (mant << 13));
}

DongSlugGlyphInstanceV2 buildGlyphInstanceV2(const GlyphEntryV2& entry,
                                             float rect_x, float rect_y, float rect_w, float rect_h,
                                             float em_x0, float em_y_top, float em_x1, float em_y_bottom,
                                             uint32_t color_rgba8,
                                             uint32_t clip_index,
                                             uint8_t flags) noexcept {
    DongSlugGlyphInstanceV2 inst{};
    inst.rect[0] = rect_x;
    inst.rect[1] = rect_y;
    inst.rect[2] = rect_w;
    inst.rect[3] = rect_h;

    inst.em_rect[0] = em_x0;
    inst.em_rect[1] = em_y_top;
    inst.em_rect[2] = em_x1;
    inst.em_rect[3] = em_y_bottom;

    inst.band_transform[0] = entry.band_scale_x;
    inst.band_transform[1] = entry.band_scale_y;
    inst.band_transform[2] = -entry.bbox.min_x * entry.band_scale_x;
    inst.band_transform[3] = -entry.bbox.min_y * entry.band_scale_y;

    const uint32_t vband_max = (entry.vband_count > 0) ? static_cast<uint32_t>(entry.vband_count - 1u) : 0u;
    const uint32_t hband_max = (entry.hband_count > 0) ? static_cast<uint32_t>(entry.hband_count - 1u) : 0u;

    inst.packed_glyph_loc = static_cast<uint32_t>(entry.band_loc_x) |
                            (static_cast<uint32_t>(entry.band_loc_y) << 16);
    inst.packed_band_max = (vband_max & 0xFFFFu) |
                           ((hband_max & 0xFFu) << 16) |
                           (static_cast<uint32_t>(flags) << 24);
    inst.color_rgba8 = color_rgba8;
    inst.clip_index = clip_index;
    return inst;
}

bool SlugCacheV2::BlockPool::allocateContiguous(uint32_t texels_needed,
                                                uint32_t& out_block,
                                                uint32_t& out_x,
                                                uint32_t& out_y) {
    // Keep every glyph allocation on a single row so curveLoc.x + 1 and band headers never wrap OOB.
    if (texels_needed == 0 || texels_needed > width || blocks.empty()) {
        return false;
    }

    auto try_block = [&](uint32_t bi) -> bool {
        BlockState& b = *blocks[bi];
        if (!b.in_use) {
            b.in_use = true;
            b.write_x = 0;
            b.write_y = 0;
        }
        uint32_t x = b.write_x;
        uint32_t y = b.write_y;
        if (x + texels_needed > width) {
            x = 0;
            ++y;
        }
        if (y >= b.row_count) {
            return false;
        }
        b.write_x = x + texels_needed;
        b.write_y = y;
        out_block = bi;
        out_x = x;
        out_y = b.start_row + y;
        active_block = bi;
        return true;
    };

    if (active_block < blocks.size() && blocks[active_block]->in_use && try_block(active_block)) {
        return true;
    }
    for (uint32_t bi = 0; bi < static_cast<uint32_t>(blocks.size()); ++bi) {
        if (!blocks[bi]->in_use && try_block(bi)) {
            return true;
        }
    }
    return false;
}

uint32_t SlugCacheV2::BlockPool::pickEvictionVictim() const {
    uint32_t victim = 0;
    uint64_t oldest = UINT64_MAX;
    for (uint32_t bi = 0; bi < static_cast<uint32_t>(blocks.size()); ++bi) {
        const uint64_t lu = blocks[bi]->last_use.load(std::memory_order_relaxed);
        if (lu < oldest) {
            oldest = lu;
            victim = bi;
        }
    }
    return victim;
}

void SlugCacheV2::BlockPool::resetBlock(uint32_t block_idx) {
    BlockState& b = *blocks[block_idx];
    b.write_x = 0;
    b.write_y = 0;
    b.in_use = false;
    b.last_use.store(0, std::memory_order_relaxed);
    dirty.merge(b.start_row, b.start_row + b.row_count);
    ++dirty_gen;
}

SlugCacheV2::SlugCacheV2(const SlugCacheConfig& config) : cfg_(config) {
    // GPU shaders assume width=4096 (kLogBandTextureWidth=12), validated on GPU upload.
    // Clamp non-positive or oversized widths while allowing smaller CPU pools for unit tests.
    if (cfg_.curve_width == 0 || cfg_.curve_width > kMaxCurveTextureWidth) {
        cfg_.curve_width = kMaxCurveTextureWidth;
    }
    if (cfg_.curve_max_rows == 0) cfg_.curve_max_rows = 1;
    if (cfg_.curve_block_rows == 0 || cfg_.curve_block_rows > cfg_.curve_max_rows) {
        cfg_.curve_block_rows = cfg_.curve_max_rows;
    }
    if (cfg_.band_width == 0 || cfg_.band_width > kMaxBandTextureWidth) {
        cfg_.band_width = kMaxBandTextureWidth;
    }
    if (cfg_.band_max_rows == 0) cfg_.band_max_rows = 1;
    if (cfg_.band_block_rows == 0 || cfg_.band_block_rows > cfg_.band_max_rows) {
        cfg_.band_block_rows = cfg_.band_max_rows;
    }

    auto init_pool = [](BlockPool& pool, uint32_t width, uint32_t max_rows, uint32_t block_rows) {
        pool.width = width;
        pool.max_rows = max_rows;
        pool.block_rows = block_rows;
        for (uint32_t row = 0; row < max_rows; row += block_rows) {
            auto blk = std::make_unique<BlockState>();
            blk->start_row = row;
            blk->row_count = std::min(block_rows, max_rows - row);
            pool.blocks.push_back(std::move(blk));
        }
    };

    init_pool(curve_pool_, cfg_.curve_width, cfg_.curve_max_rows, cfg_.curve_block_rows);
    init_pool(band_pool_, cfg_.band_width, cfg_.band_max_rows, cfg_.band_block_rows);
}

bool SlugCacheV2::getGlyph(uint64_t font_id, uint32_t glyph_id, GlyphEntryV2& out_entry) const {
    const GlyphKeyV2 key{font_id, glyph_id};
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return false;
    }
    out_entry = it->second;
    const uint64_t tick = access_clock_.fetch_add(1, std::memory_order_relaxed);
    if (out_entry.curve_block < curve_pool_.blocks.size()) {
        curve_pool_.blocks[out_entry.curve_block]->last_use.store(tick, std::memory_order_relaxed);
    }
    if (out_entry.band_block < band_pool_.blocks.size()) {
        band_pool_.blocks[out_entry.band_block]->last_use.store(tick, std::memory_order_relaxed);
    }
    return true;
}

void SlugCacheV2::ensureCurveRows(uint32_t rows_needed) {
    if (rows_needed <= curve_pool_.allocated_rows) return;
    const uint32_t target = std::min(rows_needed, cfg_.curve_max_rows);
    const size_t new_size = static_cast<size_t>(target) * cfg_.curve_width;
    curve_texels_.resize(new_size);
    curve_pool_.allocated_rows = target;
}

void SlugCacheV2::ensureBandRows(uint32_t rows_needed) {
    if (rows_needed <= band_pool_.allocated_rows) return;
    const uint32_t target = std::min(rows_needed, cfg_.band_max_rows);
    const size_t new_size = static_cast<size_t>(target) * cfg_.band_width;
    band_texels_.resize(new_size);
    band_pool_.allocated_rows = target;
}

void SlugCacheV2::evictCurveBlock(uint32_t block_idx) {
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->second.curve_block == block_idx) {
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
    const BlockState& b = *curve_pool_.blocks[block_idx];
    const size_t row_begin = static_cast<size_t>(b.start_row) * cfg_.curve_width;
    const size_t row_end = static_cast<size_t>(b.start_row + b.row_count) * cfg_.curve_width;
    if (row_end <= curve_texels_.size()) {
        std::fill(curve_texels_.begin() + static_cast<ptrdiff_t>(row_begin),
                  curve_texels_.begin() + static_cast<ptrdiff_t>(row_end),
                  CurveTexelFP16{});
    }
    curve_pool_.resetBlock(block_idx);
    ++epoch_;
    ++evictions_;
}

void SlugCacheV2::evictBandBlock(uint32_t block_idx) {
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->second.band_block == block_idx) {
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
    const BlockState& b = *band_pool_.blocks[block_idx];
    const size_t row_begin = static_cast<size_t>(b.start_row) * cfg_.band_width;
    const size_t row_end = static_cast<size_t>(b.start_row + b.row_count) * cfg_.band_width;
    if (row_end <= band_texels_.size()) {
        std::fill(band_texels_.begin() + static_cast<ptrdiff_t>(row_begin),
                  band_texels_.begin() + static_cast<ptrdiff_t>(row_end),
                  BandTexelU16{});
    }
    band_pool_.resetBlock(block_idx);
    ++epoch_;
    ++evictions_;
}

bool SlugCacheV2::allocateCurveWithEviction(uint32_t texels_needed, uint32_t& out_block,
                                            uint32_t& out_x, uint32_t& out_y) {
    if (curve_pool_.allocateContiguous(texels_needed, out_block, out_x, out_y)) {
        return true;
    }
    if (texels_needed == 0 || texels_needed > cfg_.curve_width || curve_pool_.blocks.empty()) {
        return false;
    }
    const uint32_t victim = curve_pool_.pickEvictionVictim();
    evictCurveBlock(victim);
    return curve_pool_.allocateContiguous(texels_needed, out_block, out_x, out_y);
}

bool SlugCacheV2::allocateBandWithEviction(uint32_t texels_needed, uint32_t& out_block,
                                           uint32_t& out_x, uint32_t& out_y) {
    if (band_pool_.allocateContiguous(texels_needed, out_block, out_x, out_y)) {
        return true;
    }
    if (texels_needed == 0 || texels_needed > cfg_.band_width || band_pool_.blocks.empty()) {
        return false;
    }
    const uint32_t victim = band_pool_.pickEvictionVictim();
    evictBandBlock(victim);
    return band_pool_.allocateContiguous(texels_needed, out_block, out_x, out_y);
}

bool SlugCacheV2::insertGlyph(uint64_t font_id, uint32_t glyph_id,
                              const std::vector<QuadraticBezier>& curves,
                              const BBox& bbox,
                              GlyphEntryV2& out_entry) {
    if (curves.empty() || !bbox.valid()) {
        return false;
    }

    const GlyphKeyV2 key{font_id, glyph_id};
    // Fast read path.
    {
        std::shared_lock<std::shared_mutex> rlock(mutex_);
        auto it = entries_.find(key);
        if (it != entries_.end()) {
            out_entry = it->second;
            const uint64_t tick = access_clock_.fetch_add(1, std::memory_order_relaxed);
            curve_pool_.blocks[out_entry.curve_block]->last_use.store(tick, std::memory_order_relaxed);
            band_pool_.blocks[out_entry.band_block]->last_use.store(tick, std::memory_order_relaxed);
            return true;
        }
    }

    // Encode curves and build bands outside the lock (pure CPU work).
    CurveEncodeResult curve_enc = encodeCurves(curves);
    if (curve_enc.texels_used == 0 || curve_enc.texels_used > cfg_.curve_width) {
        return false;
    }

    // Build bands with local base (0, 0) first to know exact band texel count.
    BandBuildResult band_probe = buildBands(curves, curve_enc, bbox, 0, 0);
    if (band_probe.texels_used == 0 || band_probe.texels_used > cfg_.band_width) {
        return false;
    }

    std::unique_lock<std::shared_mutex> wlock(mutex_);
    // Double-check after acquiring write lock.
    auto existing = entries_.find(key);
    if (existing != entries_.end()) {
        out_entry = existing->second;
        const uint64_t tick = access_clock_.fetch_add(1, std::memory_order_relaxed);
        curve_pool_.blocks[out_entry.curve_block]->last_use.store(tick, std::memory_order_relaxed);
        band_pool_.blocks[out_entry.band_block]->last_use.store(tick, std::memory_order_relaxed);
        return true;
    }

    uint32_t curve_block = 0, curve_x = 0, curve_y = 0;
    if (!allocateCurveWithEviction(curve_enc.texels_used, curve_block, curve_x, curve_y)) {
        return false;
    }
    const uint32_t saved_curve_write_x = curve_pool_.blocks[curve_block]->write_x;
    const uint32_t saved_curve_write_y = curve_pool_.blocks[curve_block]->write_y;

    uint32_t band_block = 0, band_x = 0, band_y = 0;
    if (!allocateBandWithEviction(band_probe.texels_used, band_block, band_x, band_y)) {
        // Rewind the curve block bump pointer so failed band allocation doesn't leak curve texels.
        auto& cb = *curve_pool_.blocks[curve_block];
        if (cb.write_y == saved_curve_write_y &&
            cb.write_x == saved_curve_write_x &&
            cb.write_x >= curve_enc.texels_used) {
            cb.write_x -= curve_enc.texels_used;
        }
        return false;
    }

    // Rebase band curve coordinates directly to allocated (curve_x, curve_y) (same row guaranteed!).
    const uint32_t header_count = static_cast<uint32_t>(band_probe.hband_count) +
                                  static_cast<uint32_t>(band_probe.vband_count);
    for (uint32_t i = header_count; i < band_probe.texels_used; ++i) {
        band_probe.texels[i].u[0] = static_cast<uint16_t>(band_probe.texels[i].u[0] + curve_x);
        band_probe.texels[i].u[1] = static_cast<uint16_t>(curve_y);
    }

    ensureCurveRows(curve_y + 1);
    ensureBandRows(band_y + 1);

    const size_t curve_base = static_cast<size_t>(curve_y) * cfg_.curve_width + curve_x;
    for (uint32_t i = 0; i < curve_enc.texels_used; ++i) {
        const auto& src = curve_enc.texels[i].data;
        curve_texels_[curve_base + i] = CurveTexelFP16{{
            floatToHalf(src[0]),
            floatToHalf(src[1]),
            floatToHalf(src[2]),
            floatToHalf(src[3]),
        }};
    }
    curve_pool_.dirty.merge(curve_y, curve_y + 1);
    ++curve_pool_.dirty_gen;

    const size_t band_base = static_cast<size_t>(band_y) * cfg_.band_width + band_x;
    for (uint32_t i = 0; i < band_probe.texels_used; ++i) {
        band_texels_[band_base + i] = BandTexelU16{{
            band_probe.texels[i].u[0],
            band_probe.texels[i].u[1],
        }};
    }
    band_pool_.dirty.merge(band_y, band_y + 1);
    ++band_pool_.dirty_gen;

    const uint64_t tick = access_clock_.fetch_add(1, std::memory_order_relaxed);
    curve_pool_.blocks[curve_block]->last_use.store(tick, std::memory_order_relaxed);
    band_pool_.blocks[band_block]->last_use.store(tick, std::memory_order_relaxed);

    GlyphEntryV2 entry{};
    entry.bbox = bbox;
    entry.band_loc_x = static_cast<uint16_t>(band_x);
    entry.band_loc_y = static_cast<uint16_t>(band_y);
    entry.hband_count = band_probe.hband_count;
    entry.vband_count = band_probe.vband_count;
    entry.band_scale_x = band_probe.band_scale_x;
    entry.band_scale_y = band_probe.band_scale_y;
    entry.curve_count = static_cast<uint32_t>(curves.size());
    entry.curve_texels_used = curve_enc.texels_used;
    entry.band_texels_used = band_probe.texels_used;
    entry.curve_block = curve_block;
    entry.band_block = band_block;
    entry.epoch = epoch_;

    entries_[key] = entry;
    out_entry = entry;
    return true;
}

DirtyRowRange SlugCacheV2::getCurveDirtyRange() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return curve_pool_.dirty;
}

DirtyRowRange SlugCacheV2::getBandDirtyRange() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return band_pool_.dirty;
}

void SlugCacheV2::clearDirtyRanges() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    curve_pool_.dirty = {};
    band_pool_.dirty = {};
}

SlugCacheV2::SlugDirtySnapshot SlugCacheV2::snapshotAndCopyDirty(
    uint32_t uploaded_curve_w, uint32_t uploaded_curve_h,
    uint32_t uploaded_band_w, uint32_t uploaded_band_h,
    std::vector<CurveTexelFP16>& out_curve,
    bool& out_curve_full,
    std::vector<BandTexelU16>& out_band,
    bool& out_band_full) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    SlugDirtySnapshot snap{};
    snap.curve_allocated_rows = curve_pool_.allocated_rows;
    snap.band_allocated_rows = band_pool_.allocated_rows;
    snap.curve_dirty = curve_pool_.dirty;
    snap.band_dirty = band_pool_.dirty;
    snap.curve_dirty_gen = curve_pool_.dirty_gen;
    snap.band_dirty_gen = band_pool_.dirty_gen;
    snap.epoch = epoch_;

    out_curve_full = (snap.curve_allocated_rows > 0) &&
                     (uploaded_curve_w != cfg_.curve_width || snap.curve_allocated_rows > uploaded_curve_h);
    out_band_full = (snap.band_allocated_rows > 0) &&
                    (uploaded_band_w != cfg_.band_width || snap.band_allocated_rows > uploaded_band_h);

    if (out_curve_full) {
        const size_t count = static_cast<size_t>(cfg_.curve_width) * snap.curve_allocated_rows;
        out_curve.resize(count);
        std::memcpy(out_curve.data(), curve_texels_.data(), count * sizeof(CurveTexelFP16));
    } else if (!snap.curve_dirty.empty() && snap.curve_allocated_rows > 0) {
        const uint32_t end = std::min(snap.curve_dirty.end, snap.curve_allocated_rows);
        if (end > snap.curve_dirty.begin) {
            const size_t offset = static_cast<size_t>(snap.curve_dirty.begin) * cfg_.curve_width;
            const size_t count = static_cast<size_t>(end - snap.curve_dirty.begin) * cfg_.curve_width;
            out_curve.resize(count);
            std::memcpy(out_curve.data(), curve_texels_.data() + offset, count * sizeof(CurveTexelFP16));
            snap.curve_dirty.end = end;
        } else {
            snap.curve_dirty = {};
            out_curve.clear();
        }
    } else {
        out_curve.clear();
    }

    if (out_band_full) {
        const size_t count = static_cast<size_t>(cfg_.band_width) * snap.band_allocated_rows;
        out_band.resize(count);
        std::memcpy(out_band.data(), band_texels_.data(), count * sizeof(BandTexelU16));
    } else if (!snap.band_dirty.empty() && snap.band_allocated_rows > 0) {
        const uint32_t end = std::min(snap.band_dirty.end, snap.band_allocated_rows);
        if (end > snap.band_dirty.begin) {
            const size_t offset = static_cast<size_t>(snap.band_dirty.begin) * cfg_.band_width;
            const size_t count = static_cast<size_t>(end - snap.band_dirty.begin) * cfg_.band_width;
            out_band.resize(count);
            std::memcpy(out_band.data(), band_texels_.data() + offset, count * sizeof(BandTexelU16));
            snap.band_dirty.end = end;
        } else {
            snap.band_dirty = {};
            out_band.clear();
        }
    } else {
        out_band.clear();
    }
    return snap;
}

void SlugCacheV2::commitUploadedDirty(const SlugDirtySnapshot& snap, bool curve_ok, bool band_ok) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (curve_ok && curve_pool_.dirty_gen == snap.curve_dirty_gen) {
        curve_pool_.dirty = {};
    }
    if (band_ok && band_pool_.dirty_gen == snap.band_dirty_gen) {
        band_pool_.dirty = {};
    }
}

uint32_t SlugCacheV2::curveAllocatedRows() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return curve_pool_.allocated_rows;
}

uint32_t SlugCacheV2::bandAllocatedRows() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return band_pool_.allocated_rows;
}

size_t SlugCacheV2::copyCurveRows(uint32_t row_begin, uint32_t row_end,
                                  CurveTexelFP16* dst, size_t dst_count) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (!dst || row_begin >= row_end || row_begin >= curve_pool_.allocated_rows) return 0;
    const uint32_t clamped_end = std::min(row_end, curve_pool_.allocated_rows);
    const size_t offset = static_cast<size_t>(row_begin) * cfg_.curve_width;
    const size_t count = std::min(static_cast<size_t>(clamped_end - row_begin) * cfg_.curve_width, dst_count);
    std::memcpy(dst, curve_texels_.data() + offset, count * sizeof(CurveTexelFP16));
    return count;
}

size_t SlugCacheV2::copyBandRows(uint32_t row_begin, uint32_t row_end,
                                 BandTexelU16* dst, size_t dst_count) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (!dst || row_begin >= row_end || row_begin >= band_pool_.allocated_rows) return 0;
    const uint32_t clamped_end = std::min(row_end, band_pool_.allocated_rows);
    const size_t offset = static_cast<size_t>(row_begin) * cfg_.band_width;
    const size_t count = std::min(static_cast<size_t>(clamped_end - row_begin) * cfg_.band_width, dst_count);
    std::memcpy(dst, band_texels_.data() + offset, count * sizeof(BandTexelU16));
    return count;
}

uint64_t SlugCacheV2::epoch() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return epoch_;
}

SlugCacheStats SlugCacheV2::stats() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    SlugCacheStats s{};
    s.cached_glyphs = static_cast<uint32_t>(entries_.size());
    s.curve_rows_allocated = curve_pool_.allocated_rows;
    s.band_rows_allocated = band_pool_.allocated_rows;
    for (const auto& b : curve_pool_.blocks) {
        if (b->in_use) ++s.curve_blocks_used;
    }
    for (const auto& b : band_pool_.blocks) {
        if (b->in_use) ++s.band_blocks_used;
    }
    s.evictions = evictions_;
    s.epoch = epoch_;
    s.curve_bytes_allocated = curve_texels_.size() * sizeof(CurveTexelFP16);
    s.band_bytes_allocated = band_texels_.size() * sizeof(BandTexelU16);
    return s;
}

void SlugCacheV2::clear() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    entries_.clear();
    curve_texels_.clear();
    band_texels_.clear();
    curve_pool_.allocated_rows = 0;
    curve_pool_.active_block = 0;
    curve_pool_.dirty = {};
    for (auto& b : curve_pool_.blocks) {
        b->write_x = 0;
        b->write_y = 0;
        b->in_use = false;
        b->last_use.store(0, std::memory_order_relaxed);
    }
    band_pool_.allocated_rows = 0;
    band_pool_.active_block = 0;
    band_pool_.dirty = {};
    for (auto& b : band_pool_.blocks) {
        b->write_x = 0;
        b->write_y = 0;
        b->in_use = false;
        b->last_use.store(0, std::memory_order_relaxed);
    }
    ++epoch_;
}

} // namespace dong::render::slug
