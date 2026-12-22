#include "image_atlas_v2.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>

// Isolated single-TU stb_image (zero ODR conflict with color_emoji_atlas_v2.cpp
// or texture_loader.cpp). Memory-only decode supporting PNG/JPEG/BMP/GIF/TGA.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_MAX_DIMENSIONS 8192

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#endif

#include "../../third_party/gpu_texture_compress/external/stb/stb_image.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace dong::render {

namespace {

inline bool shouldBypassAtlas(const ImageAtlasConfig& cfg, uint32_t w, uint32_t h) noexcept {
    if (w == 0 || h == 0) return false;
    if (cfg.oversize_threshold > 0 && (w > cfg.oversize_threshold || h > cfg.oversize_threshold)) {
        return true;
    }
    const uint64_t pad2 = static_cast<uint64_t>(cfg.padding) * 2u;
    return (static_cast<uint64_t>(w) + pad2 > cfg.width) ||
           (static_cast<uint64_t>(h) + pad2 > cfg.height);
}

} // namespace

ImageAtlasV2::ImageAtlasV2(const ImageAtlasConfig& config)
    : config_(config) {
    // Reserve index 0 as invalid sentinel.
    slots_.push_back(Slot{});
}

void ImageAtlasV2::premultiplyRgba8(const uint8_t* src,
                                    uint8_t* dst,
                                    size_t pixel_count) noexcept {
    if (!src || !dst) return;
    for (size_t i = 0; i < pixel_count; ++i) {
        const size_t off = i * 4u;
        const uint32_t a = src[off + 3u];
        if (a == 255u) {
            dst[off + 0u] = src[off + 0u];
            dst[off + 1u] = src[off + 1u];
            dst[off + 2u] = src[off + 2u];
            dst[off + 3u] = 255u;
        } else if (a == 0u) {
            dst[off + 0u] = 0u;
            dst[off + 1u] = 0u;
            dst[off + 2u] = 0u;
            dst[off + 3u] = 0u;
        } else {
            dst[off + 0u] = static_cast<uint8_t>((static_cast<uint32_t>(src[off + 0u]) * a + 127u) / 255u);
            dst[off + 1u] = static_cast<uint8_t>((static_cast<uint32_t>(src[off + 1u]) * a + 127u) / 255u);
            dst[off + 2u] = static_cast<uint8_t>((static_cast<uint32_t>(src[off + 2u]) * a + 127u) / 255u);
            dst[off + 3u] = static_cast<uint8_t>(a);
        }
    }
}

bool ImageAtlasV2::getInfo(ImageHandle handle, ImageInfo& out_info) const {
    out_info = ImageInfo{};
    if (!handle.valid()) return false;
    std::shared_lock lock(mutex_);
    if (handle.id >= slots_.size()) return false;
    const Slot& s = slots_[handle.id];
    if (!s.alive || s.gen != handle.gen) return false;
    out_info = s.info;
    return true;
}

bool ImageAtlasV2::findByKey(std::string_view key, ImageInfo& out_info) const {
    out_info = ImageInfo{};
    if (key.empty()) return false;
    std::shared_lock lock(mutex_);
    auto it = key_to_slot_.find(std::string(key));
    if (it == key_to_slot_.end()) return false;
    const Slot& s = slots_[it->second];
    if (!s.alive) return false;
    out_info = s.info;
    cache_hits_.fetch_add(1u, std::memory_order_relaxed);
    return true;
}

bool ImageAtlasV2::isValid(ImageHandle handle) const {
    if (!handle.valid()) return false;
    std::shared_lock lock(mutex_);
    if (handle.id >= slots_.size()) return false;
    const Slot& s = slots_[handle.id];
    return s.alive && s.gen == handle.gen;
}

bool ImageAtlasV2::ensureAllocatedLocked() {
    if (!pixels_.empty()) return true;
    if (config_.width == 0 || config_.height == 0) return false;
    const uint64_t bytes = static_cast<uint64_t>(config_.width) * config_.height * 4u;
    if (bytes > static_cast<uint64_t>(std::numeric_limits<size_t>::max())) return false;
    pixels_.assign(static_cast<size_t>(bytes), 0u);
    cursor_x_ = 0;
    cursor_y_ = 0;
    shelf_height_ = 0;
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
    return true;
}

