#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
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
#include "../core/dong_mutex.hpp"
#ifndef DONG_WASM_SHARED_MUTEX_COMPAT_DEFINED
#define DONG_WASM_SHARED_MUTEX_COMPAT_DEFINED
namespace dong::detail {
using SharedMutexCompat = ::dong::SharedMutex;
} // namespace dong::detail
#endif
#endif
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dong::render {

struct ImageHandle {
    uint32_t id = 0;   // 1-based slot index; 0 = invalid
    uint32_t gen = 0;

    bool valid() const noexcept { return id != 0; }
    bool operator==(const ImageHandle& o) const noexcept {
        return id == o.id && gen == o.gen;
    }
    bool operator!=(const ImageHandle& o) const noexcept { return !(*this == o); }
};

enum class ImageStorageKind : uint8_t {
    Atlas = 0,       // Shelf-packed inside the lazy premultiplied RGBA8 atlas page
    Standalone = 1,  // Oversized image bypassed atlas (caller uploads standalone pixels)
    External = 2,    // Host-registered external texture / video frame handle
};

struct ImageInfo {
    ImageHandle handle{};
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t atlas_x = 0;
    uint32_t atlas_y = 0;
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 1.0f;
    float v1 = 1.0f;
    uint64_t epoch = 0;
    uint64_t external_id = 0;
    ImageStorageKind storage = ImageStorageKind::Atlas;
    bool premul = true;
    bool valid = false;
};

struct ImageDirtyRange {
    uint32_t y_begin = 0;
    uint32_t y_end = 0; // Exclusive

    bool empty() const noexcept { return y_begin >= y_end; }
    uint32_t rowCount() const noexcept { return empty() ? 0u : (y_end - y_begin); }
};

struct ImageAtlasConfig {
    uint32_t width = 2048;
    uint32_t height = 2048;
    uint32_t padding = 1;
    // Images strictly larger than oversize_threshold in either dimension bypass
    // the shelf-packed atlas and are returned as Standalone records.
    uint32_t oversize_threshold = 512;
};

struct ImageAtlasStats {
    uint32_t width = 0;
    uint32_t height = 0;
    size_t atlas_entry_count = 0;
    size_t standalone_entry_count = 0;
    size_t external_entry_count = 0;
    size_t allocated_bytes = 0;
    uint64_t decode_count = 0;
    uint64_t cache_hits = 0;
    uint64_t epoch = 0;
    uint64_t reset_count = 0;
    bool allocated = false;
};

// Thread-safe, zero-SDL3, single-pass image decoder & lazy shelf-packed
// premultiplied RGBA8 atlas replacing legacy decoder/atlas/double-decode paths.
// - Allocates 0 B until the first atlas-packed image is inserted.
// - Decodes PNG/JPEG/BMP/GIF/TGA from memory via canonical single-TU stb_image.
// - Oversized images bypass the atlas as Standalone records.
// - Supports external/raw RGBA8 textures (video frames, host handles).
class ImageAtlasV2 {
public:
    explicit ImageAtlasV2(const ImageAtlasConfig& config = ImageAtlasConfig{});
    ~ImageAtlasV2() = default;

    ImageAtlasV2(const ImageAtlasV2&) = delete;
    ImageAtlasV2& operator=(const ImageAtlasV2&) = delete;

    // Lookup cached image metadata without decoding.
    bool getInfo(ImageHandle handle, ImageInfo& out_info) const;
    bool findByKey(std::string_view key, ImageInfo& out_info) const;
    bool isValid(ImageHandle handle) const;

    // Single-pass decode from memory (PNG/JPEG/BMP/GIF/TGA) straight into the
    // lazy premultiplied RGBA8 atlas (or Standalone if > oversize_threshold).
    // If out_standalone_rgba != nullptr and the newly decoded image is Standalone,
    // receives its premultiplied RGBA8 pixel buffer (width * height * 4 bytes).
    bool getOrInsertEncoded(std::string_view key,
                            const uint8_t* data,
                            size_t size,
                            ImageInfo& out_info,
                            std::vector<uint8_t>* out_standalone_rgba = nullptr);

    // Insert raw RGBA8 pixels (video frame, procedural icon, etc.).
    // Converts straight alpha -> premultiplied unless already_premul == true.
    bool getOrInsertRawRgba(std::string_view key,
                            uint32_t width,
                            uint32_t height,
                            const uint8_t* rgba,
                            bool already_premul,
                            ImageInfo& out_info,
                            std::vector<uint8_t>* out_standalone_rgba = nullptr);

    // Register or update an external texture handle (zero atlas allocation).
    bool registerExternal(std::string_view key,
                          uint32_t width,
                          uint32_t height,
                          uint64_t external_id,
                          bool premul,
                          ImageInfo& out_info);

    // Remove one entry (bumps slot generation so old ImageHandle becomes stale).
    bool evict(ImageHandle handle);

    // Dirty row range for incremental GPU texture uploads.
    ImageDirtyRange getDirtyRange() const;
    void clearDirtyRange();
    bool copyRows(uint32_t y_begin, uint32_t y_end, std::vector<uint8_t>& out_rgba) const;

    // Atomic dirty-range generation token for race-free incremental GPU uploads.
    uint64_t dirtyGeneration() const noexcept;
    bool clearDirtyRangeIfGeneration(uint64_t gen) noexcept;

    // Frame-pinning guard: entries pinned in the active frame are skipped by LRU eviction
    // and prevent mid-frame atlas page resets from invalidating active-frame UVs.
    void beginFrame(uint64_t frame_id) noexcept;
    bool pinEntry(ImageHandle handle) noexcept;
    bool pinEntry(std::string_view key) noexcept;
    uint64_t currentFrame() const noexcept;

    // Clear all atlas-packed entries and bump epoch (keeps standalone/external alive).
    void resetAtlasPage();
    // Release all entries and free CPU staging buffer back to 0 B.
    void release();

    bool isAllocated() const;
    uint64_t getEpoch() const;
    ImageAtlasStats getStats() const;

    // Utility: convert straight RGBA8 to premultiplied RGBA8 in-place or into dst.
    static void premultiplyRgba8(const uint8_t* src, uint8_t* dst, size_t pixel_count) noexcept;

private:
    struct Slot {
        uint32_t gen = 1;
        bool alive = false;
        std::string key;
        ImageInfo info{};
        uint32_t slot_w = 0;
        uint32_t slot_h = 0;
        uint64_t last_used_frame = 0;
    };

    bool ensureAllocatedLocked();
    void resetAtlasPageLocked();
    void markDirtyLocked(uint32_t y_begin, uint32_t y_end);
    bool packRectLocked(uint32_t w, uint32_t h, uint32_t& out_x, uint32_t& out_y);
    bool hasPinnedAtlasInCurrentFrameLocked() const noexcept;
    bool tryEvictLruUnpinnedAtlasLocked(uint32_t w, uint32_t h,
                                        uint32_t& out_x, uint32_t& out_y,
                                        uint32_t& out_slot_w, uint32_t& out_slot_h);
    ImageHandle allocSlotLocked(std::string_view key, const ImageInfo& info,
                                uint32_t slot_w = 0, uint32_t slot_h = 0);
    void releaseSlotLocked(uint32_t slot_id);
    bool commitPixelsLocked(std::string_view key,
                            uint32_t width,
                            uint32_t height,
                            const uint8_t* premul_rgba,
                            ImageInfo& out_info,
                            std::vector<uint8_t>* out_standalone_rgba);

    ImageAtlasConfig config_;

    mutable dong::detail::SharedMutexCompat mutex_;
    std::vector<uint8_t> pixels_; // Empty until first atlas-packed insert.
    std::vector<Slot> slots_;     // Index 0 reserved (invalid).
    std::vector<uint32_t> free_slots_;
    std::unordered_map<std::string, uint32_t> key_to_slot_;

    uint32_t cursor_x_ = 0;
    uint32_t cursor_y_ = 0;
    uint32_t shelf_height_ = 0;
    uint32_t dirty_y_begin_ = 0;
    uint32_t dirty_y_end_ = 0;
    std::atomic<uint64_t> dirty_generation_{0};
    std::atomic<uint64_t> current_frame_id_{0};
    uint64_t epoch_ = 1;
    uint64_t reset_count_ = 0;
    size_t atlas_entry_count_ = 0;
    size_t standalone_entry_count_ = 0;
    size_t external_entry_count_ = 0;
    std::atomic<uint64_t> decode_count_{0};
    mutable std::atomic<uint64_t> cache_hits_{0};
};

} // namespace dong::render
