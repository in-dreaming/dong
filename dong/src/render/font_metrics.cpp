#include "font_metrics.hpp"
#include "embedded_fallback_font.hpp"
#include "../core/log.h"
#include "../core/dong_path_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <vector>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_COLOR_H
#include FT_LCD_FILTER_H
#include FT_TRUETYPE_TABLES_H

namespace dong::render {

namespace {

FT_Library g_ft_library = nullptr;
bool g_ft_initialized = false;

// Design-units FT_Face cache (key: font_path)
std::unordered_map<std::string, FT_Face> g_design_face_cache;

// Pixel-sized FT_Face cache (key: font_path#pixel_size)
std::unordered_map<std::string, FT_Face> g_pixel_face_cache;

// Refcounted in-memory font byte buffers. Each FT_Face opened against a memory buffer
// holds its own std::shared_ptr via OwnedMemoryFTStream (FT_OPEN_STREAM), so replacing
// or unregistering an entry can never cause a use-after-free.
std::unordered_map<std::string, std::shared_ptr<const std::vector<uint8_t>>> g_memory_font_store;

// Simple LRU counters
std::unordered_map<std::string, uint64_t> g_design_face_last_used;
std::unordered_map<std::string, uint64_t> g_pixel_face_last_used;
uint64_t g_face_usage_counter = 0;

constexpr std::size_t kMaxDesignFaces = 32;
constexpr std::size_t kMaxPixelFaces = 64;

// FreeType FT_OPEN_STREAM wrapper that pins a shared_ptr<const std::vector<uint8_t>>
// for the entire lifetime of the FT_Face without touching face->generic (which HarfBuzz
// overwrites in hb_ft_face_create_cached).
struct OwnedMemoryFTStream {
    FT_StreamRec rec{};
    std::shared_ptr<const std::vector<uint8_t>> owner;
    bool* closed_flag = nullptr;
};

void closeOwnedMemoryFTStream(FT_Stream stream) {
    if (!stream) {
        return;
    }
    auto* owned = static_cast<OwnedMemoryFTStream*>(stream->descriptor.pointer);
    if (!owned) {
        return;
    }
    if (owned->closed_flag) {
        *owned->closed_flag = true;
    }
    delete owned;
}

// Caller MUST hold getSharedFreeTypeMutex().
FT_Error openMemoryFaceOwnedLocked(FT_Library lib,
                                   std::shared_ptr<const std::vector<uint8_t>> owner,
                                   FT_Face* out_face) {
    if (!lib || !out_face || !owner || owner->empty()) {
        return FT_Err_Invalid_Argument;
    }
    *out_face = nullptr;

    auto* mem_stream = new (std::nothrow) OwnedMemoryFTStream{};
    if (!mem_stream) {
        return FT_Err_Out_Of_Memory;
    }
    bool was_closed = false;
    mem_stream->owner = std::move(owner);
    mem_stream->closed_flag = &was_closed;
    mem_stream->rec.base = const_cast<unsigned char*>(
        reinterpret_cast<const unsigned char*>(mem_stream->owner->data()));
    mem_stream->rec.size = static_cast<unsigned long>(mem_stream->owner->size());
    mem_stream->rec.pos = 0;
    mem_stream->rec.descriptor.pointer = mem_stream;
    mem_stream->rec.pathname.pointer = nullptr;
    mem_stream->rec.read = nullptr; // memory-backed stream
    mem_stream->rec.close = closeOwnedMemoryFTStream;

    FT_Open_Args args{};
    args.flags = FT_OPEN_STREAM;
    args.stream = &mem_stream->rec;

    const FT_Error err = FT_Open_Face(lib, &args, 0, out_face);
    if (!was_closed) {
        if (err == 0 && *out_face != nullptr) {
            mem_stream->closed_flag = nullptr;
        } else {
            delete mem_stream;
        }
    }
    return err;
}

inline uint16_t readBE16(const uint8_t* p, size_t off) noexcept {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[off]) << 8) |
                                 static_cast<uint16_t>(p[off + 1]));
}

inline uint32_t readBE24(const uint8_t* p, size_t off) noexcept {
    return (static_cast<uint32_t>(p[off]) << 16) |
           (static_cast<uint32_t>(p[off + 1]) << 8) |
           static_cast<uint32_t>(p[off + 2]);
}

inline uint32_t readBE32(const uint8_t* p, size_t off) noexcept {
    return (static_cast<uint32_t>(p[off]) << 24) |
           (static_cast<uint32_t>(p[off + 1]) << 16) |
           (static_cast<uint32_t>(p[off + 2]) << 8) |
           static_cast<uint32_t>(p[off + 3]);
}