void ImageAtlasV2::markDirtyLocked(uint32_t y_begin, uint32_t y_end) {
    if (y_begin >= y_end) return;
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

bool ImageAtlasV2::hasPinnedAtlasInCurrentFrameLocked() const noexcept {
    const uint64_t frame = current_frame_id_.load(std::memory_order_acquire);
    if (frame == 0u) return false;
    for (uint32_t id = 1; id < slots_.size(); ++id) {
        const Slot& s = slots_[id];
        if (s.alive && s.info.storage == ImageStorageKind::Atlas && s.last_used_frame == frame) {
            return true;
        }
    }
    return false;
}

bool ImageAtlasV2::tryEvictLruUnpinnedAtlasLocked(uint32_t w, uint32_t h,
                                                  uint32_t& out_x, uint32_t& out_y,
                                                  uint32_t& out_slot_w, uint32_t& out_slot_h) {
    const uint64_t frame = current_frame_id_.load(std::memory_order_acquire);
    uint32_t best_id = 0;
    uint64_t best_frame = std::numeric_limits<uint64_t>::max();
    uint64_t best_area = std::numeric_limits<uint64_t>::max();

    for (uint32_t id = 1; id < slots_.size(); ++id) {
        const Slot& s = slots_[id];
        if (!s.alive || s.info.storage != ImageStorageKind::Atlas) continue;
        if (frame != 0u && s.last_used_frame == frame) continue; // Skip active-frame pinned entries
        if (s.slot_w < w || s.slot_h < h) continue;
        const uint64_t area = static_cast<uint64_t>(s.slot_w) * static_cast<uint64_t>(s.slot_h);
        if (s.last_used_frame < best_frame ||
            (s.last_used_frame == best_frame && area < best_area)) {
            best_frame = s.last_used_frame;
            best_area = area;
            best_id = id;
        }
    }
    if (best_id == 0) return false;

    out_x = slots_[best_id].info.atlas_x;
    out_y = slots_[best_id].info.atlas_y;
    out_slot_w = slots_[best_id].slot_w;
    out_slot_h = slots_[best_id].slot_h;
    releaseSlotLocked(best_id);
    return true;
}

bool ImageAtlasV2::packRectLocked(uint32_t w, uint32_t h, uint32_t& out_x, uint32_t& out_y) {
    const uint32_t p = config_.padding;
    const uint64_t cell_w = static_cast<uint64_t>(w) + p * 2u;
    const uint64_t cell_h = static_cast<uint64_t>(h) + p * 2u;
    if (cell_w > config_.width || cell_h > config_.height) return false;

    if (cursor_x_ + cell_w > config_.width) {
        cursor_x_ = 0;
        cursor_y_ += shelf_height_;
        shelf_height_ = 0;
    }
    if (cursor_y_ + cell_h > config_.height) {
        return false;
    }

    out_x = cursor_x_ + p;
    out_y = cursor_y_ + p;
    cursor_x_ += static_cast<uint32_t>(cell_w);
    if (static_cast<uint32_t>(cell_h) > shelf_height_) {
        shelf_height_ = static_cast<uint32_t>(cell_h);
    }
    return true;
}

ImageHandle ImageAtlasV2::allocSlotLocked(std::string_view key, const ImageInfo& info,
                                          uint32_t slot_w, uint32_t slot_h) {
    uint32_t id = 0;
    if (!free_slots_.empty()) {
        id = free_slots_.back();
        free_slots_.pop_back();
    } else {
        id = static_cast<uint32_t>(slots_.size());
        slots_.push_back(Slot{});
    }
    Slot& s = slots_[id];
    s.alive = true;
    s.key.assign(key);
    s.info = info;
    s.info.handle = ImageHandle{id, s.gen};
    s.info.valid = true;
    s.slot_w = slot_w ? slot_w : info.width;
    s.slot_h = slot_h ? slot_h : info.height;
    s.last_used_frame = current_frame_id_.load(std::memory_order_acquire);
    key_to_slot_[s.key] = id;
    return s.info.handle;
}

void ImageAtlasV2::releaseSlotLocked(uint32_t slot_id) {
    if (slot_id == 0 || slot_id >= slots_.size()) return;
    Slot& s = slots_[slot_id];
    if (!s.alive) return;
    switch (s.info.storage) {
        case ImageStorageKind::Atlas:
            if (atlas_entry_count_ > 0) --atlas_entry_count_;
            break;
        case ImageStorageKind::Standalone:
            if (standalone_entry_count_ > 0) --standalone_entry_count_;
            break;
        case ImageStorageKind::External:
            if (external_entry_count_ > 0) --external_entry_count_;
            break;
    }
    key_to_slot_.erase(s.key);
    s.key.clear();
    s.alive = false;
    s.info = ImageInfo{};
    s.slot_w = 0;
    s.slot_h = 0;
    s.last_used_frame = 0;
    ++s.gen;
    if (s.gen == 0) s.gen = 1;
    free_slots_.push_back(slot_id);
}

void ImageAtlasV2::resetAtlasPageLocked() {
    for (uint32_t id = 1; id < slots_.size(); ++id) {
        if (slots_[id].alive && slots_[id].info.storage == ImageStorageKind::Atlas) {
            releaseSlotLocked(id);
        }
    }
    cursor_x_ = 0;
    cursor_y_ = 0;
    shelf_height_ = 0;
    ++epoch_;
    ++reset_count_;
    if (!pixels_.empty()) {
        std::memset(pixels_.data(), 0, pixels_.size());
        dirty_y_begin_ = 0;
        dirty_y_end_ = config_.height;
        dirty_generation_.fetch_add(1u, std::memory_order_release);
    }
}

bool ImageAtlasV2::commitPixelsLocked(std::string_view key,
                                      uint32_t width,
                                      uint32_t height,
                                      const uint8_t* premul_rgba,
                                      ImageInfo& out_info,
                                      std::vector<uint8_t>* out_standalone_rgba) {
    if (shouldBypassAtlas(config_, width, height)) {
        ImageInfo info{};
        info.width = width;
        info.height = height;
        info.u0 = 0.0f;
        info.v0 = 0.0f;
        info.u1 = 1.0f;
        info.v1 = 1.0f;
        info.epoch = epoch_;
        info.storage = ImageStorageKind::Standalone;
        info.premul = true;
        const ImageHandle h = allocSlotLocked(key, info);
        ++standalone_entry_count_;
        out_info = slots_[h.id].info;
        if (out_standalone_rgba) {
            if (static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4u / static_cast<size_t>(height)) {
                return false;
            }
            const size_t bytes = static_cast<size_t>(width) * height * 4u;
            out_standalone_rgba->assign(premul_rgba, premul_rgba + bytes);
        }
        return true;
    }

    if (!ensureAllocatedLocked()) return false;

    uint32_t ax = 0;
    uint32_t ay = 0;
    uint32_t slot_w = width;
    uint32_t slot_h = height;
    if (!packRectLocked(width, height, ax, ay)) {
        if (hasPinnedAtlasInCurrentFrameLocked()) {
            if (!tryEvictLruUnpinnedAtlasLocked(width, height, ax, ay, slot_w, slot_h)) {
                return false;
            }
        } else {
            resetAtlasPageLocked();
            if (!packRectLocked(width, height, ax, ay)) {
                return false;
            }
        }
    }

    // Zero 1px gutter ring (and entire reused slot box) to prevent bilinear bleed.
    const uint32_t p = config_.padding;
    const uint32_t clear_w = std::max(width, slot_w);
    const uint32_t clear_h = std::max(height, slot_h);
    const uint32_t cell_y0 = ay - p;
    const uint32_t cell_y1 = ay + clear_h + p;
    const uint32_t cell_x0 = ax - p;
    const uint32_t cell_w = clear_w + p * 2u;
    const size_t atlas_stride = static_cast<size_t>(config_.width) * 4u;
    for (uint32_t ry = cell_y0; ry < cell_y1; ++ry) {
        std::memset(pixels_.data() + static_cast<size_t>(ry) * atlas_stride + static_cast<size_t>(cell_x0) * 4u,
                    0, static_cast<size_t>(cell_w) * 4u);
    }

    // Copy premultiplied rows into atlas interior.
    const size_t row_bytes = static_cast<size_t>(width) * 4u;
    for (uint32_t ry = 0; ry < height; ++ry) {
        uint8_t* dst = pixels_.data() + static_cast<size_t>(ay + ry) * atlas_stride + static_cast<size_t>(ax) * 4u;
        const uint8_t* src = premul_rgba + static_cast<size_t>(ry) * row_bytes;
        std::memcpy(dst, src, row_bytes);
    }
    markDirtyLocked(cell_y0, cell_y1);

    ImageInfo info{};
    info.width = width;
    info.height = height;
    info.atlas_x = ax;
    info.atlas_y = ay;
    const float inv_w = 1.0f / static_cast<float>(config_.width);
    const float inv_h = 1.0f / static_cast<float>(config_.height);
    info.u0 = static_cast<float>(ax) * inv_w;
    info.v0 = static_cast<float>(ay) * inv_h;
    info.u1 = static_cast<float>(ax + width) * inv_w;
    info.v1 = static_cast<float>(ay + height) * inv_h;
    info.epoch = epoch_;
    info.storage = ImageStorageKind::Atlas;
    info.premul = true;

    const ImageHandle h = allocSlotLocked(key, info, slot_w, slot_h);
    ++atlas_entry_count_;
    out_info = slots_[h.id].info;
    return true;
}

bool ImageAtlasV2::getOrInsertEncoded(std::string_view key,
                                      const uint8_t* data,
                                      size_t size,
                                      ImageInfo& out_info,
                                      std::vector<uint8_t>* out_standalone_rgba) {
    out_info = ImageInfo{};
    if (key.empty() || !data || size == 0 || size > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    // Fast read-lock cache lookup.
    if (findByKey(key, out_info)) {
        return true;
    }

    // Single-pass decode + premultiplication OUTSIDE the mutex.
    int w = 0;
    int h = 0;
    int comp = 0;
    stbi_uc* decoded = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 4);
    if (!decoded || w <= 0 || h <= 0) {
        if (decoded) stbi_image_free(decoded);
        return false;
    }
    decode_count_.fetch_add(1u, std::memory_order_relaxed);
    const size_t pixel_count = static_cast<size_t>(w) * static_cast<size_t>(h);
    premultiplyRgba8(decoded, decoded, pixel_count);

    // Double-checked insert under exclusive lock.
    bool ok = false;
    {
        std::unique_lock lock(mutex_);
        auto it = key_to_slot_.find(std::string(key));
        if (it != key_to_slot_.end() && slots_[it->second].alive) {
            out_info = slots_[it->second].info;
            cache_hits_.fetch_add(1u, std::memory_order_relaxed);
            ok = true;
        } else {
            ok = commitPixelsLocked(key, static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                                    decoded, out_info, out_standalone_rgba);
        }
    }
    stbi_image_free(decoded);
    return ok;
}

bool ImageAtlasV2::getOrInsertRawRgba(std::string_view key,
                                      uint32_t width,
                                      uint32_t height,
                                      const uint8_t* rgba,
                                      bool already_premul,
                                      ImageInfo& out_info,
                                      std::vector<uint8_t>* out_standalone_rgba) {
    out_info = ImageInfo{};
    if (key.empty() || !rgba || width == 0 || height == 0) return false;

    if (findByKey(key, out_info)) {
        return true;
    }

    std::vector<uint8_t> premul_buf;
    const uint8_t* src = rgba;
    if (!already_premul) {
        if (static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / 4u / static_cast<size_t>(height)) {
            return false;
        }
        const size_t pixel_count = static_cast<size_t>(width) * height;
        premul_buf.resize(pixel_count * 4u);
        premultiplyRgba8(rgba, premul_buf.data(), pixel_count);
        src = premul_buf.data();
    }

    std::unique_lock lock(mutex_);
    auto it = key_to_slot_.find(std::string(key));
    if (it != key_to_slot_.end() && slots_[it->second].alive) {
        out_info = slots_[it->second].info;
        cache_hits_.fetch_add(1u, std::memory_order_relaxed);
        return true;
    }
    return commitPixelsLocked(key, width, height, src, out_info, out_standalone_rgba);
}

bool ImageAtlasV2::registerExternal(std::string_view key,
                                    uint32_t width,
                                    uint32_t height,
                                    uint64_t external_id,
                                    bool premul,
                                    ImageInfo& out_info) {
    out_info = ImageInfo{};
    if (key.empty() || width == 0 || height == 0) return false;
    std::unique_lock lock(mutex_);
    auto it = key_to_slot_.find(std::string(key));
    if (it != key_to_slot_.end() && slots_[it->second].alive &&
        slots_[it->second].info.storage == ImageStorageKind::External) {
        Slot& s = slots_[it->second];
        s.info.width = width;
        s.info.height = height;
        s.info.external_id = external_id;
        s.info.premul = premul;
        out_info = s.info;
        return true;
    }
    if (it != key_to_slot_.end() && slots_[it->second].alive) {
        releaseSlotLocked(it->second);
    }
    ImageInfo info{};
    info.width = width;
    info.height = height;
    info.external_id = external_id;
    info.storage = ImageStorageKind::External;
    info.premul = premul;
    info.epoch = epoch_;
    const ImageHandle h = allocSlotLocked(key, info);
    ++external_entry_count_;
    out_info = slots_[h.id].info;
    return true;
}

bool ImageAtlasV2::evict(ImageHandle handle) {
    if (!handle.valid()) return false;
    std::unique_lock lock(mutex_);
    if (handle.id >= slots_.size()) return false;
    const Slot& s = slots_[handle.id];
    if (!s.alive || s.gen != handle.gen) return false;
    releaseSlotLocked(handle.id);
    return true;
}

ImageDirtyRange ImageAtlasV2::getDirtyRange() const {
    std::shared_lock lock(mutex_);
    return ImageDirtyRange{dirty_y_begin_, dirty_y_end_};
}

void ImageAtlasV2::clearDirtyRange() {
    std::unique_lock lock(mutex_);
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
}

uint64_t ImageAtlasV2::dirtyGeneration() const noexcept {
    return dirty_generation_.load(std::memory_order_acquire);
}

bool ImageAtlasV2::clearDirtyRangeIfGeneration(uint64_t gen) noexcept {
    std::unique_lock lock(mutex_);
    if (dirty_generation_.load(std::memory_order_acquire) != gen) {
        return false;
    }
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
    return true;
}

void ImageAtlasV2::beginFrame(uint64_t frame_id) noexcept {
    current_frame_id_.store(frame_id, std::memory_order_release);
}

bool ImageAtlasV2::pinEntry(ImageHandle handle) noexcept {
    if (!handle.valid()) return false;
    std::unique_lock lock(mutex_);
    if (handle.id >= slots_.size()) return false;
    Slot& s = slots_[handle.id];
    if (!s.alive || s.gen != handle.gen) return false;
    s.last_used_frame = current_frame_id_.load(std::memory_order_acquire);
    return true;
}

bool ImageAtlasV2::pinEntry(std::string_view key) noexcept {
    if (key.empty()) return false;
    std::unique_lock lock(mutex_);
    auto it = key_to_slot_.find(std::string(key));
    if (it == key_to_slot_.end()) return false;
    Slot& s = slots_[it->second];
    if (!s.alive) return false;
    s.last_used_frame = current_frame_id_.load(std::memory_order_acquire);
    return true;
}

uint64_t ImageAtlasV2::currentFrame() const noexcept {
    return current_frame_id_.load(std::memory_order_acquire);
}

bool ImageAtlasV2::copyRows(uint32_t y_begin,
                            uint32_t y_end,
                            std::vector<uint8_t>& out_rgba) const {
    std::shared_lock lock(mutex_);
    if (pixels_.empty() || y_begin >= y_end || y_end > config_.height) return false;
    const size_t stride = static_cast<size_t>(config_.width) * 4u;
    const size_t start = static_cast<size_t>(y_begin) * stride;
    const size_t bytes = static_cast<size_t>(y_end - y_begin) * stride;
    out_rgba.assign(pixels_.data() + start, pixels_.data() + start + bytes);
    return true;
}

void ImageAtlasV2::resetAtlasPage() {
    std::unique_lock lock(mutex_);
    resetAtlasPageLocked();
}

void ImageAtlasV2::release() {
    std::unique_lock lock(mutex_);
    for (uint32_t id = 1; id < slots_.size(); ++id) {
        if (slots_[id].alive) releaseSlotLocked(id);
    }
    std::vector<uint8_t>().swap(pixels_);
    cursor_x_ = 0;
    cursor_y_ = 0;
    shelf_height_ = 0;
    dirty_y_begin_ = 0;
    dirty_y_end_ = 0;
    ++epoch_;
    dirty_generation_.fetch_add(1u, std::memory_order_release);
}

bool ImageAtlasV2::isAllocated() const {
    std::shared_lock lock(mutex_);
    return !pixels_.empty();
}

uint64_t ImageAtlasV2::getEpoch() const {
    std::shared_lock lock(mutex_);
    return epoch_;
}

ImageAtlasStats ImageAtlasV2::getStats() const {
    std::shared_lock lock(mutex_);
    ImageAtlasStats st{};
    st.width = config_.width;
    st.height = config_.height;
    st.atlas_entry_count = atlas_entry_count_;
    st.standalone_entry_count = standalone_entry_count_;
    st.external_entry_count = external_entry_count_;
    st.allocated_bytes = pixels_.size();
    st.decode_count = decode_count_.load(std::memory_order_relaxed);
    st.cache_hits = cache_hits_.load(std::memory_order_relaxed);
    st.epoch = epoch_;
    st.reset_count = reset_count_;
    st.allocated = !pixels_.empty();
    return st;
}

} // namespace dong::render
