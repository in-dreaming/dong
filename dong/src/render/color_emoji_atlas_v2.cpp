#include "color_emoji_atlas_v2.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>

// Isolate stb_image in this TU with zero ODR clashes and PNG-from-memory only.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 8192

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#endif

#include "../../third_party/gpu_texture_compress/external/stb/stb_image.h"

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dong::render {

namespace {

// Convert straight-alpha RGBA8 pixels in-place to premultiplied RGBA8.
void premultiplyRgba8(uint8_t* rgba, size_t pixel_count) noexcept {
    for (size_t i = 0; i < pixel_count; ++i) {
        uint8_t* p = rgba + i * 4;
        const uint32_t a = p[3];
        if (a == 255u) continue;
        if (a == 0u) {
            p[0] = 0;
            p[1] = 0;
            p[2] = 0;
            continue;
        }
        p[0] = static_cast<uint8_t>((static_cast<uint32_t>(p[0]) * a + 127u) / 255u);
        p[1] = static_cast<uint8_t>((static_cast<uint32_t>(p[1]) * a + 127u) / 255u);
        p[2] = static_cast<uint8_t>((static_cast<uint32_t>(p[2]) * a + 127u) / 255u);
    }
}

// Simple area-box downscale on already premultiplied RGBA8 pixels.
std::vector<uint8_t> downscalePremulRgba8(const uint8_t* src,
                                          uint32_t sw, uint32_t sh,
                                          uint32_t dw, uint32_t dh) {
    std::vector<uint8_t> dst(static_cast<size_t>(dw) * dh * 4u, 0);
    for (uint32_t dy = 0; dy < dh; ++dy) {
        const uint32_t sy0 = (dy * sh) / dh;
        const uint32_t sy1 = std::max(sy0 + 1u, ((dy + 1u) * sh + dh - 1u) / dh);
        const uint32_t y_end = std::min(sy1, sh);
        for (uint32_t dx = 0; dx < dw; ++dx) {
            const uint32_t sx0 = (dx * sw) / dw;
            const uint32_t sx1 = std::max(sx0 + 1u, ((dx + 1u) * sw + dw - 1u) / dw);
            const uint32_t x_end = std::min(sx1, sw);

            uint32_t sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0, count = 0;
            for (uint32_t sy = sy0; sy < y_end; ++sy) {
                const uint8_t* row = src + (static_cast<size_t>(sy) * sw + sx0) * 4u;
                for (uint32_t sx = sx0; sx < x_end; ++sx) {
                    sum_r += row[0];
                    sum_g += row[1];
                    sum_b += row[2];
                    sum_a += row[3];
                    row += 4;
                    ++count;
                }
            }
            if (count > 0) {
                uint8_t* out = dst.data() + (static_cast<size_t>(dy) * dw + dx) * 4u;
                const uint32_t half = count / 2u;
                out[0] = static_cast<uint8_t>((sum_r + half) / count);
                out[1] = static_cast<uint8_t>((sum_g + half) / count);
                out[2] = static_cast<uint8_t>((sum_b + half) / count);
                out[3] = static_cast<uint8_t>((sum_a + half) / count);
            }
        }
    }
    return dst;
}

} // namespace

size_t EmojiAtlasKeyHash::operator()(const EmojiAtlasKey& k) const noexcept {
    size_t h = std::hash<uint64_t>{}(k.font_id);
    h ^= std::hash<uint32_t>{}(k.glyph_id) + 0x9e3779b9u + (h << 6) + (h >> 2);
    h ^= std::hash<uint16_t>{}(k.strike_ppem) + 0x9e3779b9u + (h << 6) + (h >> 2);
    return h;
}

ColorEmojiAtlasV2::ColorEmojiAtlasV2(const EmojiAtlasConfig& config)
    : config_(config),
      cursor_x_(config.padding),
      cursor_y_(config.padding) {}

bool ColorEmojiAtlasV2::ensureAllocatedLocked() {
    if (!pixels_.empty()) return true;
    if (config_.width == 0 || config_.height == 0) return false;

    const size_t w = static_cast<size_t>(config_.width);
    const size_t h = static_cast<size_t>(config_.height);
    if (w > std::numeric_limits<size_t>::max() / 4u / h) return false;

    const size_t total_bytes = w * h * 4u;
    pixels_.assign(total_bytes, 0u);
    cursor_x_ = config_.padding;
    cursor_y_ = config_.padding;
    shelf_height_ = 0;
    dirty_y_begin_ = 0;
    dirty_y_end_ = config_.height;
    dirty_generation_.fetch_add(1u, std::memory_order_release);
    return true;
}

void ColorEmojiAtlasV2::resetPageLocked() {
    entries_.clear();
    if (!pixels_.empty()) {
        std::memset(pixels_.data(), 0, pixels_.size());
    }
    cursor_x_ = config_.padding;
    cursor_y_ = config_.padding;
    shelf_height_ = 0;
    ++epoch_;
    ++reset_count_;
    if (!pixels_.empty()) {
        dirty_y_begin_ = 0;
        dirty_y_end_ = config_.height;
        dirty_generation_.fetch_add(1u, std::memory_order_release);
    } else {
        dirty_y_begin_ = 0;
        dirty_y_end_ = 0;
    }
}

void ColorEmojiAtlasV2::markDirtyLocked(uint32_t y_begin, uint32_t y_end) {
    if (y_begin >= y_end || config_.height == 0) return;
    y_end = std::min(y_end, config_.height);
    if (dirty_y_begin_ >= dirty_y_end_) {
        dirty_y_begin_ = y_begin;
        dirty_y_end_ = y_end;
    } else {
        dirty_y_begin_ = std::min(dirty_y_begin_, y_begin);
        dirty_y_end_ = std::max(dirty_y_end_, y_end);
    }
    dirty_generation_.fetch_add(1u, std::memory_order_release);
}

bool ColorEmojiAtlasV2::hasPinnedEntriesInCurrentFrameLocked() const noexcept {
    const uint64_t frame = current_frame_id_.load(std::memory_order_acquire);
    if (frame == 0u) return false;
    for (const auto& [k, ie] : entries_) {
        (void)k;
        if (ie.entry.valid && ie.last_used_frame == frame) {
            return true;
        }
    }
    return false;
}

bool ColorEmojiAtlasV2::tryEvictLruUnpinnedLocked(uint32_t w, uint32_t h,
                                                  uint32_t& out_x, uint32_t& out_y,
                                                  uint32_t& out_slot_w, uint32_t& out_slot_h) {
    const uint64_t frame = current_frame_id_.load(std::memory_order_acquire);
    auto best_it = entries_.end();
    uint64_t best_frame = std::numeric_limits<uint64_t>::max();
    uint64_t best_area = std::numeric_limits<uint64_t>::max();

    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        const InternalEntry& ie = it->second;
        if (!ie.entry.valid) continue;
        if (frame != 0u && ie.last_used_frame == frame) continue; // Never evict active-frame pinned entry
        if (ie.slot_w < w || ie.slot_h < h) continue;
        const uint64_t area = static_cast<uint64_t>(ie.slot_w) * static_cast<uint64_t>(ie.slot_h);
        if (ie.last_used_frame < best_frame ||
            (ie.last_used_frame == best_frame && area < best_area)) {
            best_frame = ie.last_used_frame;
            best_area = area;
            best_it = it;
        }
    }
    if (best_it == entries_.end()) return false;

    out_x = best_it->second.entry.x;
    out_y = best_it->second.entry.y;
    out_slot_w = best_it->second.slot_w;
    out_slot_h = best_it->second.slot_h;
    entries_.erase(best_it);
    return true;
}