bool validateCmapSubtable(const uint8_t* sub, size_t avail) noexcept {
    if (avail < 2u) {
        return false;
    }
    const uint16_t format = readBE16(sub, 0u);
    switch (format) {
        case 0u: {
            if (avail < 4u) return false;
            const uint32_t sub_len = readBE16(sub, 2u);
            return sub_len <= avail && sub_len >= 262u;
        }
        case 2u: {
            if (avail < 4u) return false;
            const uint32_t sub_len = readBE16(sub, 2u);
            if (sub_len > avail || sub_len < 6u + 512u) return false;
            uint32_t max_subs = 0u;
            for (uint32_t n = 0; n < 256u; ++n) {
                const uint32_t idx = static_cast<uint32_t>(readBE16(sub, 6u + n * 2u)) >> 3;
                if (idx > max_subs) max_subs = idx;
            }
            const uint64_t subs_off = 518u;
            const uint64_t glyph_ids_off = subs_off + static_cast<uint64_t>(max_subs + 1u) * 8u;
            if (glyph_ids_off > avail) return false;
            for (uint32_t n = 0; n <= max_subs; ++n) {
                const size_t entry_off = static_cast<size_t>(subs_off + static_cast<uint64_t>(n) * 8u);
                const uint32_t code_count = readBE16(sub, entry_off + 2u);
                const uint32_t offset = readBE16(sub, entry_off + 6u);
                if (code_count == 0u) continue;
                if (offset != 0u) {
                    const uint64_t ids_off = static_cast<uint64_t>(entry_off + 6u) + offset;
                    if (ids_off < glyph_ids_off ||
                        ids_off + static_cast<uint64_t>(code_count) * 2u > sub_len) {
                        return false;
                    }
                }
            }
            return true;
        }
        case 4u: {
            if (avail < 16u) return false;
            const uint32_t num_segs = static_cast<uint32_t>(readBE16(sub, 6u)) / 2u;
            if (avail < 16u + static_cast<uint64_t>(num_segs) * 8u) return false;
            const size_t ends_off = 14u;
            const size_t starts_off = 16u + static_cast<size_t>(num_segs) * 2u;
            const size_t deltas_off = starts_off + static_cast<size_t>(num_segs) * 2u;
            const size_t offsets_off = deltas_off + static_cast<size_t>(num_segs) * 2u;
            const size_t glyph_ids_off = offsets_off + static_cast<size_t>(num_segs) * 2u;
            for (uint32_t n = 0; n < num_segs; ++n) {
                const uint32_t start = readBE16(sub, starts_off + n * 2u);
                const uint32_t end = readBE16(sub, ends_off + n * 2u);
                const uint32_t offset = readBE16(sub, offsets_off + n * 2u);
                if (start > end) return false;
                if (offset != 0u && offset != 0xFFFFu) {
                    if (n != num_segs - 1u || !(start == 0xFFFFu && end == 0xFFFFu)) {
                        const uint64_t p_off = static_cast<uint64_t>(offsets_off + n * 2u) + offset;
                        const uint64_t range_bytes = static_cast<uint64_t>(end - start + 1u) * 2u;
                        if (p_off < glyph_ids_off || p_off + range_bytes > avail) {
                            return false;
                        }
                    }
                } else if (offset == 0xFFFFu) {
                    if (n != num_segs - 1u || !(start == 0xFFFFu && end == 0xFFFFu)) {
                        return false;
                    }
                }
            }
            return true;
        }
        case 6u: {
            if (avail < 10u) return false;
            const uint32_t sub_len = readBE16(sub, 2u);
            const uint32_t count = readBE16(sub, 8u);
            return sub_len <= avail && sub_len >= 10u + count * 2u;
        }
        case 8u: {
            if (avail < 16u + 8192u) return false;
            const uint32_t sub_len = readBE32(sub, 4u);
            if (sub_len > avail || sub_len < 16u + 8192u) return false;
            const uint32_t num_groups = readBE32(sub, 12u + 8192u);
            const size_t groups_off = 16u + 8192u;
            if (num_groups > (avail - groups_off) / 12u) return false;
            uint32_t last = 0u;
            for (uint32_t n = 0; n < num_groups; ++n) {
                const size_t g = groups_off + static_cast<size_t>(n) * 12u;
                const uint32_t start = readBE32(sub, g);
                const uint32_t end = readBE32(sub, g + 4u);
                if (start > end) return false;
                if (n > 0u && start <= last) return false;
                last = end;
            }
            return true;
        }
        case 10u: {
            if (avail < 20u) return false;
            const uint32_t sub_len = readBE32(sub, 4u);
            const uint32_t count = readBE32(sub, 16u);
            return sub_len <= avail && sub_len >= 20u && ((sub_len - 20u) / 2u) >= count;
        }
        case 12u:
        case 13u: {
            if (avail < 16u) return false;
            const uint32_t sub_len = readBE32(sub, 4u);
            const uint32_t num_groups = readBE32(sub, 12u);
            if (sub_len > avail || sub_len < 16u || ((sub_len - 16u) / 12u) < num_groups) {
                return false;
            }
            uint32_t last = 0u;
            for (uint32_t n = 0; n < num_groups; ++n) {
                const size_t g = 16u + static_cast<size_t>(n) * 12u;
                const uint32_t start = readBE32(sub, g);
                const uint32_t end = readBE32(sub, g + 4u);
                if (start > end) return false;
                if (n > 0u && start <= last) return false;
                last = end;
            }
            return true;
        }
        case 14u: {
            if (avail < 10u) return false;
            const uint32_t sub_len = readBE32(sub, 2u);
            const uint32_t num_selectors = readBE32(sub, 6u);
            if (sub_len > avail || sub_len < 10u || ((sub_len - 10u) / 11u) < num_selectors) {
                return false;
            }
            uint32_t last_var_sel = 1u;
            for (uint32_t n = 0; n < num_selectors; ++n) {
                const size_t s_off = 10u + static_cast<size_t>(n) * 11u;
                const uint32_t var_sel = readBE24(sub, s_off);
                const uint32_t def_off = readBE32(sub, s_off + 3u);
                const uint32_t nondef_off = readBE32(sub, s_off + 7u);
                if (def_off >= sub_len || nondef_off >= sub_len) return false;
                if (var_sel < last_var_sel) return false;
                last_var_sel = var_sel + 1u;

                if (def_off != 0u) {
                    if (def_off > avail || avail - def_off < 4u) return false;
                    const uint32_t num_ranges = readBE32(sub, def_off);
                    if (num_ranges > (avail - def_off - 4u) / 4u) return false;
                    uint32_t last_base = 0u;
                    for (uint32_t i = 0; i < num_ranges; ++i) {
                        const size_t r_off = static_cast<size_t>(def_off) + 4u + static_cast<size_t>(i) * 4u;
                        const uint32_t base = readBE24(sub, r_off);
                        const uint32_t cnt = sub[r_off + 3u];
                        if (base + cnt >= 0x110000u || base < last_base) return false;
                        last_base = base + cnt + 1u;
                    }
                }
                if (nondef_off != 0u) {
                    if (nondef_off > avail || avail - nondef_off < 4u) return false;
                    const uint32_t num_mappings = readBE32(sub, nondef_off);
                    if (num_mappings > (avail - nondef_off - 4u) / 5u) return false;
                    uint32_t last_uni = 0u;
                    for (uint32_t i = 0; i < num_mappings; ++i) {
                        const size_t m_off = static_cast<size_t>(nondef_off) + 4u + static_cast<size_t>(i) * 5u;
                        const uint32_t uni = readBE24(sub, m_off);
                        if (uni >= 0x110000u || uni < last_uni) return false;
                        last_uni = uni + 1u;
                    }
                }
            }
            return true;
        }
        default:
            // Formats outside {0,2,4,6,8,10,12,13,14} are ignored by FreeType without calling validate().
            return true;
    }
}

