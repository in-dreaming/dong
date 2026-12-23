#pragma once

#include "../core/dong_mutex.hpp"
#include "slug/slug_types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct hb_blob_t;
struct hb_face_t;
struct hb_font_t;

namespace dong::render {

// Zero-copy RAII wrapper over hb_blob_t*.
class OwnedHbBlob {
public:
    OwnedHbBlob() = default;
    explicit OwnedHbBlob(hb_blob_t* blob);
    ~OwnedHbBlob();

    OwnedHbBlob(const OwnedHbBlob&) = delete;
    OwnedHbBlob& operator=(const OwnedHbBlob&) = delete;
    OwnedHbBlob(OwnedHbBlob&& other) noexcept;
    OwnedHbBlob& operator=(OwnedHbBlob&& other) noexcept;

    const uint8_t* data() const noexcept;
    size_t size() const noexcept;
    bool empty() const noexcept { return size() == 0; }
    explicit operator bool() const noexcept { return blob_ != nullptr && size() > 0; }
    hb_blob_t* raw() const noexcept { return blob_; }

private:
    hb_blob_t* blob_ = nullptr;
};

// Design-unit font metrics and OS/2 style classification (zero FreeType).
struct FontFaceMetrics {
    uint32_t units_per_em = 0;
    float ascender = 0.0f;       // Positive, design units
    float descender = 0.0f;      // Negative, design units
    float line_gap = 0.0f;       // Design units
    float line_height = 0.0f;    // ascender - descender + line_gap
    float cap_height = 0.0f;     // Design units (OS/2 sCapHeight or hb_ot_metrics)
    float x_height = 0.0f;       // Design units (OS/2 sxHeight or hb_ot_metrics)
    float weight = 400.0f;       // OS/2 usWeightClass (100..900) / hb_style_get_value
    float width = 100.0f;        // Percentage (50..200) / hb_style_get_value
    float slant_angle = 0.0f;    // Degrees, CCW from upright (typically ~-12 for italic)
    bool is_italic = false;
    bool is_bold = false;
    bool has_os2 = false;
    bool use_typo_metrics = false;
    bool has_color_layers = false;  // Face contains COLRv0 table
    bool has_color_paint = false;   // Face contains COLRv1 paint table
    bool has_color_png = false;     // Face contains CBDT or sbix PNG table
};

// OpenType Variable Font axis descriptor cached on FontFaceEntry.
struct VariationAxisInfo {
    uint32_t tag = 0;       // OpenType tag ('wght', 'wdth', 'ital', 'slnt', 'opsz')
    float min_value = 0.0f;
    float default_value = 0.0f;
    float max_value = 0.0f;
};

// CSS-mapped variation instance parameters applied via hb_font_set_variations.
struct FontVariationParams {
    float weight = 400.0f;     // CSS font-weight (100..900) -> 'wght'
    float width_pct = 100.0f;  // CSS font-stretch % (50..200) -> 'wdth'
    bool italic = false;       // -> 'ital' (1.0/0.0) and 'slnt' (-12.0/0.0)
    float font_size = 0.0f;    // Optical size px (> 0) -> 'opsz'

    bool operator==(const FontVariationParams& o) const noexcept {
        return weight == o.weight && width_pct == o.width_pct &&
               italic == o.italic && font_size == o.font_size;
    }
};

uint64_t hashFontVariation(const FontVariationParams& vars) noexcept;

// Cache key identifying a face inside a TTF/OTF/TTC file.
struct FontFaceKey {
    std::string path;
    uint32_t face_index = 0;

