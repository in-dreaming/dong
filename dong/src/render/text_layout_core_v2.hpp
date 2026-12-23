#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dong::render {

using FontHandle = uint64_t;
using StyleRunId = uint32_t;
using ColorRgba8 = uint32_t; // 0xRRGGBBAA (matches dong_dom_abi.h)

inline constexpr FontHandle kInvalidFontHandle = 0;

enum class WhiteSpaceMode : uint8_t {
    Normal = 0,
    Nowrap,
    Pre,
    PreWrap,
    PreLine,
    BreakSpaces,
};

enum class TextTransformMode : uint8_t {
    None = 0,
    Uppercase,
    Lowercase,
    Capitalize,
};

enum class WordBreakMode : uint8_t {
    Normal = 0,
    BreakAll,
    KeepAll,
};

enum class OverflowWrapMode : uint8_t {
    Normal = 0,
    BreakWord,
    Anywhere,
};

enum class TextAlignMode : uint8_t {
    Left = 0,
    Center,
    Right,
    Justify,
    Start,
    End,
};

enum class TextDirectionMode : uint8_t {
    Auto = 0, // Detect base direction per paragraph from first strong UAX #9 character
    Ltr,
    Rtl,
};

enum class TextOverflowMode : uint8_t {
    Clip = 0,
    Ellipsis,
};

enum class VerticalAlignMode : uint8_t {
    Baseline = 0,
    Top,
    Middle,
    Bottom,
    Sub,
    Super,
};

// Output of the decoupled shaping callback.
// When units_per_em > 0, x_advance/x_offset/y_offset/ascender/descender/line_gap
// are in font design units (Y-up, matching HarfBuzz/FontFaceRegistry) and scaled
// by font_size / units_per_em. When units_per_em == 0, they are already in px.
struct ShapedGlyphV2 {
    uint32_t glyph_id = 0;
    uint32_t cluster = 0;       // UTF-8 byte offset into utf8_slice
    float x_advance = 0.0f;
    float x_offset = 0.0f;
    float y_offset = 0.0f;
    FontHandle font_handle = kInvalidFontHandle;
    uint32_t units_per_em = 0;
    float ascender = 0.0f;      // Positive
    float descender = 0.0f;     // Negative
    float line_gap = 0.0f;
};

struct FontRequestParams {
    StyleRunId style_run_id = 0;
    FontHandle font_handle = kInvalidFontHandle;
    float font_size = 16.0f;
    uint16_t font_weight = 400;
    bool italic = false;
    std::string_view lang{};
    float width_pct = 100.0f;
    bool is_rtl = false;
};

// Abstract shaping hook (decouples IFC from HarfBuzz/FontFaceRegistry).
// Returns false only on hard failure; empty utf8_slice or whitespace-only runs
// may succeed with empty or space glyphs.
using TextShaperFn = bool (*)(void* user_data,
                              std::string_view utf8_slice,
                              const FontRequestParams& params,
                              std::vector<ShapedGlyphV2>& out_glyphs);

struct InlineSpanInput {
    StyleRunId style_run_id = 0;
    std::string_view utf8_text{};
    FontHandle font_handle = kInvalidFontHandle;
    ColorRgba8 color_rgba8 = 0x000000FFu;
    float font_size = 16.0f;
    uint16_t font_weight = 400;
    bool italic = false;
    float letter_spacing_px = 0.0f;
    float word_spacing_px = 0.0f;
    TextTransformMode text_transform = TextTransformMode::None;
    VerticalAlignMode vertical_align = VerticalAlignMode::Baseline;
    float vertical_offset_px = 0.0f; // Extra manual baseline offset (Y-up positive)
    std::string_view lang{};

    // Atomic inline-block box support (when is_atomic_box == true, utf8_text is ignored).
    bool is_atomic_box = false;
    uint64_t box_id = 0;
    float box_width_px = 0.0f;
    float box_height_px = 0.0f;
    // Distance from top of box to baseline; negative means use box_height_px (bottom edge).
    float box_baseline_px = -1.0f;
    float width_pct = 100.0f;
};

struct ParagraphStyle {
    WhiteSpaceMode white_space = WhiteSpaceMode::Normal;
    WordBreakMode word_break = WordBreakMode::Normal;
    OverflowWrapMode overflow_wrap = OverflowWrapMode::Normal;
    TextAlignMode text_align = TextAlignMode::Left;
    TextOverflowMode text_overflow = TextOverflowMode::Clip;
    uint32_t line_clamp = 0;        // 0 = unlimited
    float line_height = 1.2f;       // Unitless multiplier unless line_height_is_px is true
    bool line_height_is_px = false;
    float tab_size = 8.0f;          // Space multiples unless tab_size_is_px is true
    bool tab_size_is_px = false;
    float text_indent_px = 0.0f;
    float base_font_size_px = 16.0f;
    FontHandle fallback_font_handle = kInvalidFontHandle;
    ColorRgba8 ellipsis_color_rgba8 = 0x000000FFu;
    std::string_view lang{};
    TextDirectionMode direction = TextDirectionMode::Auto;
};