std::string makePixelFaceKey(const std::string& font_path, uint32_t pixel_size) {
    std::string key = font_path;
    key.push_back('#');
    key.append(std::to_string(pixel_size));
    return key;
}

bool ensureLibraryInitialized() {
    if (g_ft_initialized) {
        return g_ft_library != nullptr;
    }

    if (FT_Init_FreeType(&g_ft_library) != 0) {
        DONG_LOG_INFO("FontMetrics: failed to initialize FreeType library");
        g_ft_library = nullptr;
        g_ft_initialized = true;
        return false;
    }

    FT_Library_SetLcdFilter(g_ft_library, FT_LCD_FILTER_LIGHT);

    g_ft_initialized = true;
    return true;
}

void evictFacesForFontPathLocked(const std::string& font_path) {
    auto it_d = g_design_face_cache.find(font_path);
    if (it_d != g_design_face_cache.end()) {
        if (it_d->second) {
            FT_Done_Face(it_d->second);
        }
        g_design_face_cache.erase(it_d);
        g_design_face_last_used.erase(font_path);
    }
    const std::string prefix = font_path + "#";
    for (auto it = g_pixel_face_cache.begin(); it != g_pixel_face_cache.end(); ) {
        if (it->first.rfind(prefix, 0) == 0) {
            if (it->second) {
                FT_Done_Face(it->second);
            }
            g_pixel_face_last_used.erase(it->first);
            it = g_pixel_face_cache.erase(it);
        } else {
            ++it;
        }
    }
}

void evictOldestDesignFaceIfNeededLocked(const std::string& keep_key) {
    if (g_design_face_cache.size() <= kMaxDesignFaces) {
        return;
    }
    std::string oldest_key;
    uint64_t oldest_use = UINT64_MAX;
    for (const auto& kv : g_design_face_last_used) {
        if (kv.second < oldest_use) {
            oldest_use = kv.second;
            oldest_key = kv.first;
        }
    }
    if (!oldest_key.empty() && oldest_key != keep_key) {
        auto it_face = g_design_face_cache.find(oldest_key);
        if (it_face != g_design_face_cache.end()) {
            if (it_face->second) {
                FT_Done_Face(it_face->second);
            }
            g_design_face_cache.erase(it_face);
        }
        g_design_face_last_used.erase(oldest_key);
        DONG_LOG_INFO("FontMetrics: evicted design-units face '%s' from cache", oldest_key.c_str());
    }
}

void evictOldestPixelFaceIfNeededLocked(const std::string& keep_key) {
    if (g_pixel_face_cache.size() <= kMaxPixelFaces) {
        return;
    }
    std::string oldest_key;
    uint64_t oldest_use = UINT64_MAX;
    for (const auto& kv : g_pixel_face_last_used) {
        if (kv.second < oldest_use) {
            oldest_use = kv.second;
            oldest_key = kv.first;
        }
    }
    if (!oldest_key.empty() && oldest_key != keep_key) {
        auto it_face = g_pixel_face_cache.find(oldest_key);
        if (it_face != g_pixel_face_cache.end()) {
            if (it_face->second) {
                FT_Done_Face(it_face->second);
            }
            g_pixel_face_cache.erase(it_face);
        }
        g_pixel_face_last_used.erase(oldest_key);
        DONG_LOG_INFO("FontMetrics: evicted pixel face '%s' from cache", oldest_key.c_str());
    }
}

} // namespace

