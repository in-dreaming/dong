#pragma once

#include "../font_face_registry.hpp"
#include "../text_layout_core_v2.hpp"
#include "slug_cache_v2.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dong::render::slug {

// Fallback draw record for color-bitmap emoji glyphs (CBDT / sbix PNG).
// These bypass the Slug vector curve cache and route to the shared ImageAtlas.
struct ColorEmojiDrawV2 {
    FontHandle font_handle = kInvalidFontHandle;
    uint32_t glyph_id = 0;
    float x = 0.0f;       // Top-left screen X (Y-down)
    float y = 0.0f;       // Top-left screen Y (Y-down)
    float width = 0.0f;
    float height = 0.0f;
    uint32_t color_rgba8 = 0xFFFFFFFFu; // Premultiplied tint 0xRRGGBBAA
    uint32_t clip_index = DONG_NO_CLIP_INDEX;
    uint32_t ppem = 0;
    bool is_colr_paint = false;
};

struct SlugEmitStats {
    uint32_t slug_glyphs_emitted = 0;
    uint32_t emoji_glyphs_emitted = 0;
    uint32_t colr_layers_emitted = 0;
    uint32_t skipped_empty_glyphs = 0;
    uint32_t cache_hits = 0;
    uint32_t cache_inserts = 0;
};

// Premultiplies straight-alpha 0xRRGGBBAA into premultiplied 0xRRGGBBAA.
uint32_t premultiplyRgba8(uint32_t straight_rgba8) noexcept;

// End-to-end zero-FreeType, zero-msdfgen text system connecting:
//   FontFaceRegistry (HarfBuzz-lean) -> TextLayoutCoreV2 (ParagraphLayoutCache)
//   -> SlugCacheV2 (RGBA16_FLOAT + RG16_UINT + dirty rows) -> DongSlugGlyphInstanceV2 (64 B).
class SlugTextSystemV2 {
public:
    explicit SlugTextSystemV2(const SlugCacheConfig& cache_config = {});
    ~SlugTextSystemV2() = default;

    SlugTextSystemV2(const SlugTextSystemV2&) = delete;
    SlugTextSystemV2& operator=(const SlugTextSystemV2&) = delete;

    // Register an existing FontFaceEntry (or deduplicate by (path, face_index)).
    FontHandle registerFace(const std::shared_ptr<const FontFaceEntry>& entry);

    // Load via FontFaceRegistry (single mmap shared across TTC indices) and register.
    FontHandle registerFontFile(std::string_view path, uint32_t face_index = 0);

    // Append a fallback font used when the primary font returns glyph_id == 0.
    void addFallbackFont(FontHandle handle);

    // Optional on-demand fallback resolver called when neither primary nor any
    // registered fallback font covers a Unicode codepoint (prevents tofu squares).
    using MissingCodepointResolverFn = FontHandle (*)(void* user_data,
                                                      uint32_t codepoint,
                                                      FontHandle primary_handle,
                                                      bool prefer_color);
    void setMissingCodepointResolver(MissingCodepointResolverFn fn, void* user_data) noexcept;

    std::shared_ptr<const FontFaceEntry> resolveFace(FontHandle handle) const;

    // TextShaperFn adapter for TextLayoutCoreV2 / ParagraphLayoutCache.
    // Pass `this` as user_data.
    static bool textShaperCallback(void* user_data,
                                   std::string_view utf8_slice,
                                   const FontRequestParams& params,
                                   std::vector<ShapedGlyphV2>& out_glyphs);

    // Shape a UTF-8 slice into design-unit ShapedGlyphV2 entries, splitting runs
    // cleanly across registered fallback fonts whenever glyph_id == 0.
    bool shape(std::string_view utf8_slice,
               const FontRequestParams& params,
               std::vector<ShapedGlyphV2>& out_glyphs) const;

    // Emit 64-byte DongSlugGlyphInstanceV2 records from a cached ParagraphLayout.
    // Never invokes shaping (read-only over ParagraphLayout). Extracts outlines on
    // SlugCacheV2 miss, routes CBDT/sbix PNG emoji to out_emoji_draws, and expands
    // COLRv0 layers directly into Slug vector instances.
    SlugEmitStats emitGlyphInstances(const ParagraphLayout& layout,
                                     float origin_x,
                                     float origin_y,
                                     uint32_t clip_index,
                                     std::vector<DongSlugGlyphInstanceV2>& out_slug_instances,
                                     std::vector<ColorEmojiDrawV2>* out_emoji_draws = nullptr,
                                     bool input_colors_premultiplied = false);

    // Direct access to incremental GPU upload state (Dong.ResourceUpload).
    DirtyRowRange getCurveDirtyRange() const { return slug_cache_.getCurveDirtyRange(); }
    DirtyRowRange getBandDirtyRange() const { return slug_cache_.getBandDirtyRange(); }
    void clearDirtyRanges() { slug_cache_.clearDirtyRanges(); }

    uint32_t curveWidth() const noexcept { return slug_cache_.curveWidth(); }
    uint32_t curveAllocatedRows() const { return slug_cache_.curveAllocatedRows(); }
    uint32_t bandWidth() const noexcept { return slug_cache_.bandWidth(); }
    uint32_t bandAllocatedRows() const { return slug_cache_.bandAllocatedRows(); }

    size_t copyCurveRows(uint32_t row_begin, uint32_t row_end,
                         CurveTexelFP16* dst, size_t dst_count) const {
        return slug_cache_.copyCurveRows(row_begin, row_end, dst, dst_count);
    }
    size_t copyBandRows(uint32_t row_begin, uint32_t row_end,
                        BandTexelU16* dst, size_t dst_count) const {
        return slug_cache_.copyBandRows(row_begin, row_end, dst, dst_count);
    }

    uint64_t cacheEpoch() const { return slug_cache_.epoch(); }
    SlugCacheStats cacheStats() const { return slug_cache_.stats(); }

    FontFaceRegistry& registry() noexcept { return registry_; }
    const FontFaceRegistry& registry() const noexcept { return registry_; }
    SlugCacheV2& slugCache() noexcept { return slug_cache_; }
    const SlugCacheV2& slugCache() const noexcept { return slug_cache_; }

private:
    bool ensureSlugGlyph(const FontFaceEntry& face,
                         FontHandle font_handle,
                         uint32_t glyph_id,
                         const FontVariationParams* vars,
                         GlyphEntryV2& out_entry,
                         SlugEmitStats& stats);

    void appendSingleSlugInstance(const GlyphEntryV2& entry,
                                  float glyph_x,
                                  float glyph_y,
                                  float font_size,
                                  uint32_t units_per_em,
                                  uint32_t color_premul_rgba8,
                                  uint32_t clip_index,
                                  std::vector<DongSlugGlyphInstanceV2>& out_instances) const;

    FontFaceRegistry registry_;
    SlugCacheV2 slug_cache_;

    mutable std::shared_mutex faces_mutex_;
    FontHandle next_handle_ = 1;
    std::unordered_map<FontHandle, std::shared_ptr<const FontFaceEntry>> faces_by_handle_;
    std::unordered_map<FontFaceKey, FontHandle, FontFaceKeyHash> handle_by_key_;
    std::vector<FontHandle> fallback_handles_;
    MissingCodepointResolverFn missing_cp_resolver_ = nullptr;
    void* missing_cp_user_data_ = nullptr;
};

} // namespace dong::render::slug