bool ColorEmojiAtlasV2::packRectLocked(uint32_t w, uint32_t h,
                                       uint32_t& out_x, uint32_t& out_y) {
    const uint32_t pad = config_.padding;
    if (w == 0 || h == 0) return false;
    if (w > config_.width || h > config_.height) return false;
    if (pad * 2u >= config_.width || pad * 2u >= config_.height) return false;
    if (w > config_.width - pad * 2u || h > config_.height - pad * 2u) return false;

    // Wrap to next shelf if remaining width is insufficient.
    if (cursor_x_ + w + pad > config_.width) {
        cursor_x_ = pad;
        cursor_y_ += shelf_height_ + pad;
        shelf_height_ = 0;
    }

    if (cursor_y_ + h + pad > config_.height) {
        return false;  // Full page
    }

    out_x = cursor_x_;
    out_y = cursor_y_;
    cursor_x_ += w + pad;
    shelf_height_ = std::max(shelf_height_, h);
    return true;
}

bool ColorEmojiAtlasV2::find(const EmojiAtlasKey& key, EmojiAtlasEntry& out_entry) const {
    std::shared_lock<std::shared_mutex> read_lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end() || !it->second.entry.valid) return false;
    out_entry = it->second.entry;
    return true;
}

bool ColorEmojiAtlasV2::getOrInsertPng(const EmojiAtlasKey& key,
                                       const uint8_t* png_data,
                                       size_t png_size,
                                       EmojiAtlasEntry& out_entry) {
    out_entry = EmojiAtlasEntry{};
    if (!png_data || png_size == 0 || png_size > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    // Fast path: cache hit without touching stb_image or allocating pixels_.
    {
        std::shared_lock<std::shared_mutex> read_lock(mutex_);
        if (auto it = entries_.find(key); it != entries_.end() && it->second.entry.valid) {
            out_entry = it->second.entry;
            return true;
        }
    }

    // Decode PNG outside the lock so concurrent threads decode in parallel.
    int src_w = 0, src_h = 0, channels = 0;
    stbi_uc* decoded = stbi_load_from_memory(
        png_data, static_cast<int>(png_size), &src_w, &src_h, &channels, 4);
    if (!decoded || src_w <= 0 || src_h <= 0) {
        if (decoded) stbi_image_free(decoded);
        return false;
    }

    const uint32_t uw = static_cast<uint32_t>(src_w);
    const uint32_t uh = static_cast<uint32_t>(src_h);
    premultiplyRgba8(decoded, static_cast<size_t>(uw) * uh);

    uint32_t dst_w = uw;
    uint32_t dst_h = uh;
    std::vector<uint8_t> scaled;
    const uint8_t* upload_src = decoded;

    uint32_t cap = config_.max_glyph_dim;
    const uint32_t max_packable_w = (config_.width > config_.padding * 2u)
                                        ? (config_.width - config_.padding * 2u)
                                        : 0u;
    const uint32_t max_packable_h = (config_.height > config_.padding * 2u)
                                        ? (config_.height - config_.padding * 2u)
                                        : 0u;
    if (max_packable_w == 0 || max_packable_h == 0) {
        stbi_image_free(decoded);
        return false;
    }
    if (cap == 0 || cap > std::min(max_packable_w, max_packable_h)) {
        cap = std::min(max_packable_w, max_packable_h);
    }

    if (dst_w > cap || dst_h > cap) {
        const double scale = std::min(static_cast<double>(cap) / static_cast<double>(dst_w),
                                      static_cast<double>(cap) / static_cast<double>(dst_h));
        dst_w = std::max(1u, static_cast<uint32_t>(dst_w * scale + 0.5));
        dst_h = std::max(1u, static_cast<uint32_t>(dst_h * scale + 0.5));
        scaled = downscalePremulRgba8(decoded, uw, uh, dst_w, dst_h);
        upload_src = scaled.data();
    }

    std::unique_lock<std::shared_mutex> write_lock(mutex_);
    const uint64_t active_frame = current_frame_id_.load(std::memory_order_acquire);
    if (auto it = entries_.find(key); it != entries_.end() && it->second.entry.valid) {
        if (active_frame != 0u) it->second.last_used_frame = active_frame;
        out_entry = it->second.entry;
        stbi_image_free(decoded);
        return true;
    }

    if (!ensureAllocatedLocked()) {
        stbi_image_free(decoded);
        return false;
    }

    uint32_t px = 0, py = 0;
    uint32_t slot_w = dst_w;
    uint32_t slot_h = dst_h;
    bool reused_slot = false;
    if (!packRectLocked(dst_w, dst_h, px, py)) {
        if (hasPinnedEntriesInCurrentFrameLocked()) {
            // Active frame has pinned entries: try LRU eviction of unpinned entries only.
            if (!tryEvictLruUnpinnedLocked(dst_w, dst_h, px, py, slot_w, slot_h)) {
                stbi_image_free(decoded);
                return false;
            }
            reused_slot = true;
        } else {
            resetPageLocked();
            if (!packRectLocked(dst_w, dst_h, px, py)) {
                stbi_image_free(decoded);
                return false;
            }
        }
    }

    const size_t atlas_stride = static_cast<size_t>(config_.width) * 4u;
    if (reused_slot) {
        const size_t clear_bytes = static_cast<size_t>(slot_w) * 4u;
        for (uint32_t row = 0; row < slot_h; ++row) {
            std::memset(pixels_.data() + static_cast<size_t>(py + row) * atlas_stride +
                            static_cast<size_t>(px) * 4u,
                        0, clear_bytes);
        }
    }

    const size_t row_bytes = static_cast<size_t>(dst_w) * 4u;
    for (uint32_t row = 0; row < dst_h; ++row) {
        uint8_t* dst_ptr = pixels_.data() + static_cast<size_t>(py + row) * atlas_stride +
                           static_cast<size_t>(px) * 4u;
        const uint8_t* src_ptr = upload_src + static_cast<size_t>(row) * row_bytes;
        std::memcpy(dst_ptr, src_ptr, row_bytes);
    }

    const uint32_t dy0 = (py > 0) ? (py - 1u) : 0u;
    const uint32_t dy1 = std::min(config_.height, py + std::max(dst_h, slot_h) + 1u);
    markDirtyLocked(dy0, dy1);

    const float inv_w = 1.0f / static_cast<float>(config_.width);
    const float inv_h = 1.0f / static_cast<float>(config_.height);

    EmojiAtlasEntry entry;
    entry.x = px;
    entry.y = py;
    entry.width = dst_w;
    entry.height = dst_h;
    entry.src_width = uw;
    entry.src_height = uh;
    entry.u0 = static_cast<float>(px) * inv_w;
    entry.v0 = static_cast<float>(py) * inv_h;
    entry.u1 = static_cast<float>(px + dst_w) * inv_w;
    entry.v1 = static_cast<float>(py + dst_h) * inv_h;
    entry.epoch = epoch_;
    entry.valid = true;

    entries_[key] = InternalEntry{entry, slot_w, slot_h, active_frame};
    out_entry = entry;

    stbi_image_free(decoded);
    return true;
}

EmojiDirtyRange ColorEmojiAtlasV2::getDirtyRange() const {
    std::shared_lock<std::shared_mutex> read_lock(mutex_);
    return EmojiDirtyRange{dirty_y_begin_, dirty_y_end_};
}

void ColorEmojiAtlasV2::clearDirtyRange() {
    std::unique_lock<std::shared_mutex> write_lock(mutex_);
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
}

uint64_t ColorEmojiAtlasV2::dirtyGeneration() const noexcept {
    return dirty_generation_.load(std::memory_order_acquire);
}

bool ColorEmojiAtlasV2::clearDirtyRangeIfGeneration(uint64_t gen) noexcept {
    std::unique_lock<std::shared_mutex> write_lock(mutex_);
    if (dirty_generation_.load(std::memory_order_acquire) != gen) {
        return false;
    }
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
    return true;
}

void ColorEmojiAtlasV2::beginFrame(uint64_t frame_id) noexcept {
    current_frame_id_.store(frame_id, std::memory_order_release);
}

bool ColorEmojiAtlasV2::pinEntry(const EmojiAtlasKey& key) noexcept {
    std::unique_lock<std::shared_mutex> write_lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end() || !it->second.entry.valid) return false;
    it->second.last_used_frame = current_frame_id_.load(std::memory_order_acquire);
    return true;
}