dong::Mutex& getSharedFreeTypeMutex() {
    static dong::Mutex s_ft_mutex;
    return s_ft_mutex;
}

bool validateSfntCmapBytes(const uint8_t* data, size_t len) {
    if (!data || len < 12u) {
        return false;
    }

    size_t face_offset = 0u;
    uint32_t sfnt_tag = readBE32(data, 0u);
    if (sfnt_tag == 0x774F4632u || sfnt_tag == 0x774F4646u) {
        // WOFF2 / WOFF containers are not raw SFNT/TTF/OTF tables.
        return false;
    }
    if (sfnt_tag == 0x74746366u) { // 'ttcf' TrueType Collection
        if (len < 16u) {
            return false;
        }
        const uint32_t num_fonts = readBE32(data, 8u);
        if (num_fonts == 0u || num_fonts > (len - 12u) / 4u) {
            return false;
        }
        face_offset = readBE32(data, 12u);
        if (face_offset > len || len - face_offset < 12u) {
            return false;
        }
        sfnt_tag = readBE32(data, face_offset);
    }

    const bool is_sfnt =
        (sfnt_tag == 0x00010000u) || // TrueType
        (sfnt_tag == 0x4F54544Fu) || // 'OTTO' (CFF OpenType)
        (sfnt_tag == 0x74727565u) || // 'true' (Apple TrueType)
        (sfnt_tag == 0x74797031u);   // 'typ1'
    if (!is_sfnt) {
        return false;
    }

    const uint16_t num_tables = readBE16(data, face_offset + 4u);
    if (num_tables == 0u ||
        static_cast<uint64_t>(num_tables) * 16u > (len - face_offset - 12u)) {
        return false;
    }

    for (uint16_t t = 0; t < num_tables; ++t) {
        const size_t rec = face_offset + 12u + static_cast<size_t>(t) * 16u;
        const uint32_t tag = readBE32(data, rec);
        const uint32_t tbl_off = readBE32(data, rec + 8u);
        const uint32_t tbl_len = readBE32(data, rec + 12u);
        if (tbl_off > len || tbl_len > len - tbl_off) {
            return false;
        }
        if (tag == 0x636D6170u) { // 'cmap'
            if (tbl_len < 4u) {
                return false;
            }
            const uint8_t* cmap = data + tbl_off;
            const uint16_t num_cmaps = readBE16(cmap, 2u);
            size_t pos = 4u;
            for (uint16_t i = 0; i < num_cmaps && pos + 8u <= tbl_len; ++i, pos += 8u) {
                const uint32_t sub_off = readBE32(cmap, pos + 4u);
                if (sub_off == 0u || sub_off > tbl_len - 2u) {
                    continue;
                }
                if (!validateCmapSubtable(cmap + sub_off, tbl_len - sub_off)) {
                    return false;
                }
            }
        }
    }

    return true;
}

bool registerMemoryFontBytes(const std::string& virtual_path, const uint8_t* data, size_t len) {
    if (virtual_path.empty() || !data || len == 0) {
        return false;
    }

    // Strict SFNT + cmap pre-validation before handing untrusted bytes to FreeType,
    // preventing ft_longjmp -> __builtin_trap() on Wasm and rejecting malformed fonts cleanly.
    if (!validateSfntCmapBytes(data, len)) {
        DONG_LOG_WARN("FontMetrics: SFNT/cmap pre-validation failed for '%s' (len=%zu)",
                      virtual_path.c_str(), len);
        return false;
    }

    auto owned = std::make_shared<const std::vector<uint8_t>>(data, data + len);

    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    if (!ensureLibraryInitialized()) {
        return false;
    }

    auto it = g_memory_font_store.find(virtual_path);
    if (it != g_memory_font_store.end() && it->second &&
        it->second->size() == len &&
        std::memcmp(it->second->data(), data, len) == 0) {
        return true;
    }

    // Validate bytes via FT_Open_Face before committing so corrupt buffers never poison a slot.
    FT_Face probe = nullptr;
    const FT_Error err = openMemoryFaceOwnedLocked(g_ft_library, owned, &probe);
    if (err != 0 || !probe) {
        DONG_LOG_WARN("FontMetrics: FT_Open_Face validation failed for '%s' (err=%d, len=%zu)",
                      virtual_path.c_str(), static_cast<int>(err), len);
        return false;
    }
    FT_Done_Face(probe);

    if (it != g_memory_font_store.end()) {
        evictFacesForFontPathLocked(virtual_path);
        it->second = std::move(owned);
    } else {
        g_memory_font_store.emplace(virtual_path, std::move(owned));
    }
    return true;
}

bool hasIdenticalMemoryFontBytes(const std::string& virtual_path, const uint8_t* data, size_t len) {
    if (virtual_path.empty() || !data || len == 0) {
        return false;
    }
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    auto it = g_memory_font_store.find(virtual_path);
    return it != g_memory_font_store.end() && it->second &&
           it->second->size() == len &&
           std::memcmp(it->second->data(), data, len) == 0;
}

