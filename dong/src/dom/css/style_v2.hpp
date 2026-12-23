#pragma once

#include "../../../include/dong_dom_abi.h"
#include "../atom_table.hpp"
#include "../dom_arena.hpp"

#include <atomic>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dong::dom {

// ============================================================================
// PropertyBitset — 256-bit fixed bitset covering DONG_PROP_COUNT (251)
// Replaces explicitly_set_properties_ / important_properties_ / global_keyword hash maps.
// ============================================================================

struct PropertyBitset {
    static_assert(DONG_PROP_COUNT <= 256, "PropertyBitset words[4] holds up to 256 properties");
    uint64_t words[4]{};

    constexpr void set(DongPropertyId id) noexcept {
        if (id < DONG_PROP_COUNT) {
            words[id >> 6] |= (uint64_t{1} << (id & 63));
        }
    }
    constexpr void clear(DongPropertyId id) noexcept {
        if (id < DONG_PROP_COUNT) {
            words[id >> 6] &= ~(uint64_t{1} << (id & 63));
        }
    }
    constexpr bool test(DongPropertyId id) const noexcept {
        if (id >= DONG_PROP_COUNT) return false;
        return (words[id >> 6] & (uint64_t{1} << (id & 63))) != 0;
    }
    constexpr void reset() noexcept {
        words[0] = words[1] = words[2] = words[3] = 0;
    }
    constexpr bool any() const noexcept {
        return (words[0] | words[1] | words[2] | words[3]) != 0;
    }
    constexpr PropertyBitset& operator|=(const PropertyBitset& o) noexcept {
        words[0] |= o.words[0];
        words[1] |= o.words[1];
        words[2] |= o.words[2];
        words[3] |= o.words[3];
        return *this;
    }
    constexpr PropertyBitset& operator&=(const PropertyBitset& o) noexcept {
        words[0] &= o.words[0];
        words[1] &= o.words[1];
        words[2] &= o.words[2];
        words[3] &= o.words[3];
        return *this;
    }
};
static_assert(sizeof(PropertyBitset) == 32, "PropertyBitset must be 32 bytes");

// ============================================================================
// Binary color & compact length values
// ============================================================================

struct StyleColor {
    DongColorRgba8 rgba8 = 0x00000000u; // 0xRRGGBBAA

    static constexpr StyleColor transparent() noexcept { return {0x00000000u}; }
    static constexpr StyleColor black() noexcept { return {0x000000FFu}; }
    static constexpr StyleColor white() noexcept { return {0xFFFFFFFFu}; }
    static constexpr StyleColor fromRgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) noexcept {
        return {DONG_RGBA8(r, g, b, a)};
    }
    constexpr uint8_t r() const noexcept { return DONG_RGBA8_R(rgba8); }
    constexpr uint8_t g() const noexcept { return DONG_RGBA8_G(rgba8); }
    constexpr uint8_t b() const noexcept { return DONG_RGBA8_B(rgba8); }
    constexpr uint8_t a() const noexcept { return DONG_RGBA8_A(rgba8); }
    constexpr bool isTransparent() const noexcept { return a() == 0; }
    bool operator==(const StyleColor& o) const noexcept { return rgba8 == o.rgba8; }
};
static_assert(sizeof(StyleColor) == 4, "StyleColor must be 4 bytes");

enum class LengthUnit : uint8_t {
    Auto = 0,
    Px = 1,
    Percent = 2,
    Em = 3,
    Rem = 4,
    Vw = 5,
    Vh = 6,
    Vmin = 7,
    Vmax = 8,
    Unitless = 9,
    None = 10,
    Fr = 11,
    MinContent = 12,
    MaxContent = 13,
    FitContent = 14,
};

// 4-byte packed CSS length: signed 28-bit fixed-point (1/64 unit) + 4-bit LengthUnit.
// Range: approx [-2,097,152 .. +2,097,151.98] with 0.0156 sub-pixel precision.
struct CompactLength {
    uint32_t bits = 0; // default = 0 with Auto unit

    static constexpr int32_t kScale = 64;
    static constexpr int32_t kMaxFixed = (1 << 27) - 1;
    static constexpr int32_t kMinFixed = -(1 << 27);

    static constexpr CompactLength autoLen() noexcept { return {0u}; }
    static constexpr CompactLength noneLen() noexcept {
        return {static_cast<uint32_t>(LengthUnit::None)};
    }
    static constexpr CompactLength make(float v, LengthUnit u) noexcept {
        if (!(v == v)) return autoLen(); // NaN guard (constexpr-friendly)
        double scaled = static_cast<double>(v) * kScale;
        if (scaled > static_cast<double>(kMaxFixed)) scaled = static_cast<double>(kMaxFixed);
        if (scaled < static_cast<double>(kMinFixed)) scaled = static_cast<double>(kMinFixed);
        const int32_t q = static_cast<int32_t>(scaled >= 0.0 ? scaled + 0.5 : scaled - 0.5);
        return {(static_cast<uint32_t>(q) << 4) | (static_cast<uint32_t>(u) & 0xFu)};
    }
    static constexpr CompactLength px(float v) noexcept { return make(v, LengthUnit::Px); }
    static constexpr CompactLength percent(float v) noexcept { return make(v, LengthUnit::Percent); }
    static constexpr CompactLength zeroPx() noexcept { return make(0.0f, LengthUnit::Px); }

