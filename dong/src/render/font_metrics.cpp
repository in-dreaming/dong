#include "font_metrics.hpp"
#include "embedded_fallback_font.hpp"
#include "../core/log.h"
#include "../core/dong_path_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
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

// Pinned in-memory font byte buffers kept alive for FT_New_Memory_Face lifetime.
// Replaced buffers are parked in g_retired_memory_fonts so any live FT_Face referencing
// them remains memory-safe until shutdown.
std::unordered_map<std::string, std::unique_ptr<std::vector<uint8_t>>> g_memory_font_store;
std::vector<std::unique_ptr<std::vector<uint8_t>>> g_retired_memory_fonts;

// Simple LRU counters
std::unordered_map<std::string, uint64_t> g_design_face_last_used;
std::unordered_map<std::string, uint64_t> g_pixel_face_last_used;
uint64_t g_face_usage_counter = 0;

constexpr std::size_t kMaxDesignFaces = 32;
constexpr std::size_t kMaxPixelFaces = 64;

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

} // namespace

dong::Mutex& getSharedFreeTypeMutex() {
    static dong::Mutex s_ft_mutex;
    return s_ft_mutex;
}

bool registerMemoryFontBytes(const std::string& virtual_path, const uint8_t* data, size_t len) {
    if (virtual_path.empty() || !data || len == 0) {
        return false;
    }
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    if (!ensureLibraryInitialized()) {
        return false;
    }

    // Validate bytes before committing so corrupt buffers never poison an existing slot.
    FT_Face probe = nullptr;
    const FT_Error err = FT_New_Memory_Face(
        g_ft_library,
        reinterpret_cast<const FT_Byte*>(data),
        static_cast<FT_Long>(len),
        0,
        &probe);
    if (err != 0 || !probe) {
        DONG_LOG_WARN("FontMetrics: FT_New_Memory_Face validation failed for '%s' (err=%d, len=%zu)",
                      virtual_path.c_str(), static_cast<int>(err), len);
        return false;
    }
    FT_Done_Face(probe);

    auto it = g_memory_font_store.find(virtual_path);
    if (it != g_memory_font_store.end() && it->second &&
        it->second->size() == len &&
        std::memcmp(it->second->data(), data, len) == 0) {
        return true;
    }

    auto copy = std::make_unique<std::vector<uint8_t>>(data, data + len);
    if (it != g_memory_font_store.end()) {
        evictFacesForFontPathLocked(virtual_path);
        static constexpr size_t kMaxRetiredMemoryFonts = 16;
        if (g_retired_memory_fonts.size() >= kMaxRetiredMemoryFonts) {
            g_retired_memory_fonts.erase(g_retired_memory_fonts.begin());
        }
        g_retired_memory_fonts.push_back(std::move(it->second));
        it->second = std::move(copy);
    } else {
        g_memory_font_store.emplace(virtual_path, std::move(copy));
    }
    return true;
}