void unregisterMemoryFontBytes(const std::string& virtual_path) {
    if (virtual_path.empty()) {
        return;
    }
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    evictFacesForFontPathLocked(virtual_path);
    g_memory_font_store.erase(virtual_path);
}

bool hasMemoryFontBytes(const std::string& virtual_path) {
    if (virtual_path == kEmbeddedFallbackFontPath) {
        return true;
    }
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    auto it = g_memory_font_store.find(virtual_path);
    return it != g_memory_font_store.end() && it->second && !it->second->empty();
}

FT_Error openFreeTypeFace(FT_Library lib, const std::string& font_path, FT_Face* out_face) {
    if (!lib || !out_face || font_path.empty()) {
        return FT_Err_Invalid_Argument;
    }
    *out_face = nullptr;

    if (font_path.rfind("host://", 0) == 0) {
        return FT_Err_Cannot_Open_Resource;
    }

    // Fast path under lock: embedded fallback, memory store, or native disk file.
    {
        dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
        if (font_path == kEmbeddedFallbackFontPath) {
            return FT_New_Memory_Face(
                lib,
                reinterpret_cast<const FT_Byte*>(getEmbeddedFallbackFontData()),
                static_cast<FT_Long>(getEmbeddedFallbackFontSize()),
                0,
                out_face);
        }

        auto mem_it = g_memory_font_store.find(font_path);
        if (mem_it != g_memory_font_store.end() && mem_it->second && !mem_it->second->empty()) {
            return openMemoryFaceOwnedLocked(lib, mem_it->second, out_face);
        }

        if (font_path.rfind("mem://", 0) == 0) {
            return FT_Err_Cannot_Open_Resource;
        }

#if !defined(__wasm__)
        FT_Error err = FT_New_Face(lib, font_path.c_str(), 0, out_face);
        if (err == 0 && *out_face != nullptr) {
            return 0;
        }
#endif
    }

    // Slow path: read via DongFileSystem OUTSIDE getSharedFreeTypeMutex().
    std::vector<uint8_t> fs_bytes;
    if (!dong::path::readAllViaPlatformFS(font_path, fs_bytes) || fs_bytes.empty()) {
        return FT_Err_Cannot_Open_Resource;
    }
    if (!validateSfntCmapBytes(fs_bytes.data(), fs_bytes.size())) {
        DONG_LOG_WARN("FontMetrics: SFNT/cmap pre-validation failed for VFS font '%s' (len=%zu)",
                      font_path.c_str(), fs_bytes.size());
        return FT_Err_Invalid_Table;
    }

    auto owned = std::make_shared<const std::vector<uint8_t>>(std::move(fs_bytes));

    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    auto mem_it = g_memory_font_store.find(font_path);
    if (mem_it != g_memory_font_store.end() && mem_it->second && !mem_it->second->empty()) {
        return openMemoryFaceOwnedLocked(lib, mem_it->second, out_face);
    }

    const FT_Error mem_err = openMemoryFaceOwnedLocked(lib, owned, out_face);
    if (mem_err == 0 && *out_face != nullptr) {
        g_memory_font_store[font_path] = std::move(owned);
        return 0;
    }
    return mem_err;
}

FT_Error openFreeTypeFaceLocked(FT_Library lib, const std::string& font_path, FT_Face* out_face) {
    if (!lib || !out_face || font_path.empty()) {
        return FT_Err_Invalid_Argument;
    }
    *out_face = nullptr;

    // Virtual host-rendered fonts ("host://...") are handled by DongHostTextProvider, not FreeType.
    if (font_path.rfind("host://", 0) == 0) {
        return FT_Err_Cannot_Open_Resource;
    }

    // Built-in compact ASCII/Latin fallback TTF (rodata, zero heap allocation).
    if (font_path == kEmbeddedFallbackFontPath) {
        return FT_New_Memory_Face(
            lib,
            reinterpret_cast<const FT_Byte*>(getEmbeddedFallbackFontData()),
            static_cast<FT_Long>(getEmbeddedFallbackFontSize()),
            0,
            out_face);
    }

    // Refcounted memory font buffer (registered via dong_font_register_memory or @font-face).
    auto mem_it = g_memory_font_store.find(font_path);
    if (mem_it != g_memory_font_store.end() && mem_it->second && !mem_it->second->empty()) {
        return openMemoryFaceOwnedLocked(lib, mem_it->second, out_face);
    }

    if (font_path.rfind("mem://", 0) == 0) {
        return FT_Err_Cannot_Open_Resource;
    }

#if !defined(__wasm__)
    FT_Error err = FT_New_Face(lib, font_path.c_str(), 0, out_face);
    if (err == 0 && *out_face != nullptr) {
        return 0;
    }
#endif

    // Fallback: load via platform-injected DongFileSystem (callers that can unlock should prefer openFreeTypeFace).
    std::vector<uint8_t> fs_bytes;
    if (dong::path::readAllViaPlatformFS(font_path, fs_bytes) && !fs_bytes.empty()) {
        if (!validateSfntCmapBytes(fs_bytes.data(), fs_bytes.size())) {
            DONG_LOG_WARN("FontMetrics: SFNT/cmap pre-validation failed for VFS font '%s' (len=%zu)",
                          font_path.c_str(), fs_bytes.size());
            return FT_Err_Invalid_Table;
        }
        auto owned = std::make_shared<const std::vector<uint8_t>>(std::move(fs_bytes));
        const FT_Error mem_err = openMemoryFaceOwnedLocked(lib, owned, out_face);
        if (mem_err == 0 && *out_face != nullptr) {
            g_memory_font_store[font_path] = std::move(owned);
            return 0;
        }
        return mem_err;
    }

    return FT_Err_Cannot_Open_Resource;
}

