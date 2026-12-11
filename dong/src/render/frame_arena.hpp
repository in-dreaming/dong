#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace dong::render {

// Fast chunked bump allocator for per-frame Render IR payloads and spans.
//
// Properties:
// - Pointer-stable: alloc<T>() and allocSpan<T>(n) never invalidate previously
//   returned pointers until reset() or destruction.
// - Compact 32-bit handles: emplace<T>() / pushSpan<T>() return a relocatable
//   uint32_t handle (16-bit chunk index | 16-bit byte offset), allowing command
//   headers to stay <= 32 bytes while resolving payloads in O(1).
// - O(1) reset(): bumps an internal generation counter without freeing chunks,
//   yielding zero steady-state heap allocations across frames.
class FrameArena {
public:
    static constexpr uint32_t kInvalidOffset = UINT32_MAX;
    static constexpr uint32_t kInvalidStringId = UINT32_MAX;
    static constexpr size_t kDefaultChunkSize = 64u * 1024u;
    static constexpr size_t kChunkAlignment = 64u;
    static constexpr size_t kMaxHandleOffset = 65536u;
    static constexpr size_t kMaxChunkCount = 65534u;

    FrameArena() = default;
    ~FrameArena() = default;

    FrameArena(FrameArena&&) noexcept = default;
    FrameArena& operator=(FrameArena&&) noexcept = default;

    FrameArena(const FrameArena& other) {
        copyFrom(other);
    }

    FrameArena& operator=(const FrameArena& other) {
        if (this != &other) {
            copyFrom(other);
        }
        return *this;
    }

    // O(1) reset: retains allocated chunk memory for reuse on subsequent frames.
    void reset() noexcept {
        ++generation_;
        if (generation_ == 0) {
            for (auto& chunk : chunks_) {
                chunk.gen = 0;
                chunk.used = 0;
            }
            generation_ = 1;
        }
        current_chunk_ = 0;
        total_bytes_used_ = 0;
        string_entries_.clear();
        string_map_.clear();
    }

    // Releases all backing chunk memory.
    void release() noexcept {
        chunks_.clear();
        current_chunk_ = 0;
        total_bytes_used_ = 0;
        generation_ = 1;
        string_entries_.clear();
        string_map_.clear();
    }

    // Allocate a single default-initialized object with stable pointer lifetime until reset().
    template <typename T>
    T* alloc() {
        static_assert(std::is_trivially_destructible_v<T>,
                      "FrameArena::alloc<T> requires trivially destructible types");
        uint32_t handle = kInvalidOffset;
        void* mem = allocRaw(sizeof(T), alignof(T), &handle);
        if (!mem) {
            return nullptr;
        }
        return ::new (mem) T();
    }

    // Allocate a contiguous array of `count` default-initialized objects (pointer-stable until reset()).
    template <typename T>
    T* allocSpan(size_t count) {
        static_assert(std::is_trivially_destructible_v<T>,
                      "FrameArena::allocSpan<T> requires trivially destructible types");
        if (count == 0) {
            return nullptr;
        }
        uint32_t handle = kInvalidOffset;
        void* mem = allocRaw(sizeof(T) * count, alignof(T), &handle);
        if (!mem) {
            return nullptr;
        }
        T* ptr = static_cast<T*>(mem);
        for (size_t i = 0; i < count; ++i) {
            ::new (static_cast<void*>(ptr + i)) T();
        }
        return ptr;
    }