    constexpr LengthUnit unit() const noexcept {
        return static_cast<LengthUnit>(bits & 0xFu);
    }
    constexpr float value() const noexcept {
        const int32_t q = static_cast<int32_t>(bits) >> 4; // arithmetic right shift
        return static_cast<float>(q) / static_cast<float>(kScale);
    }
    constexpr bool isAuto() const noexcept { return unit() == LengthUnit::Auto; }
    constexpr bool isNone() const noexcept { return unit() == LengthUnit::None; }
    constexpr bool isPx() const noexcept { return unit() == LengthUnit::Px; }
    constexpr bool isPercent() const noexcept { return unit() == LengthUnit::Percent; }
    bool operator==(const CompactLength& o) const noexcept { return bits == o.bits; }
};
static_assert(sizeof(CompactLength) == 4, "CompactLength must be 4 bytes");

// ============================================================================
// StyleRareData (ref-counted Copy-on-Write; defaults to static immutable instance)
// ============================================================================

struct ShadowRecord {
    float offset_x = 0.0f;
    float offset_y = 0.0f;
    float blur = 0.0f;
    float spread = 0.0f;
    StyleColor color = StyleColor::black();
    uint8_t inset = 0;
    uint8_t pad[3]{};
};

struct FilterRecord {
    enum class Kind : uint8_t {
        Blur, Brightness, Contrast, Grayscale, HueRotate, Invert, Opacity, Saturate, Sepia
    };
    Kind kind = Kind::Blur;
    uint8_t pad[3]{};
    float amount = 0.0f;
};

struct TimingFunctionV2 {
    enum class Kind : uint8_t {
        Ease = 0,
        Linear = 1,
        EaseIn = 2,
        EaseOut = 3,
        EaseInOut = 4,
        CubicBezier = 5,
        Steps = 6,
    };
    Kind kind = Kind::Ease;
    uint8_t step_start = 0; // 1 = jump-start, 0 = jump-end
    uint16_t steps = 1;
    float x1 = 0.25f;
    float y1 = 0.1f;
    float x2 = 0.25f;
    float y2 = 1.0f;
};

struct TransitionSpecV2 {
    DongPropertyId prop_id = DONG_PROP_NONE; // DONG_PROP_NONE with all_props=true means "all"
    bool all_props = true;
    bool none = false;
    float duration_sec = 0.0f;
    float delay_sec = 0.0f;
    TimingFunctionV2 timing{};
};

struct AnimationSpecV2 {
    enum class Direction : uint8_t { Normal = 0, Reverse = 1, Alternate = 2, AlternateReverse = 3 };
    enum class FillMode : uint8_t { None = 0, Forwards = 1, Backwards = 2, Both = 3 };
    enum class PlayState : uint8_t { Running = 0, Paused = 1 };

    std::string name;
    float duration_sec = 0.0f;
    float delay_sec = 0.0f;
    float iteration_count = 1.0f; // < 0 means infinite
    Direction direction = Direction::Normal;
    FillMode fill_mode = FillMode::None;
    PlayState play_state = PlayState::Running;
    TimingFunctionV2 timing{};
};

struct GradientStopRecord {
    float position = 0.0f;
    StyleColor color = StyleColor::transparent();
};

enum class GradientKind : uint8_t {
    None = 0,
    Linear = 1,
    Radial = 2,
    Conic = 3,
};

struct BgGradientLayerV2 {
    std::vector<GradientStopRecord> stops;
    GradientKind kind = GradientKind::None;
    uint8_t repeating = 0;
    float angle_deg = 180.0f;
    float cx = 0.5f;
    float cy = 0.5f;
    float rx = 0.5f;
    float ry = 0.5f;
};

enum ElementStateExtFlags : uint32_t {
    kElemStateFocusVisible = 1u << 8,
};

struct StyleRareData {
    mutable std::atomic<uint32_t> ref_count{1};
    bool is_static_default = false;

    // Extended box / layout
    CompactLength min_width = CompactLength::autoLen();
    CompactLength max_width = CompactLength::noneLen();
    CompactLength min_height = CompactLength::autoLen();
    CompactLength max_height = CompactLength::noneLen();
    CompactLength inset[4]{}; // top, right, bottom, left (Auto)
    float border_radius_px[4]{}; // full float radii when any corner exceeds uint16_t 1/16px cap
    float aspect_ratio = 0.0f;
    int32_t order = 0;

    // Extended alignment & box keywords
    uint8_t justify_items = DONG_ALIGN_ITEMS_NORMAL;
    uint8_t justify_self = DONG_ALIGN_SELF_AUTO;
    uint8_t has_justify_items = 0;
    uint8_t has_justify_self = 0;
    uint8_t css_float = DONG_FLOAT_NONE;
    uint8_t css_clear = DONG_CLEAR_NONE;
    uint8_t overscroll_behavior_x = DONG_OVERSCROLL_AUTO;
    uint8_t overscroll_behavior_y = DONG_OVERSCROLL_AUTO;
    uint8_t scroll_behavior = DONG_SCROLL_BEHAVIOR_AUTO;
    uint8_t touch_action = DONG_TOUCH_ACTION_AUTO;
    uint8_t resize = DONG_RESIZE_NONE;
    uint8_t appearance = DONG_APPEARANCE_AUTO;
    uint8_t color_scheme = DONG_COLOR_SCHEME_NORMAL;

    // Per-side border color overrides
    StyleColor border_side_color[4]{};
    uint8_t has_border_side_color = 0; // bitmask T=1, R=2, B=4, L=8