void ScopedFTFace::reset() noexcept {
    if (face_) {
        dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
        FT_Done_Face(face_);
        face_ = nullptr;
    }
}

bool initializeFontLibrary() {
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    return ensureLibraryInitialized();
}

FT_Library getSharedFreeTypeLibrary() {
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    if (!ensureLibraryInitialized()) {
        return nullptr;
    }
    return g_ft_library;
}

namespace {

FT_Face getOrCreateDesignUnitsFaceInternal(const std::string& font_path, bool add_ref) {
    if (font_path.empty() || font_path.rfind("host://", 0) == 0) {
        return nullptr;
    }

    FT_Library lib = nullptr;
    {
        dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
        if (!ensureLibraryInitialized()) {
            return nullptr;
        }
        lib = g_ft_library;
        ++g_face_usage_counter;

        auto it = g_design_face_cache.find(font_path);
        if (it != g_design_face_cache.end() && it->second) {
            g_design_face_last_used[font_path] = g_face_usage_counter;
            if (add_ref && FT_Reference_Face(it->second) != 0) {
                DONG_LOG_ERROR("FontMetrics: FT_Reference_Face failed for design face '%s'", font_path.c_str());
                return nullptr;
            }
            return it->second;
        }
    }

    // Open face outside mutex when VFS I/O is needed.
    FT_Face face = nullptr;
    const FT_Error error = openFreeTypeFace(lib, font_path, &face);
    if (error != 0 || !face) {
        DONG_LOG_ERROR("FontMetrics: failed to open design face '%s': error=%d", font_path.c_str(), error);
        return nullptr;
    }

    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    ++g_face_usage_counter;
    auto existing = g_design_face_cache.find(font_path);
    if (existing != g_design_face_cache.end() && existing->second) {
        // Another thread populated the cache while we were loading.
        FT_Done_Face(face);
        g_design_face_last_used[font_path] = g_face_usage_counter;
        if (add_ref && FT_Reference_Face(existing->second) != 0) {
            return nullptr;
        }
        return existing->second;
    }

    DONG_LOG_INFO("FontMetrics: Loaded design face '%s' (family='%s', style='%s')",
                  font_path.c_str(),
                  face->family_name ? face->family_name : "?",
                  face->style_name ? face->style_name : "?");

    if (FT_Set_Pixel_Sizes(face, 0, face->units_per_EM > 0 ? face->units_per_EM : 16) != 0 &&
        face->num_fixed_sizes > 0) {
        (void)FT_Select_Size(face, 0);
    }

    g_design_face_cache[font_path] = face;
    g_design_face_last_used[font_path] = g_face_usage_counter;
    evictOldestDesignFaceIfNeededLocked(font_path);

    if (add_ref && FT_Reference_Face(face) != 0) {
        DONG_LOG_ERROR("FontMetrics: FT_Reference_Face failed for design face '%s'", font_path.c_str());
        return nullptr;
    }
    return face;
}

} // namespace

ScopedFTFace acquireDesignUnitsFace(const std::string& font_path) {
    FT_Face face = getOrCreateDesignUnitsFaceInternal(font_path, true);
    return face ? ScopedFTFace(face) : ScopedFTFace{};
}

FT_Face getOrCreateDesignUnitsFace(const std::string& font_path) {
    return getOrCreateDesignUnitsFaceInternal(font_path, false);
}

bool getFontMetrics(FT_Face face, UnifiedFontMetrics& out_metrics) {
    if (!face) {
        return false;
    }

    out_metrics.units_per_em = face->units_per_EM;

    TT_OS2* os2 = static_cast<TT_OS2*>(FT_Get_Sfnt_Table(face, ft_sfnt_os2));
    if (os2 && os2->sTypoAscender != 0 && os2->sTypoDescender != 0) {
        out_metrics.ascent_units = static_cast<float>(os2->sTypoAscender);
        out_metrics.descent_units = static_cast<float>(os2->sTypoDescender);
        out_metrics.line_gap_units = static_cast<float>(os2->sTypoLineGap);
        out_metrics.height_units = out_metrics.ascent_units - out_metrics.descent_units + out_metrics.line_gap_units;
    } else {
        out_metrics.ascent_units = static_cast<float>(face->ascender);
        out_metrics.descent_units = static_cast<float>(face->descender);
        out_metrics.line_gap_units = static_cast<float>(face->height - face->ascender + face->descender);
        out_metrics.height_units = static_cast<float>(face->height);
    }

    return true;
}