    // Copy a trivially copyable value into the arena and return its 32-bit handle.
    template <typename T>
    uint32_t emplace(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>,
                      "FrameArena::emplace<T> requires trivially copyable types");
        uint32_t handle = kInvalidOffset;
        void* mem = allocRaw(sizeof(T), alignof(T), &handle);
        if (!mem) {
            return kInvalidOffset;
        }
        std::memcpy(mem, &value, sizeof(T));
        return handle;
    }

    // Copy a contiguous span of trivially copyable items into the arena and return its 32-bit handle.
    template <typename T>
    uint32_t pushSpan(const T* data, size_t count) {
        static_assert(std::is_trivially_copyable_v<T>,
                      "FrameArena::pushSpan<T> requires trivially copyable types");
        if (!data || count == 0) {
            return kInvalidOffset;
        }
        uint32_t handle = kInvalidOffset;
        const size_t bytes = sizeof(T) * count;
        void* mem = allocRaw(bytes, alignof(T), &handle);
        if (!mem) {
            return kInvalidOffset;
        }
        std::memcpy(mem, data, bytes);
        return handle;
    }

    // Resolve a 32-bit handle returned by emplace<T>() to a const reference.
    template <typename T>
    const T& get(uint32_t offset) const {
        const uint32_t chunk_idx = offset >> 16;
        const uint32_t byte_off = offset & 0xFFFFu;
        return *reinterpret_cast<const T*>(chunks_[chunk_idx].data.get() + byte_off);
    }

    // Resolve a 32-bit handle returned by emplace<T>() to a mutable reference.
    template <typename T>
    T& getMut(uint32_t offset) {
        const uint32_t chunk_idx = offset >> 16;
        const uint32_t byte_off = offset & 0xFFFFu;
        return *reinterpret_cast<T*>(chunks_[chunk_idx].data.get() + byte_off);
    }

    // Resolve a 32-bit handle returned by pushSpan<T>() to a const pointer (nullptr if kInvalidOffset).
    template <typename T>
    const T* getSpan(uint32_t offset) const {
        if (offset == kInvalidOffset) {
            return nullptr;
        }
        const uint32_t chunk_idx = offset >> 16;
        const uint32_t byte_off = offset & 0xFFFFu;
        if (chunk_idx >= chunks_.size()) {
            return nullptr;
        }
        return reinterpret_cast<const T*>(chunks_[chunk_idx].data.get() + byte_off);
    }

    // Resolve a 32-bit handle returned by pushSpan<T>() to a mutable pointer (nullptr if kInvalidOffset).
    template <typename T>
    T* getSpanMut(uint32_t offset) {
        if (offset == kInvalidOffset) {
            return nullptr;
        }
        const uint32_t chunk_idx = offset >> 16;
        const uint32_t byte_off = offset & 0xFFFFu;
        if (chunk_idx >= chunks_.size()) {
            return nullptr;
        }
        return reinterpret_cast<T*>(chunks_[chunk_idx].data.get() + byte_off);
    }

    // Intern a string into the arena (deduplicated per frame; zero std::string heap allocs).
    // Empty strings return kInvalidStringId (which resolves to "" via getString/getCString).
    uint32_t internString(std::string_view sv) {
        if (sv.empty()) {
            return kInvalidStringId;
        }
        auto it = string_map_.find(sv);
        if (it != string_map_.end()) {
            return it->second;
        }
        uint32_t handle = kInvalidOffset;
        char* dst = static_cast<char*>(allocRaw(sv.size() + 1, 1, &handle));
        if (!dst) {
            return kInvalidStringId;
        }
        std::memcpy(dst, sv.data(), sv.size());
        dst[sv.size()] = '\0';

        const uint32_t id = static_cast<uint32_t>(string_entries_.size());
        string_entries_.push_back(StringEntry{handle, static_cast<uint32_t>(sv.size())});
        string_map_.emplace(std::string_view(dst, sv.size()), id);
        return id;
    }

    std::string_view getString(uint32_t id) const {
        if (id >= string_entries_.size()) {
            return {};
        }
        const auto& e = string_entries_[id];
        const char* ptr = getSpan<char>(e.handle);
        return ptr ? std::string_view(ptr, e.length) : std::string_view{};
    }

    const char* getCString(uint32_t id) const {
        if (id >= string_entries_.size()) {
            return "";
        }
        const char* ptr = getSpan<char>(string_entries_[id].handle);
        return ptr ? ptr : "";
    }

    size_t internedStringCount() const noexcept { return string_entries_.size(); }
    size_t bytesUsed() const noexcept { return total_bytes_used_; }
    size_t chunkCount() const noexcept { return chunks_.size(); }

    size_t capacityBytes() const noexcept {
        size_t total = 0;
        for (const auto& c : chunks_) {
            total += c.capacity;
        }
        return total;
    }