    // Outline
    float outline_width = 0.0f;
    float outline_offset = 0.0f;
    StyleColor outline_color = StyleColor::black();
    uint8_t outline_style = DONG_BORDER_STYLE_NONE;

    // Form colors
    StyleColor caret_color = StyleColor::black();
    StyleColor accent_color = StyleColor::fromRgba(0x1E, 0x88, 0xE5, 0xFF);
    uint8_t has_caret_color = 0;
    uint8_t has_accent_color = 0;

    // Background / replaced media
    static constexpr uint8_t kBgClipText = 3u;
    DongAtomId background_image = DONG_ATOM_INVALID;
    DongAtomId background_size = DONG_ATOM_INVALID;
    float background_pos_x = 0.0f;
    float background_pos_y = 0.0f;
    uint8_t background_repeat = DONG_BG_REPEAT_REPEAT;
    uint8_t background_attachment = DONG_BG_ATTACHMENT_SCROLL;
    uint8_t background_clip = DONG_BG_BOX_BORDER_BOX;
    uint8_t background_origin = DONG_BG_BOX_PADDING_BOX;
    uint8_t object_fit = DONG_OBJECT_FIT_FILL;
    uint8_t image_rendering = DONG_IMAGE_RENDERING_AUTO;
    float object_pos_x = 50.0f;
    float object_pos_y = 50.0f;
    uint8_t object_pos_x_pct = 1;
    uint8_t object_pos_y_pct = 1;