    bool operator==(const FontFaceKey& o) const noexcept {
        return face_index == o.face_index && path == o.path;
    }
};

struct FontFaceKeyHash {
    size_t operator()(const FontFaceKey& k) const noexcept;
};

// Immutable, reference-counted HarfBuzz face + font pair backed by an mmap blob.
// All HarfBuzz objects are made immutable before publishing, so concurrent reads,
// shaping, metric queries, and outline extraction from any thread are safe.
class FontFaceEntry {
public:
    FontFaceEntry(std::string path,
                  uint32_t face_index,
                  std::shared_ptr<OwnedHbBlob> file_blob,
                  hb_face_t* face,
                  hb_font_t* font,
                  const FontFaceMetrics& metrics);
    ~FontFaceEntry();

    FontFaceEntry(const FontFaceEntry&) = delete;
    FontFaceEntry& operator=(const FontFaceEntry&) = delete;
    FontFaceEntry(FontFaceEntry&&) = delete;
    FontFaceEntry& operator=(FontFaceEntry&&) = delete;

    const std::string& path() const noexcept { return path_; }
    uint32_t faceIndex() const noexcept { return face_index_; }
    hb_face_t* hbFace() const noexcept { return face_; }
    hb_font_t* hbFont() const noexcept { return font_; }
    const FontFaceMetrics& metrics() const noexcept { return metrics_; }
    bool isVariable() const noexcept { return !axes_.empty(); }
    const std::vector<VariationAxisInfo>& variationAxes() const noexcept { return axes_; }
    // Returns cached immutable variation hb_font_t* (or base hbFont() if non-variable/default).
    hb_font_t* getOrCreateVariationFont(const FontVariationParams& vars) const;

private:
    std::string path_;
    uint32_t face_index_ = 0;
    std::shared_ptr<OwnedHbBlob> file_blob_;  // Shared across faces in the same TTC file
    hb_face_t* face_ = nullptr;
    hb_font_t* font_ = nullptr;
    FontFaceMetrics metrics_{};
    std::vector<VariationAxisInfo> axes_;
    mutable dong::SharedMutex var_mutex_;
    mutable std::unordered_map<uint64_t, hb_font_t*> variation_fonts_;
};

// Color emoji capability summary for a single glyph.
struct ColorGlyphInfo {
    bool has_layers = false;    // COLRv0 layered vector glyph
    uint32_t layer_count = 0;
    bool has_paint = false;     // COLRv1 paint-tree glyph
    bool has_png = false;       // CBDT/sbix embedded PNG glyph
};

// One COLRv0 color layer resolved against a CPAL palette.
struct ColorGlyphLayer {
    uint32_t glyph_id = 0;
    uint32_t color_index = 0;   // 0xFFFF means use foreground text color
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;
    bool is_foreground = false;
};

// One shaped glyph in design units (Y-up, matching HarfBuzz/OpenType).
struct RegistryShapedGlyph {
    uint32_t glyph_id = 0;
    uint32_t cluster = 0;       // Byte offset in input UTF-8 string
    int32_t x_advance = 0;
    int32_t y_advance = 0;
    int32_t x_offset = 0;
    int32_t y_offset = 0;
};

// Thread-safe, zero-FreeType font registry built solely on HarfBuzz-lean.
// Caches file blobs by path (so TTC faces share one mmap) and immutable
// (hb_face_t, hb_font_t) entries by (path, face_index) with RAII cleanup.
class FontFaceRegistry {
public:
    FontFaceRegistry() = default;
    ~FontFaceRegistry() = default;

    FontFaceRegistry(const FontFaceRegistry&) = delete;
    FontFaceRegistry& operator=(const FontFaceRegistry&) = delete;

    // Load or retrieve a cached font face. Returns nullptr on failure.
    std::shared_ptr<const FontFaceEntry> getOrLoadFace(std::string_view path,
                                                       uint32_t face_index = 0);

    // Register an in-memory TTF/OTF/TTC blob under `virtual_key` (e.g. "mem://Inter#1").
    // Copies `bytes` into an immutable HarfBuzz blob; returns face count (0 on failure).
    uint32_t registerMemoryBlob(std::string_view virtual_key,
                                const uint8_t* bytes,
                                size_t size);