private:
    struct AlignedDeleter {
        void operator()(uint8_t* ptr) const noexcept {
            if (ptr) {
                ::operator delete(ptr, std::align_val_t{kChunkAlignment});
            }
        }
    };

    struct Chunk {
        std::unique_ptr<uint8_t[], AlignedDeleter> data;
        size_t capacity = 0;
        size_t used = 0;
        uint64_t gen = 0;
    };

    struct StringEntry {
        uint32_t handle = kInvalidOffset;
        uint32_t length = 0;
    };

    static Chunk allocateChunk(size_t capacity, uint64_t gen) {
        Chunk c;
        c.data.reset(static_cast<uint8_t*>(::operator new(capacity, std::align_val_t{kChunkAlignment})));
        c.capacity = capacity;
        c.used = 0;
        c.gen = gen;
        return c;
    }

    void* allocRaw(size_t byte_size, size_t alignment, uint32_t* out_handle) {
        if (byte_size == 0) {
            if (out_handle) *out_handle = kInvalidOffset;
            return nullptr;
        }
        if (alignment == 0) alignment = 1;
        if (alignment > kChunkAlignment) alignment = kChunkAlignment;

        // 1. Try current chunk first (fast path for almost every allocation).
        if (!chunks_.empty()) {
            Chunk& cur = chunks_[current_chunk_];
            if (cur.gen != generation_) {
                cur.used = 0;
                cur.gen = generation_;
            }
            const size_t aligned = (cur.used + alignment - 1) & ~(alignment - 1);
            if (aligned < kMaxHandleOffset && aligned + byte_size <= cur.capacity) {
                cur.used = aligned + byte_size;
                total_bytes_used_ += byte_size;
                if (out_handle) {
                    *out_handle = (static_cast<uint32_t>(current_chunk_) << 16) |
                                  static_cast<uint32_t>(aligned);
                }
                return cur.data.get() + aligned;
            }
        }

        // 2. Scan existing chunks after current_chunk_ for a reusable slot.
        const size_t start_idx = chunks_.empty() ? 0 : (current_chunk_ + 1);
        for (size_t idx = start_idx; idx < chunks_.size(); ++idx) {
            Chunk& c = chunks_[idx];
            if (c.capacity < byte_size) {
                continue;
            }
            if (c.gen != generation_) {
                c.used = 0;
                c.gen = generation_;
            }
            const size_t aligned = (c.used + alignment - 1) & ~(alignment - 1);
            if (aligned < kMaxHandleOffset && aligned + byte_size <= c.capacity) {
                c.used = aligned + byte_size;
                total_bytes_used_ += byte_size;
                if (byte_size <= kDefaultChunkSize) {
                    current_chunk_ = idx;
                }
                if (out_handle) {
                    *out_handle = (static_cast<uint32_t>(idx) << 16) |
                                  static_cast<uint32_t>(aligned);
                }
                return c.data.get() + aligned;
            }
        }

        // 3. Allocate a fresh chunk.
        if (chunks_.size() >= kMaxChunkCount) {
            if (out_handle) *out_handle = kInvalidOffset;
            return nullptr;
        }
        const size_t chunk_cap = std::max(kDefaultChunkSize, byte_size);
        const size_t new_idx = chunks_.size();
        chunks_.push_back(allocateChunk(chunk_cap, generation_));
        Chunk& nc = chunks_.back();
        nc.used = byte_size;
        total_bytes_used_ += byte_size;
        if (byte_size <= kDefaultChunkSize) {
            current_chunk_ = new_idx;
        }
        if (out_handle) {
            *out_handle = static_cast<uint32_t>(new_idx) << 16;
        }
        return nc.data.get();
    }

    void copyFrom(const FrameArena& other) {
        chunks_.clear();
        chunks_.reserve(other.chunks_.size());
        generation_ = 1;
        current_chunk_ = other.current_chunk_;
        total_bytes_used_ = other.total_bytes_used_;

        for (const auto& oc : other.chunks_) {
            const size_t active_used = (oc.gen == other.generation_) ? oc.used : 0;
            Chunk nc = allocateChunk(oc.capacity, active_used > 0 ? generation_ : 0);
            if (active_used > 0) {
                std::memcpy(nc.data.get(), oc.data.get(), active_used);
                nc.used = active_used;
            }
            chunks_.push_back(std::move(nc));
        }

        string_entries_ = other.string_entries_;
        string_map_.clear();
        string_map_.reserve(string_entries_.size());
        for (uint32_t i = 0; i < static_cast<uint32_t>(string_entries_.size()); ++i) {
            const auto& e = string_entries_[i];
            if (const char* p = getSpan<char>(e.handle)) {
                string_map_.emplace(std::string_view(p, e.length), i);
            }
        }
    }

    std::vector<Chunk> chunks_;
    size_t current_chunk_ = 0;
    size_t total_bytes_used_ = 0;
    uint64_t generation_ = 1;
    std::vector<StringEntry> string_entries_;
    std::unordered_map<std::string_view, uint32_t> string_map_;
};

} // namespace dong::render