bool getGlyphMetrics(FT_Face face, uint32_t glyph_id, UnifiedGlyphMetrics& out_metrics) {
    if (!face) {
        return false;
    }

    if (FT_Load_Glyph(face, glyph_id, FT_LOAD_NO_SCALE) != 0) {
        DONG_LOG_INFO("FontMetrics: failed to load glyph %u in design units", glyph_id);
        return false;
    }

    constexpr float kFtFixedToUnits = 1.0f / 64.0f;

    out_metrics.glyph_id = glyph_id;
    out_metrics.advance_x_units = static_cast<float>(face->glyph->advance.x) * kFtFixedToUnits;
    out_metrics.bearing_x_units = static_cast<float>(face->glyph->metrics.horiBearingX) * kFtFixedToUnits;
    out_metrics.bearing_y_units = static_cast<float>(face->glyph->metrics.horiBearingY) * kFtFixedToUnits;
    out_metrics.width_units = static_cast<float>(face->glyph->metrics.width) * kFtFixedToUnits;
    out_metrics.height_units = static_cast<float>(face->glyph->metrics.height) * kFtFixedToUnits;

    return true;
}

ScopedFTFace getOrCreateFontFace(const std::string& font_path, uint32_t pixel_size) {
    if (font_path.empty() || font_path.rfind("host://", 0) == 0) {
        return ScopedFTFace{};
    }
    if (pixel_size == 0) {
        pixel_size = 64;
    }

    const std::string key = makePixelFaceKey(font_path, pixel_size);
    FT_Library lib = nullptr;
    {
        dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
        if (!ensureLibraryInitialized()) {
            return ScopedFTFace{};
        }
        lib = g_ft_library;
        ++g_face_usage_counter;

        auto it = g_pixel_face_cache.find(key);
        if (it != g_pixel_face_cache.end() && it->second) {
            g_pixel_face_last_used[key] = g_face_usage_counter;
            FT_Face cached = it->second;
            if (FT_Reference_Face(cached) != 0) {
                return ScopedFTFace{};
            }
            return ScopedFTFace(cached);
        }
    }

    FT_Face face = nullptr;
    if (openFreeTypeFace(lib, font_path, &face) != 0 || !face) {
        DONG_LOG_INFO("FontMetrics: failed to load font face '%s'", font_path.c_str());
        return ScopedFTFace{};
    }

    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    ++g_face_usage_counter;
    auto existing = g_pixel_face_cache.find(key);
    if (existing != g_pixel_face_cache.end() && existing->second) {
        FT_Done_Face(face);
        g_pixel_face_last_used[key] = g_face_usage_counter;
        if (FT_Reference_Face(existing->second) != 0) {
            return ScopedFTFace{};
        }
        return ScopedFTFace(existing->second);
    }

    if (FT_Set_Pixel_Sizes(face, 0, pixel_size) != 0 && face->num_fixed_sizes > 0) {
        int best_idx = 0;
        int best_diff = std::abs(static_cast<int>(face->available_sizes[0].height) - static_cast<int>(pixel_size));
        for (int i = 1; i < face->num_fixed_sizes; ++i) {
            int diff = std::abs(static_cast<int>(face->available_sizes[i].height) - static_cast<int>(pixel_size));
            if (diff < best_diff) {
                best_diff = diff;
                best_idx = i;
            }
        }
        (void)FT_Select_Size(face, best_idx);
    }

    g_pixel_face_cache[key] = face;
    g_pixel_face_last_used[key] = g_face_usage_counter;
    evictOldestPixelFaceIfNeededLocked(key);

    if (FT_Reference_Face(face) != 0) {
        DONG_LOG_ERROR("FontMetrics: FT_Reference_Face failed for pixel face '%s'", font_path.c_str());
        return ScopedFTFace{};
    }
    return ScopedFTFace(face);
}

