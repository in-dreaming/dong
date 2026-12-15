#pragma once

#include <string>
#include <unordered_map>
#include <cstdint>
#include <cstddef>

#include "../core/dong_threading.hpp"
#include "../../include/dong_drawlist.h"

#include <ft2build.h>
#include FT_FREETYPE_H

namespace dong::render {

// 统一字体度量信息（design units 空间）
struct UnifiedFontMetrics {
    uint32_t units_per_em = 0;      // 字体的 EM 单位（如 2048）
    float ascent_units = 0.0f;      // design units
    float descent_units = 0.0f;     // design units（通常为负值）
    float line_gap_units = 0.0f;    // design units
    float height_units = 0.0f;      // ascent - descent + line_gap
};

// 统一字形度量信息（design units 空间）
struct UnifiedGlyphMetrics {
    uint32_t glyph_id = 0;
    float advance_x_units = 0.0f;   // design units
    float bearing_x_units = 0.0f;   // design units
    float bearing_y_units = 0.0f;   // design units
    float width_units = 0.0f;       // design units
    float height_units = 0.0f;      // design units
    
    // MSDF 生成元数据（与字号无关）
    float msdf_scale = 1.0f;
    float msdf_translate_x = 0.0f;
    float msdf_translate_y = 0.0f;
};

// 确保 FreeType 库已初始化，失败返回 false。
bool initializeFontLibrary();

// 获取共享的 FreeType 库句柄，如未初始化则返回 nullptr。
FT_Library getSharedFreeTypeLibrary();

// 保护共享 FT_Library 以及共享 FT_Face 访问的全局互斥锁。
dong::Mutex& getSharedFreeTypeMutex();

// Validate SFNT/TTC header, table directory bounds, and cmap subtables (formats 0/2/4/6/8/10/12/13/14)
// so malformed or truncated subtables are rejected cleanly without triggering FreeType ft_longjmp traps.
bool validateSfntCmapBytes(const uint8_t* data, size_t len);

// Register (or replace) raw TTF/OTF bytes in Dong's refcounted memory font store under `virtual_path`.
// Each opened FT_Face retains a shared_ptr to its byte buffer via FT_OPEN_STREAM so replacement
// or eviction can never cause a use-after-free.
bool registerMemoryFontBytes(const std::string& virtual_path, const uint8_t* data, size_t len);

// Returns true if `virtual_path` is registered with byte-identical content.
bool hasIdenticalMemoryFontBytes(const std::string& virtual_path, const uint8_t* data, size_t len);

// Remove `virtual_path` from the memory font store and evict its cached faces.
// Any live FT_Face already opened against the buffer retains its own shared_ptr ref until closed.
void unregisterMemoryFontBytes(const std::string& virtual_path);

// Returns true if `virtual_path` resolves to an in-memory font buffer (including built-in fallback).
bool hasMemoryFontBytes(const std::string& virtual_path);

// Open an FT_Face from memory store, embedded fallback, disk path, or DongFileSystem.
// Reads VFS bytes outside getSharedFreeTypeMutex() to avoid holding the FT mutex across VFS I/O.
// Caller MUST NOT hold getSharedFreeTypeMutex().
FT_Error openFreeTypeFace(FT_Library lib, const std::string& font_path, FT_Face* out_face);

// Open an FT_Face from memory store, embedded fallback, DongFileSystem, or disk path.
// Caller MUST hold getSharedFreeTypeMutex().
FT_Error openFreeTypeFaceLocked(FT_Library lib, const std::string& font_path, FT_Face* out_face);

// Rasterize a glyph from a FreeType-backed font_path into alpha8 or straight RGBA8 pixels for host atlases.
// Returns false for "host://" virtual fonts or invalid glyphs. When out_buf == nullptr, fills out_info
// and returns true as a buffer-size query.
bool rasterizeGlyphBitmapFromFontPath(const std::string& font_path,
                                      uint32_t glyph_id,
                                      float font_size_px,
                                      uint8_t* out_buf,
                                      uint32_t out_cap,
                                      dong_glyph_bitmap_info_t* out_info);

// RAII handle holding an FT_Reference_Face reference to an FT_Face so concurrent
// LRU eviction cannot free the underlying face while a caller is using it.
class ScopedFTFace {
public:
    ScopedFTFace() = default;
    ~ScopedFTFace() { reset(); }

    ScopedFTFace(const ScopedFTFace&) = delete;
    ScopedFTFace& operator=(const ScopedFTFace&) = delete;

    ScopedFTFace(ScopedFTFace&& other) noexcept : face_(other.face_) {
        other.face_ = nullptr;
    }

    ScopedFTFace& operator=(ScopedFTFace&& other) noexcept {
        if (this != &other) {
            reset();
            face_ = other.face_;
            other.face_ = nullptr;
        }
        return *this;
    }

    FT_Face get() const noexcept { return face_; }
    explicit operator bool() const noexcept { return face_ != nullptr; }
    FT_Face operator->() const noexcept { return face_; }

    // Release ownership of the referenced FT_Face; caller must eventually call
    // FT_Done_Face while holding getSharedFreeTypeMutex().
    FT_Face release() noexcept {
        FT_Face f = face_;
        face_ = nullptr;
        return f;
    }

    void reset() noexcept;

private:
    friend ScopedFTFace acquireDesignUnitsFace(const std::string& font_path);
    friend ScopedFTFace getOrCreateFontFace(const std::string& font_path, uint32_t pixel_size);

    explicit ScopedFTFace(FT_Face referenced_face) noexcept : face_(referenced_face) {}

    FT_Face face_ = nullptr;
};

// 获取或创建指定字体的 FT_Face（无缩放，design units 模式），返回受引用计数保护的句柄。
ScopedFTFace acquireDesignUnitsFace(const std::string& font_path);

// 获取或创建指定字体的 FT_Face（无缩放，design units 模式）
// 返回的 FT_Face 由本模块持有与回收，调用方不应调用 FT_Done_Face。
FT_Face getOrCreateDesignUnitsFace(const std::string& font_path);

// 获取字体的统一度量（design units）
bool getFontMetrics(FT_Face face, UnifiedFontMetrics& out_metrics);

// 获取字形的统一度量（design units）
bool getGlyphMetrics(FT_Face face, uint32_t glyph_id, UnifiedGlyphMetrics& out_metrics);

// 获取或创建指定字体与像素大小的 FT_Face，返回受引用计数保护的句柄，防止 LRU 淘汰竞争 UAF。
ScopedFTFace getOrCreateFontFace(const std::string& font_path, uint32_t pixel_size);

} // namespace dong::render