    // Border image (nine-slice)
    // border_image_width_unit: 0 = multiple of border-width, 1 = px, 2 = %, 3 = auto
    DongAtomId border_image_source = DONG_ATOM_INVALID;
    float border_image_slice[4] = {100.0f, 100.0f, 100.0f, 100.0f};
    uint8_t border_image_slice_pct[4] = {1, 1, 1, 1};
    float border_image_width[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    uint8_t border_image_width_unit[4] = {0, 0, 0, 0};
    uint8_t border_image_repeat_h = DONG_BORDER_IMAGE_REPEAT_STRETCH;
    uint8_t border_image_repeat_v = DONG_BORDER_IMAGE_REPEAT_STRETCH;
    uint8_t border_image_fill = 0;

    // Mask & clip
    DongAtomId mask_image = DONG_ATOM_INVALID;
    DongAtomId mask_size = DONG_ATOM_INVALID;
    DongAtomId mask_position = DONG_ATOM_INVALID;
    DongAtomId clip_path = DONG_ATOM_INVALID;
    uint8_t mask_mode = DONG_MASK_MODE_ALPHA;
    uint8_t mask_clip = DONG_MASK_CLIP_BORDER_BOX;
    uint8_t mask_repeat = DONG_BG_REPEAT_NO_REPEAT;

    // Visual effects / blend / shadows / gradients
    std::vector<ShadowRecord> box_shadows;
    ShadowRecord text_shadow{};
    std::vector<ShadowRecord> text_shadows;
    std::vector<FilterRecord> filters;
    std::vector<FilterRecord> backdrop_filters;
    std::vector<GradientStopRecord> gradient_stops;
    std::vector<BgGradientLayerV2> extra_bg_gradients;
    GradientKind gradient_kind = GradientKind::None;
    uint8_t gradient_repeating = 0;
    float gradient_angle_deg = 180.0f;
    float gradient_cx = 0.5f;
    float gradient_cy = 0.5f;
    float gradient_rx = 0.5f;
    float gradient_ry = 0.5f;
    uint8_t mix_blend_mode = DONG_BLEND_NORMAL;
    uint8_t background_blend_mode = DONG_BLEND_NORMAL;

    // Extended typography
    float letter_spacing = 0.0f;
    float word_spacing = 0.0f;
    float text_indent = 0.0f;
    float tab_size = 8.0f;
    int32_t line_clamp = 0;
    StyleColor text_decoration_color = StyleColor::black();
    float text_decoration_thickness = 0.0f;
    uint8_t has_text_decoration_color = 0;
    uint8_t text_decoration_style = DONG_TEXT_DECO_STYLE_SOLID;
    uint8_t tab_size_is_px = 0;
    uint8_t text_transform = DONG_TEXT_TRANSFORM_NONE;
    uint8_t overflow_wrap = DONG_OVERFLOW_WRAP_NORMAL;
    uint8_t vertical_align = DONG_VERTICAL_ALIGN_BASELINE;
    uint8_t text_align_last = DONG_TEXT_ALIGN_LAST_AUTO;
    uint8_t font_variant = DONG_FONT_VARIANT_NORMAL;
    uint8_t hyphens = DONG_HYPHENS_MANUAL;
    uint8_t unicode_bidi = DONG_UNICODE_BIDI_NORMAL;

    // Transform / 2D 3x2 affine matrix [a, b, c, d, e, f] + % translation basis coeffs
    float transform_matrix[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    float transform_e_pct[2] = {0.0f, 0.0f}; // e += e_pct[0] * box_w + e_pct[1] * box_h
    float transform_f_pct[2] = {0.0f, 0.0f}; // f += f_pct[0] * box_w + f_pct[1] * box_h
    uint8_t has_transform_matrix = 0;
    float transform_tx = 0.0f;
    float transform_ty = 0.0f;
    uint8_t transform_tx_pct = 0;
    uint8_t transform_ty_pct = 0;
    float transform_sx = 1.0f;
    float transform_sy = 1.0f;
    float transform_rotate = 0.0f;
    float transform_skew_x = 0.0f;
    float transform_skew_y = 0.0f;
    float transform_origin_x = 50.0f;
    float transform_origin_y = 50.0f;
    uint8_t transform_origin_x_pct = 1;
    uint8_t transform_origin_y_pct = 1;
    float perspective = 0.0f;
    float perspective_origin_x = 50.0f;
    float perspective_origin_y = 50.0f;
    uint8_t transform_style = DONG_TRANSFORM_STYLE_FLAT;
    uint8_t backface_visibility = DONG_BACKFACE_VISIBILITY_VISIBLE;

    // Transitions & animations
    DongAtomId transition_spec = DONG_ATOM_INVALID;
    DongAtomId animation_spec = DONG_ATOM_INVALID;
    std::vector<TransitionSpecV2> transitions;
    std::vector<AnimationSpecV2> animations;

    // Table
    uint8_t border_collapse = DONG_BORDER_COLLAPSE_SEPARATE;
    uint8_t table_layout = DONG_TABLE_LAYOUT_AUTO;
    uint8_t caption_side = DONG_CAPTION_SIDE_TOP;
    float border_spacing_x = 2.0f;
    float border_spacing_y = 2.0f;

    // Lists, counters, quotes, content (no default heap strings!)
    uint8_t list_style_type = DONG_LIST_STYLE_NONE;
    uint8_t list_style_position = DONG_LIST_STYLE_OUTSIDE;
    DongAtomId counter_reset = DONG_ATOM_INVALID;
    DongAtomId counter_increment = DONG_ATOM_INVALID;
    DongAtomId quotes_atom = DONG_ATOM_INVALID;
    DongAtomId content_atom = DONG_ATOM_INVALID;

    // Containment / scroll snap / spatial nav
    DongAtomId will_change = DONG_ATOM_INVALID;
    DongAtomId contain = DONG_ATOM_INVALID;
    DongAtomId content_visibility = DONG_ATOM_INVALID;
    DongAtomId container_type = DONG_ATOM_INVALID;
    DongAtomId container_name = DONG_ATOM_INVALID;
    DongAtomId scroll_snap_type = DONG_ATOM_INVALID;
    DongAtomId scroll_snap_align = DONG_ATOM_INVALID;
    DongAtomId scroll_snap_stop = DONG_ATOM_INVALID;
    DongAtomId nav_target[4]{}; // up, down, left, right

    // Evaluate resolved 2D 3x2 affine transform matrix [a, b, c, d, e, f] for box dimensions.
    void evalTransformMatrix(float box_w, float box_h, float out_m[6]) const noexcept;

    // Returns the process-wide immortal default StyleRareData (zero heap alloc).
    static const StyleRareData& defaultInstance() noexcept;

    StyleRareData() = default;
    StyleRareData(const StyleRareData& o);
    StyleRareData& operator=(const StyleRareData& o) = delete;
};

// ============================================================================
// ComputedStyleCore — <= 160 bytes (exact: 144 bytes on 64-bit)
// ============================================================================

enum StyleCoreFlags : uint16_t {
    kStyleFlagNone          = 0,
    kStyleFlagHasLineHeight = 1u << 0,
    kStyleFlagCreatesBFC    = 1u << 1,
    kStyleFlagIsolation     = 1u << 2,
    kStyleFlagIsPseudo      = 1u << 3,
    kStyleFlagLineHeightNum = 1u << 4,
    kStyleFlagRadiusTlPct   = 1u << 5,
    kStyleFlagRadiusTrPct   = 1u << 6,
    kStyleFlagRadiusBrPct   = 1u << 7,
    kStyleFlagRadiusBlPct   = 1u << 8,
    kStyleFlagLargeRadius   = 1u << 9,
};

struct ComputedStyleCore {
    static constexpr int32_t kZIndexAuto = std::numeric_limits<int32_t>::min();

    // Immutable shared CoW pointer (never null; defaults to &StyleRareData::defaultInstance()).
    const StyleRareData* rare_ = &StyleRareData::defaultInstance();

    // Box model (48 B)
    CompactLength width = CompactLength::autoLen();
    CompactLength height = CompactLength::autoLen();
    CompactLength margin[4] = {
        CompactLength::zeroPx(), CompactLength::zeroPx(),
        CompactLength::zeroPx(), CompactLength::zeroPx(),
    };
    CompactLength padding[4] = {
        CompactLength::zeroPx(), CompactLength::zeroPx(),
        CompactLength::zeroPx(), CompactLength::zeroPx(),
    };

    // Flex / gap / typography lengths (16 B)
    CompactLength flex_basis = CompactLength::autoLen();
    CompactLength row_gap = CompactLength::zeroPx();
    CompactLength column_gap = CompactLength::zeroPx();
    CompactLength line_height = CompactLength::autoLen();

    // Core numeric values (20 B)
    float flex_grow = 0.0f;
    float flex_shrink = 1.0f;
    float font_size = 16.0f;
    int32_t z_index = kZIndexAuto;
    DongAtomId font_family_atom = DONG_ATOM_INVALID;

    // Core binary colors (12 B)
    StyleColor color = StyleColor::black();
    StyleColor background_color = StyleColor::transparent();
    StyleColor border_color = StyleColor::black();

    // Per-side border widths & corner radii stored as 1/16 px uint16_t (16 B)
    uint16_t border_width_16[4]{};
    uint16_t border_radius_16[4]{};

    // Packed per-side border styles (4 x 4-bit) + flags (4 B)
    uint16_t border_style_packed = 0;
    uint16_t flags = kStyleFlagNone;

    // Compact 1-byte visual / layout / flex / text enums (24 B)
    uint8_t opacity = 255;
    uint8_t display = DONG_DISPLAY_BLOCK;
    uint8_t position = DONG_POSITION_STATIC;
    uint8_t box_sizing = DONG_BOX_SIZING_CONTENT_BOX;
    uint8_t flex_direction = DONG_FLEX_DIR_ROW;
    uint8_t flex_wrap = DONG_FLEX_WRAP_NOWRAP;
    uint8_t justify_content = DONG_JUSTIFY_FLEX_START;
    uint8_t align_items = DONG_ALIGN_ITEMS_STRETCH;
    uint8_t align_content = DONG_ALIGN_CONTENT_STRETCH;
    uint8_t align_self = DONG_ALIGN_SELF_AUTO;
    uint8_t overflow_x = DONG_OVERFLOW_VISIBLE;
    uint8_t overflow_y = DONG_OVERFLOW_VISIBLE;
    uint8_t visibility = DONG_VISIBILITY_VISIBLE;
    uint8_t pointer_events = DONG_POINTER_EVENTS_AUTO;
    uint8_t cursor = DONG_CURSOR_AUTO;
    uint8_t font_weight = DONG_FONT_WEIGHT_NORMAL;
    uint8_t font_style = DONG_FONT_STYLE_NORMAL;
    uint8_t text_align = DONG_TEXT_ALIGN_LEFT;
    uint8_t white_space = DONG_WHITE_SPACE_NORMAL;
    uint8_t text_decoration = DONG_TEXT_DECO_NONE;
    uint8_t text_overflow = DONG_TEXT_OVERFLOW_CLIP;
    uint8_t word_break = DONG_WORD_BREAK_NORMAL;
    uint8_t user_select = DONG_USER_SELECT_AUTO;
    uint8_t direction = DONG_DIRECTION_LTR;

    ComputedStyleCore() noexcept = default;
    ComputedStyleCore(const ComputedStyleCore& other) noexcept;
    ComputedStyleCore& operator=(const ComputedStyleCore& other) noexcept;
    ComputedStyleCore(ComputedStyleCore&& other) noexcept;
    ComputedStyleCore& operator=(ComputedStyleCore&& other) noexcept;
    ~ComputedStyleCore() noexcept;

    // CoW rare-data accessors
    const StyleRareData& rare() const noexcept { return *rare_; }
    StyleRareData& rareMut();
    bool hasDefaultRare() const noexcept { return rare_->is_static_default; }
    uint32_t rareRefCount() const noexcept {
        return rare_->ref_count.load(std::memory_order_acquire);
    }

    // Convenience border helpers (side: 0=T,1=R,2=B,3=L; corner: 0=TL,1=TR,2=BR,3=BL)
    void setBorderWidthPx(int side, float px) noexcept;
    float borderWidthPx(int side) const noexcept;
    void setBorderRadiusPx(int corner, float px) noexcept;
    float borderRadiusPx(int corner) const noexcept;
    void setBorderRadiusPercent(int corner, float pct) noexcept;
    bool isBorderRadiusPercent(int corner) const noexcept;
    float borderRadiusPercent(int corner) const noexcept;
    void setBorderStyle(int side, uint8_t style) noexcept;
    uint8_t borderStyle(int side) const noexcept;
    void setOpacityFloat(float v) noexcept;
    float opacityFloat() const noexcept { return static_cast<float>(opacity) / 255.0f; }
};
static_assert(sizeof(ComputedStyleCore) <= 160, "ComputedStyleCore must be <= 160 bytes");

// Optional context for resolving relative CSS units (em/rem/vw/vh/vmin/vmax), calc(), var(), and global keywords.
struct StyleResolveContext {
    float parent_font_size = 16.0f;
    float root_font_size = 16.0f;
    float viewport_w = 800.0f;
    float viewport_h = 600.0f;
    float percent_basis_w = 0.0f;
    float percent_basis_h = 0.0f;
    const std::unordered_map<std::string, std::string>* custom_props = nullptr;
    const ComputedStyleCore* parent_style = nullptr;
    const ComputedStyleCore* ua_style = nullptr;
    mutable bool* out_used_pct_calc = nullptr;
};

// ============================================================================
// Parsing helpers & compact CSSDeclaration (12 bytes)
// ============================================================================

DongPropertyId parsePropertyId(std::string_view name) noexcept;
bool parseEnumKeyword(DongPropertyId prop, std::string_view val, uint16_t* out) noexcept;
bool parseColorRgba8(std::string_view text, StyleColor* out_color) noexcept;
bool parseCompactLength(std::string_view text, CompactLength* out_len) noexcept;
bool isInheritedProperty(DongPropertyId prop) noexcept;

enum class DeclValueKind : uint8_t {
    RawString = 0,
    Length = 1,
    ColorRgba8 = 2,
    Enum = 3,
    Float = 4,
    Int = 5,
    GlobalKeyword = 6, // v.enum_val: 0=initial, 1=inherit, 2=unset, 3=revert
};

enum DeclFlags : uint8_t {
    kDeclFlagNone      = 0,
    kDeclFlagImportant = 1u << 0,
};

struct CSSDeclaration {
    DongPropertyId prop_id = DONG_PROP_NONE;
    uint8_t flags = kDeclFlagNone;
    DeclValueKind value_kind = DeclValueKind::RawString;
    uint32_t raw_offset = 0; // Offset into stylesheet string_arena for RawString
    union {
        uint32_t raw_len;
        uint32_t rgba8;
        uint32_t compact_len;
        float f32;
        int32_t i32;
        uint16_t enum_val;
    } v{};

    bool isImportant() const noexcept { return (flags & kDeclFlagImportant) != 0; }
};
static_assert(sizeof(CSSDeclaration) == 12, "CSSDeclaration must be 12 bytes");

struct RawDeclaration {
    std::string_view name;
    std::string_view value;
    bool important = false;
};

// Semicolon / quote / url() / parenthesis / comment-safe CSS declaration tokenizer.
void tokenizeDeclarations(std::string_view block, std::vector<RawDeclaration>& out);

// Compile raw declarations into compact binary CSSDeclaration records.
void compileDeclarations(std::string_view block,
                         AtomTable& atoms,
                         std::string& string_arena,
                         std::vector<CSSDeclaration>& out,
                         PropertyBitset* out_set_mask = nullptr,
                         PropertyBitset* out_important_mask = nullptr);

// Apply one compiled declaration onto ComputedStyleCore (zero string reparsing for typed values).
void applyDeclaration(const CSSDeclaration& decl,
                      std::string_view string_arena,
                      AtomTable& atoms,
                      ComputedStyleCore& style,
                      const StyleResolveContext* ctx = nullptr);

// ============================================================================
// AncestorBloomFilter (64-bit) & CompiledSelector (right-to-left)
// ============================================================================

struct AncestorBloomFilter {
    uint64_t bits = 0;

    static uint64_t hashAtomMask(DongAtomId atom) noexcept;
    void addAtom(DongAtomId atom) noexcept { bits |= hashAtomMask(atom); }
    void addElement(const DOMArena& arena, DongNodeHandle node) noexcept;
    bool mayContain(uint64_t mask) const noexcept { return (bits & mask) == mask; }
};

enum class SelectorCombinator : uint8_t {
    None = 0,              // Rightmost (subject) step
    Descendant = 1,        // ' '
    Child = 2,             // '>'
    NextSibling = 3,       // '+'
    SubsequentSibling = 4, // '~'
};

enum class AttrMatchOp : uint8_t {
    Exists = 0,
    Equals = 1,
    Prefix = 2,
    Suffix = 3,
    Substring = 4,
    Includes = 5,  // ~= whitespace-separated word
    DashMatch = 6, // |= exact or prefix-
};

struct AttrSelector {
    DongAtomId name = DONG_ATOM_INVALID;
    DongAtomId value = DONG_ATOM_INVALID;
    AttrMatchOp op = AttrMatchOp::Exists;
};

enum PseudoClassBits : uint16_t {
    kPseudoNone         = 0,
    kPseudoHover        = 1u << 0,
    kPseudoFocus        = 1u << 1,
    kPseudoActive       = 1u << 2,
    kPseudoDisabled     = 1u << 3,
    kPseudoChecked      = 1u << 4,
    kPseudoFirstChild   = 1u << 5,
    kPseudoLastChild    = 1u << 6,
    kPseudoEmpty        = 1u << 7,
    kPseudoRoot         = 1u << 8,
    kPseudoFirstOfType  = 1u << 9,
    kPseudoLastOfType   = 1u << 10,
    kPseudoFocusVisible = 1u << 11,
};

struct NthSelector {
    int32_t a = 0;
    int32_t b = 0;
    uint8_t of_type = 0;
};

struct CompiledSelector;

struct SelectorStep {
    SelectorCombinator combinator = SelectorCombinator::None; // Relation to the step BEFORE it (to its right)
    uint8_t universal = 0;
    uint16_t pseudo_mask = kPseudoNone;
    DongAtomId tag = DONG_ATOM_INVALID;
    DongAtomId id = DONG_ATOM_INVALID;
    std::vector<DongAtomId> classes;
    std::vector<AttrSelector> attrs;
    std::vector<NthSelector> nth_rules;
    std::vector<CompiledSelector> not_selectors;
    std::vector<std::vector<CompiledSelector>> is_groups;
};

struct CompiledSelector {
    // Stored right-to-left: steps[0] is the subject compound selector.
    std::vector<SelectorStep> steps;
    uint32_t specificity = 0;          // (id << 16) | (class_attr_pseudo << 8) | tag
    uint64_t ancestor_bloom_mask = 0;  // Required ancestor bits (Descendant / Child steps)
    uint8_t pseudo_element = DONG_PSEUDO_NONE;

    DongAtomId keyId() const noexcept { return steps.empty() ? DONG_ATOM_INVALID : steps[0].id; }
    DongAtomId keyClass() const noexcept {
        return (!steps.empty() && !steps[0].classes.empty()) ? steps[0].classes[0] : DONG_ATOM_INVALID;
    }
    DongAtomId keyTag() const noexcept { return steps.empty() ? DONG_ATOM_INVALID : steps[0].tag; }
};

bool parseSelectorList(std::string_view text, AtomTable& atoms, std::vector<CompiledSelector>& out);

bool matchesSelector(const DOMArena& arena,
                     DongNodeHandle node,
                     const CompiledSelector& sel,
                     AncestorBloomFilter ancestor_bloom = {}) noexcept;

// ============================================================================
// StyleSheetV2 — indexed by rightmost Tag / Class / ID DongAtomId
// ============================================================================

// Decode CSS `content:` property string (handles quoted strings, empty `''`, and `\XXXXXX` unicode escapes).
// Returns true and sets out_generates_box=true when content generates a pseudo-element box.
bool decodeCssContentString(std::string_view raw, bool& out_generates_box, std::string& out_utf8);

struct FontFaceRuleV2 {
    std::string family;
    std::string src_url;
    uint16_t weight = 400;
    bool italic = false;
};

struct KeyframeStopV2 {
    float offset = 0.0f; // [0..1]
    uint32_t decl_offset = 0;
    uint32_t decl_count = 0;
};

struct KeyframesRuleV2 {
    std::string name;
    std::vector<KeyframeStopV2> stops;
};

struct MediaConditionV2 {
    float min_width = -1.0f;
    float max_width = -1.0f;
    float min_height = -1.0f;
    float max_height = -1.0f;
    uint8_t color_scheme = 0; // 0 = any, 1 = light, 2 = dark
    bool negated = false;
    bool impossible = false;
};

struct MediaQueryV2 {
    std::vector<MediaConditionV2> branches;
    bool matches(float vp_w, float vp_h, bool prefer_dark = false) const noexcept;
};

struct CustomPropEntryV2 {
    uint32_t name_offset = 0;
    uint16_t name_len = 0;
    uint16_t pad = 0;
    uint32_t val_offset = 0;
    uint32_t val_len = 0;
};

struct CSSRuleV2 {
    CompiledSelector selector;
    uint32_t decl_offset = 0;
    uint32_t decl_count = 0;
    uint32_t source_order = 0;
    uint32_t media_query_index = UINT32_MAX;
    uint32_t custom_prop_offset = 0;
    uint16_t custom_prop_count = 0;
    uint16_t pad = 0;
};

struct MatchStats {
    size_t candidates_checked = 0;
    size_t bloom_pruned = 0;
    size_t matched = 0;
};

struct MatchedRule {
    uint32_t rule_index = 0;
    uint32_t specificity = 0;
    uint32_t source_order = 0;
};

class StyleSheetV2 {
public:
    StyleSheetV2() = default;

    // Parse CSS text (comments, rules, @font-face, @media) and index rules.
    void parse(std::string_view css_text, AtomTable& atoms, std::string_view base_dir = {});
    void clear();

    size_t ruleCount() const noexcept { return rules_.size(); }
    size_t declarationCount() const noexcept { return declarations_.size(); }
    const std::vector<CSSRuleV2>& rules() const noexcept { return rules_; }
    const std::vector<CSSDeclaration>& declarations() const noexcept { return declarations_; }
    const std::vector<FontFaceRuleV2>& fontFaces() const noexcept { return font_faces_; }
    const std::vector<KeyframesRuleV2>& keyframes() const noexcept { return keyframes_; }
    const KeyframesRuleV2* findKeyframes(std::string_view name) const noexcept;
    const std::vector<CustomPropEntryV2>& customPropEntries() const noexcept { return custom_prop_entries_; }
    std::string_view stringArena() const noexcept { return string_arena_; }
    const std::unordered_map<std::string, std::string>& customProps() const noexcept {
        return root_custom_props_;
    }

    // Collect matching rules for `node` using rightmost-key buckets + ancestor Bloom filter.
    void collectMatchingRules(const DOMArena& arena,
                              DongNodeHandle node,
                              AncestorBloomFilter ancestor_bloom,
                              std::vector<MatchedRule>& out,
                              MatchStats* stats = nullptr,
                              float viewport_w = -1.0f,
                              float viewport_h = -1.0f,
                              bool prefer_dark = false) const;

    // Collect matching pseudo-element rules (DONG_PSEUDO_BEFORE / AFTER / MARKER / PLACEHOLDER / SELECTION / BACKDROP) for `node`.
    void collectMatchingPseudoRules(const DOMArena& arena,
                                    DongNodeHandle node,
                                    uint8_t pseudo_element,
                                    AncestorBloomFilter ancestor_bloom,
                                    std::vector<MatchedRule>& out,
                                    float viewport_w = -1.0f,
                                    float viewport_h = -1.0f,
                                    bool prefer_dark = false) const;

    // Incremental invalidation metadata
    uint16_t ancestorPseudoMask() const noexcept { return ancestor_pseudo_mask_; }
    bool hasAncestorCombinators() const noexcept { return has_ancestor_combinators_; }
    bool hasStructuralOrSiblingSelectors() const noexcept { return has_structural_or_sibling_; }
    bool hasMediaQueries() const noexcept { return !media_queries_.empty(); }

    // Full cascade computation onto `out_style`.
    void computeCascade(const DOMArena& arena,
                        DongNodeHandle node,
                        AncestorBloomFilter ancestor_bloom,
                        AtomTable& atoms,
                        ComputedStyleCore& out_style,
                        PropertyBitset* out_set_mask = nullptr,
                        PropertyBitset* out_important_mask = nullptr,
                        MatchStats* stats = nullptr) const;

private:
    void parseBlock(std::string_view css_text,
                    AtomTable& atoms,
                    std::string_view base_dir,
                    uint32_t media_query_index,
                    uint32_t& order);
    void indexRule(uint32_t rule_index);

    std::vector<CSSRuleV2> rules_;
    std::vector<CSSDeclaration> declarations_;
    std::vector<FontFaceRuleV2> font_faces_;
    std::vector<KeyframesRuleV2> keyframes_;
    std::vector<MediaQueryV2> media_queries_;
    std::vector<CustomPropEntryV2> custom_prop_entries_;
    std::string string_arena_;

    std::unordered_map<DongAtomId, std::vector<uint32_t>> by_id_;
    std::unordered_map<DongAtomId, std::vector<uint32_t>> by_class_;
    std::unordered_map<DongAtomId, std::vector<uint32_t>> by_tag_;
    std::vector<uint32_t> universal_;
    std::unordered_map<std::string, std::string> root_custom_props_;
    uint16_t ancestor_pseudo_mask_ = kPseudoNone;
    bool has_ancestor_combinators_ = false;
    bool has_structural_or_sibling_ = false;
};

// Internal cross-TU helpers shared solely across style_v2.cpp, style_parser_v2.cpp, style_selectors_v2.cpp.
namespace css_detail {
inline bool isAsciiSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}
inline char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}
inline bool isIdentChar(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' ||
           static_cast<unsigned char>(c) >= 0x80u;
}
inline uint8_t clampByte(float v) noexcept {
    if (!(v > 0.0f)) return 0;
    if (v >= 255.0f) return 255;
    return static_cast<uint8_t>(v + 0.5f);
}
inline uint16_t packPx16(float px) noexcept {
    if (!(px > 0.0f)) return 0;
    const float scaled = px * 16.0f + 0.5f;
    if (scaled >= 65535.0f) return 65535;
    return static_cast<uint16_t>(scaled);
}
std::string_view trimSpace(std::string_view sv) noexcept;
bool eqIgnoreCase(std::string_view a, std::string_view b) noexcept;
bool startsWithCI(std::string_view sv, std::string_view prefix) noexcept;
size_t skipWsAndComments(std::string_view s, size_t i) noexcept;
void splitWhitespace(std::string_view sv, std::vector<std::string_view>& out);
void splitTopLevelComma(std::string_view sv, std::vector<std::string_view>& out);
bool parseFloatExact(std::string_view sv, float* out, std::string_view* rest = nullptr) noexcept;
bool parseIntExact(std::string_view sv, int32_t* out) noexcept;
bool parseAngleDeg(std::string_view tok, float* out_deg) noexcept;
bool isColorProperty(DongPropertyId prop) noexcept;
bool isLengthProperty(DongPropertyId prop) noexcept;
float resolveLengthPxCtx(CompactLength l, float cur_font_size, const StyleResolveContext* ctx) noexcept;
bool tryEvalCalcToLength(std::string_view raw,
                         DongPropertyId prop_id,
                         float font_size,
                         const StyleResolveContext* ctx,
                         CompactLength* out_len);
bool parseLengthOrCalc(std::string_view tok,
                       DongPropertyId prop_id,
                       float font_size,
                       const StyleResolveContext* ctx,
                       CompactLength* out_len);
bool substituteCssVars(std::string_view raw,
                       const std::unordered_map<std::string, std::string>& vars,
                       std::string& out);
bool parsePosKeywordOrPct(std::string_view tok, bool is_y, float* out_norm) noexcept;
bool parseSingleGradientFunction(std::string_view fn,
                                 GradientKind& out_kind,
                                 uint8_t& out_repeating,
                                 float& out_angle_deg,
                                 float& out_cx,
                                 float& out_cy,
                                 float& out_rx,
                                 float& out_ry,
                                 std::vector<GradientStopRecord>& out_stops);
bool parseBorderStyleKeyword(std::string_view tok, uint8_t* out_style) noexcept;
bool parseBorderWidthToken(std::string_view tok,
                           float cur_font_size,
                           const StyleResolveContext* ctx,
                           float* out_px) noexcept;
bool parseShadowSingle(std::string_view part,
                       StyleColor fallback_color,
                       float cur_font_size,
                       const StyleResolveContext* ctx,
                       ShadowRecord* out);
void parseTransformValue(std::string_view raw,
                         float cur_font_size,
                         const StyleResolveContext* ctx,
                         StyleRareData& r);
void syncTransformMatrixFromScalars(StyleRareData& r) noexcept;
void parseBorderImageSliceValue(std::string_view raw, StyleRareData& r, bool allow_fill_reset);
void parseBorderImageWidthValue(std::string_view raw,
                                float cur_font_size,
                                const StyleResolveContext* ctx,
                                StyleRareData& r);
void parseBorderImageRepeatValue(std::string_view raw, StyleRareData& r);
void parseBorderImageShorthand(std::string_view raw,
                               AtomTable& atoms,
                               float cur_font_size,
                               const StyleResolveContext* ctx,
                               StyleRareData& r);
void parseObjectPositionValue(std::string_view raw,
                              float cur_font_size,
                              const StyleResolveContext* ctx,
                              StyleRareData& r);
bool parseTimeSec(std::string_view sv, float& out_s) noexcept;
bool parseTimingFn(std::string_view sv, TimingFunctionV2& out_tf);
std::string stripCssQuotes(std::string_view sv);
std::string pickFontFaceSrcUrl(std::string_view src_val, std::string_view base_dir);
MediaQueryV2 parseMediaQueryHeader(std::string_view expr);
bool matchSelectorIgnoringPseudoElem(const DOMArena& arena,
                                     DongNodeHandle node,
                                     const CompiledSelector& sel) noexcept;
} // namespace css_detail

} // namespace dong::dom