    // Lookup an already-cached font face without touching disk.
    std::shared_ptr<const FontFaceEntry> findFace(std::string_view path,
                                                  uint32_t face_index = 0) const;

    // Remove one face from the cache (existing shared_ptr holders remain valid).
    bool evictFace(std::string_view path, uint32_t face_index = 0);

    // Release all cached faces and file blobs (existing shared_ptr holders remain valid).
    void clear();

    size_t faceCount() const;
    size_t blobCount() const;

    // Query number of faces inside a TTF/OTF/TTC file without caching.
    static uint32_t getFaceCountInFile(std::string_view path);

    // Copy cached design-unit metrics & OS/2 style flags.
    static bool getMetrics(const FontFaceEntry& entry, FontFaceMetrics& out_metrics);

    // Extract glyph outline in normalized em-space (1.0 = 1 em) as quadratic Beziers
    // suitable for slug::encodeCurves / slug::buildBands.
    // Returns false if the glyph has no vector outline (e.g. space or bitmap-only glyph).
    static bool getGlyphOutline(const FontFaceEntry& entry,
                                uint32_t glyph_id,
                                std::vector<slug::QuadraticBezier>& out_curves,
                                slug::BBox* out_bbox = nullptr,
                                const FontVariationParams* vars = nullptr);

    // Lookup nominal glyph ID for a Unicode codepoint.
    static bool getNominalGlyph(const FontFaceEntry& entry,
                                uint32_t codepoint,
                                uint32_t& out_glyph_id);

    // Query horizontal advance in design units.
    static bool getGlyphAdvance(const FontFaceEntry& entry,
                                uint32_t glyph_id,
                                int32_t& out_x_advance,
                                const FontVariationParams* vars = nullptr);

    // Check COLRv0 vector layer, COLRv1 paint, & CBDT/sbix PNG availability for a glyph.
    // If ppem > 0, checks PNG lookup using a temporary sub-font at that ppem.
    static ColorGlyphInfo detectColorGlyph(const FontFaceEntry& entry,
                                           uint32_t glyph_id,
                                           uint32_t ppem = 0);

    // Retrieve COLRv0 layers and resolved palette colors (if CPAL exists).
    static bool getColorGlyphLayers(const FontFaceEntry& entry,
                                    uint32_t glyph_id,
                                    std::vector<ColorGlyphLayer>& out_layers,
                                    uint32_t palette_index = 0);

    // Retrieve embedded PNG blob (CBDT or sbix) for a glyph. Returns empty blob if absent.
    // If ppem > 0, selects the best matching strike via a lightweight sub-font.
    static OwnedHbBlob getColorGlyphPng(const FontFaceEntry& entry,
                                        uint32_t glyph_id,
                                        uint32_t ppem = 0);

    // Shape a UTF-8 string using a thread-local pooled hb_buffer_t.
    // Outputs glyph IDs, UTF-8 byte clusters, and design-unit advances/offsets.
    // direction_override: 0 = auto-guess, >0 = force LTR, <0 = force RTL.
    static bool shapeUtf8(const FontFaceEntry& entry,
                          std::string_view utf8,
                          std::vector<RegistryShapedGlyph>& out_glyphs,
                          int32_t* out_total_advance = nullptr,
                          const char* bcp47_lang = nullptr,
                          const FontVariationParams* vars = nullptr,
                          int8_t direction_override = 0,
                          bool* out_is_rtl = nullptr);

private:
    std::shared_ptr<OwnedHbBlob> getOrMapBlobLocked(const std::string& path);

    mutable dong::SharedMutex mutex_;
    std::unordered_map<std::string, std::shared_ptr<OwnedHbBlob>> memory_blobs_;
    std::unordered_map<std::string, std::weak_ptr<OwnedHbBlob>> blob_cache_;
    std::unordered_map<FontFaceKey, std::shared_ptr<const FontFaceEntry>, FontFaceKeyHash> face_cache_;
};

} // namespace dong::render