uint64_t ColorEmojiAtlasV2::currentFrame() const noexcept {
    return current_frame_id_.load(std::memory_order_acquire);
}

bool ColorEmojiAtlasV2::copyRows(uint32_t y_begin,
                                 uint32_t y_end,
                                 std::vector<uint8_t>& out_rgba) const {
    out_rgba.clear();
    std::shared_lock<std::shared_mutex> read_lock(mutex_);
    if (pixels_.empty() || y_begin >= y_end || y_end > config_.height) return false;
    const size_t stride = static_cast<size_t>(config_.width) * 4u;
    const size_t byte_count = static_cast<size_t>(y_end - y_begin) * stride;
    out_rgba.resize(byte_count);
    std::memcpy(out_rgba.data(), pixels_.data() + static_cast<size_t>(y_begin) * stride, byte_count);
    return true;
}

void ColorEmojiAtlasV2::release() {
    std::unique_lock<std::shared_mutex> write_lock(mutex_);
    entries_.clear();
    std::vector<uint8_t>().swap(pixels_);
    cursor_x_ = config_.padding;
    cursor_y_ = config_.padding;
    shelf_height_ = 0;
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
    ++epoch_;
    dirty_generation_.fetch_add(1u, std::memory_order_release);
}

void ColorEmojiAtlasV2::resetPage() {
    std::unique_lock<std::shared_mutex> write_lock(mutex_);
    resetPageLocked();
}

bool ColorEmojiAtlasV2::isAllocated() const {
    std::shared_lock<std::shared_mutex> read_lock(mutex_);
    return !pixels_.empty();
}

uint64_t ColorEmojiAtlasV2::getEpoch() const {
    std::shared_lock<std::shared_mutex> read_lock(mutex_);
    return epoch_;
}

EmojiAtlasStats ColorEmojiAtlasV2::getStats() const {
    std::shared_lock<std::shared_mutex> read_lock(mutex_);
    EmojiAtlasStats st;
    st.width = config_.width;
    st.height = config_.height;
    st.entry_count = entries_.size();
    st.allocated_bytes = pixels_.capacity();
    st.epoch = epoch_;
    st.reset_count = reset_count_;
    st.allocated = !pixels_.empty();
    return st;
}

} // namespace dong::render