bool hasMemoryFontBytes(const std::string& virtual_path) {
    if (virtual_path == kEmbeddedFallbackFontPath) {
        return true;
    }
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    return g_memory_font_store.find(virtual_path) != g_memory_font_store.end();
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

    // Pinned memory font buffer (registered via dong_font_register_memory or @font-face).
    auto mem_it = g_memory_font_store.find(font_path);
    if (mem_it != g_memory_font_store.end() && mem_it->second && !mem_it->second->empty()) {
        return FT_New_Memory_Face(
            lib,
            reinterpret_cast<const FT_Byte*>(mem_it->second->data()),
            static_cast<FT_Long>(mem_it->second->size()),
            0,
            out_face);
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

    // Load via platform-injected DongFileSystem (Wasm virtual FS, .dpkg archives, custom VFS).
    std::vector<uint8_t> fs_bytes;
    if (dong::path::readAllViaPlatformFS(font_path, fs_bytes) && !fs_bytes.empty()) {
        auto owned = std::make_unique<std::vector<uint8_t>>(std::move(fs_bytes));
        const FT_Byte* ptr = reinterpret_cast<const FT_Byte*>(owned->data());
        const FT_Long sz = static_cast<FT_Long>(owned->size());
        FT_Error mem_err = FT_New_Memory_Face(lib, ptr, sz, 0, out_face);
        if (mem_err == 0 && *out_face != nullptr) {
            g_memory_font_store.emplace(font_path, std::move(owned));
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

// Caller MUST hold getSharedFreeTypeMutex().
FT_Face getOrCreateDesignUnitsFaceLocked(const std::string& font_path) {
    if (font_path.empty() || font_path.rfind("host://", 0) == 0) {
        return nullptr;
    }
    if (!ensureLibraryInitialized()) {
        return nullptr;
    }

    ++g_face_usage_counter;

    auto it = g_design_face_cache.find(font_path);
    if (it != g_design_face_cache.end()) {
        g_design_face_last_used[font_path] = g_face_usage_counter;
        return it->second;
    }

    FT_Face face = nullptr;
    FT_Error error = openFreeTypeFaceLocked(g_ft_library, font_path, &face);
    if (error != 0) {
        DONG_LOG_ERROR("FontMetrics: failed to open design face '%s': error=%d", font_path.c_str(), error);
        return nullptr;
    }
    if (!face) {
        DONG_LOG_ERROR("FontMetrics: openFreeTypeFaceLocked returned NULL face for '%s'", font_path.c_str());
        return nullptr;
    }

    DONG_LOG_INFO("FontMetrics: Loaded design face '%s' (family='%s', style='%s')",
                  font_path.c_str(),
                  face->family_name ? face->family_name : "?",
                  face->style_name ? face->style_name : "?");

    if (FT_Set_Pixel_Sizes(face, 0, face->units_per_EM > 0 ? face->units_per_EM : 16) != 0 &&
        face->num_fixed_sizes > 0) {
        (void)FT_Select_Size(face, 0);
    }

    g_design_face_cache.emplace(font_path, face);
    g_design_face_last_used[font_path] = g_face_usage_counter;

    if (g_design_face_cache.size() > kMaxDesignFaces) {
        std::string oldest_key;
        uint64_t oldest_use = UINT64_MAX;
        for (const auto& kv : g_design_face_last_used) {
            if (kv.second < oldest_use) {
                oldest_use = kv.second;
                oldest_key = kv.first;
            }
        }
        if (!oldest_key.empty() && oldest_key != font_path) {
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

    return face;
}

} // namespace

ScopedFTFace acquireDesignUnitsFace(const std::string& font_path) {
    if (font_path.empty() || font_path.rfind("host://", 0) == 0) {
        return ScopedFTFace{};
    }
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    FT_Face face = getOrCreateDesignUnitsFaceLocked(font_path);
    if (!face) {
        return ScopedFTFace{};
    }
    if (FT_Reference_Face(face) != 0) {
        DONG_LOG_ERROR("FontMetrics: FT_Reference_Face failed for design face '%s'", font_path.c_str());
        return ScopedFTFace{};
    }
    return ScopedFTFace(face);
}

FT_Face getOrCreateDesignUnitsFace(const std::string& font_path) {
    if (font_path.empty() || font_path.rfind("host://", 0) == 0) {
        return nullptr;
    }
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    return getOrCreateDesignUnitsFaceLocked(font_path);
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
    dong::LockGuard<dong::Mutex> lock(getSharedFreeTypeMutex());
    if (!ensureLibraryInitialized()) {
        return ScopedFTFace{};
    }

    ++g_face_usage_counter;

    const std::string key = makePixelFaceKey(font_path, pixel_size);
    auto it = g_pixel_face_cache.find(key);
    if (it != g_pixel_face_cache.end()) {
        g_pixel_face_last_used[key] = g_face_usage_counter;
        FT_Face cached = it->second;
        if (!cached || FT_Reference_Face(cached) != 0) {
            return ScopedFTFace{};
        }
        return ScopedFTFace(cached);
    }

    FT_Face face = nullptr;
    if (openFreeTypeFaceLocked(g_ft_library, font_path, &face) != 0 || !face) {
        DONG_LOG_INFO("FontMetrics: failed to load font face '%s'", font_path.c_str());
        return ScopedFTFace{};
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

    g_pixel_face_cache.emplace(key, face);
    g_pixel_face_last_used[key] = g_face_usage_counter;

    if (g_pixel_face_cache.size() > kMaxPixelFaces) {
        std::string oldest_key;
        uint64_t oldest_use = UINT64_MAX;
        for (const auto& kv : g_pixel_face_last_used) {
            if (kv.second < oldest_use) {
                oldest_use = kv.second;
                oldest_key = kv.first;
            }
        }
        if (!oldest_key.empty() && oldest_key != key) {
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

    const float clamped_px = std::clamp(
        std::isfinite(font_size_px) ? font_size_px : 16.0f, 4.0f, 256.0f);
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

    out_info->width = w;
    out_info->height = h;
    out_info->bearing_x = static_cast<int32_t>(slot->bitmap_left);
    out_info->bearing_y = static_cast<int32_t>(slot->bitmap_top);
    out_info->advance_x = static_cast<float>(slot->advance.x) / 64.0f;
    out_info->is_rgba = is_rgba ? 1u : 0u;
    out_info->required_bytes = req_bytes;
    out_info->reserved = 0u;

    if (!out_buf) {
        return true; // Size query
    }
    if (req_bytes == 0u) {
        return true; // Empty/whitespace glyph
    }
    if (out_cap < req_bytes || !bmp.buffer) {
        return false;
    }

    const int pitch = bmp.pitch;
    const uint32_t abs_pitch = static_cast<uint32_t>(pitch >= 0 ? pitch : -pitch);
    uint32_t min_src_row_bytes = 0u;
    if (is_rgba) {
        min_src_row_bytes = w * 4u;
    } else if (bmp.pixel_mode == FT_PIXEL_MODE_MONO) {
        min_src_row_bytes = (w + 7u) / 8u;
    } else if (bmp.pixel_mode == FT_PIXEL_MODE_GRAY) {
        min_src_row_bytes = w;
    } else {
        return false;
    }
    if (abs_pitch < min_src_row_bytes) {
        return false;
    }

    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* src_row = (pitch >= 0)
            ? (bmp.buffer + static_cast<size_t>(y) * static_cast<size_t>(pitch))
            : (bmp.buffer + static_cast<size_t>(h - 1u - y) * static_cast<size_t>(abs_pitch));
        uint8_t* dst_row = out_buf + static_cast<size_t>(y) * w * bpp;

        if (is_rgba) {
            for (uint32_t x = 0; x < w; ++x) {
                // FreeType FT_PIXEL_MODE_BGRA is premultiplied BGRA; convert to RGBA.
                dst_row[x * 4u + 0u] = src_row[x * 4u + 2u];
                dst_row[x * 4u + 1u] = src_row[x * 4u + 1u];
                dst_row[x * 4u + 2u] = src_row[x * 4u + 0u];
                dst_row[x * 4u + 3u] = src_row[x * 4u + 3u];
            }
        } else if (bmp.pixel_mode == FT_PIXEL_MODE_MONO) {
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t byte_val = src_row[x >> 3];
                const uint8_t bit = static_cast<uint8_t>(0x80u >> (x & 7u));
                dst_row[x] = (byte_val & bit) ? 255u : 0u;
            }
        } else {
            std::memcpy(dst_row, src_row, w);
        }
    }
    return true;
}

} // namespace dong::render