bool rasterizeGlyphBitmapFromFontPath(const std::string& font_path,
                                      uint32_t glyph_id,
                                      float font_size_px,
                                      uint8_t* out_buf,
                                      uint32_t out_cap,
                                      dong_glyph_bitmap_info_t* out_info) {
    if (!out_info) {
        return false;
    }
    std::memset(out_info, 0, sizeof(*out_info));
    if (font_path.empty() || font_path.rfind("host://", 0) == 0) {
        return false;
    }

    const float req_px = (std::isfinite(font_size_px) && font_size_px > 0.0f) ? font_size_px : 16.0f;
    const float clamped_px = std::clamp(req_px, 4.0f, 256.0f);
    const uint32_t px_size = static_cast<uint32_t>(std::lround(clamped_px));
    ScopedFTFace scoped = getOrCreateFontFace(font_path, px_size);
    FT_Face face = scoped.get();
    if (!face) {
        return false;
    }

    dong::LockGuard<dong::Mutex> ft_lock(getSharedFreeTypeMutex());
    const FT_Int32 load_flags = FT_HAS_COLOR(face)
        ? (FT_LOAD_COLOR | FT_LOAD_RENDER)
        : FT_LOAD_RENDER;
    if (FT_Load_Glyph(face, glyph_id, load_flags) != 0 || !face->glyph) {
        return false;
    }

    const FT_GlyphSlot slot = face->glyph;
    const FT_Bitmap& bmp = slot->bitmap;
    const uint32_t w = static_cast<uint32_t>(bmp.width);
    const uint32_t h = static_cast<uint32_t>(bmp.rows);
    const bool is_rgba = (bmp.pixel_mode == FT_PIXEL_MODE_BGRA);
    const uint32_t bpp = is_rgba ? 4u : 1u;
    const uint64_t req_bytes64 = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * bpp;
    if (req_bytes64 > UINT32_MAX) {
        return false;
    }
    const uint32_t req_bytes = static_cast<uint32_t>(req_bytes64);

    // Validate bitmap pixel mode & pitch BEFORE returning size-query success.
    const int pitch = bmp.pitch;
    const uint32_t abs_pitch = static_cast<uint32_t>(pitch >= 0 ? pitch : -pitch);
    uint32_t min_src_row_bytes = 0u;
    if (req_bytes > 0u) {
        if (is_rgba) {
            min_src_row_bytes = w * 4u;
        } else if (bmp.pixel_mode == FT_PIXEL_MODE_MONO) {
            min_src_row_bytes = (w + 7u) / 8u;
        } else if (bmp.pixel_mode == FT_PIXEL_MODE_GRAY2) {
            min_src_row_bytes = (w + 3u) / 4u;
        } else if (bmp.pixel_mode == FT_PIXEL_MODE_GRAY4) {
            min_src_row_bytes = (w + 1u) / 2u;
        } else if (bmp.pixel_mode == FT_PIXEL_MODE_GRAY) {
            min_src_row_bytes = w;
        } else {
            return false;
        }
        if (abs_pitch < min_src_row_bytes) {
            return false;
        }
    }

    // Report actual FreeType raster pixel size in `reserved` when clamped or fixed-strike
    // (0 means exact requested size per #124 frozen ABI).
    uint32_t actual_raster_px = px_size;
    if (face->size && face->size->metrics.y_ppem > 0) {
        actual_raster_px = static_cast<uint32_t>(face->size->metrics.y_ppem);
    }
    const uint32_t reported_raster_px =
        (std::fabs(static_cast<float>(actual_raster_px) - req_px) > 0.5f) ? actual_raster_px : 0u;

    out_info->width = w;
    out_info->height = h;
    out_info->bearing_x = static_cast<int32_t>(slot->bitmap_left);
    out_info->bearing_y = static_cast<int32_t>(slot->bitmap_top);
    out_info->advance_x = static_cast<float>(slot->advance.x) / 64.0f;
    out_info->is_rgba = is_rgba ? 1u : 0u;
    out_info->required_bytes = req_bytes;
    out_info->reserved = reported_raster_px;

    if (!out_buf) {
        return true; // Size query
    }
    if (req_bytes == 0u) {
        return true; // Empty/whitespace glyph
    }
    if (out_cap < req_bytes || !bmp.buffer) {
        return false;
    }

    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* src_row = (pitch >= 0)
            ? (bmp.buffer + static_cast<size_t>(y) * static_cast<size_t>(pitch))
            : (bmp.buffer + static_cast<size_t>(h - 1u - y) * static_cast<size_t>(abs_pitch));
        uint8_t* dst_row = out_buf + static_cast<size_t>(y) * w * bpp;

        if (is_rgba) {
            for (uint32_t x = 0; x < w; ++x) {
                // FreeType FT_PIXEL_MODE_BGRA is premultiplied BGRA; un-premultiply to straight RGBA.
                uint8_t b = src_row[x * 4u + 0u];
                uint8_t g = src_row[x * 4u + 1u];
                uint8_t r = src_row[x * 4u + 2u];
                const uint8_t a = src_row[x * 4u + 3u];
                if (a == 0u) {
                    r = 0u;
                    g = 0u;
                    b = 0u;
                } else if (a < 255u) {
                    const uint32_t half = static_cast<uint32_t>(a) / 2u;
                    r = static_cast<uint8_t>(std::min<uint32_t>(255u, (static_cast<uint32_t>(r) * 255u + half) / a));
                    g = static_cast<uint8_t>(std::min<uint32_t>(255u, (static_cast<uint32_t>(g) * 255u + half) / a));
                    b = static_cast<uint8_t>(std::min<uint32_t>(255u, (static_cast<uint32_t>(b) * 255u + half) / a));
                }
                dst_row[x * 4u + 0u] = r;
                dst_row[x * 4u + 1u] = g;
                dst_row[x * 4u + 2u] = b;
                dst_row[x * 4u + 3u] = a;
            }
        } else if (bmp.pixel_mode == FT_PIXEL_MODE_MONO) {
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t byte_val = src_row[x >> 3];
                const uint8_t bit = static_cast<uint8_t>(0x80u >> (x & 7u));
                dst_row[x] = (byte_val & bit) ? 255u : 0u;
            }
        } else if (bmp.pixel_mode == FT_PIXEL_MODE_GRAY2) {
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t shift = static_cast<uint8_t>(6u - (x & 3u) * 2u);
                const uint8_t v = static_cast<uint8_t>((src_row[x >> 2] >> shift) & 0x03u);
                dst_row[x] = static_cast<uint8_t>(v * 85u);
            }
        } else if (bmp.pixel_mode == FT_PIXEL_MODE_GRAY4) {
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t shift = static_cast<uint8_t>((x & 1u) == 0u ? 4u : 0u);
                const uint8_t v = static_cast<uint8_t>((src_row[x >> 1] >> shift) & 0x0Fu);
                dst_row[x] = static_cast<uint8_t>(v * 17u);
            }
        } else {
            std::memcpy(dst_row, src_row, w);
        }
    }
    return true;
}

} // namespace dong::render