// One glyph placed in final paragraph coordinates (top-left origin, Y-down).
struct PositionedGlyph {
    uint32_t glyph_id = 0;
    uint32_t cluster = 0;
    float x = 0.0f;         // Final pen X + x_offset_px
    float y = 0.0f;         // Final baseline_y - y_offset_px
    float x_advance = 0.0f; // Effective advance after spacing/justify
};

// Contiguous run of positioned glyphs sharing font/color/size/style/baseline.
struct PositionedGlyphRun {
    FontHandle font_handle = kInvalidFontHandle;
    ColorRgba8 color_rgba8 = 0x000000FFu;
    float font_size = 16.0f;
    StyleRunId style_run_id = 0;
    float baseline_x = 0.0f;
    float baseline_y = 0.0f;
    float advance_width = 0.0f;
    uint32_t glyph_offset = 0;
    uint32_t glyph_count = 0;
    bool is_ellipsis = false;
    uint16_t font_weight = 400;
    float width_pct = 100.0f;
    bool italic = false;
    uint8_t bidi_level = 0;
};

struct PositionedAtomicBox {
    uint64_t box_id = 0;
    StyleRunId style_run_id = 0;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float baseline_y = 0.0f;
};

struct ParagraphLine {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float ascent = 0.0f;
    float descent = 0.0f;
    float baseline_y = 0.0f;
    uint32_t run_offset = 0;
    uint32_t run_count = 0;
    uint32_t box_offset = 0;
    uint32_t box_count = 0;
    bool hard_break = false;
    bool truncated_with_ellipsis = false;
    uint8_t base_bidi_level = 0;
};

// Immutable output of IFC layout; safe to read directly from Painter with zero shaping.
struct ParagraphLayout {
    std::vector<ParagraphLine> lines;
    std::vector<PositionedGlyphRun> positioned_runs;
    std::vector<PositionedGlyph> positioned_glyphs;
    std::vector<PositionedAtomicBox> positioned_boxes;
    float avail_width = 0.0f;
    float content_width = 0.0f;
    float content_height = 0.0f;
    float min_content_width = 0.0f;
    float max_content_width = 0.0f;
    bool truncated = false;
    uint8_t base_bidi_level = 0;
};

// Phase 1 reusable shaped representation (shape once per dirty paragraph, then
// re-wrap across any number of available widths with zero shaper callbacks).
struct PreparedParagraph {
    struct GlyphItem {
        uint32_t glyph_id = 0;
        uint32_t cluster = 0;
        float x_advance_px = 0.0f;
        float x_offset_px = 0.0f;
        float y_offset_px = 0.0f;
        FontHandle font_handle = kInvalidFontHandle;
        float ascent_px = 0.0f;
        float descent_px = 0.0f; // Positive magnitude below baseline
        float line_gap_px = 0.0f;
    };

    struct Cluster {
        uint32_t glyph_offset = 0;
        uint32_t glyph_count = 0;
        uint32_t span_index = 0;
        uint32_t codepoint = 0; // Representative codepoint (first in cluster)
        float advance_px = 0.0f;
        float raw_advance_px = 0.0f;
        bool is_space = false;
        bool is_nbsp = false;
        bool is_tab = false;
        bool is_mandatory_break = false;
        bool is_atomic_box = false;
        bool is_hyphen = false;
        bool is_cjk = false;
        bool is_no_line_start = false;
        bool is_no_line_end = false;
        bool can_break_after = false;
        bool can_break_before = false;
        uint8_t bidi_level = 0;
        uint8_t para_bidi_level = 0;
        bool is_bidi_ws = false;
        bool is_zwsp = false;
        bool is_wj = false;
        bool is_bom = false;
        bool is_soft_hyphen = false;
        bool is_sea_script = false;
        bool is_sea_leading_vowel = false;
        bool is_sea_dependent_mark = false;
        bool is_sea_virama = false;
    };

    struct SpanMeta {
        StyleRunId style_run_id = 0;
        FontHandle font_handle = kInvalidFontHandle;
        ColorRgba8 color_rgba8 = 0x000000FFu;
        float font_size = 16.0f;
        float letter_spacing_px = 0.0f;
        float word_spacing_px = 0.0f;
        VerticalAlignMode vertical_align = VerticalAlignMode::Baseline;
        float vertical_offset_px = 0.0f;
        float ascent_px = 0.0f;
        float descent_px = 0.0f; // Positive magnitude below baseline
        float line_gap_px = 0.0f;
        bool is_atomic_box = false;
        uint64_t box_id = 0;
        float box_width_px = 0.0f;
        float box_height_px = 0.0f;
        float box_baseline_px = 0.0f;
        uint16_t font_weight = 400;
        float width_pct = 100.0f;
        bool italic = false;
        std::vector<GlyphItem> soft_hyphen_glyphs;
        float soft_hyphen_width_px = 0.0f;
    };

