#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace dong::render {

struct EmojiAtlasKey {
    uint64_t font_id = 0;
    uint32_t glyph_id = 0;
    uint16_t strike_ppem = 0;  // 0 = default/largest strike

    bool operator==(const EmojiAtlasKey& o) const noexcept {
        return font_id == o.font_id &&
               glyph_id == o.glyph_id &&
               strike_ppem == o.strike_ppem;
    }
};

struct EmojiAtlasKeyHash {
    size_t operator()(const EmojiAtlasKey& k) const noexcept;
};

struct EmojiAtlasEntry {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t src_width = 0;
    uint32_t src_height = 0;
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    uint64_t epoch = 0;
    bool valid = false;
};

struct EmojiDirtyRange {
    uint32_t y_begin = 0;
    uint32_t y_end = 0;  // Exclusive

    bool empty() const noexcept { return y_begin >= y_end; }
    uint32_t rowCount() const noexcept { return empty() ? 0u : (y_end - y_begin); }
};

struct EmojiAtlasConfig {
    uint32_t width = 1024;
    uint32_t height = 1024;
    uint32_t padding = 1;
    uint32_t max_glyph_dim = 160;  // Box-downscale only larger strikes (e.g. 512px sbix); 0 disables
};

struct EmojiAtlasStats {
    uint32_t width = 0;
    uint32_t height = 0;
    size_t entry_count = 0;
    size_t allocated_bytes = 0;
    uint64_t epoch = 0;
    uint64_t reset_count = 0;
    bool allocated = false;
};

// Thread-safe, lazy-allocated premultiplied-RGBA8 shelf-packed atlas dedicated
// solely to color bitmap emoji (CBDT/sbix PNG blobs from HarfBuzz-lean).
// - Zero FreeType / zero msdfgen dependencies.
// - Allocates NO CPU buffer until the first valid emoji PNG is inserted
//   (0 B RAM/VRAM on pages without color emoji).
// - Tracks dirty row intervals for incremental GPU uploads and performs a
//   clean full-page epoch reset when capacity is exhausted.
class ColorEmojiAtlasV2 {
public:
    explicit ColorEmojiAtlasV2(const EmojiAtlasConfig& config = EmojiAtlasConfig{});
    ~ColorEmojiAtlasV2() = default;

    ColorEmojiAtlasV2(const ColorEmojiAtlasV2&) = delete;
    ColorEmojiAtlasV2& operator=(const ColorEmojiAtlasV2&) = delete;

    // Lookup a previously packed emoji by value (safe across page resets).
    bool find(const EmojiAtlasKey& key, EmojiAtlasEntry& out_entry) const;

    // Decode a PNG blob from memory (via stb_image STBI_ONLY_PNG), convert to
    // premultiplied RGBA8, shelf-pack into the lazy staging page, and return the
    // entry by value. Reuses an existing entry if already packed.
    bool getOrInsertPng(const EmojiAtlasKey& key,
                        const uint8_t* png_data,
                        size_t png_size,
                        EmojiAtlasEntry& out_entry);

    // Dirty row range for incremental GPU texture upload.
    EmojiDirtyRange getDirtyRange() const;
    void clearDirtyRange();

    // Atomic dirty-range generation token for race-free async/incremental GPU uploads.
    // Callers capture `gen = dirtyGeneration()`, read/upload `getDirtyRange()`, then call
    // `clearDirtyRangeIfGeneration(gen)` so concurrent inserts are never lost.
    uint64_t dirtyGeneration() const noexcept;
    bool clearDirtyRangeIfGeneration(uint64_t gen) noexcept;

    // Frame-pinning guard: entries pinned in the active frame are skipped by LRU eviction
    // and protect against mid-frame page resets corrupting in-flight UV references.
    void beginFrame(uint64_t frame_id) noexcept;
    bool pinEntry(const EmojiAtlasKey& key) noexcept;
    uint64_t currentFrame() const noexcept;

    // Copy contiguous premultiplied RGBA8 rows [y_begin, y_end) into out_rgba.
    // Returns false if unallocated or range invalid.
    bool copyRows(uint32_t y_begin,
                  uint32_t y_end,
                  std::vector<uint8_t>& out_rgba) const;

    // Release all entries and free the CPU staging buffer back to 0 bytes.
    void release();

    // Reset entries and shelf cursor while keeping allocated storage (bumps epoch).
    void resetPage();

    bool isAllocated() const;
    uint64_t getEpoch() const;
    EmojiAtlasStats getStats() const;

private:
    struct InternalEntry {
        EmojiAtlasEntry entry{};
        uint32_t slot_w = 0;
        uint32_t slot_h = 0;
        uint64_t last_used_frame = 0;
    };

    bool ensureAllocatedLocked();
    void resetPageLocked();
    void markDirtyLocked(uint32_t y_begin, uint32_t y_end);
    bool packRectLocked(uint32_t w, uint32_t h, uint32_t& out_x, uint32_t& out_y);
    bool hasPinnedEntriesInCurrentFrameLocked() const noexcept;
    bool tryEvictLruUnpinnedLocked(uint32_t w, uint32_t h,
                                   uint32_t& out_x, uint32_t& out_y,
                                   uint32_t& out_slot_w, uint32_t& out_slot_h);

    EmojiAtlasConfig config_;

    mutable std::shared_mutex mutex_;
    std::vector<uint8_t> pixels_;  // Empty until first valid emoji insert
    std::unordered_map<EmojiAtlasKey, InternalEntry, EmojiAtlasKeyHash> entries_;
    uint32_t cursor_x_ = 0;
    uint32_t cursor_y_ = 0;
    uint32_t shelf_height_ = 0;
    uint32_t dirty_y_begin_ = 0;
    uint32_t dirty_y_end_ = 0;
    std::atomic<uint64_t> dirty_generation_{0};
    std::atomic<uint64_t> current_frame_id_{0};
    uint64_t epoch_ = 1;
    uint64_t reset_count_ = 0;
};

} // namespace dong::render