    ParagraphStyle style{};
    std::vector<SpanMeta> spans;
    std::vector<GlyphItem> glyphs;
    std::vector<Cluster> clusters;
    std::vector<GlyphItem> ellipsis_glyphs;
    float ellipsis_width_px = 0.0f;
    float ellipsis_font_size_px = 16.0f;
    float space_advance_px = 0.0f;
    float min_content_width = 0.0f;
    float max_content_width = 0.0f;
    bool has_hard_break = false;
    uint8_t base_bidi_level = 0;
};

struct IntrinsicWidths {
    float min_content_width = 0.0f;
    float max_content_width = 0.0f;
};

// Stateless helpers.
uint64_t hashParagraphInput(const ParagraphStyle& style,
                            const InlineSpanInput* spans,
                            size_t span_count);

bool prepareParagraph(const ParagraphStyle& style,
                      const InlineSpanInput* spans,
                      size_t span_count,
                      TextShaperFn shaper,
                      void* user_data,
                      PreparedParagraph& out_prepared,
                      size_t* out_shaper_calls = nullptr);

void layoutParagraph(const PreparedParagraph& prepared,
                     float avail_width,
                     ParagraphLayout& out_layout);

// Single-pass IFC cache keyed on (content_version_hash, quantized_avail_width).
// Shapes each dirty paragraph at most once across Taffy measure() ->
// compute_layout() -> Painter (0 shaping passes in Painter).
// Returned pointers remain valid until invalidate()/clear() or LRU eviction.
class ParagraphLayoutCache {
public:
    struct Stats {
        size_t shaping_passes = 0;      // Calls to prepareParagraph()
        size_t shaper_callbacks = 0;    // Total TextShaperFn invocations
        size_t layout_passes = 0;       // Calls to layoutParagraph()
        size_t prepare_cache_hits = 0;
        size_t layout_cache_hits = 0;
    };

    explicit ParagraphLayoutCache(size_t max_layout_entries = 1024,
                                  size_t max_prepared_entries = 512);

    // Query intrinsic widths for Taffy without adding a wrapped layout entry.
    IntrinsicWidths measureIntrinsic(uint64_t content_version_hash,
                                     const ParagraphStyle& style,
                                     const InlineSpanInput* spans,
                                     size_t span_count,
                                     TextShaperFn shaper,
                                     void* user_data);

    // Shape (if missing) and wrap (if missing for quantized_avail_width).
    const ParagraphLayout* getOrLayout(uint64_t content_version_hash,
                                       float avail_width,
                                       const ParagraphStyle& style,
                                       const InlineSpanInput* spans,
                                       size_t span_count,
                                       TextShaperFn shaper,
                                       void* user_data);

    // Painter-side read-only lookup (NEVER shapes, returns nullptr on miss).
    const ParagraphLayout* findLayout(uint64_t content_version_hash,
                                      float avail_width) const;

    void invalidate(uint64_t content_version_hash);
    void clear();
    void resetStats() { stats_ = Stats{}; }
    const Stats& stats() const noexcept { return stats_; }

    static int32_t quantizeWidth(float avail_width);

private:
    struct LayoutKey {
        uint64_t content_hash = 0;
        int32_t quantized_width = 0;

        bool operator==(const LayoutKey& o) const noexcept {
            return content_hash == o.content_hash && quantized_width == o.quantized_width;
        }
    };

    struct LayoutKeyHash {
        size_t operator()(const LayoutKey& k) const noexcept {
            uint64_t h = k.content_hash ^ (static_cast<uint64_t>(static_cast<uint32_t>(k.quantized_width)) * 0x9E3779B97F4A7C15ULL);
            h ^= (h >> 33);
            h *= 0xFF51AFD7ED558CCDULL;
            h ^= (h >> 33);
            return static_cast<size_t>(h);
        }
    };

    const PreparedParagraph* getOrPrepare(uint64_t content_version_hash,
                                          const ParagraphStyle& style,
                                          const InlineSpanInput* spans,
                                          size_t span_count,
                                          TextShaperFn shaper,
                                          void* user_data);

    size_t max_layout_entries_;
    size_t max_prepared_entries_;
    std::unordered_map<uint64_t, std::unique_ptr<PreparedParagraph>> prepared_;
    std::unordered_map<LayoutKey, std::unique_ptr<ParagraphLayout>, LayoutKeyHash> layouts_;
    Stats stats_{};
};

} // namespace dong::render
