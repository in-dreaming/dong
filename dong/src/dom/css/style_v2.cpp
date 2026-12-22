#include "style_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dong::dom {

namespace {

// ============================================================================
// ASCII / locale-independent parsing helpers (zero exceptions, zero RTTI)
// ============================================================================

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

std::string_view trimSpace(std::string_view sv) noexcept {
    while (!sv.empty() && isAsciiSpace(sv.front())) sv.remove_prefix(1);
    while (!sv.empty() && isAsciiSpace(sv.back())) sv.remove_suffix(1);
    return sv;
}

bool eqIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

bool parseFloatExact(std::string_view sv, float* out, std::string_view* rest = nullptr) noexcept {
    sv = trimSpace(sv);
    if (sv.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (sv[i] == '-') {
        neg = true;
        ++i;
    } else if (sv[i] == '+') {
        ++i;
    }
    double val = 0.0;
    bool saw_digit = false;
    while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
        saw_digit = true;
        val = val * 10.0 + static_cast<double>(sv[i] - '0');
        ++i;
    }
    if (i < sv.size() && sv[i] == '.') {
        ++i;
        double frac = 0.1;
        while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
            saw_digit = true;
            val += static_cast<double>(sv[i] - '0') * frac;
            frac *= 0.1;
            ++i;
        }
    }
    if (!saw_digit) return false;
    if (i < sv.size() && (sv[i] == 'e' || sv[i] == 'E')) {
        size_t j = i + 1;
        bool eneg = false;
        if (j < sv.size() && (sv[j] == '-' || sv[j] == '+')) {
            eneg = (sv[j] == '-');
            ++j;
        }
        int exp = 0;
        bool saw_exp = false;
        while (j < sv.size() && sv[j] >= '0' && sv[j] <= '9') {
            saw_exp = true;
            if (exp < 100) exp = exp * 10 + (sv[j] - '0');
            ++j;
        }
        if (saw_exp) {
            i = j;
            val *= std::pow(10.0, eneg ? -exp : exp);
        }
    }
    if (out) *out = static_cast<float>(neg ? -val : val);
    if (rest) *rest = sv.substr(i);
    return true;
}

bool parseIntExact(std::string_view sv, int32_t* out) noexcept {
    sv = trimSpace(sv);
    if (sv.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (sv[i] == '-') {
        neg = true;
        ++i;
    } else if (sv[i] == '+') {
        ++i;
    }
    if (i == sv.size()) return false;
    int64_t val = 0;
    while (i < sv.size()) {
        const char c = sv[i];
        if (c < '0' || c > '9') return false;
        val = val * 10 + (c - '0');
        if (val > 2147483648LL) return false;
        ++i;
    }
    if (neg) val = -val;
    if (val < std::numeric_limits<int32_t>::min() || val > std::numeric_limits<int32_t>::max()) {
        return false;
    }
    if (out) *out = static_cast<int32_t>(val);
    return true;
}

inline int hexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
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

inline std::string_view lowerInto(std::string_view sv, char* buf, size_t cap) noexcept {
    const size_t n = std::min(sv.size(), cap);
    for (size_t i = 0; i < n; ++i) buf[i] = asciiLower(sv[i]);
    return {buf, n};
}

// ============================================================================
// Sorted 250-entry CSS property lookup table (1:1 with dong_dom_abi.h)
// ============================================================================

struct PropEntry {
    std::string_view name;
    DongPropertyId id;
};

constexpr PropEntry kPropertyTable[] = {
    {"-webkit-appearance", DONG_PROP_WEBKIT_APPEARANCE},
    {"-webkit-line-clamp", DONG_PROP_WEBKIT_LINE_CLAMP},
    {"-webkit-mask", DONG_PROP_WEBKIT_MASK},
    {"-webkit-mask-image", DONG_PROP_WEBKIT_MASK_IMAGE},
    {"accent-color", DONG_PROP_ACCENT_COLOR},
    {"align-content", DONG_PROP_ALIGN_CONTENT},
    {"align-items", DONG_PROP_ALIGN_ITEMS},
    {"align-self", DONG_PROP_ALIGN_SELF},
    {"animation", DONG_PROP_ANIMATION},
    {"animation-delay", DONG_PROP_ANIMATION_DELAY},
    {"animation-direction", DONG_PROP_ANIMATION_DIRECTION},
    {"animation-duration", DONG_PROP_ANIMATION_DURATION},
    {"animation-fill-mode", DONG_PROP_ANIMATION_FILL_MODE},
    {"animation-iteration-count", DONG_PROP_ANIMATION_ITERATION_COUNT},
    {"animation-name", DONG_PROP_ANIMATION_NAME},
    {"animation-play-state", DONG_PROP_ANIMATION_PLAY_STATE},
    {"animation-timing-function", DONG_PROP_ANIMATION_TIMING_FUNCTION},
    {"appearance", DONG_PROP_APPEARANCE},
    {"aspect-ratio", DONG_PROP_ASPECT_RATIO},
    {"backdrop-filter", DONG_PROP_BACKDROP_FILTER},
    {"backface-visibility", DONG_PROP_BACKFACE_VISIBILITY},
    {"background", DONG_PROP_BACKGROUND},
    {"background-attachment", DONG_PROP_BACKGROUND_ATTACHMENT},
    {"background-blend-mode", DONG_PROP_BACKGROUND_BLEND_MODE},
    {"background-clip", DONG_PROP_BACKGROUND_CLIP},
    {"background-color", DONG_PROP_BACKGROUND_COLOR},
    {"background-image", DONG_PROP_BACKGROUND_IMAGE},
    {"background-origin", DONG_PROP_BACKGROUND_ORIGIN},
    {"background-position", DONG_PROP_BACKGROUND_POSITION},
    {"background-repeat", DONG_PROP_BACKGROUND_REPEAT},
    {"background-size", DONG_PROP_BACKGROUND_SIZE},
    {"border", DONG_PROP_BORDER},
    {"border-block", DONG_PROP_BORDER_BLOCK},
    {"border-block-end", DONG_PROP_BORDER_BLOCK_END},
    {"border-block-end-color", DONG_PROP_BORDER_BLOCK_END_COLOR},
    {"border-block-end-style", DONG_PROP_BORDER_BLOCK_END_STYLE},
    {"border-block-end-width", DONG_PROP_BORDER_BLOCK_END_WIDTH},
    {"border-block-start", DONG_PROP_BORDER_BLOCK_START},
    {"border-block-start-color", DONG_PROP_BORDER_BLOCK_START_COLOR},
    {"border-block-start-style", DONG_PROP_BORDER_BLOCK_START_STYLE},
    {"border-block-start-width", DONG_PROP_BORDER_BLOCK_START_WIDTH},
    {"border-bottom", DONG_PROP_BORDER_BOTTOM},
    {"border-bottom-color", DONG_PROP_BORDER_BOTTOM_COLOR},
    {"border-bottom-left-radius", DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS},
    {"border-bottom-right-radius", DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS},
    {"border-bottom-style", DONG_PROP_BORDER_BOTTOM_STYLE},
    {"border-bottom-width", DONG_PROP_BORDER_BOTTOM_WIDTH},
    {"border-collapse", DONG_PROP_BORDER_COLLAPSE},
    {"border-color", DONG_PROP_BORDER_COLOR},
    {"border-image", DONG_PROP_BORDER_IMAGE},
    {"border-image-fill", DONG_PROP_BORDER_IMAGE_FILL},
    {"border-image-repeat", DONG_PROP_BORDER_IMAGE_REPEAT},
    {"border-image-slice", DONG_PROP_BORDER_IMAGE_SLICE},
    {"border-image-source", DONG_PROP_BORDER_IMAGE_SOURCE},
    {"border-image-width", DONG_PROP_BORDER_IMAGE_WIDTH},
    {"border-inline", DONG_PROP_BORDER_INLINE},
    {"border-inline-end", DONG_PROP_BORDER_INLINE_END},
    {"border-inline-end-color", DONG_PROP_BORDER_INLINE_END_COLOR},
    {"border-inline-end-style", DONG_PROP_BORDER_INLINE_END_STYLE},
    {"border-inline-end-width", DONG_PROP_BORDER_INLINE_END_WIDTH},
    {"border-inline-start", DONG_PROP_BORDER_INLINE_START},
    {"border-inline-start-color", DONG_PROP_BORDER_INLINE_START_COLOR},
    {"border-inline-start-style", DONG_PROP_BORDER_INLINE_START_STYLE},
    {"border-inline-start-width", DONG_PROP_BORDER_INLINE_START_WIDTH},
    {"border-left", DONG_PROP_BORDER_LEFT},
    {"border-left-color", DONG_PROP_BORDER_LEFT_COLOR},
    {"border-left-style", DONG_PROP_BORDER_LEFT_STYLE},
    {"border-left-width", DONG_PROP_BORDER_LEFT_WIDTH},
    {"border-radius", DONG_PROP_BORDER_RADIUS},
    {"border-right", DONG_PROP_BORDER_RIGHT},
    {"border-right-color", DONG_PROP_BORDER_RIGHT_COLOR},
    {"border-right-style", DONG_PROP_BORDER_RIGHT_STYLE},
    {"border-right-width", DONG_PROP_BORDER_RIGHT_WIDTH},
    {"border-spacing", DONG_PROP_BORDER_SPACING},
    {"border-style", DONG_PROP_BORDER_STYLE},
    {"border-top", DONG_PROP_BORDER_TOP},
    {"border-top-color", DONG_PROP_BORDER_TOP_COLOR},
    {"border-top-left-radius", DONG_PROP_BORDER_TOP_LEFT_RADIUS},
    {"border-top-right-radius", DONG_PROP_BORDER_TOP_RIGHT_RADIUS},
    {"border-top-style", DONG_PROP_BORDER_TOP_STYLE},
    {"border-top-width", DONG_PROP_BORDER_TOP_WIDTH},
    {"border-width", DONG_PROP_BORDER_WIDTH},
    {"bottom", DONG_PROP_BOTTOM},
    {"box-shadow", DONG_PROP_BOX_SHADOW},
    {"box-sizing", DONG_PROP_BOX_SIZING},
    {"caption-side", DONG_PROP_CAPTION_SIDE},
    {"caret-color", DONG_PROP_CARET_COLOR},
    {"clear", DONG_PROP_CLEAR},
    {"clip-path", DONG_PROP_CLIP_PATH},
    {"color", DONG_PROP_COLOR},
    {"color-scheme", DONG_PROP_COLOR_SCHEME},
    {"column-gap", DONG_PROP_COLUMN_GAP},
    {"contain", DONG_PROP_CONTAIN},
    {"container", DONG_PROP_CONTAINER},
    {"container-name", DONG_PROP_CONTAINER_NAME},
    {"container-type", DONG_PROP_CONTAINER_TYPE},
    {"content", DONG_PROP_CONTENT},
    {"content-visibility", DONG_PROP_CONTENT_VISIBILITY},
    {"counter-increment", DONG_PROP_COUNTER_INCREMENT},
    {"counter-reset", DONG_PROP_COUNTER_RESET},
    {"cursor", DONG_PROP_CURSOR},
    {"direction", DONG_PROP_DIRECTION},
    {"display", DONG_PROP_DISPLAY},
    {"filter", DONG_PROP_FILTER},
    {"flex", DONG_PROP_FLEX},
    {"flex-basis", DONG_PROP_FLEX_BASIS},
    {"flex-direction", DONG_PROP_FLEX_DIRECTION},
    {"flex-flow", DONG_PROP_FLEX_FLOW},
    {"flex-grow", DONG_PROP_FLEX_GROW},
    {"flex-shrink", DONG_PROP_FLEX_SHRINK},
    {"flex-wrap", DONG_PROP_FLEX_WRAP},
    {"float", DONG_PROP_FLOAT},
    {"font", DONG_PROP_FONT},
    {"font-family", DONG_PROP_FONT_FAMILY},
    {"font-size", DONG_PROP_FONT_SIZE},
    {"font-style", DONG_PROP_FONT_STYLE},
    {"font-variant", DONG_PROP_FONT_VARIANT},
    {"font-weight", DONG_PROP_FONT_WEIGHT},
    {"gap", DONG_PROP_GAP},
    {"grid-area", DONG_PROP_GRID_AREA},
    {"grid-auto-columns", DONG_PROP_GRID_AUTO_COLUMNS},
    {"grid-auto-flow", DONG_PROP_GRID_AUTO_FLOW},
    {"grid-auto-rows", DONG_PROP_GRID_AUTO_ROWS},
    {"grid-column", DONG_PROP_GRID_COLUMN},
    {"grid-column-end", DONG_PROP_GRID_COLUMN_END},
    {"grid-column-start", DONG_PROP_GRID_COLUMN_START},
    {"grid-gap", DONG_PROP_GRID_GAP},
    {"grid-row", DONG_PROP_GRID_ROW},
    {"grid-row-end", DONG_PROP_GRID_ROW_END},
    {"grid-row-start", DONG_PROP_GRID_ROW_START},
    {"grid-template-areas", DONG_PROP_GRID_TEMPLATE_AREAS},
    {"grid-template-columns", DONG_PROP_GRID_TEMPLATE_COLUMNS},
    {"grid-template-rows", DONG_PROP_GRID_TEMPLATE_ROWS},
    {"height", DONG_PROP_HEIGHT},
    {"hyphens", DONG_PROP_HYPHENS},
    {"image-rendering", DONG_PROP_IMAGE_RENDERING},
    {"inset", DONG_PROP_INSET},
    {"isolation", DONG_PROP_ISOLATION},
    {"justify-content", DONG_PROP_JUSTIFY_CONTENT},
    {"justify-items", DONG_PROP_JUSTIFY_ITEMS},
    {"justify-self", DONG_PROP_JUSTIFY_SELF},
    {"left", DONG_PROP_LEFT},
    {"letter-spacing", DONG_PROP_LETTER_SPACING},
    {"line-height", DONG_PROP_LINE_HEIGHT},
    {"list-style", DONG_PROP_LIST_STYLE},
    {"list-style-position", DONG_PROP_LIST_STYLE_POSITION},
    {"list-style-type", DONG_PROP_LIST_STYLE_TYPE},
    {"margin", DONG_PROP_MARGIN},
    {"margin-block", DONG_PROP_MARGIN_BLOCK},
    {"margin-block-end", DONG_PROP_MARGIN_BLOCK_END},
    {"margin-block-start", DONG_PROP_MARGIN_BLOCK_START},
    {"margin-bottom", DONG_PROP_MARGIN_BOTTOM},
    {"margin-inline", DONG_PROP_MARGIN_INLINE},
    {"margin-inline-end", DONG_PROP_MARGIN_INLINE_END},
    {"margin-inline-start", DONG_PROP_MARGIN_INLINE_START},
    {"margin-left", DONG_PROP_MARGIN_LEFT},
    {"margin-right", DONG_PROP_MARGIN_RIGHT},
    {"margin-top", DONG_PROP_MARGIN_TOP},
    {"mask", DONG_PROP_MASK},
    {"mask-clip", DONG_PROP_MASK_CLIP},
    {"mask-image", DONG_PROP_MASK_IMAGE},
    {"mask-mode", DONG_PROP_MASK_MODE},
    {"mask-position", DONG_PROP_MASK_POSITION},
    {"mask-repeat", DONG_PROP_MASK_REPEAT},
    {"mask-size", DONG_PROP_MASK_SIZE},
    {"max-height", DONG_PROP_MAX_HEIGHT},
    {"max-width", DONG_PROP_MAX_WIDTH},
    {"min-height", DONG_PROP_MIN_HEIGHT},
    {"min-width", DONG_PROP_MIN_WIDTH},
    {"mix-blend-mode", DONG_PROP_MIX_BLEND_MODE},
    {"nav-down", DONG_PROP_NAV_DOWN},
    {"nav-left", DONG_PROP_NAV_LEFT},
    {"nav-right", DONG_PROP_NAV_RIGHT},
    {"nav-up", DONG_PROP_NAV_UP},
    {"object-fit", DONG_PROP_OBJECT_FIT},
    {"object-position", DONG_PROP_OBJECT_POSITION},
    {"opacity", DONG_PROP_OPACITY},
    {"order", DONG_PROP_ORDER},
    {"outline", DONG_PROP_OUTLINE},
    {"outline-color", DONG_PROP_OUTLINE_COLOR},
    {"outline-offset", DONG_PROP_OUTLINE_OFFSET},
    {"outline-style", DONG_PROP_OUTLINE_STYLE},
    {"outline-width", DONG_PROP_OUTLINE_WIDTH},
    {"overflow", DONG_PROP_OVERFLOW},
    {"overflow-wrap", DONG_PROP_OVERFLOW_WRAP},
    {"overflow-x", DONG_PROP_OVERFLOW_X},
    {"overflow-y", DONG_PROP_OVERFLOW_Y},
    {"overscroll-behavior", DONG_PROP_OVERSCROLL_BEHAVIOR},
    {"overscroll-behavior-x", DONG_PROP_OVERSCROLL_BEHAVIOR_X},
    {"overscroll-behavior-y", DONG_PROP_OVERSCROLL_BEHAVIOR_Y},
    {"padding", DONG_PROP_PADDING},
    {"padding-block", DONG_PROP_PADDING_BLOCK},
    {"padding-block-end", DONG_PROP_PADDING_BLOCK_END},
    {"padding-block-start", DONG_PROP_PADDING_BLOCK_START},
    {"padding-bottom", DONG_PROP_PADDING_BOTTOM},
    {"padding-inline", DONG_PROP_PADDING_INLINE},
    {"padding-inline-end", DONG_PROP_PADDING_INLINE_END},
    {"padding-inline-start", DONG_PROP_PADDING_INLINE_START},
    {"padding-left", DONG_PROP_PADDING_LEFT},
    {"padding-right", DONG_PROP_PADDING_RIGHT},
    {"padding-top", DONG_PROP_PADDING_TOP},
    {"perspective", DONG_PROP_PERSPECTIVE},
    {"perspective-origin", DONG_PROP_PERSPECTIVE_ORIGIN},
    {"place-content", DONG_PROP_PLACE_CONTENT},
    {"place-items", DONG_PROP_PLACE_ITEMS},
    {"place-self", DONG_PROP_PLACE_SELF},
    {"pointer-events", DONG_PROP_POINTER_EVENTS},
    {"position", DONG_PROP_POSITION},
    {"quotes", DONG_PROP_QUOTES},
    {"resize", DONG_PROP_RESIZE},
    {"right", DONG_PROP_RIGHT},
    {"row-gap", DONG_PROP_ROW_GAP},
    {"scroll-behavior", DONG_PROP_SCROLL_BEHAVIOR},
    {"scroll-snap-align", DONG_PROP_SCROLL_SNAP_ALIGN},
    {"scroll-snap-stop", DONG_PROP_SCROLL_SNAP_STOP},
    {"scroll-snap-type", DONG_PROP_SCROLL_SNAP_TYPE},
    {"tab-size", DONG_PROP_TAB_SIZE},
    {"table-layout", DONG_PROP_TABLE_LAYOUT},
    {"text-align", DONG_PROP_TEXT_ALIGN},
    {"text-align-last", DONG_PROP_TEXT_ALIGN_LAST},
    {"text-decoration", DONG_PROP_TEXT_DECORATION},
    {"text-decoration-color", DONG_PROP_TEXT_DECORATION_COLOR},
    {"text-decoration-line", DONG_PROP_TEXT_DECORATION_LINE},
    {"text-decoration-style", DONG_PROP_TEXT_DECORATION_STYLE},
    {"text-decoration-thickness", DONG_PROP_TEXT_DECORATION_THICKNESS},
    {"text-indent", DONG_PROP_TEXT_INDENT},
    {"text-overflow", DONG_PROP_TEXT_OVERFLOW},
    {"text-shadow", DONG_PROP_TEXT_SHADOW},
    {"text-transform", DONG_PROP_TEXT_TRANSFORM},
    {"top", DONG_PROP_TOP},
    {"touch-action", DONG_PROP_TOUCH_ACTION},
    {"transform", DONG_PROP_TRANSFORM},
    {"transform-origin", DONG_PROP_TRANSFORM_ORIGIN},
    {"transform-style", DONG_PROP_TRANSFORM_STYLE},
    {"transition", DONG_PROP_TRANSITION},
    {"transition-delay", DONG_PROP_TRANSITION_DELAY},
    {"transition-duration", DONG_PROP_TRANSITION_DURATION},
    {"transition-property", DONG_PROP_TRANSITION_PROPERTY},
    {"transition-timing-function", DONG_PROP_TRANSITION_TIMING_FUNCTION},
    {"unicode-bidi", DONG_PROP_UNICODE_BIDI},
    {"user-select", DONG_PROP_USER_SELECT},
    {"vertical-align", DONG_PROP_VERTICAL_ALIGN},
    {"visibility", DONG_PROP_VISIBILITY},
    {"white-space", DONG_PROP_WHITE_SPACE},
    {"width", DONG_PROP_WIDTH},
    {"will-change", DONG_PROP_WILL_CHANGE},
    {"word-break", DONG_PROP_WORD_BREAK},
    {"word-spacing", DONG_PROP_WORD_SPACING},
    {"word-wrap", DONG_PROP_WORD_WRAP},
    {"z-index", DONG_PROP_Z_INDEX},
};

constexpr size_t kPropertyTableCount = sizeof(kPropertyTable) / sizeof(kPropertyTable[0]);
static_assert(kPropertyTableCount == DONG_PROP_COUNT - 1,
              "kPropertyTable must cover all 250 properties");

constexpr bool isSortedTable() noexcept {
    for (size_t i = 1; i < kPropertyTableCount; ++i) {
        if (!(kPropertyTable[i - 1].name < kPropertyTable[i].name)) return false;
    }
    return true;
}
static_assert(isSortedTable(), "kPropertyTable must be strictly sorted");

// ============================================================================
// Enum string parsing helpers (returns true if recognized)
// ============================================================================

bool parseEnumValue(DongPropertyId prop, std::string_view val, uint16_t* out) noexcept {
    char buf[32];
    if (val.size() > sizeof(buf)) return false;
    const std::string_view lv = lowerInto(val, buf, sizeof(buf));

    auto ret = [&](uint16_t v) {
        *out = v;
        return true;
    };

    switch (prop) {
    case DONG_PROP_DISPLAY:
        if (lv == "block") return ret(DONG_DISPLAY_BLOCK);
        if (lv == "inline") return ret(DONG_DISPLAY_INLINE);
        if (lv == "inline-block") return ret(DONG_DISPLAY_INLINE_BLOCK);
        if (lv == "flex") return ret(DONG_DISPLAY_FLEX);
        if (lv == "inline-flex") return ret(DONG_DISPLAY_INLINE_FLEX);
        if (lv == "none") return ret(DONG_DISPLAY_NONE);
        if (lv == "flow-root") return ret(DONG_DISPLAY_FLOW_ROOT);
        if (lv == "contents") return ret(DONG_DISPLAY_CONTENTS);
        if (lv == "table") return ret(DONG_DISPLAY_TABLE);
        if (lv == "inline-table") return ret(DONG_DISPLAY_INLINE_TABLE);
        if (lv == "table-caption") return ret(DONG_DISPLAY_TABLE_CAPTION);
        if (lv == "table-row") return ret(DONG_DISPLAY_TABLE_ROW);
        if (lv == "table-cell") return ret(DONG_DISPLAY_TABLE_CELL);
        if (lv == "table-row-group") return ret(DONG_DISPLAY_TABLE_ROW_GROUP);
        if (lv == "table-header-group") return ret(DONG_DISPLAY_TABLE_HEADER_GROUP);
        if (lv == "table-footer-group") return ret(DONG_DISPLAY_TABLE_FOOTER_GROUP);
        if (lv == "table-column-group") return ret(DONG_DISPLAY_TABLE_COLUMN_GROUP);
        if (lv == "table-column") return ret(DONG_DISPLAY_TABLE_COLUMN);
        if (lv == "list-item") return ret(DONG_DISPLAY_LIST_ITEM);
        if (lv == "grid") return ret(DONG_DISPLAY_GRID);
        if (lv == "inline-grid") return ret(DONG_DISPLAY_INLINE_GRID);
        return false;
    case DONG_PROP_POSITION:
        if (lv == "static") return ret(DONG_POSITION_STATIC);
        if (lv == "relative") return ret(DONG_POSITION_RELATIVE);
        if (lv == "absolute") return ret(DONG_POSITION_ABSOLUTE);
        if (lv == "fixed") return ret(DONG_POSITION_FIXED);
        if (lv == "sticky") return ret(DONG_POSITION_STICKY);
        return false;
    case DONG_PROP_BOX_SIZING:
        if (lv == "content-box") return ret(DONG_BOX_SIZING_CONTENT_BOX);
        if (lv == "border-box") return ret(DONG_BOX_SIZING_BORDER_BOX);
        return false;
    case DONG_PROP_FLEX_DIRECTION:
        if (lv == "row") return ret(DONG_FLEX_DIR_ROW);
        if (lv == "row-reverse") return ret(DONG_FLEX_DIR_ROW_REVERSE);
        if (lv == "column") return ret(DONG_FLEX_DIR_COLUMN);
        if (lv == "column-reverse") return ret(DONG_FLEX_DIR_COLUMN_REVERSE);
        return false;
    case DONG_PROP_FLEX_WRAP:
        if (lv == "nowrap") return ret(DONG_FLEX_WRAP_NOWRAP);
        if (lv == "wrap") return ret(DONG_FLEX_WRAP_WRAP);
        if (lv == "wrap-reverse") return ret(DONG_FLEX_WRAP_WRAP_REVERSE);
        return false;
    case DONG_PROP_JUSTIFY_CONTENT:
        if (lv == "flex-start") return ret(DONG_JUSTIFY_FLEX_START);
        if (lv == "flex-end") return ret(DONG_JUSTIFY_FLEX_END);
        if (lv == "center") return ret(DONG_JUSTIFY_CENTER);
        if (lv == "space-between") return ret(DONG_JUSTIFY_SPACE_BETWEEN);
        if (lv == "space-around") return ret(DONG_JUSTIFY_SPACE_AROUND);
        if (lv == "space-evenly") return ret(DONG_JUSTIFY_SPACE_EVENLY);
        if (lv == "start") return ret(DONG_JUSTIFY_START);
        if (lv == "end") return ret(DONG_JUSTIFY_END);
        return false;
    case DONG_PROP_ALIGN_ITEMS:
        if (lv == "stretch") return ret(DONG_ALIGN_ITEMS_STRETCH);
        if (lv == "normal") return ret(DONG_ALIGN_ITEMS_NORMAL);
        if (lv == "flex-start") return ret(DONG_ALIGN_ITEMS_FLEX_START);
        if (lv == "flex-end") return ret(DONG_ALIGN_ITEMS_FLEX_END);
        if (lv == "center") return ret(DONG_ALIGN_ITEMS_CENTER);
        if (lv == "baseline") return ret(DONG_ALIGN_ITEMS_BASELINE);
        if (lv == "start") return ret(DONG_ALIGN_ITEMS_START);
        if (lv == "end") return ret(DONG_ALIGN_ITEMS_END);
        return false;
    case DONG_PROP_ALIGN_CONTENT:
        if (lv == "stretch") return ret(DONG_ALIGN_CONTENT_STRETCH);
        if (lv == "normal") return ret(DONG_ALIGN_CONTENT_NORMAL);
        if (lv == "flex-start") return ret(DONG_ALIGN_CONTENT_FLEX_START);
        if (lv == "flex-end") return ret(DONG_ALIGN_CONTENT_FLEX_END);
        if (lv == "center") return ret(DONG_ALIGN_CONTENT_CENTER);
        if (lv == "space-between") return ret(DONG_ALIGN_CONTENT_SPACE_BETWEEN);
        if (lv == "space-around") return ret(DONG_ALIGN_CONTENT_SPACE_AROUND);
        if (lv == "start") return ret(DONG_ALIGN_CONTENT_START);
        if (lv == "end") return ret(DONG_ALIGN_CONTENT_END);
        return false;
    case DONG_PROP_ALIGN_SELF:
        if (lv == "auto") return ret(DONG_ALIGN_SELF_AUTO);
        if (lv == "stretch") return ret(DONG_ALIGN_SELF_STRETCH);
        if (lv == "flex-start") return ret(DONG_ALIGN_SELF_FLEX_START);
        if (lv == "flex-end") return ret(DONG_ALIGN_SELF_FLEX_END);
        if (lv == "center") return ret(DONG_ALIGN_SELF_CENTER);
        if (lv == "baseline") return ret(DONG_ALIGN_SELF_BASELINE);
        if (lv == "start") return ret(DONG_ALIGN_SELF_START);
        if (lv == "end") return ret(DONG_ALIGN_SELF_END);
        return false;
    case DONG_PROP_OVERFLOW:
    case DONG_PROP_OVERFLOW_X:
    case DONG_PROP_OVERFLOW_Y:
        if (lv == "visible") return ret(DONG_OVERFLOW_VISIBLE);
        if (lv == "hidden") return ret(DONG_OVERFLOW_HIDDEN);
        if (lv == "scroll") return ret(DONG_OVERFLOW_SCROLL);
        if (lv == "auto") return ret(DONG_OVERFLOW_AUTO);
        if (lv == "clip") return ret(DONG_OVERFLOW_CLIP);
        return false;
    case DONG_PROP_VISIBILITY:
        if (lv == "visible") return ret(DONG_VISIBILITY_VISIBLE);
        if (lv == "hidden") return ret(DONG_VISIBILITY_HIDDEN);
        if (lv == "collapse") return ret(DONG_VISIBILITY_COLLAPSE);
        return false;
    case DONG_PROP_POINTER_EVENTS:
        if (lv == "auto") return ret(DONG_POINTER_EVENTS_AUTO);
        if (lv == "none") return ret(DONG_POINTER_EVENTS_NONE);
        return false;
    case DONG_PROP_FONT_WEIGHT:
        if (lv == "normal" || lv == "400") return ret(DONG_FONT_WEIGHT_NORMAL);
        if (lv == "bold" || lv == "700") return ret(DONG_FONT_WEIGHT_BOLD);
        if (lv == "bolder") return ret(DONG_FONT_WEIGHT_BOLDER);
        if (lv == "lighter") return ret(DONG_FONT_WEIGHT_LIGHTER);
        if (lv == "100") return ret(DONG_FONT_WEIGHT_100);
        if (lv == "200") return ret(DONG_FONT_WEIGHT_200);
        if (lv == "300") return ret(DONG_FONT_WEIGHT_300);
        if (lv == "500") return ret(DONG_FONT_WEIGHT_500);
        if (lv == "600") return ret(DONG_FONT_WEIGHT_600);
        if (lv == "800") return ret(DONG_FONT_WEIGHT_800);
        if (lv == "900") return ret(DONG_FONT_WEIGHT_900);
        return false;
    case DONG_PROP_FONT_STYLE:
        if (lv == "normal") return ret(DONG_FONT_STYLE_NORMAL);
        if (lv == "italic") return ret(DONG_FONT_STYLE_ITALIC);
        if (lv == "oblique") return ret(DONG_FONT_STYLE_OBLIQUE);
        return false;
    case DONG_PROP_TEXT_ALIGN:
        if (lv == "left") return ret(DONG_TEXT_ALIGN_LEFT);
        if (lv == "right") return ret(DONG_TEXT_ALIGN_RIGHT);
        if (lv == "center") return ret(DONG_TEXT_ALIGN_CENTER);
        if (lv == "justify") return ret(DONG_TEXT_ALIGN_JUSTIFY);
        if (lv == "start") return ret(DONG_TEXT_ALIGN_START);
        if (lv == "end") return ret(DONG_TEXT_ALIGN_END);
        return false;
    case DONG_PROP_WHITE_SPACE:
        if (lv == "normal") return ret(DONG_WHITE_SPACE_NORMAL);
        if (lv == "nowrap") return ret(DONG_WHITE_SPACE_NOWRAP);
        if (lv == "pre") return ret(DONG_WHITE_SPACE_PRE);
        if (lv == "pre-wrap") return ret(DONG_WHITE_SPACE_PRE_WRAP);
        if (lv == "pre-line") return ret(DONG_WHITE_SPACE_PRE_LINE);
        if (lv == "break-spaces") return ret(DONG_WHITE_SPACE_BREAK_SPACES);
        return false;
    case DONG_PROP_TEXT_OVERFLOW:
        if (lv == "clip") return ret(DONG_TEXT_OVERFLOW_CLIP);
        if (lv == "ellipsis") return ret(DONG_TEXT_OVERFLOW_ELLIPSIS);
        return false;
    case DONG_PROP_TEXT_TRANSFORM:
        if (lv == "none") return ret(DONG_TEXT_TRANSFORM_NONE);
        if (lv == "uppercase") return ret(DONG_TEXT_TRANSFORM_UPPERCASE);
        if (lv == "lowercase") return ret(DONG_TEXT_TRANSFORM_LOWERCASE);
        if (lv == "capitalize") return ret(DONG_TEXT_TRANSFORM_CAPITALIZE);
        return false;
    case DONG_PROP_OVERFLOW_WRAP:
    case DONG_PROP_WORD_WRAP:
        if (lv == "normal") return ret(DONG_OVERFLOW_WRAP_NORMAL);
        if (lv == "break-word") return ret(DONG_OVERFLOW_WRAP_BREAK_WORD);
        if (lv == "anywhere") return ret(DONG_OVERFLOW_WRAP_ANYWHERE);
        return false;
    case DONG_PROP_VERTICAL_ALIGN:
        if (lv == "baseline") return ret(DONG_VERTICAL_ALIGN_BASELINE);
        if (lv == "top") return ret(DONG_VERTICAL_ALIGN_TOP);
        if (lv == "bottom") return ret(DONG_VERTICAL_ALIGN_BOTTOM);
        if (lv == "middle") return ret(DONG_VERTICAL_ALIGN_MIDDLE);
        if (lv == "sub") return ret(DONG_VERTICAL_ALIGN_SUB);
        if (lv == "super") return ret(DONG_VERTICAL_ALIGN_SUPER);
        if (lv == "text-top") return ret(DONG_VERTICAL_ALIGN_TEXT_TOP);
        if (lv == "text-bottom") return ret(DONG_VERTICAL_ALIGN_TEXT_BOTTOM);
        return false;
    case DONG_PROP_WORD_BREAK:
        if (lv == "normal") return ret(DONG_WORD_BREAK_NORMAL);
        if (lv == "break-all") return ret(DONG_WORD_BREAK_BREAK_ALL);
        if (lv == "keep-all") return ret(DONG_WORD_BREAK_KEEP_ALL);
        if (lv == "break-word") return ret(DONG_WORD_BREAK_BREAK_WORD);
        return false;
    case DONG_PROP_USER_SELECT:
        if (lv == "auto") return ret(DONG_USER_SELECT_AUTO);
        if (lv == "none") return ret(DONG_USER_SELECT_NONE);
        if (lv == "text") return ret(DONG_USER_SELECT_TEXT);
        if (lv == "all") return ret(DONG_USER_SELECT_ALL);
        return false;
    case DONG_PROP_DIRECTION:
        if (lv == "ltr") return ret(DONG_DIRECTION_LTR);
        if (lv == "rtl") return ret(DONG_DIRECTION_RTL);
        return false;
    case DONG_PROP_CURSOR:
        if (lv == "auto") return ret(DONG_CURSOR_AUTO);
        if (lv == "default") return ret(DONG_CURSOR_DEFAULT);
        if (lv == "pointer") return ret(DONG_CURSOR_POINTER);
        if (lv == "text") return ret(DONG_CURSOR_TEXT);
        if (lv == "move") return ret(DONG_CURSOR_MOVE);
        if (lv == "not-allowed") return ret(DONG_CURSOR_NOT_ALLOWED);
        if (lv == "crosshair") return ret(DONG_CURSOR_CROSSHAIR);
        if (lv == "wait") return ret(DONG_CURSOR_WAIT);
        if (lv == "help") return ret(DONG_CURSOR_HELP);
        if (lv == "grab") return ret(DONG_CURSOR_GRAB);
        if (lv == "grabbing") return ret(DONG_CURSOR_GRABBING);
        return false;
    case DONG_PROP_BORDER_STYLE:
    case DONG_PROP_BORDER_TOP_STYLE:
    case DONG_PROP_BORDER_RIGHT_STYLE:
    case DONG_PROP_BORDER_BOTTOM_STYLE:
    case DONG_PROP_BORDER_LEFT_STYLE:
    case DONG_PROP_OUTLINE_STYLE:
        if (lv == "none") return ret(DONG_BORDER_STYLE_NONE);
        if (lv == "hidden") return ret(DONG_BORDER_STYLE_HIDDEN);
        if (lv == "solid") return ret(DONG_BORDER_STYLE_SOLID);
        if (lv == "dashed") return ret(DONG_BORDER_STYLE_DASHED);
        if (lv == "dotted") return ret(DONG_BORDER_STYLE_DOTTED);
        if (lv == "double") return ret(DONG_BORDER_STYLE_DOUBLE);
        if (lv == "groove") return ret(DONG_BORDER_STYLE_GROOVE);
        if (lv == "ridge") return ret(DONG_BORDER_STYLE_RIDGE);
        if (lv == "inset") return ret(DONG_BORDER_STYLE_INSET);
        if (lv == "outset") return ret(DONG_BORDER_STYLE_OUTSET);
        return false;
    case DONG_PROP_TEXT_DECORATION:
    case DONG_PROP_TEXT_DECORATION_LINE: {
        if (lv == "none") return ret(DONG_TEXT_DECO_NONE);
        uint16_t mask = 0;
        if (lv.find("underline") != std::string_view::npos) mask |= DONG_TEXT_DECO_UNDERLINE;
        if (lv.find("overline") != std::string_view::npos) mask |= DONG_TEXT_DECO_OVERLINE;
        if (lv.find("line-through") != std::string_view::npos) mask |= DONG_TEXT_DECO_LINE_THROUGH;
        return mask != 0 ? ret(mask) : false;
    }
    case DONG_PROP_BORDER_COLLAPSE:
        if (lv == "separate") return ret(DONG_BORDER_COLLAPSE_SEPARATE);
        if (lv == "collapse") return ret(DONG_BORDER_COLLAPSE_COLLAPSE);
        return false;
    case DONG_PROP_TABLE_LAYOUT:
        if (lv == "auto") return ret(DONG_TABLE_LAYOUT_AUTO);
        if (lv == "fixed") return ret(DONG_TABLE_LAYOUT_FIXED);
        return false;
    case DONG_PROP_CAPTION_SIDE:
        if (lv == "top") return ret(DONG_CAPTION_SIDE_TOP);
        if (lv == "bottom") return ret(DONG_CAPTION_SIDE_BOTTOM);
        return false;
    case DONG_PROP_LIST_STYLE_TYPE:
        if (lv == "none") return ret(DONG_LIST_STYLE_NONE);
        if (lv == "disc") return ret(DONG_LIST_STYLE_DISC);
        if (lv == "circle") return ret(DONG_LIST_STYLE_CIRCLE);
        if (lv == "square") return ret(DONG_LIST_STYLE_SQUARE);
        if (lv == "decimal") return ret(DONG_LIST_STYLE_DECIMAL);
        if (lv == "lower-alpha") return ret(DONG_LIST_STYLE_LOWER_ALPHA);
        if (lv == "upper-alpha") return ret(DONG_LIST_STYLE_UPPER_ALPHA);
        if (lv == "lower-roman") return ret(DONG_LIST_STYLE_LOWER_ROMAN);
        if (lv == "upper-roman") return ret(DONG_LIST_STYLE_UPPER_ROMAN);
        return false;
    case DONG_PROP_LIST_STYLE_POSITION:
        if (lv == "outside") return ret(DONG_LIST_STYLE_OUTSIDE);
        if (lv == "inside") return ret(DONG_LIST_STYLE_INSIDE);
        return false;
    case DONG_PROP_MIX_BLEND_MODE:
    case DONG_PROP_BACKGROUND_BLEND_MODE:
        if (lv == "normal") return ret(DONG_BLEND_NORMAL);
        if (lv == "multiply") return ret(DONG_BLEND_MULTIPLY);
        if (lv == "screen") return ret(DONG_BLEND_SCREEN);
        if (lv == "overlay") return ret(DONG_BLEND_OVERLAY);
        if (lv == "darken") return ret(DONG_BLEND_DARKEN);
        if (lv == "lighten") return ret(DONG_BLEND_LIGHTEN);
        return false;
    case DONG_PROP_TRANSFORM_STYLE:
        if (lv == "flat") return ret(DONG_TRANSFORM_STYLE_FLAT);
        if (lv == "preserve-3d") return ret(DONG_TRANSFORM_STYLE_PRESERVE_3D);
        return false;
    case DONG_PROP_BACKFACE_VISIBILITY:
        if (lv == "visible") return ret(DONG_BACKFACE_VISIBILITY_VISIBLE);
        if (lv == "hidden") return ret(DONG_BACKFACE_VISIBILITY_HIDDEN);
        return false;
    case DONG_PROP_OBJECT_FIT:
        if (lv == "fill") return ret(DONG_OBJECT_FIT_FILL);
        if (lv == "contain") return ret(DONG_OBJECT_FIT_CONTAIN);
        if (lv == "cover") return ret(DONG_OBJECT_FIT_COVER);
        if (lv == "none") return ret(DONG_OBJECT_FIT_NONE);
        if (lv == "scale-down") return ret(DONG_OBJECT_FIT_SCALE_DOWN);
        return false;
    case DONG_PROP_BACKGROUND_REPEAT:
        if (lv == "repeat") return ret(DONG_BG_REPEAT_REPEAT);
        if (lv == "no-repeat") return ret(DONG_BG_REPEAT_NO_REPEAT);
        if (lv == "repeat-x") return ret(DONG_BG_REPEAT_REPEAT_X);
        if (lv == "repeat-y") return ret(DONG_BG_REPEAT_REPEAT_Y);
        if (lv == "space") return ret(DONG_BG_REPEAT_SPACE);
        if (lv == "round") return ret(DONG_BG_REPEAT_ROUND);
        return false;
    case DONG_PROP_BACKGROUND_ATTACHMENT:
        if (lv == "scroll") return ret(DONG_BG_ATTACHMENT_SCROLL);
        if (lv == "fixed") return ret(DONG_BG_ATTACHMENT_FIXED);
        if (lv == "local") return ret(DONG_BG_ATTACHMENT_LOCAL);
        return false;
    case DONG_PROP_BACKGROUND_CLIP:
        if (lv == "text") return ret(StyleRareData::kBgClipText);
        if (lv == "border-box") return ret(DONG_BG_BOX_BORDER_BOX);
        if (lv == "padding-box") return ret(DONG_BG_BOX_PADDING_BOX);
        if (lv == "content-box") return ret(DONG_BG_BOX_CONTENT_BOX);
        return false;
    case DONG_PROP_BACKGROUND_ORIGIN:
        if (lv == "border-box") return ret(DONG_BG_BOX_BORDER_BOX);
        if (lv == "padding-box") return ret(DONG_BG_BOX_PADDING_BOX);
        if (lv == "content-box") return ret(DONG_BG_BOX_CONTENT_BOX);
        return false;
    case DONG_PROP_IMAGE_RENDERING:
        if (lv == "auto") return ret(DONG_IMAGE_RENDERING_AUTO);
        if (lv == "pixelated") return ret(DONG_IMAGE_RENDERING_PIXELATED);
        if (lv == "crisp-edges") return ret(DONG_IMAGE_RENDERING_CRISP_EDGES);
        return false;
    default:
        return false;
    }
}

bool isColorProperty(DongPropertyId prop) noexcept {
    switch (prop) {
    case DONG_PROP_COLOR:
    case DONG_PROP_BACKGROUND_COLOR:
    case DONG_PROP_BORDER_COLOR:
    case DONG_PROP_BORDER_TOP_COLOR:
    case DONG_PROP_BORDER_RIGHT_COLOR:
    case DONG_PROP_BORDER_BOTTOM_COLOR:
    case DONG_PROP_BORDER_LEFT_COLOR:
    case DONG_PROP_OUTLINE_COLOR:
    case DONG_PROP_CARET_COLOR:
    case DONG_PROP_ACCENT_COLOR:
    case DONG_PROP_TEXT_DECORATION_COLOR:
        return true;
    default:
        return false;
    }
}

bool isLengthProperty(DongPropertyId prop) noexcept {
    switch (prop) {
    case DONG_PROP_WIDTH:
    case DONG_PROP_HEIGHT:
    case DONG_PROP_MIN_WIDTH:
    case DONG_PROP_MAX_WIDTH:
    case DONG_PROP_MIN_HEIGHT:
    case DONG_PROP_MAX_HEIGHT:
    case DONG_PROP_MARGIN_TOP:
    case DONG_PROP_MARGIN_RIGHT:
    case DONG_PROP_MARGIN_BOTTOM:
    case DONG_PROP_MARGIN_LEFT:
    case DONG_PROP_MARGIN_INLINE_START:
    case DONG_PROP_MARGIN_INLINE_END:
    case DONG_PROP_MARGIN_BLOCK_START:
    case DONG_PROP_MARGIN_BLOCK_END:
    case DONG_PROP_PADDING_TOP:
    case DONG_PROP_PADDING_RIGHT:
    case DONG_PROP_PADDING_BOTTOM:
    case DONG_PROP_PADDING_LEFT:
    case DONG_PROP_PADDING_INLINE_START:
    case DONG_PROP_PADDING_INLINE_END:
    case DONG_PROP_PADDING_BLOCK_START:
    case DONG_PROP_PADDING_BLOCK_END:
    case DONG_PROP_TOP:
    case DONG_PROP_RIGHT:
    case DONG_PROP_BOTTOM:
    case DONG_PROP_LEFT:
    case DONG_PROP_INSET:
    case DONG_PROP_FLEX_BASIS:
    case DONG_PROP_GAP:
    case DONG_PROP_ROW_GAP:
    case DONG_PROP_COLUMN_GAP:
    case DONG_PROP_GRID_GAP:
    case DONG_PROP_FONT_SIZE:
    case DONG_PROP_LINE_HEIGHT:
    case DONG_PROP_LETTER_SPACING:
    case DONG_PROP_WORD_SPACING:
    case DONG_PROP_TEXT_INDENT:
    case DONG_PROP_BORDER_WIDTH:
    case DONG_PROP_BORDER_TOP_WIDTH:
    case DONG_PROP_BORDER_RIGHT_WIDTH:
    case DONG_PROP_BORDER_BOTTOM_WIDTH:
    case DONG_PROP_BORDER_LEFT_WIDTH:
    case DONG_PROP_BORDER_RADIUS:
    case DONG_PROP_BORDER_TOP_LEFT_RADIUS:
    case DONG_PROP_BORDER_TOP_RIGHT_RADIUS:
    case DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS:
    case DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
    case DONG_PROP_OUTLINE_WIDTH:
    case DONG_PROP_OUTLINE_OFFSET:
        return true;
    default:
        return false;
    }
}

void splitWhitespace(std::string_view sv, std::vector<std::string_view>& out) {
    out.clear();
    size_t i = 0;
    while (i < sv.size()) {
        while (i < sv.size() && isAsciiSpace(sv[i])) ++i;
        if (i >= sv.size()) break;
        const size_t start = i;
        int paren = 0;
        char quote = '\0';
        while (i < sv.size() && (paren > 0 || quote != '\0' || !isAsciiSpace(sv[i]))) {
            const char c = sv[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < sv.size()) { i += 2; continue; }
                if (c == quote) quote = '\0';
            } else if (c == '\'' || c == '"') {
                quote = c;
            } else if (c == '(') {
                ++paren;
            } else if (c == ')' && paren > 0) {
                --paren;
            }
            ++i;
        }
        out.push_back(sv.substr(start, i - start));
    }
}

void splitTopLevelComma(std::string_view sv, std::vector<std::string_view>& out) {
    out.clear();
    size_t i = 0;
    const size_t n = sv.size();
    while (i <= n) {
        const size_t start = i;
        int paren = 0;
        char quote = '\0';
        while (i < n) {
            const char c = sv[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < n) { i += 2; continue; }
                if (c == quote) quote = '\0';
            } else if (c == '\'' || c == '"') {
                quote = c;
            } else if (c == '(') {
                ++paren;
            } else if (c == ')' && paren > 0) {
                --paren;
            } else if (c == ',' && paren == 0) {
                break;
            }
            ++i;
        }
        const std::string_view part = trimSpace(sv.substr(start, i - start));
        if (!part.empty()) out.push_back(part);
        if (i >= n) break;
        ++i; // skip ','
    }
}

inline bool startsWithCI(std::string_view sv, std::string_view prefix) noexcept {
    return sv.size() >= prefix.size() && eqIgnoreCase(sv.substr(0, prefix.size()), prefix);
}

inline bool parseAngleDeg(std::string_view tok, float* out_deg) noexcept {
    tok = trimSpace(tok);
    float v = 0.0f;
    std::string_view unit;
    if (!parseFloatExact(tok, &v, &unit)) return false;
    unit = trimSpace(unit);
    if (eqIgnoreCase(unit, "deg") || (unit.empty() && v == 0.0f)) {
        *out_deg = v;
        return true;
    }
    if (eqIgnoreCase(unit, "rad")) {
        *out_deg = v * (180.0f / 3.14159265358979323846f);
        return true;
    }
    if (eqIgnoreCase(unit, "turn")) {
        *out_deg = v * 360.0f;
        return true;
    }
    if (eqIgnoreCase(unit, "grad")) {
        *out_deg = v * 0.9f;
        return true;
    }
    return false;
}

inline float resolveLengthPxCtx(CompactLength l,
                                float cur_font_size,
                                const StyleResolveContext* ctx) noexcept {
    const float root_fs = ctx ? ctx->root_font_size : 16.0f;
    const float vw = ctx ? ctx->viewport_w : 800.0f;
    const float vh = ctx ? ctx->viewport_h : 600.0f;
    switch (l.unit()) {
    case LengthUnit::Px:
    case LengthUnit::Unitless:
        return l.value();
    case LengthUnit::Em:
        return l.value() * cur_font_size;
    case LengthUnit::Rem:
        return l.value() * root_fs;
    case LengthUnit::Vw:
        return (l.value() * 0.01f) * vw;
    case LengthUnit::Vh:
        return (l.value() * 0.01f) * vh;
    case LengthUnit::Vmin:
        return (l.value() * 0.01f) * std::min(vw, vh);
    case LengthUnit::Vmax:
        return (l.value() * 0.01f) * std::max(vw, vh);
    default:
        return 0.0f;
    }
}

inline bool parsePosKeywordOrPct(std::string_view tok, bool is_y, float* out_norm) noexcept {
    tok = trimSpace(tok);
    if (eqIgnoreCase(tok, "center")) { *out_norm = 0.5f; return true; }
    if (!is_y) {
        if (eqIgnoreCase(tok, "left")) { *out_norm = 0.0f; return true; }
        if (eqIgnoreCase(tok, "right")) { *out_norm = 1.0f; return true; }
    } else {
        if (eqIgnoreCase(tok, "top")) { *out_norm = 0.0f; return true; }
        if (eqIgnoreCase(tok, "bottom")) { *out_norm = 1.0f; return true; }
    }
    CompactLength len;
    if (parseCompactLength(tok, &len)) {
        if (len.isPercent()) { *out_norm = len.value() * 0.01f; return true; }
        if (len.isPx()) { *out_norm = std::clamp(len.value() * 0.01f, 0.0f, 1.0f); return true; }
    }
    return false;
}

bool parseSingleGradientFunction(std::string_view fn,
                                 GradientKind& out_kind,
                                 uint8_t& out_repeating,
                                 float& out_angle_deg,
                                 float& out_cx,
                                 float& out_cy,
                                 float& out_rx,
                                 float& out_ry,
                                 std::vector<GradientStopRecord>& out_stops) {
    fn = trimSpace(fn);
    if (fn.size() < 10 || fn.back() != ')') return false;

    GradientKind kind = GradientKind::None;
    bool repeating = false;
    size_t open_paren = std::string_view::npos;

    if (startsWithCI(fn, "linear-gradient(")) {
        kind = GradientKind::Linear;
        open_paren = 15;
    } else if (startsWithCI(fn, "repeating-linear-gradient(")) {
        kind = GradientKind::Linear;
        repeating = true;
        open_paren = 25;
    } else if (startsWithCI(fn, "radial-gradient(")) {
        kind = GradientKind::Radial;
        open_paren = 15;
    } else if (startsWithCI(fn, "repeating-radial-gradient(")) {
        kind = GradientKind::Radial;
        repeating = true;
        open_paren = 25;
    } else if (startsWithCI(fn, "conic-gradient(")) {
        kind = GradientKind::Conic;
        open_paren = 14;
    } else if (startsWithCI(fn, "repeating-conic-gradient(")) {
        kind = GradientKind::Conic;
        repeating = true;
        open_paren = 24;
    } else {
        return false;
    }

    const std::string_view inner = trimSpace(fn.substr(open_paren + 1, fn.size() - open_paren - 2));
    if (inner.empty()) return false;

    std::vector<std::string_view> args;
    splitTopLevelComma(inner, args);
    if (args.empty()) return false;

    float angle_deg = (kind == GradientKind::Linear) ? 180.0f : 0.0f;
    float cx = 0.5f, cy = 0.5f, rx = 0.5f, ry = 0.5f;
    size_t stop_start = 0;

    // Parse optional first argument (direction/angle/shape/position).
    if (kind == GradientKind::Linear) {
        std::vector<std::string_view> toks;
        splitWhitespace(args[0], toks);
        if (!toks.empty()) {
            float deg = 0.0f;
            if (toks.size() == 1 && parseAngleDeg(toks[0], &deg)) {
                angle_deg = deg;
                stop_start = 1;
            } else if (eqIgnoreCase(toks[0], "to") && toks.size() >= 2) {
                bool top = false, bottom = false, left = false, right = false;
                for (size_t k = 1; k < toks.size(); ++k) {
                    if (eqIgnoreCase(toks[k], "top")) top = true;
                    else if (eqIgnoreCase(toks[k], "bottom")) bottom = true;
                    else if (eqIgnoreCase(toks[k], "left")) left = true;
                    else if (eqIgnoreCase(toks[k], "right")) right = true;
                }
                if (top && right) angle_deg = 45.0f;
                else if (bottom && right) angle_deg = 135.0f;
                else if (bottom && left) angle_deg = 225.0f;
                else if (top && left) angle_deg = 315.0f;
                else if (top) angle_deg = 0.0f;
                else if (right) angle_deg = 90.0f;
                else if (bottom) angle_deg = 180.0f;
                else if (left) angle_deg = 270.0f;
                stop_start = 1;
            }
        }
    } else if (kind == GradientKind::Radial) {
        std::vector<std::string_view> toks;
        splitWhitespace(args[0], toks);
        StyleColor test_col;
        if (!toks.empty() && !parseColorRgba8(toks[0], &test_col)) {
            bool is_closest_side = false;
            bool is_farthest_corner = false;
            for (size_t k = 0; k < toks.size(); ++k) {
                if (eqIgnoreCase(toks[k], "closest-side")) {
                    is_closest_side = true;
                } else if (eqIgnoreCase(toks[k], "farthest-corner")) {
                    is_farthest_corner = true;
                } else if (eqIgnoreCase(toks[k], "at") && k + 1 < toks.size()) {
                    float px = 0.5f, py = 0.5f;
                    if (parsePosKeywordOrPct(toks[k + 1], false, &px)) {
                        cx = px;
                        if (k + 2 < toks.size() && parsePosKeywordOrPct(toks[k + 2], true, &py)) {
                            cy = py;
                            ++k;
                        }
                        ++k;
                    } else if (parsePosKeywordOrPct(toks[k + 1], true, &py)) {
                        cy = py;
                        ++k;
                    }
                }
            }
            const float dx = std::max(cx, 1.0f - cx);
            const float dy = std::max(cy, 1.0f - cy);
            if (is_closest_side) {
                rx = std::max(0.01f, std::min(cx, 1.0f - cx));
                ry = std::max(0.01f, std::min(cy, 1.0f - cy));
            } else if (is_farthest_corner) {
                const float r = std::sqrt(dx * dx + dy * dy);
                rx = std::max(0.01f, r);
                ry = std::max(0.01f, r);
            } else {
                rx = std::max(0.01f, dx);
                ry = std::max(0.01f, dy);
            }
            stop_start = 1;
        }
    } else if (kind == GradientKind::Conic) {
        std::vector<std::string_view> toks;
        splitWhitespace(args[0], toks);
        StyleColor test_col;
        if (!toks.empty() && !parseColorRgba8(toks[0], &test_col)) {
            for (size_t k = 0; k < toks.size(); ++k) {
                if (eqIgnoreCase(toks[k], "from") && k + 1 < toks.size()) {
                    float deg = 0.0f;
                    if (parseAngleDeg(toks[k + 1], &deg)) {
                        angle_deg = deg;
                        ++k;
                    }
                } else if (eqIgnoreCase(toks[k], "at") && k + 1 < toks.size()) {
                    float px = 0.5f, py = 0.5f;
                    if (parsePosKeywordOrPct(toks[k + 1], false, &px)) {
                        cx = px;
                        if (k + 2 < toks.size() && parsePosKeywordOrPct(toks[k + 2], true, &py)) {
                            cy = py;
                            ++k;
                        }
                        ++k;
                    }
                }
            }
            stop_start = 1;
        }
    }

    struct RawStop {
        StyleColor color;
        float pos;
        bool has_pos;
    };
    std::vector<RawStop> raw_stops;
    raw_stops.reserve(args.size() - stop_start);

    auto parseStopPos = [&](std::string_view tok, float* out_p) -> bool {
        if (kind == GradientKind::Conic) {
            float deg = 0.0f;
            if (parseAngleDeg(tok, &deg)) {
                *out_p = deg / 360.0f;
                return true;
            }
        }
        CompactLength l;
        if (!parseCompactLength(tok, &l)) return false;
        if (l.isPercent()) { *out_p = l.value() * 0.01f; return true; }
        if (l.isPx()) { *out_p = std::clamp(l.value() * 0.005f, 0.0f, 1.0f); return true; }
        return false;
    };

    for (size_t s = stop_start; s < args.size(); ++s) {
        std::vector<std::string_view> toks;
        splitWhitespace(args[s], toks);
        if (toks.empty()) continue;
        StyleColor c{};
        if (!parseColorRgba8(toks[0], &c)) continue;
        if (toks.size() == 1) {
            raw_stops.push_back(RawStop{c, 0.0f, false});
        } else {
            bool added = false;
            for (size_t k = 1; k < std::min<size_t>(toks.size(), 3); ++k) {
                float p = 0.0f;
                if (parseStopPos(toks[k], &p)) {
                    raw_stops.push_back(RawStop{c, p, true});
                    added = true;
                }
            }
            if (!added) raw_stops.push_back(RawStop{c, 0.0f, false});
        }
    }

    if (raw_stops.size() < 2) return false;

    // Auto-distribute missing stop positions (CSS Images 3 §3.4.3).
    if (!raw_stops.front().has_pos) {
        raw_stops.front().pos = 0.0f;
        raw_stops.front().has_pos = true;
    }
    if (!raw_stops.back().has_pos) {
        raw_stops.back().pos = 1.0f;
        raw_stops.back().has_pos = true;
    }
    float max_seen = raw_stops.front().pos;
    for (size_t i = 1; i < raw_stops.size(); ++i) {
        if (raw_stops[i].has_pos) {
            if (raw_stops[i].pos < max_seen) raw_stops[i].pos = max_seen;
            max_seen = raw_stops[i].pos;
        }
    }
    size_t i = 0;
    while (i + 1 < raw_stops.size()) {
        size_t j = i + 1;
        while (j < raw_stops.size() && !raw_stops[j].has_pos) ++j;
        if (j > i + 1 && j < raw_stops.size()) {
            const float p0 = raw_stops[i].pos;
            const float p1 = raw_stops[j].pos;
            const size_t span = j - i;
            for (size_t k = i + 1; k < j; ++k) {
                raw_stops[k].pos = p0 + (p1 - p0) * (static_cast<float>(k - i) / static_cast<float>(span));
                raw_stops[k].has_pos = true;
            }
        }
        i = j;
    }

    out_stops.clear();
    out_stops.reserve(raw_stops.size());
    for (const RawStop& rs : raw_stops) {
        out_stops.push_back(GradientStopRecord{rs.pos, rs.color});
    }
    out_kind = kind;
    out_repeating = repeating ? 1u : 0u;
    out_angle_deg = angle_deg;
    out_cx = cx;
    out_cy = cy;
    out_rx = rx;
    out_ry = ry;
    return true;
}

bool parseGradientValue(std::string_view raw, StyleRareData& r) {
    std::vector<std::string_view> layers;
    splitTopLevelComma(raw, layers);
    bool found_primary = false;
    r.extra_bg_gradients.clear();
    for (std::string_view layer : layers) {
        GradientKind k = GradientKind::None;
        uint8_t rep = 0;
        float ang = 180.0f, cx = 0.5f, cy = 0.5f, rx = 0.5f, ry = 0.5f;
        std::vector<GradientStopRecord> stops;
        if (parseSingleGradientFunction(layer, k, rep, ang, cx, cy, rx, ry, stops)) {
            if (!found_primary) {
                r.gradient_kind = k;
                r.gradient_repeating = rep;
                r.gradient_angle_deg = ang;
                r.gradient_cx = cx;
                r.gradient_cy = cy;
                r.gradient_rx = rx;
                r.gradient_ry = ry;
                r.gradient_stops = std::move(stops);
                found_primary = true;
            } else {
                BgGradientLayerV2 extra{};
                extra.stops = std::move(stops);
                extra.kind = k;
                extra.repeating = rep;
                extra.angle_deg = ang;
                extra.cx = cx;
                extra.cy = cy;
                extra.rx = rx;
                extra.ry = ry;
                r.extra_bg_gradients.push_back(std::move(extra));
            }
        }
    }
    return found_primary;
}

bool parseBorderStyleKeyword(std::string_view tok, uint8_t* out_style) noexcept {
    uint16_t ev = 0;
    if (parseEnumValue(DONG_PROP_BORDER_STYLE, tok, &ev)) {
        *out_style = static_cast<uint8_t>(ev);
        return true;
    }
    return false;
}

bool parseBorderWidthToken(std::string_view tok,
                           float cur_font_size,
                           const StyleResolveContext* ctx,
                           float* out_px) noexcept {
    if (eqIgnoreCase(tok, "thin")) { *out_px = 1.0f; return true; }
    if (eqIgnoreCase(tok, "medium")) { *out_px = 3.0f; return true; }
    if (eqIgnoreCase(tok, "thick")) { *out_px = 5.0f; return true; }
    CompactLength len;
    if (parseCompactLength(tok, &len) &&
        (len.isPx() || len.unit() == LengthUnit::Em || len.unit() == LengthUnit::Rem ||
         len.unit() == LengthUnit::Vw || len.unit() == LengthUnit::Vh)) {
        *out_px = std::max(0.0f, resolveLengthPxCtx(len, cur_font_size, ctx));
        return true;
    }
    return false;
}

bool parseShadowSingle(std::string_view part,
                       StyleColor fallback_color,
                       float cur_font_size,
                       const StyleResolveContext* ctx,
                       ShadowRecord* out) {
    std::vector<std::string_view> toks;
    splitWhitespace(part, toks);
    if (toks.empty()) return false;

    ShadowRecord rec{};
    rec.color = fallback_color;
    float lens[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int len_cnt = 0;
    bool has_color = false;

    for (std::string_view t : toks) {
        if (eqIgnoreCase(t, "inset")) {
            rec.inset = 1;
            continue;
        }
        StyleColor c{};
        if (!has_color && parseColorRgba8(t, &c)) {
            rec.color = c;
            has_color = true;
            continue;
        }
        if (!has_color && eqIgnoreCase(t, "currentcolor")) {
            rec.color = fallback_color;
            has_color = true;
            continue;
        }
        CompactLength l{};
        if (len_cnt < 4 && parseCompactLength(t, &l) && !l.isAuto() && !l.isNone() && !l.isPercent()) {
            lens[len_cnt++] = resolveLengthPxCtx(l, cur_font_size, ctx);
        }
    }
    if (len_cnt < 2) return false;
    rec.offset_x = lens[0];
    rec.offset_y = lens[1];
    rec.blur = std::max(0.0f, lens[2]);
    rec.spread = lens[3];
    *out = rec;
    return true;
}

void parseTransformValue(std::string_view raw,
                         float cur_font_size,
                         const StyleResolveContext* ctx,
                         StyleRareData& r) {
    r.transform_tx = 0.0f;
    r.transform_ty = 0.0f;
    r.transform_tx_pct = 0;
    r.transform_ty_pct = 0;
    r.transform_sx = 1.0f;
    r.transform_sy = 1.0f;
    r.transform_rotate = 0.0f;
    r.transform_skew_x = 0.0f;
    r.transform_skew_y = 0.0f;

    raw = trimSpace(raw);
    if (raw.empty() || eqIgnoreCase(raw, "none")) return;

    size_t i = 0;
    const size_t n = raw.size();
    while (i < n) {
        while (i < n && isAsciiSpace(raw[i])) ++i;
        if (i >= n) break;
        const size_t name_start = i;
        while (i < n && raw[i] != '(' && !isAsciiSpace(raw[i])) ++i;
        const std::string_view fname = raw.substr(name_start, i - name_start);
        while (i < n && isAsciiSpace(raw[i])) ++i;
        if (i >= n || raw[i] != '(') break;
        ++i;
        const size_t arg_start = i;
        int depth = 1;
        while (i < n && depth > 0) {
            if (raw[i] == '(') ++depth;
            else if (raw[i] == ')') --depth;
            ++i;
        }
        const size_t arg_end = (depth == 0) ? (i - 1) : i;
        const std::string_view arg_str = raw.substr(arg_start, arg_end - arg_start);

        std::vector<std::string_view> args;
        splitTopLevelComma(arg_str, args);
        if (args.empty()) continue;

        auto applyTx = [&](std::string_view tok) {
            CompactLength l{};
            if (parseCompactLength(tok, &l)) {
                if (l.isPercent()) {
                    r.transform_tx = l.value();
                    r.transform_tx_pct = 1;
                } else {
                    r.transform_tx = resolveLengthPxCtx(l, cur_font_size, ctx);
                    r.transform_tx_pct = 0;
                }
            }
        };
        auto applyTy = [&](std::string_view tok) {
            CompactLength l{};
            if (parseCompactLength(tok, &l)) {
                if (l.isPercent()) {
                    r.transform_ty = l.value();
                    r.transform_ty_pct = 1;
                } else {
                    r.transform_ty = resolveLengthPxCtx(l, cur_font_size, ctx);
                    r.transform_ty_pct = 0;
                }
            }
        };

        if (eqIgnoreCase(fname, "translate") || eqIgnoreCase(fname, "translate3d")) {
            applyTx(args[0]);
            if (args.size() >= 2) applyTy(args[1]);
        } else if (eqIgnoreCase(fname, "translatex")) {
            applyTx(args[0]);
        } else if (eqIgnoreCase(fname, "translatey")) {
            applyTy(args[0]);
        } else if (eqIgnoreCase(fname, "scale")) {
            float sx = 1.0f, sy = 1.0f;
            if (parseFloatExact(args[0], &sx)) {
                sy = (args.size() >= 2 && parseFloatExact(args[1], &sy)) ? sy : sx;
                r.transform_sx *= sx;
                r.transform_sy *= sy;
            }
        } else if (eqIgnoreCase(fname, "scalex")) {
            float sx = 1.0f;
            if (parseFloatExact(args[0], &sx)) r.transform_sx *= sx;
        } else if (eqIgnoreCase(fname, "scaley")) {
            float sy = 1.0f;
            if (parseFloatExact(args[0], &sy)) r.transform_sy *= sy;
        } else if (eqIgnoreCase(fname, "rotate") || eqIgnoreCase(fname, "rotatez")) {
            float deg = 0.0f;
            if (parseAngleDeg(args[0], &deg)) r.transform_rotate += deg;
        } else if (eqIgnoreCase(fname, "skew")) {
            float dx = 0.0f, dy = 0.0f;
            if (parseAngleDeg(args[0], &dx)) {
                r.transform_skew_x += dx;
                if (args.size() >= 2 && parseAngleDeg(args[1], &dy)) {
                    r.transform_skew_y += dy;
                }
            }
        } else if (eqIgnoreCase(fname, "skewx")) {
            float deg = 0.0f;
            if (parseAngleDeg(args[0], &deg)) r.transform_skew_x += deg;
        } else if (eqIgnoreCase(fname, "skewy")) {
            float deg = 0.0f;
            if (parseAngleDeg(args[0], &deg)) r.transform_skew_y += deg;
        }
    }
}

bool substituteCssVars(std::string_view raw,
                       const std::unordered_map<std::string, std::string>& vars,
                       std::string& out) {
    out.clear();
    bool changed = false;
    size_t i = 0;
    const size_t n = raw.size();
    while (i < n) {
        if (i + 4 <= n && startsWithCI(raw.substr(i, 4), "var(")) {
            size_t j = i + 4;
            int depth = 1;
            size_t comma_pos = std::string_view::npos;
            while (j < n && depth > 0) {
                if (raw[j] == '(') ++depth;
                else if (raw[j] == ')') --depth;
                else if (raw[j] == ',' && depth == 1 && comma_pos == std::string_view::npos) {
                    comma_pos = j;
                }
                ++j;
            }
            if (depth == 0) {
                const size_t end_paren = j - 1;
                const std::string_view var_name = trimSpace(
                    raw.substr(i + 4, (comma_pos != std::string_view::npos ? comma_pos : end_paren) - (i + 4)));
                const std::string_view fallback =
                    (comma_pos != std::string_view::npos)
                        ? trimSpace(raw.substr(comma_pos + 1, end_paren - (comma_pos + 1)))
                        : std::string_view{};
                auto it = vars.find(std::string(var_name));
                if (it != vars.end()) {
                    out.append(it->second);
                    changed = true;
                } else if (!fallback.empty()) {
                    out.append(fallback);
                    changed = true;
                }
                i = j;
                continue;
            }
        }
        out.push_back(raw[i++]);
    }
    return changed;
}

// ============================================================================
// Selector matching helpers
// ============================================================================

inline uint64_t splitmix64(uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

bool matchAttr(const DOMArena& arena, DongNodeHandle node, const AttrSelector& as) noexcept {
    std::string_view val;
    if (arena.getAttr(node, as.name, &val) != DONG_RESULT_OK) return false;
    if (as.op == AttrMatchOp::Exists) return true;
    const std::string_view target = arena.atoms().resolve(as.value);
    switch (as.op) {
    case AttrMatchOp::Equals: return val == target;
    case AttrMatchOp::Prefix: return val.starts_with(target);
    case AttrMatchOp::Suffix: return val.ends_with(target);
    case AttrMatchOp::Substring: return val.find(target) != std::string_view::npos;
    case AttrMatchOp::Exists: return true;
    }
    return false;
}

bool matchPseudoClass(const DOMArena& arena, DongNodeHandle node, uint16_t mask) noexcept {
    if (mask == kPseudoNone) return true;
    const ElementData* e = arena.getElement(node);
    if (!e) return false;
    if ((mask & kPseudoHover) && !(e->state_flags & kElemStateHover)) return false;
    if ((mask & kPseudoFocus) && !(e->state_flags & kElemStateFocus)) return false;
    if ((mask & kPseudoActive) && !(e->state_flags & kElemStateActive)) return false;
    if ((mask & kPseudoDisabled) && !(e->state_flags & kElemStateDisabled)) return false;
    if ((mask & kPseudoChecked) && !(e->state_flags & kElemStateChecked)) return false;
    if (mask & kPseudoFirstChild) {
        DongNodeHandle prev = arena.prevSibling(node);
        while (prev.index != 0) {
            if (arena.nodeKind(prev) == DONG_NODE_ELEMENT) return false;
            prev = arena.prevSibling(prev);
        }
    }
    if (mask & kPseudoLastChild) {
        DongNodeHandle next = arena.nextSibling(node);
        while (next.index != 0) {
            if (arena.nodeKind(next) == DONG_NODE_ELEMENT) return false;
            next = arena.nextSibling(next);
        }
    }
    if ((mask & kPseudoEmpty) && arena.firstChild(node).index != 0) return false;
    if (mask & kPseudoRoot) {
        const DongNodeHandle p = arena.parent(node);
        if (p.index != 0 && arena.nodeKind(p) != DONG_NODE_DOCUMENT) return false;
    }
    return true;
}

bool matchesStep(const DOMArena& arena, DongNodeHandle node, const SelectorStep& step) noexcept {
    const ElementData* e = arena.getElement(node);
    if (!e) return false;
    if (step.tag != DONG_ATOM_INVALID && e->tag != step.tag) return false;
    if (step.id != DONG_ATOM_INVALID && e->id_atom != step.id) return false;
    for (DongAtomId cls : step.classes) {
        if (!arena.hasClass(node, cls)) return false;
    }
    for (const AttrSelector& attr : step.attrs) {
        if (!matchAttr(arena, node, attr)) return false;
    }
    if (!matchPseudoClass(arena, node, step.pseudo_mask)) return false;
    return true;
}

bool matchStepRecursive(const DOMArena& arena,
                        DongNodeHandle node,
                        const CompiledSelector& sel,
                        size_t step_idx) noexcept {
    if (!matchesStep(arena, node, sel.steps[step_idx])) return false;
    if (step_idx + 1 >= sel.steps.size()) return true;

    const SelectorCombinator comb = sel.steps[step_idx + 1].combinator;
    switch (comb) {
    case SelectorCombinator::Child: {
        const DongNodeHandle p = arena.parent(node);
        return p.index != 0 && matchStepRecursive(arena, p, sel, step_idx + 1);
    }
    case SelectorCombinator::Descendant: {
        DongNodeHandle p = arena.parent(node);
        while (p.index != 0) {
            if (arena.nodeKind(p) == DONG_NODE_ELEMENT &&
                matchStepRecursive(arena, p, sel, step_idx + 1)) {
                return true;
            }
            p = arena.parent(p);
        }
        return false;
    }
    case SelectorCombinator::NextSibling: {
        DongNodeHandle prev = arena.prevSibling(node);
        while (prev.index != 0 && arena.nodeKind(prev) != DONG_NODE_ELEMENT) {
            prev = arena.prevSibling(prev);
        }
        return prev.index != 0 && matchStepRecursive(arena, prev, sel, step_idx + 1);
    }
    case SelectorCombinator::SubsequentSibling: {
        DongNodeHandle prev = arena.prevSibling(node);
        while (prev.index != 0) {
            if (arena.nodeKind(prev) == DONG_NODE_ELEMENT &&
                matchStepRecursive(arena, prev, sel, step_idx + 1)) {
                return true;
            }
            prev = arena.prevSibling(prev);
        }
        return false;
    }
    case SelectorCombinator::None:
        return true;
    }
    return false;
}

// Skip whitespace and /* ... */ comments.
size_t skipWsAndComments(std::string_view s, size_t i) noexcept {
    while (i < s.size()) {
        if (isAsciiSpace(s[i])) {
            ++i;
            continue;
        }
        if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < s.size() && !(s[i] == '*' && s[i + 1] == '/')) ++i;
            i = (i + 1 < s.size()) ? i + 2 : s.size();
            continue;
        }
        break;
    }
    return i;
}

} // namespace

// ============================================================================
// StyleRareData & ComputedStyleCore CoW lifecycle
// ============================================================================

const StyleRareData& StyleRareData::defaultInstance() noexcept {
    static const StyleRareData kDefault = []() {
        StyleRareData d;
        d.ref_count.store(1u, std::memory_order_relaxed);
        d.is_static_default = true;
        return d;
    }();
    return kDefault;
}

StyleRareData::StyleRareData(const StyleRareData& o)
    : ref_count(1u),
      is_static_default(false),
      min_width(o.min_width),
      max_width(o.max_width),
      min_height(o.min_height),
      max_height(o.max_height),
      aspect_ratio(o.aspect_ratio),
      order(o.order),
      has_border_side_color(o.has_border_side_color),
      outline_width(o.outline_width),
      outline_offset(o.outline_offset),
      outline_color(o.outline_color),
      outline_style(o.outline_style),
      background_image(o.background_image),
      background_size(o.background_size),
      background_pos_x(o.background_pos_x),
      background_pos_y(o.background_pos_y),
      background_repeat(o.background_repeat),
      background_attachment(o.background_attachment),
      background_clip(o.background_clip),
      background_origin(o.background_origin),
      object_fit(o.object_fit),
      image_rendering(o.image_rendering),
      object_pos_x(o.object_pos_x),
      object_pos_y(o.object_pos_y),
      grid_template_columns(o.grid_template_columns),
      grid_template_rows(o.grid_template_rows),
      grid_auto_columns(o.grid_auto_columns),
      grid_auto_rows(o.grid_auto_rows),
      grid_column(o.grid_column),
      grid_row(o.grid_row),
      grid_template_areas(o.grid_template_areas),
      grid_auto_flow(o.grid_auto_flow),
      border_image_source(o.border_image_source),
      border_image_repeat_h(o.border_image_repeat_h),
      border_image_repeat_v(o.border_image_repeat_v),
      border_image_fill(o.border_image_fill),
      mask_image(o.mask_image),
      mask_size(o.mask_size),
      mask_position(o.mask_position),
      mask_mode(o.mask_mode),
      mask_clip(o.mask_clip),
      mask_repeat(o.mask_repeat),
      box_shadows(o.box_shadows),
      text_shadow(o.text_shadow),
      text_shadows(o.text_shadows),
      filters(o.filters),
      backdrop_filters(o.backdrop_filters),
      gradient_stops(o.gradient_stops),
      extra_bg_gradients(o.extra_bg_gradients),
      gradient_kind(o.gradient_kind),
      gradient_repeating(o.gradient_repeating),
      gradient_angle_deg(o.gradient_angle_deg),
      gradient_cx(o.gradient_cx),
      gradient_cy(o.gradient_cy),
      gradient_rx(o.gradient_rx),
      gradient_ry(o.gradient_ry),
      mix_blend_mode(o.mix_blend_mode),
      background_blend_mode(o.background_blend_mode),
      letter_spacing(o.letter_spacing),
      word_spacing(o.word_spacing),
      text_indent(o.text_indent),
      text_transform(o.text_transform),
      overflow_wrap(o.overflow_wrap),
      vertical_align(o.vertical_align),
      transform_tx(o.transform_tx),
      transform_ty(o.transform_ty),
      transform_tx_pct(o.transform_tx_pct),
      transform_ty_pct(o.transform_ty_pct),
      transform_sx(o.transform_sx),
      transform_sy(o.transform_sy),
      transform_rotate(o.transform_rotate),
      transform_skew_x(o.transform_skew_x),
      transform_skew_y(o.transform_skew_y),
      transform_origin_x(o.transform_origin_x),
      transform_origin_y(o.transform_origin_y),
      transform_origin_x_pct(o.transform_origin_x_pct),
      transform_origin_y_pct(o.transform_origin_y_pct),
      perspective(o.perspective),
      transform_style(o.transform_style),
      backface_visibility(o.backface_visibility),
      transition_spec(o.transition_spec),
      animation_spec(o.animation_spec),
      transitions(o.transitions),
      animations(o.animations),
      border_collapse(o.border_collapse),
      table_layout(o.table_layout),
      caption_side(o.caption_side),
      border_spacing_x(o.border_spacing_x),
      border_spacing_y(o.border_spacing_y),
      list_style_type(o.list_style_type),
      list_style_position(o.list_style_position),
      counter_reset(o.counter_reset),
      counter_increment(o.counter_increment),
      quotes_atom(o.quotes_atom),
      content_atom(o.content_atom),
      contain(o.contain),
      container_name(o.container_name) {
    for (int i = 0; i < 4; ++i) {
        inset[i] = o.inset[i];
        border_side_color[i] = o.border_side_color[i];
        border_image_slice[i] = o.border_image_slice[i];
        border_image_width[i] = o.border_image_width[i];
        nav_target[i] = o.nav_target[i];
    }
}

static inline void retainRare(const StyleRareData* p) noexcept {
    if (p && !p->is_static_default) {
        p->ref_count.fetch_add(1u, std::memory_order_relaxed);
    }
}

static inline void releaseRare(const StyleRareData* p) noexcept {
    if (p && !p->is_static_default) {
        if (p->ref_count.fetch_sub(1u, std::memory_order_acq_rel) == 1u) {
            delete p;
        }
    }
}

static inline void copyCoreValueFields(ComputedStyleCore& dst,
                                       const ComputedStyleCore& src) noexcept {
    dst.width = src.width;
    dst.height = src.height;
    for (int i = 0; i < 4; ++i) {
        dst.margin[i] = src.margin[i];
        dst.padding[i] = src.padding[i];
        dst.border_width_16[i] = src.border_width_16[i];
        dst.border_radius_16[i] = src.border_radius_16[i];
    }
    dst.flex_basis = src.flex_basis;
    dst.row_gap = src.row_gap;
    dst.column_gap = src.column_gap;
    dst.line_height = src.line_height;
    dst.flex_grow = src.flex_grow;
    dst.flex_shrink = src.flex_shrink;
    dst.font_size = src.font_size;
    dst.z_index = src.z_index;
    dst.font_family_atom = src.font_family_atom;
    dst.color = src.color;
    dst.background_color = src.background_color;
    dst.border_color = src.border_color;
    dst.border_style_packed = src.border_style_packed;
    dst.flags = src.flags;
    dst.opacity = src.opacity;
    dst.display = src.display;
    dst.position = src.position;
    dst.box_sizing = src.box_sizing;
    dst.flex_direction = src.flex_direction;
    dst.flex_wrap = src.flex_wrap;
    dst.justify_content = src.justify_content;
    dst.align_items = src.align_items;
    dst.align_content = src.align_content;
    dst.align_self = src.align_self;
    dst.overflow_x = src.overflow_x;
    dst.overflow_y = src.overflow_y;
    dst.visibility = src.visibility;
    dst.pointer_events = src.pointer_events;
    dst.cursor = src.cursor;
    dst.font_weight = src.font_weight;
    dst.font_style = src.font_style;
    dst.text_align = src.text_align;
    dst.white_space = src.white_space;
    dst.text_decoration = src.text_decoration;
    dst.text_overflow = src.text_overflow;
    dst.word_break = src.word_break;
    dst.user_select = src.user_select;
    dst.direction = src.direction;
}

ComputedStyleCore::ComputedStyleCore(const ComputedStyleCore& other) noexcept
    : rare_(other.rare_) {
    copyCoreValueFields(*this, other);
    retainRare(rare_);
}

ComputedStyleCore& ComputedStyleCore::operator=(const ComputedStyleCore& other) noexcept {
    if (this != &other) {
        const StyleRareData* old = rare_;
        retainRare(other.rare_);
        rare_ = other.rare_;
        copyCoreValueFields(*this, other);
        releaseRare(old);
    }
    return *this;
}

ComputedStyleCore::ComputedStyleCore(ComputedStyleCore&& other) noexcept
    : rare_(other.rare_) {
    copyCoreValueFields(*this, other);
    other.rare_ = &StyleRareData::defaultInstance();
}

ComputedStyleCore& ComputedStyleCore::operator=(ComputedStyleCore&& other) noexcept {
    if (this != &other) {
        const StyleRareData* old = rare_;
        rare_ = other.rare_;
        copyCoreValueFields(*this, other);
        other.rare_ = &StyleRareData::defaultInstance();
        releaseRare(old);
    }
    return *this;
}

ComputedStyleCore::~ComputedStyleCore() noexcept {
    releaseRare(rare_);
}

StyleRareData& ComputedStyleCore::rareMut() {
    if (rare_->is_static_default || rare_->ref_count.load(std::memory_order_acquire) > 1u) {
        StyleRareData* copy = new StyleRareData(*rare_);
        releaseRare(rare_);
        rare_ = copy;
        return *copy;
    }
    return *const_cast<StyleRareData*>(rare_);
}

void ComputedStyleCore::setBorderWidthPx(int side, float px) noexcept {
    if (side >= 0 && side < 4) border_width_16[side] = packPx16(px);
}

float ComputedStyleCore::borderWidthPx(int side) const noexcept {
    return (side >= 0 && side < 4) ? static_cast<float>(border_width_16[side]) / 16.0f : 0.0f;
}

static constexpr uint16_t kBorderRadiusPctMask[4] = {
    kStyleFlagRadiusTlPct,
    kStyleFlagRadiusTrPct,
    kStyleFlagRadiusBrPct,
    kStyleFlagRadiusBlPct,
};

void ComputedStyleCore::setBorderRadiusPx(int corner, float px) noexcept {
    if (corner >= 0 && corner < 4) {
        border_radius_16[corner] = packPx16(px);
        flags = static_cast<uint16_t>(flags & ~kBorderRadiusPctMask[corner]);
    }
}

float ComputedStyleCore::borderRadiusPx(int corner) const noexcept {
    return (corner >= 0 && corner < 4) ? static_cast<float>(border_radius_16[corner]) / 16.0f : 0.0f;
}

void ComputedStyleCore::setBorderRadiusPercent(int corner, float pct) noexcept {
    if (corner >= 0 && corner < 4) {
        border_radius_16[corner] = packPx16(pct);
        flags = static_cast<uint16_t>(flags | kBorderRadiusPctMask[corner]);
    }
}

bool ComputedStyleCore::isBorderRadiusPercent(int corner) const noexcept {
    return (corner >= 0 && corner < 4) && ((flags & kBorderRadiusPctMask[corner]) != 0u);
}

float ComputedStyleCore::borderRadiusPercent(int corner) const noexcept {
    return (corner >= 0 && corner < 4) ? static_cast<float>(border_radius_16[corner]) / 16.0f : 0.0f;
}

void ComputedStyleCore::setBorderStyle(int side, uint8_t style) noexcept {
    if (side < 0 || side >= 4) return;
    if (style == DONG_BORDER_STYLE_UNSET || style > 15u) {
        style = DONG_BORDER_STYLE_NONE;
    }
    const uint16_t shift = static_cast<uint16_t>(side * 4);
    border_style_packed = static_cast<uint16_t>(
        (border_style_packed & ~(0xFu << shift)) | ((style & 0xFu) << shift));
}

uint8_t ComputedStyleCore::borderStyle(int side) const noexcept {
    if (side < 0 || side >= 4) return DONG_BORDER_STYLE_NONE;
    return static_cast<uint8_t>((border_style_packed >> (side * 4)) & 0xFu);
}

void ComputedStyleCore::setOpacityFloat(float v) noexcept {
    opacity = clampByte(v * 255.0f);
}

// ============================================================================
// Property / color / length parsers
// ============================================================================

DongPropertyId parsePropertyId(std::string_view name) noexcept {
    name = trimSpace(name);
    if (name.empty() || name.size() > 40) return DONG_PROP_NONE;
    char buf[40];
    const std::string_view key = lowerInto(name, buf, sizeof(buf));
    if (key == "-webkit-background-clip") return DONG_PROP_BACKGROUND_CLIP;
    if (key == "-webkit-backdrop-filter") return DONG_PROP_BACKDROP_FILTER;
    if (key == "-webkit-filter") return DONG_PROP_FILTER;
    size_t lo = 0;
    size_t hi = kPropertyTableCount;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const std::string_view cur = kPropertyTable[mid].name;
        if (cur == key) return kPropertyTable[mid].id;
        if (cur < key) lo = mid + 1;
        else hi = mid;
    }
    return DONG_PROP_NONE;
}

bool parseColorRgba8(std::string_view text, StyleColor* out_color) noexcept {
    if (!out_color) return false;
    text = trimSpace(text);
    if (text.empty()) return false;

    if (text[0] == '#') {
        const std::string_view hex = text.substr(1);
        if (hex.size() == 3 || hex.size() == 4) {
            const int r = hexDigit(hex[0]);
            const int g = hexDigit(hex[1]);
            const int b = hexDigit(hex[2]);
            const int a = (hex.size() == 4) ? hexDigit(hex[3]) : 15;
            if (r < 0 || g < 0 || b < 0 || a < 0) return false;
            *out_color = StyleColor::fromRgba(
                static_cast<uint8_t>(r * 17), static_cast<uint8_t>(g * 17),
                static_cast<uint8_t>(b * 17), static_cast<uint8_t>(a * 17));
            return true;
        }
        if (hex.size() == 6 || hex.size() == 8) {
            auto byte2 = [&](size_t off) -> int {
                const int hi = hexDigit(hex[off]);
                const int lo = hexDigit(hex[off + 1]);
                return (hi < 0 || lo < 0) ? -1 : (hi << 4) | lo;
            };
            const int r = byte2(0), g = byte2(2), b = byte2(4);
            const int a = (hex.size() == 8) ? byte2(6) : 255;
            if (r < 0 || g < 0 || b < 0 || a < 0) return false;
            *out_color = StyleColor::fromRgba(
                static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                static_cast<uint8_t>(b), static_cast<uint8_t>(a));
            return true;
        }
        return false;
    }

    if ((text.size() > 5) && (eqIgnoreCase(text.substr(0, 4), "rgb(") ||
                              eqIgnoreCase(text.substr(0, 5), "rgba(")) &&
        text.back() == ')') {
        const bool has_a = (text[3] == 'a' || text[3] == 'A');
        std::string_view inner = text.substr(has_a ? 5 : 4, text.size() - (has_a ? 6 : 5));
        float vals[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        int count = 0;
        while (!inner.empty() && count < 4) {
            while (!inner.empty() && (isAsciiSpace(inner.front()) || inner.front() == ',' ||
                                      inner.front() == '/')) {
                inner.remove_prefix(1);
            }
            if (inner.empty()) break;
            std::string_view rest;
            if (!parseFloatExact(inner, &vals[count], &rest)) return false;
            if (!rest.empty() && rest.front() == '%') {
                vals[count] = (count < 3) ? vals[count] * 2.55f : vals[count] * 0.01f;
                rest.remove_prefix(1);
            }
            inner = rest;
            ++count;
        }
        if (count < 3) return false;
        *out_color = StyleColor::fromRgba(clampByte(vals[0]), clampByte(vals[1]),
                                          clampByte(vals[2]),
                                          clampByte(count == 4 ? vals[3] * 255.0f : 255.0f));
        return true;
    }

    if ((text.size() > 5) && (eqIgnoreCase(text.substr(0, 4), "hsl(") ||
                              eqIgnoreCase(text.substr(0, 5), "hsla(")) &&
        text.back() == ')') {
        const bool has_a = (text[3] == 'a' || text[3] == 'A');
        std::string_view inner = text.substr(has_a ? 5 : 4, text.size() - (has_a ? 6 : 5));
        float vals[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        int count = 0;
        while (!inner.empty() && count < 4) {
            while (!inner.empty() && (isAsciiSpace(inner.front()) || inner.front() == ',' ||
                                      inner.front() == '/')) {
                inner.remove_prefix(1);
            }
            if (inner.empty()) break;
            std::string_view rest;
            if (!parseFloatExact(inner, &vals[count], &rest)) return false;
            if (count == 0) {
                if (startsWithCI(rest, "deg")) rest.remove_prefix(3);
                else if (startsWithCI(rest, "rad")) { vals[0] *= (180.0f / 3.14159265358979323846f); rest.remove_prefix(3); }
                else if (startsWithCI(rest, "turn")) { vals[0] *= 360.0f; rest.remove_prefix(4); }
                else if (startsWithCI(rest, "grad")) { vals[0] *= 0.9f; rest.remove_prefix(4); }
            } else if (!rest.empty() && rest.front() == '%') {
                vals[count] *= 0.01f;
                rest.remove_prefix(1);
            } else if (count == 1 || count == 2) {
                if (vals[count] > 1.0f) vals[count] *= 0.01f;
            }
            inner = rest;
            ++count;
        }
        if (count < 3) return false;
        float h = std::fmod(vals[0], 360.0f);
        if (h < 0.0f) h += 360.0f;
        const float s = std::clamp(vals[1], 0.0f, 1.0f);
        const float l = std::clamp(vals[2], 0.0f, 1.0f);
        const float a = std::clamp(count == 4 ? vals[3] : 1.0f, 0.0f, 1.0f);
        const float c = (1.0f - std::fabs(2.0f * l - 1.0f)) * s;
        const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
        const float m = l - c * 0.5f;
        float r = 0.0f, g = 0.0f, b = 0.0f;
        if (h < 60.0f) { r = c; g = x; b = 0.0f; }
        else if (h < 120.0f) { r = x; g = c; b = 0.0f; }
        else if (h < 180.0f) { r = 0.0f; g = c; b = x; }
        else if (h < 240.0f) { r = 0.0f; g = x; b = c; }
        else if (h < 300.0f) { r = x; g = 0.0f; b = c; }
        else { r = c; g = 0.0f; b = x; }
        *out_color = StyleColor::fromRgba(clampByte((r + m) * 255.0f),
                                          clampByte((g + m) * 255.0f),
                                          clampByte((b + m) * 255.0f),
                                          clampByte(a * 255.0f));
        return true;
    }

    struct NamedColor {
        std::string_view name;
        DongColorRgba8 rgba;
    };
    static constexpr NamedColor kNamed[] = {
        {"aliceblue", 0xF0F8FFFFu},        {"antiquewhite", 0xFAEBD7FFu},
        {"aqua", 0x00FFFFFFu},             {"aquamarine", 0x7FFFD4FFu},
        {"azure", 0xF0FFFFFFu},            {"beige", 0xF5F5DCFFu},
        {"bisque", 0xFFE4C4FFu},           {"black", 0x000000FFu},
        {"blanchedalmond", 0xFFEBCDFFu},   {"blue", 0x0000FFFFu},
        {"blueviolet", 0x8A2BE2FFu},       {"brown", 0xA52A2AFFu},
        {"burlywood", 0xDEB887FFu},        {"cadetblue", 0x5F9EA0FFu},
        {"chartreuse", 0x7FFF00FFu},       {"chocolate", 0xD2691EFFu},
        {"coral", 0xFF7F50FFu},            {"cornflowerblue", 0x6495EDFFu},
        {"cornsilk", 0xFFF8DCFFu},         {"crimson", 0xDC143CFFu},
        {"cyan", 0x00FFFFFFu},             {"darkblue", 0x00008BFFu},
        {"darkcyan", 0x008B8BFFu},         {"darkgoldenrod", 0xB8860BFFu},
        {"darkgray", 0xA9A9A9FFu},         {"darkgreen", 0x006400FFu},
        {"darkgrey", 0xA9A9A9FFu},         {"darkkhaki", 0xBDB76BFFu},
        {"darkmagenta", 0x8B008BFFu},      {"darkolivegreen", 0x556B2FFFu},
        {"darkorange", 0xFF8C00FFu},       {"darkorchid", 0x9932CCFFu},
        {"darkred", 0x8B0000FFu},          {"darksalmon", 0xE9967AFFu},
        {"darkseagreen", 0x8FBC8FFFu},     {"darkslateblue", 0x483D8BFFu},
        {"darkslategray", 0x2F4F4FFFu},    {"darkslategrey", 0x2F4F4FFFu},
        {"darkturquoise", 0x00CED1FFu},    {"darkviolet", 0x9400D3FFu},
        {"deeppink", 0xFF1493FFu},         {"deepskyblue", 0x00BFFFFFu},
        {"dimgray", 0x696969FFu},          {"dimgrey", 0x696969FFu},
        {"dodgerblue", 0x1E90FFFFu},       {"firebrick", 0xB22222FFu},
        {"floralwhite", 0xFFFAF0FFu},      {"forestgreen", 0x228B22FFu},
        {"fuchsia", 0xFF00FFFFu},          {"gainsboro", 0xDCDCDCFFu},
        {"ghostwhite", 0xF8F8FFFFu},       {"gold", 0xFFD700FFu},
        {"goldenrod", 0xDAA520FFu},        {"gray", 0x808080FFu},
        {"green", 0x008000FFu},            {"greenyellow", 0xADFF2FFFu},
        {"grey", 0x808080FFu},             {"honeydew", 0xF0FFF0FFu},
        {"hotpink", 0xFF69B4FFu},          {"indianred", 0xCD5C5CFFu},
        {"indigo", 0x4B0082FFu},           {"ivory", 0xFFFFF0FFu},
        {"khaki", 0xF0E68CFFu},            {"lavender", 0xE6E6FAFFu},
        {"lavenderblush", 0xFFF0F5FFu},    {"lawngreen", 0x7CFC00FFu},
        {"lemonchiffon", 0xFFFACDFFu},     {"lightblue", 0xADD8E6FFu},
        {"lightcoral", 0xF08080FFu},       {"lightcyan", 0xE0FFFFFFu},
        {"lightgoldenrodyellow", 0xFAFAD2FFu}, {"lightgray", 0xD3D3D3FFu},
        {"lightgreen", 0x90EE90FFu},       {"lightgrey", 0xD3D3D3FFu},
        {"lightpink", 0xFFB6C1FFu},        {"lightsalmon", 0xFFA07AFFu},
        {"lightseagreen", 0x20B2AAFFu},    {"lightskyblue", 0x87CEFAFFu},
        {"lightslategray", 0x778899FFu},   {"lightslategrey", 0x778899FFu},
        {"lightsteelblue", 0xB0C4DEFFu},   {"lightyellow", 0xFFFFE0FFu},
        {"lime", 0x00FF00FFu},             {"limegreen", 0x32CD32FFu},
        {"linen", 0xFAF0E6FFu},            {"magenta", 0xFF00FFFFu},
        {"maroon", 0x800000FFu},           {"mediumaquamarine", 0x66CDAAFFu},
        {"mediumblue", 0x0000CDFFu},       {"mediumorchid", 0xBA55D3FFu},
        {"mediumpurple", 0x9370DBFFu},     {"mediumseagreen", 0x3CB371FFu},
        {"mediumslateblue", 0x7B68EEFFu},  {"mediumspringgreen", 0x00FA9AFFu},
        {"mediumturquoise", 0x48D1CCFFu},  {"mediumvioletred", 0xC71585FFu},
        {"midnightblue", 0x191970FFu},     {"mintcream", 0xF5FFFAFFu},
        {"mistyrose", 0xFFE4E1FFu},        {"moccasin", 0xFFE4B5FFu},
        {"navajowhite", 0xFFDEADFFu},      {"navy", 0x000080FFu},
        {"oldlace", 0xFDF5E6FFu},          {"olive", 0x808000FFu},
        {"olivedrab", 0x6B8E23FFu},        {"orange", 0xFFA500FFu},
        {"orangered", 0xFF4500FFu},        {"orchid", 0xDA70D6FFu},
        {"palegoldenrod", 0xEEE8AAFFu},    {"palegreen", 0x98FB98FFu},
        {"paleturquoise", 0xAFEEEEFFu},    {"palevioletred", 0xDB7093FFu},
        {"papayawhip", 0xFFEFD5FFu},       {"peachpuff", 0xFFDAB9FFu},
        {"peru", 0xCD853FFFu},             {"pink", 0xFFC0CBFFu},
        {"plum", 0xDDA0DDFFu},             {"powderblue", 0xB0E0E6FFu},
        {"purple", 0x800080FFu},           {"rebeccapurple", 0x663399FFu},
        {"red", 0xFF0000FFu},              {"rosybrown", 0xBC8F8FFFu},
        {"royalblue", 0x4169E1FFu},        {"saddlebrown", 0x8B4513FFu},
        {"salmon", 0xFA8072FFu},           {"sandybrown", 0xF4A460FFu},
        {"seagreen", 0x2E8B57FFu},         {"seashell", 0xFFF5EEFFu},
        {"sienna", 0xA0522DFFu},           {"silver", 0xC0C0C0FFu},
        {"skyblue", 0x87CEEBFFu},          {"slateblue", 0x6A5ACDFFu},
        {"slategray", 0x708090FFu},        {"slategrey", 0x708090FFu},
        {"snow", 0xFFFAFAFFu},             {"springgreen", 0x00FF7FFFu},
        {"steelblue", 0x4682B4FFu},        {"tan", 0xD2B48CFFu},
        {"teal", 0x008080FFu},             {"thistle", 0xD8BFD8FFu},
        {"tomato", 0xFF6347FFu},           {"transparent", 0x00000000u},
        {"turquoise", 0x40E0D0FFu},        {"violet", 0xEE82EEFFu},
        {"wheat", 0xF5DEB3FFu},            {"white", 0xFFFFFFFFu},
        {"whitesmoke", 0xF5F5F5FFu},       {"yellow", 0xFFFF00FFu},
        {"yellowgreen", 0x9ACD32FFu},
    };
    constexpr size_t kNamedCount = sizeof(kNamed) / sizeof(kNamed[0]);
    if (text.size() <= 24) {
        char lbuf[24];
        const std::string_view key = lowerInto(text, lbuf, sizeof(lbuf));
        size_t lo = 0, hi = kNamedCount;
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            const std::string_view cur = kNamed[mid].name;
            if (cur == key) {
                *out_color = {kNamed[mid].rgba};
                return true;
            }
            if (cur < key) lo = mid + 1;
            else hi = mid;
        }
    }
    return false;
}

bool parseCompactLength(std::string_view text, CompactLength* out_len) noexcept {
    if (!out_len) return false;
    text = trimSpace(text);
    if (text.empty()) return false;
    if (eqIgnoreCase(text, "auto")) {
        *out_len = CompactLength::autoLen();
        return true;
    }
    if (eqIgnoreCase(text, "none")) {
        *out_len = CompactLength::noneLen();
        return true;
    }
    if (eqIgnoreCase(text, "min-content")) {
        *out_len = CompactLength::make(0.0f, LengthUnit::MinContent);
        return true;
    }
    if (eqIgnoreCase(text, "max-content")) {
        *out_len = CompactLength::make(0.0f, LengthUnit::MaxContent);
        return true;
    }
    if (eqIgnoreCase(text, "fit-content")) {
        *out_len = CompactLength::make(0.0f, LengthUnit::FitContent);
        return true;
    }

    float val = 0.0f;
    std::string_view unit_sv;
    if (!parseFloatExact(text, &val, &unit_sv)) return false;
    unit_sv = trimSpace(unit_sv);
    if (unit_sv.empty()) {
        *out_len = CompactLength::make(val, val == 0.0f ? LengthUnit::Px : LengthUnit::Unitless);
        return true;
    }
    if (eqIgnoreCase(unit_sv, "px")) { *out_len = CompactLength::px(val); return true; }
    if (unit_sv == "%") { *out_len = CompactLength::percent(val); return true; }
    if (eqIgnoreCase(unit_sv, "pt")) { *out_len = CompactLength::px(val * (96.0f / 72.0f)); return true; }
    if (eqIgnoreCase(unit_sv, "in")) { *out_len = CompactLength::px(val * 96.0f); return true; }
    if (eqIgnoreCase(unit_sv, "cm")) { *out_len = CompactLength::px(val * (96.0f / 2.54f)); return true; }
    if (eqIgnoreCase(unit_sv, "mm")) { *out_len = CompactLength::px(val * (96.0f / 25.4f)); return true; }
    if (eqIgnoreCase(unit_sv, "em")) { *out_len = CompactLength::make(val, LengthUnit::Em); return true; }
    if (eqIgnoreCase(unit_sv, "rem")) { *out_len = CompactLength::make(val, LengthUnit::Rem); return true; }
    if (eqIgnoreCase(unit_sv, "vw")) { *out_len = CompactLength::make(val, LengthUnit::Vw); return true; }
    if (eqIgnoreCase(unit_sv, "vh")) { *out_len = CompactLength::make(val, LengthUnit::Vh); return true; }
    if (eqIgnoreCase(unit_sv, "vmin")) { *out_len = CompactLength::make(val, LengthUnit::Vmin); return true; }
    if (eqIgnoreCase(unit_sv, "vmax")) { *out_len = CompactLength::make(val, LengthUnit::Vmax); return true; }
    if (eqIgnoreCase(unit_sv, "fr")) { *out_len = CompactLength::make(val, LengthUnit::Fr); return true; }
    return false;
}

// ============================================================================
// Quote / url() / paren / comment-safe CSS declaration tokenizer
// ============================================================================

void tokenizeDeclarations(std::string_view block, std::vector<RawDeclaration>& out) {
    size_t i = 0;
    const size_t n = block.size();

    while (i < n) {
        i = skipWsAndComments(block, i);
        if (i >= n) break;

        const size_t decl_start = i;
        size_t colon_pos = std::string_view::npos;
        int paren_depth = 0;
        char quote = '\0';

        // Advance to top-level ';' (respecting quotes, escapes, parens, comments).
        while (i < n) {
            const char c = block[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < n) {
                    i += 2;
                    continue;
                }
                if (c == quote) quote = '\0';
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < n && block[i + 1] == '*') {
                i += 2;
                while (i + 1 < n && !(block[i] == '*' && block[i + 1] == '/')) ++i;
                i = (i + 1 < n) ? i + 2 : n;
                continue;
            }
            if (c == '\'' || c == '"') {
                quote = c;
                ++i;
                continue;
            }
            if (c == '(') {
                ++paren_depth;
                ++i;
                continue;
            }
            if (c == ')' && paren_depth > 0) {
                --paren_depth;
                ++i;
                continue;
            }
            if (paren_depth == 0) {
                if (c == ':' && colon_pos == std::string_view::npos) {
                    colon_pos = i;
                } else if (c == ';') {
                    break;
                }
            }
            ++i;
        }

        const size_t decl_end = i;
        if (i < n && block[i] == ';') ++i;

        if (colon_pos == std::string_view::npos) continue;
        std::string_view name = trimSpace(block.substr(decl_start, colon_pos - decl_start));
        std::string_view value = trimSpace(block.substr(colon_pos + 1, decl_end - (colon_pos + 1)));
        if (name.empty() || value.empty()) continue;

        bool important = false;
        if (value.size() >= 10) {
            // Check trailing "!important" (allowing optional whitespace between '!' and 'important').
            size_t end = value.size();
            if (end >= 9 && eqIgnoreCase(value.substr(end - 9), "important")) {
                size_t bang = end - 9;
                while (bang > 0 && isAsciiSpace(value[bang - 1])) --bang;
                if (bang > 0 && value[bang - 1] == '!') {
                    important = true;
                    value = trimSpace(value.substr(0, bang - 1));
                }
            }
        }
        if (!value.empty()) {
            out.push_back(RawDeclaration{name, value, important});
        }
    }
}

void compileDeclarations(std::string_view block,
                         AtomTable& /*atoms*/,
                         std::string& string_arena,
                         std::vector<CSSDeclaration>& out,
                         PropertyBitset* out_set_mask,
                         PropertyBitset* out_important_mask) {
    std::vector<RawDeclaration> raws;
    tokenizeDeclarations(block, raws);

    for (const RawDeclaration& raw : raws) {
        const DongPropertyId id = parsePropertyId(raw.name);
        if (id == DONG_PROP_NONE) continue;

        CSSDeclaration d{};
        d.prop_id = id;
        if (raw.important) {
            d.flags |= kDeclFlagImportant;
            if (out_important_mask) out_important_mask->set(id);
        }
        if (out_set_mask) out_set_mask->set(id);

        if (eqIgnoreCase(raw.value, "initial")) {
            d.value_kind = DeclValueKind::GlobalKeyword;
            d.v.enum_val = 0;
        } else if (eqIgnoreCase(raw.value, "inherit")) {
            d.value_kind = DeclValueKind::GlobalKeyword;
            d.v.enum_val = 1;
        } else if (eqIgnoreCase(raw.value, "unset")) {
            d.value_kind = DeclValueKind::GlobalKeyword;
            d.v.enum_val = 2;
        } else if (uint16_t ev = 0; parseEnumValue(id, raw.value, &ev)) {
            d.value_kind = DeclValueKind::Enum;
            d.v.enum_val = ev;
        } else if (StyleColor col; isColorProperty(id) && parseColorRgba8(raw.value, &col)) {
            d.value_kind = DeclValueKind::ColorRgba8;
            d.v.rgba8 = col.rgba8;
        } else if (CompactLength len; isLengthProperty(id) && parseCompactLength(raw.value, &len)) {
            d.value_kind = DeclValueKind::Length;
            d.v.compact_len = len.bits;
        } else if (id == DONG_PROP_OPACITY || id == DONG_PROP_FLEX_GROW ||
                   id == DONG_PROP_FLEX_SHRINK || id == DONG_PROP_ASPECT_RATIO) {
            float fv = 0.0f;
            std::string_view rest;
            bool parsed_ok = false;
            if (parseFloatExact(raw.value, &fv, &rest)) {
                rest = trimSpace(rest);
                if (rest.empty()) {
                    parsed_ok = (id != DONG_PROP_ASPECT_RATIO) || (fv > 0.0f && std::isfinite(fv));
                } else if (id == DONG_PROP_ASPECT_RATIO && rest.front() == '/') {
                    float denom = 0.0f;
                    std::string_view rest2;
                    if (parseFloatExact(trimSpace(rest.substr(1)), &denom, &rest2) &&
                        trimSpace(rest2).empty() && fv > 0.0f && denom > 0.0f) {
                        fv = fv / denom;
                        parsed_ok = std::isfinite(fv);
                    }
                }
            }
            if (parsed_ok) {
                d.value_kind = DeclValueKind::Float;
                d.v.f32 = fv;
            } else {
                d.value_kind = DeclValueKind::RawString;
                d.raw_offset = static_cast<uint32_t>(string_arena.size());
                d.v.raw_len = static_cast<uint32_t>(raw.value.size());
                string_arena.append(raw.value);
            }
        } else if (id == DONG_PROP_Z_INDEX || id == DONG_PROP_ORDER) {
            int32_t iv = 0;
            if (parseIntExact(raw.value, &iv)) {
                d.value_kind = DeclValueKind::Int;
                d.v.i32 = iv;
            } else {
                d.value_kind = DeclValueKind::RawString;
                d.raw_offset = static_cast<uint32_t>(string_arena.size());
                d.v.raw_len = static_cast<uint32_t>(raw.value.size());
                string_arena.append(raw.value);
            }
        } else {
            d.value_kind = DeclValueKind::RawString;
            d.raw_offset = static_cast<uint32_t>(string_arena.size());
            d.v.raw_len = static_cast<uint32_t>(raw.value.size());
            string_arena.append(raw.value);
        }

        out.push_back(d);
    }
}

namespace {

struct CalcValue {
    float px = 0.0f;
    float pct = 0.0f;
    bool is_pure_number = false;
    float num = 0.0f;
    bool valid = false;
};

struct CalcParser {
    std::string_view s;
    size_t pos = 0;
    float font_size = 16.0f;
    const StyleResolveContext* ctx = nullptr;

    void skipWs() noexcept {
        while (pos < s.size() && isAsciiSpace(s[pos])) ++pos;
    }

    CalcValue parseExpr() {
        CalcValue lhs = parseTerm();
        if (!lhs.valid) return {};
        while (true) {
            skipWs();
            if (pos >= s.size()) break;
            const char op = s[pos];
            if (op != '+' && op != '-') break;
            ++pos;
            CalcValue rhs = parseTerm();
            if (!rhs.valid) return {};
            const float sign = (op == '+') ? 1.0f : -1.0f;
            if (lhs.is_pure_number && rhs.is_pure_number) {
                lhs.num += sign * rhs.num;
            } else {
                lhs.px += sign * rhs.px;
                lhs.pct += sign * rhs.pct;
                lhs.is_pure_number = false;
            }
        }
        return lhs;
    }

    CalcValue parseTerm() {
        CalcValue lhs = parseFactor();
        if (!lhs.valid) return {};
        while (true) {
            skipWs();
            if (pos >= s.size()) break;
            const char op = s[pos];
            if (op != '*' && op != '/') break;
            ++pos;
            CalcValue rhs = parseFactor();
            if (!rhs.valid) return {};
            if (op == '*') {
                if (lhs.is_pure_number && rhs.is_pure_number) {
                    lhs.num *= rhs.num;
                } else if (rhs.is_pure_number) {
                    lhs.px *= rhs.num;
                    lhs.pct *= rhs.num;
                } else if (lhs.is_pure_number) {
                    const float k = lhs.num;
                    lhs = rhs;
                    lhs.px *= k;
                    lhs.pct *= k;
                } else {
                    return {};
                }
            } else {
                if (!rhs.is_pure_number || std::fabs(rhs.num) < 1e-9f) return {};
                if (lhs.is_pure_number) {
                    lhs.num /= rhs.num;
                } else {
                    lhs.px /= rhs.num;
                    lhs.pct /= rhs.num;
                }
            }
        }
        return lhs;
    }

    CalcValue parseFactor() {
        skipWs();
        if (pos >= s.size()) return {};
        float sign = 1.0f;
        if (s[pos] == '+' || s[pos] == '-') {
            if (s[pos] == '-') sign = -1.0f;
            ++pos;
            skipWs();
        }
        if (pos < s.size() && s[pos] == '(') {
            ++pos;
            CalcValue inner = parseExpr();
            skipWs();
            if (pos >= s.size() || s[pos] != ')') return {};
            ++pos;
            if (!inner.valid) return {};
            inner.px *= sign;
            inner.pct *= sign;
            inner.num *= sign;
            return inner;
        }
        // Nested calc(...)
        if (pos + 5 <= s.size() && startsWithCI(s.substr(pos, 5), "calc(")) {
            pos += 5;
            CalcValue inner = parseExpr();
            skipWs();
            if (pos >= s.size() || s[pos] != ')') return {};
            ++pos;
            if (!inner.valid) return {};
            inner.px *= sign;
            inner.pct *= sign;
            inner.num *= sign;
            return inner;
        }
        // Parse numeric literal + optional unit
        const size_t start = pos;
        bool has_digit = false;
        while (pos < s.size() && (s[pos] >= '0' && s[pos] <= '9')) { has_digit = true; ++pos; }
        if (pos < s.size() && s[pos] == '.') {
            ++pos;
            while (pos < s.size() && (s[pos] >= '0' && s[pos] <= '9')) { has_digit = true; ++pos; }
        }
        if (!has_digit) return {};
        float val = 0.0f;
        if (!parseFloatExact(s.substr(start, pos - start), &val)) return {};
        val *= sign;

        const size_t ustart = pos;
        if (pos < s.size() && s[pos] == '%') {
            ++pos;
        } else {
            while (pos < s.size() && ((s[pos] >= 'a' && s[pos] <= 'z') || (s[pos] >= 'A' && s[pos] <= 'Z'))) {
                ++pos;
            }
        }
        const std::string_view unit = s.substr(ustart, pos - ustart);
        CalcValue out{};
        out.valid = true;
        if (unit.empty()) {
            out.is_pure_number = true;
            out.num = val;
            out.px = val;
        } else if (unit == "%") {
            out.pct = val;
        } else if (eqIgnoreCase(unit, "px")) {
            out.px = val;
        } else if (eqIgnoreCase(unit, "pt")) {
            out.px = val * (96.0f / 72.0f);
        } else if (eqIgnoreCase(unit, "in")) {
            out.px = val * 96.0f;
        } else if (eqIgnoreCase(unit, "cm")) {
            out.px = val * (96.0f / 2.54f);
        } else if (eqIgnoreCase(unit, "mm")) {
            out.px = val * (96.0f / 25.4f);
        } else if (eqIgnoreCase(unit, "em")) {
            out.px = val * font_size;
        } else if (eqIgnoreCase(unit, "rem")) {
            out.px = val * (ctx ? ctx->root_font_size : 16.0f);
        } else if (eqIgnoreCase(unit, "vw")) {
            out.px = val * 0.01f * (ctx ? ctx->viewport_w : 800.0f);
        } else if (eqIgnoreCase(unit, "vh")) {
            out.px = val * 0.01f * (ctx ? ctx->viewport_h : 600.0f);
        } else if (eqIgnoreCase(unit, "vmin")) {
            const float vw = ctx ? ctx->viewport_w : 800.0f;
            const float vh = ctx ? ctx->viewport_h : 600.0f;
            out.px = val * 0.01f * std::min(vw, vh);
        } else if (eqIgnoreCase(unit, "vmax")) {
            const float vw = ctx ? ctx->viewport_w : 800.0f;
            const float vh = ctx ? ctx->viewport_h : 600.0f;
            out.px = val * 0.01f * std::max(vw, vh);
        } else {
            return {};
        }
        return out;
    }
};

bool tryEvalCalcToLength(std::string_view raw,
                         DongPropertyId prop_id,
                         float font_size,
                         const StyleResolveContext* ctx,
                         CompactLength* out_len) {
    if (!out_len) return false;
    raw = trimSpace(raw);
    if (raw.size() < 7 || !startsWithCI(raw, "calc(") || raw.back() != ')') return false;
    CalcParser p{raw.substr(5, raw.size() - 6), 0, font_size, ctx};
    CalcValue res = p.parseExpr();
    p.skipWs();
    if (!res.valid || p.pos != p.s.size()) return false;
    if (res.is_pure_number) {
        *out_len = CompactLength::px(res.num);
        return true;
    }
    if (std::fabs(res.pct) < 1e-5f) {
        *out_len = CompactLength::px(res.px);
        return true;
    }
    if (std::fabs(res.px) < 1e-5f) {
        *out_len = CompactLength::percent(res.pct);
        return true;
    }
    // Mixed % + px: resolve % against axis basis (parent explicit size or viewport).
    const bool is_vert =
        (prop_id == DONG_PROP_HEIGHT || prop_id == DONG_PROP_MIN_HEIGHT ||
         prop_id == DONG_PROP_MAX_HEIGHT || prop_id == DONG_PROP_TOP ||
         prop_id == DONG_PROP_BOTTOM || prop_id == DONG_PROP_ROW_GAP);
    float basis = 0.0f;
    if (ctx) {
        basis = is_vert ? (ctx->percent_basis_h > 0.0f ? ctx->percent_basis_h : ctx->viewport_h)
                        : (ctx->percent_basis_w > 0.0f ? ctx->percent_basis_w : ctx->viewport_w);
    } else {
        basis = is_vert ? 600.0f : 800.0f;
    }
    *out_len = CompactLength::px((res.pct * 0.01f) * basis + res.px);
    return true;
}

void applyDeclarationInternal(const CSSDeclaration& decl,
                              std::string_view string_arena,
                              AtomTable& atoms,
                              ComputedStyleCore& style,
                              const StyleResolveContext* ctx,
                              int var_depth) {
    const std::string_view raw =
        (decl.value_kind == DeclValueKind::RawString &&
         decl.raw_offset <= string_arena.size() &&
         decl.v.raw_len <= string_arena.size() - decl.raw_offset)
            ? string_arena.substr(decl.raw_offset, decl.v.raw_len)
            : std::string_view{};

    // Resolve CSS custom properties `var(--name[, fallback])` whenever present (even if custom_props is empty!).
    if (decl.value_kind == DeclValueKind::RawString && var_depth < 6 &&
        raw.size() >= 6 &&
        (raw.find("var(") != std::string_view::npos || raw.find("VAR(") != std::string_view::npos)) {
        static const std::unordered_map<std::string, std::string> kEmptyVars;
        const auto& vars = (ctx && ctx->custom_props) ? *ctx->custom_props : kEmptyVars;
        std::string expanded;
        if (substituteCssVars(raw, vars, expanded)) {
            const std::string_view exp_sv = trimSpace(expanded);
            if (!exp_sv.empty()) {
                CSSDeclaration sub{};
                sub.prop_id = decl.prop_id;
                sub.flags = decl.flags;
                std::string tmp_arena;
                if (uint16_t ev = 0; parseEnumValue(decl.prop_id, exp_sv, &ev)) {
                    sub.value_kind = DeclValueKind::Enum;
                    sub.v.enum_val = ev;
                } else if (StyleColor c; isColorProperty(decl.prop_id) && parseColorRgba8(exp_sv, &c)) {
                    sub.value_kind = DeclValueKind::ColorRgba8;
                    sub.v.rgba8 = c.rgba8;
                } else if (CompactLength l; isLengthProperty(decl.prop_id) && parseCompactLength(exp_sv, &l)) {
                    sub.value_kind = DeclValueKind::Length;
                    sub.v.compact_len = l.bits;
                } else if (decl.prop_id == DONG_PROP_OPACITY || decl.prop_id == DONG_PROP_FLEX_GROW ||
                           decl.prop_id == DONG_PROP_FLEX_SHRINK) {
                    float fv = 0.0f;
                    std::string_view rest;
                    if (parseFloatExact(exp_sv, &fv, &rest) && trimSpace(rest).empty()) {
                        sub.value_kind = DeclValueKind::Float;
                        sub.v.f32 = fv;
                    } else {
                        sub.value_kind = DeclValueKind::RawString;
                        sub.raw_offset = 0;
                        sub.v.raw_len = static_cast<uint32_t>(exp_sv.size());
                        tmp_arena.assign(exp_sv);
                    }
                } else if (decl.prop_id == DONG_PROP_Z_INDEX || decl.prop_id == DONG_PROP_ORDER) {
                    int32_t iv = 0;
                    if (parseIntExact(exp_sv, &iv)) {
                        sub.value_kind = DeclValueKind::Int;
                        sub.v.i32 = iv;
                    } else {
                        sub.value_kind = DeclValueKind::RawString;
                        sub.raw_offset = 0;
                        sub.v.raw_len = static_cast<uint32_t>(exp_sv.size());
                        tmp_arena.assign(exp_sv);
                    }
                } else {
                    sub.value_kind = DeclValueKind::RawString;
                    sub.raw_offset = 0;
                    sub.v.raw_len = static_cast<uint32_t>(exp_sv.size());
                    tmp_arena.assign(exp_sv);
                }
                applyDeclarationInternal(sub, tmp_arena, atoms, style, ctx, var_depth + 1);
                return;
            }
        }
    }

    // Evaluate CSS calc(...) expressions for any length property.
    if (decl.value_kind == DeclValueKind::RawString && isLengthProperty(decl.prop_id) &&
        raw.size() >= 7 && startsWithCI(trimSpace(raw), "calc(")) {
        CompactLength cl{};
        const float fs = (decl.prop_id == DONG_PROP_FONT_SIZE && ctx) ? ctx->parent_font_size : style.font_size;
        if (tryEvalCalcToLength(raw, decl.prop_id, fs, ctx, &cl)) {
            CSSDeclaration sub{};
            sub.prop_id = decl.prop_id;
            sub.flags = decl.flags;
            sub.value_kind = DeclValueKind::Length;
            sub.v.compact_len = cl.bits;
            applyDeclarationInternal(sub, {}, atoms, style, ctx, var_depth + 1);
            return;
        }
    }

    const CompactLength len{decl.value_kind == DeclValueKind::Length ? decl.v.compact_len : 0u};
    const StyleColor col{decl.value_kind == DeclValueKind::ColorRgba8 ? decl.v.rgba8 : 0u};

    auto applyRadiusCorner = [&](int corner, CompactLength l) {
        if (l.isPercent()) {
            style.setBorderRadiusPercent(corner, l.value());
        } else if (l.isPx() || l.unit() == LengthUnit::Em || l.unit() == LengthUnit::Rem ||
                   l.unit() == LengthUnit::Vw || l.unit() == LengthUnit::Vh ||
                   l.unit() == LengthUnit::Vmin || l.unit() == LengthUnit::Vmax) {
            style.setBorderRadiusPx(corner, std::max(0.0f, resolveLengthPxCtx(l, style.font_size, ctx)));
        }
    };

    auto applyBorderSideShorthand = [&](int single_side, std::string_view sv) {
        std::vector<std::string_view> parts;
        splitWhitespace(sv, parts);
        if (parts.empty()) return;

        bool has_w = false, has_st = false, has_col = false;
        float w_px = 0.0f;
        uint8_t bstyle = DONG_BORDER_STYLE_NONE;
        StyleColor bcol = style.color;

        for (std::string_view p : parts) {
            uint8_t st = 0;
            float wp = 0.0f;
            StyleColor c{};
            if (!has_st && parseBorderStyleKeyword(p, &st)) {
                bstyle = st;
                has_st = true;
            } else if (!has_w && parseBorderWidthToken(p, style.font_size, ctx, &wp)) {
                w_px = wp;
                has_w = true;
            } else if (!has_col && parseColorRgba8(p, &c)) {
                bcol = c;
                has_col = true;
            } else if (!has_col && eqIgnoreCase(p, "currentcolor")) {
                bcol = style.color;
                has_col = true;
            }
        }

        if (!has_w && has_st && bstyle != DONG_BORDER_STYLE_NONE && bstyle != DONG_BORDER_STYLE_HIDDEN) {
            w_px = 3.0f; // CSS medium default
        }
        if (has_w && w_px == 0.0f && !has_st) {
            bstyle = DONG_BORDER_STYLE_NONE;
        }

        if (single_side < 0) {
            for (int s = 0; s < 4; ++s) {
                style.setBorderWidthPx(s, w_px);
                style.setBorderStyle(s, bstyle);
            }
            if (has_col) {
                style.border_color = bcol;
                if (!style.hasDefaultRare()) {
                    style.rareMut().has_border_side_color = 0;
                }
            }
        } else {
            style.setBorderWidthPx(single_side, w_px);
            style.setBorderStyle(single_side, bstyle);
            if (has_col) {
                StyleRareData& r = style.rareMut();
                r.border_side_color[single_side] = bcol;
                r.has_border_side_color |= static_cast<uint8_t>(1u << single_side);
            }
        }
    };

    switch (decl.prop_id) {
    case DONG_PROP_DISPLAY:
        if (decl.value_kind == DeclValueKind::Enum) style.display = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_POSITION:
        if (decl.value_kind == DeclValueKind::Enum) style.position = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BOX_SIZING:
        if (decl.value_kind == DeclValueKind::Enum) style.box_sizing = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) style.width = len;
        break;
    case DONG_PROP_HEIGHT:
        if (decl.value_kind == DeclValueKind::Length) style.height = len;
        break;
    case DONG_PROP_MIN_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) style.rareMut().min_width = len;
        break;
    case DONG_PROP_MAX_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) style.rareMut().max_width = len;
        break;
    case DONG_PROP_MIN_HEIGHT:
        if (decl.value_kind == DeclValueKind::Length) style.rareMut().min_height = len;
        break;
    case DONG_PROP_MAX_HEIGHT:
        if (decl.value_kind == DeclValueKind::Length) style.rareMut().max_height = len;
        break;
    case DONG_PROP_MARGIN_TOP:
    case DONG_PROP_MARGIN_BLOCK_START:
        if (decl.value_kind == DeclValueKind::Length) style.margin[0] = len;
        break;
    case DONG_PROP_MARGIN_RIGHT:
    case DONG_PROP_MARGIN_INLINE_END:
        if (decl.value_kind == DeclValueKind::Length) style.margin[1] = len;
        break;
    case DONG_PROP_MARGIN_BOTTOM:
    case DONG_PROP_MARGIN_BLOCK_END:
        if (decl.value_kind == DeclValueKind::Length) style.margin[2] = len;
        break;
    case DONG_PROP_MARGIN_LEFT:
    case DONG_PROP_MARGIN_INLINE_START:
        if (decl.value_kind == DeclValueKind::Length) style.margin[3] = len;
        break;
    case DONG_PROP_PADDING_TOP:
    case DONG_PROP_PADDING_BLOCK_START:
        if (decl.value_kind == DeclValueKind::Length) style.padding[0] = len;
        break;
    case DONG_PROP_PADDING_RIGHT:
    case DONG_PROP_PADDING_INLINE_END:
        if (decl.value_kind == DeclValueKind::Length) style.padding[1] = len;
        break;
    case DONG_PROP_PADDING_BOTTOM:
    case DONG_PROP_PADDING_BLOCK_END:
        if (decl.value_kind == DeclValueKind::Length) style.padding[2] = len;
        break;
    case DONG_PROP_PADDING_LEFT:
    case DONG_PROP_PADDING_INLINE_START:
        if (decl.value_kind == DeclValueKind::Length) style.padding[3] = len;
        break;
    case DONG_PROP_MARGIN:
    case DONG_PROP_PADDING: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        if (parts.empty()) break;
        CompactLength v[4]{};
        bool ok = true;
        for (size_t i = 0; i < std::min<size_t>(parts.size(), 4); ++i) {
            if (!parseCompactLength(parts[i], &v[i])) { ok = false; break; }
        }
        if (!ok) break;
        CompactLength* dst = (decl.prop_id == DONG_PROP_MARGIN) ? style.margin : style.padding;
        if (parts.size() == 1) { dst[0] = dst[1] = dst[2] = dst[3] = v[0]; }
        else if (parts.size() == 2) { dst[0] = dst[2] = v[0]; dst[1] = dst[3] = v[1]; }
        else if (parts.size() == 3) { dst[0] = v[0]; dst[1] = dst[3] = v[1]; dst[2] = v[2]; }
        else { dst[0] = v[0]; dst[1] = v[1]; dst[2] = v[2]; dst[3] = v[3]; }
        break;
    }
    case DONG_PROP_MARGIN_INLINE:
    case DONG_PROP_PADDING_INLINE: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        if (parts.empty()) break;
        CompactLength v0{}, v1{};
        if (!parseCompactLength(parts[0], &v0)) break;
        v1 = (parts.size() >= 2 && parseCompactLength(parts[1], &v1)) ? v1 : v0;
        CompactLength* dst = (decl.prop_id == DONG_PROP_MARGIN_INLINE) ? style.margin : style.padding;
        dst[3] = v0;
        dst[1] = v1;
        break;
    }
    case DONG_PROP_MARGIN_BLOCK:
    case DONG_PROP_PADDING_BLOCK: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        if (parts.empty()) break;
        CompactLength v0{}, v1{};
        if (!parseCompactLength(parts[0], &v0)) break;
        v1 = (parts.size() >= 2 && parseCompactLength(parts[1], &v1)) ? v1 : v0;
        CompactLength* dst = (decl.prop_id == DONG_PROP_MARGIN_BLOCK) ? style.margin : style.padding;
        dst[0] = v0;
        dst[2] = v1;
        break;
    }
    case DONG_PROP_TOP: if (decl.value_kind == DeclValueKind::Length) style.rareMut().inset[0] = len; break;
    case DONG_PROP_RIGHT: if (decl.value_kind == DeclValueKind::Length) style.rareMut().inset[1] = len; break;
    case DONG_PROP_BOTTOM: if (decl.value_kind == DeclValueKind::Length) style.rareMut().inset[2] = len; break;
    case DONG_PROP_LEFT: if (decl.value_kind == DeclValueKind::Length) style.rareMut().inset[3] = len; break;
    case DONG_PROP_INSET:
        if (decl.value_kind == DeclValueKind::Length) {
            StyleRareData& r = style.rareMut();
            r.inset[0] = r.inset[1] = r.inset[2] = r.inset[3] = len;
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            splitWhitespace(raw, parts);
            if (!parts.empty()) {
                CompactLength v[4]{};
                bool ok = true;
                for (size_t i = 0; i < std::min<size_t>(parts.size(), 4); ++i) {
                    if (!parseCompactLength(parts[i], &v[i])) { ok = false; break; }
                }
                if (ok) {
                    StyleRareData& r = style.rareMut();
                    if (parts.size() == 1) { r.inset[0] = r.inset[1] = r.inset[2] = r.inset[3] = v[0]; }
                    else if (parts.size() == 2) { r.inset[0] = r.inset[2] = v[0]; r.inset[1] = r.inset[3] = v[1]; }
                    else if (parts.size() == 3) { r.inset[0] = v[0]; r.inset[1] = r.inset[3] = v[1]; r.inset[2] = v[2]; }
                    else { r.inset[0] = v[0]; r.inset[1] = v[1]; r.inset[2] = v[2]; r.inset[3] = v[3]; }
                }
            }
        }
        break;
    case DONG_PROP_Z_INDEX:
        if (decl.value_kind == DeclValueKind::Int) style.z_index = decl.v.i32;
        else if (eqIgnoreCase(raw, "auto")) style.z_index = ComputedStyleCore::kZIndexAuto;
        break;
    case DONG_PROP_ORDER:
        if (decl.value_kind == DeclValueKind::Int) style.rareMut().order = decl.v.i32;
        break;
    case DONG_PROP_ASPECT_RATIO:
        if (decl.value_kind == DeclValueKind::Float) style.rareMut().aspect_ratio = decl.v.f32;
        break;
    case DONG_PROP_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) style.color = col;
        break;
    case DONG_PROP_BACKGROUND_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) style.background_color = col;
        else if (eqIgnoreCase(raw, "currentcolor")) style.background_color = style.color;
        break;
    case DONG_PROP_BACKGROUND: {
        if (raw.empty()) break;
        const std::string_view t = trimSpace(raw);
        if (eqIgnoreCase(t, "none") || eqIgnoreCase(t, "transparent")) {
            style.background_color = StyleColor::transparent();
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                r.background_image = DONG_ATOM_INVALID;
                r.gradient_kind = GradientKind::None;
                r.gradient_stops.clear();
                r.extra_bg_gradients.clear();
            }
            break;
        }
        // Fast-path: pure solid color without allocating RareData!
        StyleColor solid_col{};
        if (parseColorRgba8(t, &solid_col)) {
            style.background_color = solid_col;
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                r.background_image = DONG_ATOM_INVALID;
                r.gradient_kind = GradientKind::None;
                r.gradient_stops.clear();
                r.extra_bg_gradients.clear();
            }
            break;
        }
        // Shorthand: may contain multi-layer gradients, url(), color, repeat, size/position.
        style.background_color = StyleColor::transparent();
        bool found_grad = false;
        bool found_url = false;
        if (!style.hasDefaultRare()) {
            style.rareMut().extra_bg_gradients.clear();
        }
        std::vector<std::string_view> layers;
        splitTopLevelComma(t, layers);
        for (std::string_view layer : layers) {
            std::vector<std::string_view> toks;
            splitWhitespace(layer, toks);
            for (std::string_view tok : toks) {
                if (startsWithCI(tok, "linear-gradient(") ||
                    startsWithCI(tok, "repeating-linear-gradient(") ||
                    startsWithCI(tok, "radial-gradient(") ||
                    startsWithCI(tok, "repeating-radial-gradient(") ||
                    startsWithCI(tok, "conic-gradient(") ||
                    startsWithCI(tok, "repeating-conic-gradient(")) {
                    GradientKind gk = GradientKind::None;
                    uint8_t grep = 0;
                    float gang = 180.0f, gcx = 0.5f, gcy = 0.5f, grx = 0.5f, gry = 0.5f;
                    std::vector<GradientStopRecord> gstops;
                    if (parseSingleGradientFunction(tok, gk, grep, gang, gcx, gcy, grx, gry, gstops)) {
                        StyleRareData& r = style.rareMut();
                        if (!found_grad) {
                            r.gradient_kind = gk;
                            r.gradient_repeating = grep;
                            r.gradient_angle_deg = gang;
                            r.gradient_cx = gcx;
                            r.gradient_cy = gcy;
                            r.gradient_rx = grx;
                            r.gradient_ry = gry;
                            r.gradient_stops = std::move(gstops);
                            if (!found_url) r.background_image = DONG_ATOM_INVALID;
                            found_grad = true;
                        } else {
                            BgGradientLayerV2 extra{};
                            extra.stops = std::move(gstops);
                            extra.kind = gk;
                            extra.repeating = grep;
                            extra.angle_deg = gang;
                            extra.cx = gcx;
                            extra.cy = gcy;
                            extra.rx = grx;
                            extra.ry = gry;
                            r.extra_bg_gradients.push_back(std::move(extra));
                        }
                    }
                } else if (!found_url && startsWithCI(tok, "url(")) {
                    StyleRareData& r = style.rareMut();
                    r.background_image = atoms.intern(tok);
                    if (!found_grad) {
                        r.gradient_kind = GradientKind::None;
                        r.gradient_stops.clear();
                    }
                    found_url = true;
                } else if (StyleColor c{}; parseColorRgba8(tok, &c)) {
                    style.background_color = c;
                } else if (uint16_t ev = 0; parseEnumValue(DONG_PROP_BACKGROUND_REPEAT, tok, &ev)) {
                    style.rareMut().background_repeat = static_cast<uint8_t>(ev);
                } else if (eqIgnoreCase(tok, "cover") || eqIgnoreCase(tok, "contain")) {
                    style.rareMut().background_size = atoms.internAsciiLower(tok);
                } else if (const size_t sl = tok.find('/'); sl != std::string_view::npos && sl + 1 < tok.size()) {
                    const std::string_view sz = trimSpace(tok.substr(sl + 1));
                    if (!sz.empty()) style.rareMut().background_size = atoms.intern(sz);
                }
            }
        }
        if (!found_grad && !found_url && !style.hasDefaultRare()) {
            StyleRareData& r = style.rareMut();
            r.background_image = DONG_ATOM_INVALID;
            r.gradient_kind = GradientKind::None;
            r.gradient_stops.clear();
            r.extra_bg_gradients.clear();
        }
        break;
    }
    case DONG_PROP_BACKGROUND_IMAGE: {
        if (raw.empty()) break;
        const std::string_view t = trimSpace(raw);
        if (eqIgnoreCase(t, "none")) {
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                r.background_image = DONG_ATOM_INVALID;
                r.gradient_kind = GradientKind::None;
                r.gradient_stops.clear();
                r.extra_bg_gradients.clear();
            }
        } else {
            std::vector<std::string_view> layers;
            splitTopLevelComma(t, layers);
            StyleRareData& r = style.rareMut();
            r.background_image = DONG_ATOM_INVALID;
            r.gradient_kind = GradientKind::None;
            r.gradient_stops.clear();
            r.extra_bg_gradients.clear();
            bool has_primary_grad = false;
            for (std::string_view layer : layers) {
                layer = trimSpace(layer);
                if (layer.empty() || eqIgnoreCase(layer, "none")) continue;
                GradientKind gk = GradientKind::None;
                uint8_t grep = 0;
                float gang = 180.0f, gcx = 0.5f, gcy = 0.5f, grx = 0.5f, gry = 0.5f;
                std::vector<GradientStopRecord> gstops;
                if (parseSingleGradientFunction(layer, gk, grep, gang, gcx, gcy, grx, gry, gstops)) {
                    if (!has_primary_grad) {
                        r.gradient_kind = gk;
                        r.gradient_repeating = grep;
                        r.gradient_angle_deg = gang;
                        r.gradient_cx = gcx;
                        r.gradient_cy = gcy;
                        r.gradient_rx = grx;
                        r.gradient_ry = gry;
                        r.gradient_stops = std::move(gstops);
                        has_primary_grad = true;
                    } else {
                        BgGradientLayerV2 extra{};
                        extra.stops = std::move(gstops);
                        extra.kind = gk;
                        extra.repeating = grep;
                        extra.angle_deg = gang;
                        extra.cx = gcx;
                        extra.cy = gcy;
                        extra.rx = grx;
                        extra.ry = gry;
                        r.extra_bg_gradients.push_back(std::move(extra));
                    }
                } else if (r.background_image == DONG_ATOM_INVALID && startsWithCI(layer, "url(")) {
                    r.background_image = atoms.intern(layer);
                } else if (r.background_image == DONG_ATOM_INVALID && !has_primary_grad) {
                    r.background_image = atoms.intern(layer);
                }
            }
        }
        break;
    }
    case DONG_PROP_BACKGROUND_SIZE:
        if (!raw.empty()) style.rareMut().background_size = atoms.intern(trimSpace(raw));
        break;
    case DONG_PROP_BACKGROUND_REPEAT:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().background_repeat = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BACKGROUND_ATTACHMENT:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().background_attachment = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BACKGROUND_CLIP:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().background_clip = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BACKGROUND_ORIGIN:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().background_origin = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BACKGROUND_POSITION: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        if (!parts.empty()) {
            float px = 0.5f, py = 0.5f;
            if (parsePosKeywordOrPct(parts[0], false, &px)) {
                style.rareMut().background_pos_x = px * 100.0f;
            }
            if (parts.size() >= 2 && parsePosKeywordOrPct(parts[1], true, &py)) {
                style.rareMut().background_pos_y = py * 100.0f;
            } else if (parts.size() == 1 && parsePosKeywordOrPct(parts[0], true, &py)) {
                style.rareMut().background_pos_y = py * 100.0f;
            }
        }
        break;
    }
    case DONG_PROP_OBJECT_FIT:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().object_fit = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_IMAGE_RENDERING:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().image_rendering = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_BOX_SHADOW: {
        const std::string_view t = trimSpace(raw);
        if (t.empty()) break;
        if (eqIgnoreCase(t, "none")) {
            if (!style.hasDefaultRare()) style.rareMut().box_shadows.clear();
            break;
        }
        std::vector<std::string_view> parts;
        splitTopLevelComma(t, parts);
        std::vector<ShadowRecord> parsed;
        parsed.reserve(parts.size());
        const StyleColor fallback = style.color.isTransparent() ? StyleColor::black() : style.color;
        for (std::string_view p : parts) {
            ShadowRecord sr{};
            if (parseShadowSingle(p, fallback, style.font_size, ctx, &sr)) {
                parsed.push_back(sr);
            }
        }
        if (!parsed.empty()) {
            style.rareMut().box_shadows = std::move(parsed);
        }
        break;
    }
    case DONG_PROP_TEXT_SHADOW: {
        const std::string_view t = trimSpace(raw);
        if (t.empty()) break;
        if (eqIgnoreCase(t, "none")) {
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                r.text_shadow = ShadowRecord{};
                r.text_shadows.clear();
            }
            break;
        }
        std::vector<std::string_view> parts;
        splitTopLevelComma(t, parts);
        std::vector<ShadowRecord> parsed;
        parsed.reserve(parts.size());
        const StyleColor fallback = style.color.isTransparent() ? StyleColor::black() : style.color;
        for (std::string_view p : parts) {
            ShadowRecord sr{};
            if (parseShadowSingle(p, fallback, style.font_size, ctx, &sr)) {
                parsed.push_back(sr);
            }
        }
        if (!parsed.empty()) {
            StyleRareData& r = style.rareMut();
            r.text_shadow = parsed.front();
            r.text_shadows = std::move(parsed);
        }
        break;
    }
    case DONG_PROP_TRANSFORM:
        if (!raw.empty()) {
            const std::string_view t = trimSpace(raw);
            if (eqIgnoreCase(t, "none")) {
                if (!style.hasDefaultRare()) {
                    parseTransformValue(t, style.font_size, ctx, style.rareMut());
                }
            } else {
                parseTransformValue(t, style.font_size, ctx, style.rareMut());
            }
        }
        break;
    case DONG_PROP_TRANSFORM_ORIGIN: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        if (!parts.empty()) {
            StyleRareData& r = style.rareMut();
            auto parseOriginAxis = [&](std::string_view tok, bool is_y, float& out_val, uint8_t& out_pct) -> bool {
                if (eqIgnoreCase(tok, "center")) { out_val = 50.0f; out_pct = 1; return true; }
                if (!is_y && eqIgnoreCase(tok, "left")) { out_val = 0.0f; out_pct = 1; return true; }
                if (!is_y && eqIgnoreCase(tok, "right")) { out_val = 100.0f; out_pct = 1; return true; }
                if (is_y && eqIgnoreCase(tok, "top")) { out_val = 0.0f; out_pct = 1; return true; }
                if (is_y && eqIgnoreCase(tok, "bottom")) { out_val = 100.0f; out_pct = 1; return true; }
                CompactLength cl{};
                if (parseCompactLength(tok, &cl)) {
                    if (cl.isPercent()) {
                        out_val = cl.value();
                        out_pct = 1;
                    } else {
                        out_val = resolveLengthPxCtx(cl, style.font_size, ctx);
                        out_pct = 0;
                    }
                    return true;
                }
                return false;
            };
            if (parts.size() == 1) {
                if (eqIgnoreCase(parts[0], "top") || eqIgnoreCase(parts[0], "bottom")) {
                    r.transform_origin_x = 50.0f;
                    r.transform_origin_x_pct = 1;
                    (void)parseOriginAxis(parts[0], true, r.transform_origin_y, r.transform_origin_y_pct);
                } else {
                    (void)parseOriginAxis(parts[0], false, r.transform_origin_x, r.transform_origin_x_pct);
                    r.transform_origin_y = 50.0f;
                    r.transform_origin_y_pct = 1;
                }
            } else {
                (void)parseOriginAxis(parts[0], false, r.transform_origin_x, r.transform_origin_x_pct);
                (void)parseOriginAxis(parts[1], true, r.transform_origin_y, r.transform_origin_y_pct);
            }
        }
        break;
    }
    case DONG_PROP_MASK_IMAGE:
    case DONG_PROP_WEBKIT_MASK_IMAGE:
        if (!raw.empty()) style.rareMut().mask_image = atoms.intern(raw);
        break;
    case DONG_PROP_CONTENT:
        if (!raw.empty()) style.rareMut().content_atom = atoms.intern(raw);
        break;
    case DONG_PROP_BORDER:
        if (!raw.empty()) applyBorderSideShorthand(-1, raw);
        break;
    case DONG_PROP_BORDER_TOP:
        if (!raw.empty()) applyBorderSideShorthand(0, raw);
        break;
    case DONG_PROP_BORDER_RIGHT:
        if (!raw.empty()) applyBorderSideShorthand(1, raw);
        break;
    case DONG_PROP_BORDER_BOTTOM:
        if (!raw.empty()) applyBorderSideShorthand(2, raw);
        break;
    case DONG_PROP_BORDER_LEFT:
        if (!raw.empty()) applyBorderSideShorthand(3, raw);
        break;
    case DONG_PROP_BORDER_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) {
            style.border_color = col;
            if (!style.hasDefaultRare()) style.rareMut().has_border_side_color = 0;
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            splitWhitespace(raw, parts);
            StyleColor v[4]{};
            bool ok = !parts.empty();
            for (size_t i = 0; i < std::min<size_t>(parts.size(), 4) && ok; ++i) {
                if (!parseColorRgba8(parts[i], &v[i])) ok = false;
            }
            if (ok) {
                if (parts.size() == 1) {
                    style.border_color = v[0];
                    if (!style.hasDefaultRare()) style.rareMut().has_border_side_color = 0;
                } else {
                    StyleRareData& r = style.rareMut();
                    if (parts.size() == 2) {
                        r.border_side_color[0] = r.border_side_color[2] = v[0];
                        r.border_side_color[1] = r.border_side_color[3] = v[1];
                    } else if (parts.size() == 3) {
                        r.border_side_color[0] = v[0];
                        r.border_side_color[1] = r.border_side_color[3] = v[1];
                        r.border_side_color[2] = v[2];
                    } else {
                        for (int s = 0; s < 4; ++s) r.border_side_color[s] = v[s];
                    }
                    r.has_border_side_color = 0x0Fu;
                }
            }
        }
        break;
    case DONG_PROP_BORDER_TOP_COLOR:
    case DONG_PROP_BORDER_RIGHT_COLOR:
    case DONG_PROP_BORDER_BOTTOM_COLOR:
    case DONG_PROP_BORDER_LEFT_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) {
            const int side = decl.prop_id - DONG_PROP_BORDER_TOP_COLOR;
            StyleRareData& r = style.rareMut();
            r.border_side_color[side] = col;
            r.has_border_side_color |= static_cast<uint8_t>(1u << side);
        }
        break;
    case DONG_PROP_BORDER_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) {
            const float wp = std::max(0.0f, resolveLengthPxCtx(len, style.font_size, ctx));
            for (int s = 0; s < 4; ++s) style.setBorderWidthPx(s, wp);
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            splitWhitespace(raw, parts);
            float v[4]{};
            bool ok = !parts.empty();
            for (size_t i = 0; i < std::min<size_t>(parts.size(), 4) && ok; ++i) {
                if (!parseBorderWidthToken(parts[i], style.font_size, ctx, &v[i])) ok = false;
            }
            if (ok) {
                if (parts.size() == 1) { for (int s = 0; s < 4; ++s) style.setBorderWidthPx(s, v[0]); }
                else if (parts.size() == 2) {
                    style.setBorderWidthPx(0, v[0]); style.setBorderWidthPx(2, v[0]);
                    style.setBorderWidthPx(1, v[1]); style.setBorderWidthPx(3, v[1]);
                } else if (parts.size() == 3) {
                    style.setBorderWidthPx(0, v[0]);
                    style.setBorderWidthPx(1, v[1]); style.setBorderWidthPx(3, v[1]);
                    style.setBorderWidthPx(2, v[2]);
                } else {
                    for (int s = 0; s < 4; ++s) style.setBorderWidthPx(s, v[s]);
                }
            }
        }
        break;
    case DONG_PROP_BORDER_TOP_WIDTH:
    case DONG_PROP_BORDER_RIGHT_WIDTH:
    case DONG_PROP_BORDER_BOTTOM_WIDTH:
    case DONG_PROP_BORDER_LEFT_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) {
            style.setBorderWidthPx(decl.prop_id - DONG_PROP_BORDER_TOP_WIDTH,
                                   std::max(0.0f, resolveLengthPxCtx(len, style.font_size, ctx)));
        } else if (!raw.empty()) {
            float wp = 0.0f;
            if (parseBorderWidthToken(raw, style.font_size, ctx, &wp)) {
                style.setBorderWidthPx(decl.prop_id - DONG_PROP_BORDER_TOP_WIDTH, wp);
            }
        }
        break;
    case DONG_PROP_BORDER_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) {
            for (int c = 0; c < 4; ++c) applyRadiusCorner(c, len);
        } else if (!raw.empty()) {
            std::string_view horiz = raw;
            if (const size_t sl = horiz.find('/'); sl != std::string_view::npos) {
                horiz = horiz.substr(0, sl);
            }
            std::vector<std::string_view> parts;
            splitWhitespace(horiz, parts);
            CompactLength v[4]{};
            bool ok = !parts.empty();
            for (size_t i = 0; i < std::min<size_t>(parts.size(), 4) && ok; ++i) {
                if (!parseCompactLength(parts[i], &v[i])) ok = false;
            }
            if (ok) {
                if (parts.size() == 1) {
                    for (int c = 0; c < 4; ++c) applyRadiusCorner(c, v[0]);
                } else if (parts.size() == 2) {
                    applyRadiusCorner(0, v[0]); applyRadiusCorner(2, v[0]);
                    applyRadiusCorner(1, v[1]); applyRadiusCorner(3, v[1]);
                } else if (parts.size() == 3) {
                    applyRadiusCorner(0, v[0]);
                    applyRadiusCorner(1, v[1]); applyRadiusCorner(3, v[1]);
                    applyRadiusCorner(2, v[2]);
                } else {
                    for (int c = 0; c < 4; ++c) applyRadiusCorner(c, v[c]);
                }
            }
        }
        break;
    case DONG_PROP_BORDER_TOP_LEFT_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) applyRadiusCorner(0, len);
        break;
    case DONG_PROP_BORDER_TOP_RIGHT_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) applyRadiusCorner(1, len);
        break;
    case DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) applyRadiusCorner(2, len);
        break;
    case DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS:
        if (decl.value_kind == DeclValueKind::Length) applyRadiusCorner(3, len);
        break;
    case DONG_PROP_BORDER_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) {
            for (int s = 0; s < 4; ++s) style.setBorderStyle(s, static_cast<uint8_t>(decl.v.enum_val));
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            splitWhitespace(raw, parts);
            uint8_t v[4]{};
            bool ok = !parts.empty();
            for (size_t i = 0; i < std::min<size_t>(parts.size(), 4) && ok; ++i) {
                if (!parseBorderStyleKeyword(parts[i], &v[i])) ok = false;
            }
            if (ok) {
                if (parts.size() == 1) { for (int s = 0; s < 4; ++s) style.setBorderStyle(s, v[0]); }
                else if (parts.size() == 2) {
                    style.setBorderStyle(0, v[0]); style.setBorderStyle(2, v[0]);
                    style.setBorderStyle(1, v[1]); style.setBorderStyle(3, v[1]);
                } else if (parts.size() == 3) {
                    style.setBorderStyle(0, v[0]);
                    style.setBorderStyle(1, v[1]); style.setBorderStyle(3, v[1]);
                    style.setBorderStyle(2, v[2]);
                } else {
                    for (int s = 0; s < 4; ++s) style.setBorderStyle(s, v[s]);
                }
            }
        }
        break;
    case DONG_PROP_BORDER_TOP_STYLE:
    case DONG_PROP_BORDER_RIGHT_STYLE:
    case DONG_PROP_BORDER_BOTTOM_STYLE:
    case DONG_PROP_BORDER_LEFT_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.setBorderStyle(decl.prop_id - DONG_PROP_BORDER_TOP_STYLE,
                                 static_cast<uint8_t>(decl.v.enum_val));
        }
        break;
    case DONG_PROP_OPACITY:
        if (decl.value_kind == DeclValueKind::Float) style.setOpacityFloat(decl.v.f32);
        break;
    case DONG_PROP_FLEX_DIRECTION:
        if (decl.value_kind == DeclValueKind::Enum) style.flex_direction = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FLEX_WRAP:
        if (decl.value_kind == DeclValueKind::Enum) style.flex_wrap = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FLEX_FLOW: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        for (std::string_view p : parts) {
            uint16_t ev = 0;
            if (parseEnumValue(DONG_PROP_FLEX_DIRECTION, p, &ev)) {
                style.flex_direction = static_cast<uint8_t>(ev);
            } else if (parseEnumValue(DONG_PROP_FLEX_WRAP, p, &ev)) {
                style.flex_wrap = static_cast<uint8_t>(ev);
            }
        }
        break;
    }
    case DONG_PROP_FLEX: {
        const std::string_view t = trimSpace(raw);
        if (t.empty()) break;
        if (eqIgnoreCase(t, "none")) {
            style.flex_grow = 0.0f;
            style.flex_shrink = 0.0f;
            style.flex_basis = CompactLength::autoLen();
            break;
        }
        if (eqIgnoreCase(t, "auto")) {
            style.flex_grow = 1.0f;
            style.flex_shrink = 1.0f;
            style.flex_basis = CompactLength::autoLen();
            break;
        }
        if (eqIgnoreCase(t, "initial")) {
            style.flex_grow = 0.0f;
            style.flex_shrink = 1.0f;
            style.flex_basis = CompactLength::autoLen();
            break;
        }
        std::vector<std::string_view> parts;
        splitWhitespace(t, parts);
        auto isPureNumber = [](std::string_view sv, float* out_f) -> bool {
            std::string_view rest;
            return parseFloatExact(sv, out_f, &rest) && trimSpace(rest).empty();
        };
        if (parts.size() == 1) {
            float g = 0.0f;
            CompactLength b{};
            if (isPureNumber(parts[0], &g)) {
                style.flex_grow = std::max(0.0f, g);
                style.flex_shrink = 1.0f;
                style.flex_basis = CompactLength::px(0.0f);
            } else if (parseCompactLength(parts[0], &b)) {
                style.flex_grow = 1.0f;
                style.flex_shrink = 1.0f;
                style.flex_basis = b;
            }
        } else if (parts.size() == 2) {
            float g = 0.0f, sh = 1.0f;
            CompactLength b{};
            if (isPureNumber(parts[0], &g)) {
                style.flex_grow = std::max(0.0f, g);
                if (isPureNumber(parts[1], &sh)) {
                    style.flex_shrink = std::max(0.0f, sh);
                    style.flex_basis = CompactLength::px(0.0f);
                } else if (parseCompactLength(parts[1], &b)) {
                    style.flex_shrink = 1.0f;
                    style.flex_basis = b;
                }
            }
        } else if (parts.size() >= 3) {
            float g = 0.0f, sh = 1.0f;
            CompactLength b{};
            if (isPureNumber(parts[0], &g) && isPureNumber(parts[1], &sh) &&
                parseCompactLength(parts[2], &b)) {
                style.flex_grow = std::max(0.0f, g);
                style.flex_shrink = std::max(0.0f, sh);
                style.flex_basis = b;
            }
        }
        break;
    }
    case DONG_PROP_JUSTIFY_CONTENT:
        if (decl.value_kind == DeclValueKind::Enum) style.justify_content = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_ALIGN_ITEMS:
        if (decl.value_kind == DeclValueKind::Enum) style.align_items = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_ALIGN_CONTENT:
        if (decl.value_kind == DeclValueKind::Enum) style.align_content = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_ALIGN_SELF:
        if (decl.value_kind == DeclValueKind::Enum) style.align_self = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_PLACE_ITEMS: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        if (!parts.empty()) {
            uint16_t ev = 0;
            if (parseEnumValue(DONG_PROP_ALIGN_ITEMS, parts[0], &ev)) {
                style.align_items = static_cast<uint8_t>(ev);
            }
        }
        break;
    }
    case DONG_PROP_PLACE_CONTENT: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        if (!parts.empty()) {
            uint16_t ev = 0;
            if (parseEnumValue(DONG_PROP_ALIGN_CONTENT, parts[0], &ev)) {
                style.align_content = static_cast<uint8_t>(ev);
            }
            const std::string_view jtok = (parts.size() >= 2) ? parts[1] : parts[0];
            if (parseEnumValue(DONG_PROP_JUSTIFY_CONTENT, jtok, &ev)) {
                style.justify_content = static_cast<uint8_t>(ev);
            }
        }
        break;
    }
    case DONG_PROP_FLEX_GROW:
        if (decl.value_kind == DeclValueKind::Float) style.flex_grow = decl.v.f32;
        break;
    case DONG_PROP_FLEX_SHRINK:
        if (decl.value_kind == DeclValueKind::Float) style.flex_shrink = decl.v.f32;
        break;
    case DONG_PROP_FLEX_BASIS:
        if (decl.value_kind == DeclValueKind::Length) style.flex_basis = len;
        break;
    case DONG_PROP_GAP:
    case DONG_PROP_GRID_GAP:
        if (decl.value_kind == DeclValueKind::Length) {
            style.row_gap = len;
            style.column_gap = len;
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            splitWhitespace(raw, parts);
            CompactLength r_gap{}, c_gap{};
            if (!parts.empty() && parseCompactLength(parts[0], &r_gap)) {
                c_gap = (parts.size() >= 2 && parseCompactLength(parts[1], &c_gap)) ? c_gap : r_gap;
                style.row_gap = r_gap;
                style.column_gap = c_gap;
            }
        }
        break;
    case DONG_PROP_ROW_GAP:
        if (decl.value_kind == DeclValueKind::Length) style.row_gap = len;
        break;
    case DONG_PROP_COLUMN_GAP:
        if (decl.value_kind == DeclValueKind::Length) style.column_gap = len;
        break;
    case DONG_PROP_OVERFLOW:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.overflow_x = style.overflow_y = static_cast<uint8_t>(decl.v.enum_val);
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            splitWhitespace(raw, parts);
            uint16_t evx = 0, evy = 0;
            if (parts.size() >= 2 &&
                parseEnumValue(DONG_PROP_OVERFLOW_X, parts[0], &evx) &&
                parseEnumValue(DONG_PROP_OVERFLOW_Y, parts[1], &evy)) {
                style.overflow_x = static_cast<uint8_t>(evx);
                style.overflow_y = static_cast<uint8_t>(evy);
            }
        }
        break;
    case DONG_PROP_OVERFLOW_X:
        if (decl.value_kind == DeclValueKind::Enum) style.overflow_x = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_OVERFLOW_Y:
        if (decl.value_kind == DeclValueKind::Enum) style.overflow_y = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_VISIBILITY:
        if (decl.value_kind == DeclValueKind::Enum) style.visibility = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_POINTER_EVENTS:
        if (decl.value_kind == DeclValueKind::Enum) style.pointer_events = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_CURSOR:
        if (decl.value_kind == DeclValueKind::Enum) style.cursor = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FONT_SIZE:
        if (decl.value_kind == DeclValueKind::Length) {
            const float parent_fs = ctx ? ctx->parent_font_size : 16.0f;
            if (len.isPercent()) {
                style.font_size = std::max(1.0f, (len.value() * 0.01f) * parent_fs);
            } else {
                const float resolved = resolveLengthPxCtx(len, parent_fs, ctx);
                if (resolved > 0.0f) style.font_size = resolved;
            }
        } else if (!raw.empty()) {
            const float parent_fs = ctx ? ctx->parent_font_size : 16.0f;
            const std::string_view t = trimSpace(raw);
            if (eqIgnoreCase(t, "xx-small")) style.font_size = 9.0f;
            else if (eqIgnoreCase(t, "x-small")) style.font_size = 10.0f;
            else if (eqIgnoreCase(t, "small")) style.font_size = 13.0f;
            else if (eqIgnoreCase(t, "medium")) style.font_size = 16.0f;
            else if (eqIgnoreCase(t, "large")) style.font_size = 18.0f;
            else if (eqIgnoreCase(t, "x-large")) style.font_size = 24.0f;
            else if (eqIgnoreCase(t, "xx-large")) style.font_size = 32.0f;
            else if (eqIgnoreCase(t, "smaller")) style.font_size = std::max(1.0f, parent_fs * 0.833f);
            else if (eqIgnoreCase(t, "larger")) style.font_size = parent_fs * 1.2f;
        }
        break;
    case DONG_PROP_FONT: {
        // font: [italic|oblique] [normal|bold|100..900] <size>[/<line-height>] <family...>
        if (raw.empty()) break;
        const std::string_view t = trimSpace(raw);
        size_t pos = 0;
        const size_t n = t.size();
        bool found_size = false;
        while (pos < n) {
            while (pos < n && isAsciiSpace(t[pos])) ++pos;
            if (pos >= n) break;
            const size_t tok_start = pos;
            while (pos < n && !isAsciiSpace(t[pos])) ++pos;
            const std::string_view tok = t.substr(tok_start, pos - tok_start);

            // Check if this token is <size> or <size>/<line-height>.
            const size_t sl = tok.find('/');
            const std::string_view sz_part = (sl != std::string_view::npos) ? tok.substr(0, sl) : tok;
            CompactLength sz_len{};
            const bool is_font_size = parseCompactLength(sz_part, &sz_len) &&
                                      sz_len.unit() != LengthUnit::Unitless &&
                                      !sz_len.isAuto() && !sz_len.isNone();
            if (is_font_size) {
                const float parent_fs = ctx ? ctx->parent_font_size : 16.0f;
                if (sz_len.isPercent()) {
                    style.font_size = std::max(1.0f, (sz_len.value() * 0.01f) * parent_fs);
                } else {
                    const float resolved = resolveLengthPxCtx(sz_len, parent_fs, ctx);
                    if (resolved > 0.0f) style.font_size = resolved;
                }
                if (sl != std::string_view::npos && sl + 1 < tok.size()) {
                    CompactLength lh_len{};
                    if (parseCompactLength(tok.substr(sl + 1), &lh_len)) {
                        style.line_height = lh_len;
                        style.flags |= kStyleFlagHasLineHeight;
                    }
                }
                found_size = true;
                break;
            }
            uint16_t ev = 0;
            if (parseEnumValue(DONG_PROP_FONT_STYLE, tok, &ev)) {
                style.font_style = static_cast<uint8_t>(ev);
            } else if (parseEnumValue(DONG_PROP_FONT_WEIGHT, tok, &ev)) {
                style.font_weight = static_cast<uint8_t>(ev);
            }
        }
        if (found_size && pos < n) {
            const std::string_view fam = trimSpace(t.substr(pos));
            if (!fam.empty()) style.font_family_atom = atoms.intern(fam);
        }
        break;
    }
    case DONG_PROP_LINE_HEIGHT:
        if (decl.value_kind == DeclValueKind::Length) {
            style.line_height = len;
            style.flags |= kStyleFlagHasLineHeight;
        }
        break;
    case DONG_PROP_FONT_FAMILY:
        if (!raw.empty()) style.font_family_atom = atoms.intern(raw);
        break;
    case DONG_PROP_FONT_WEIGHT:
        if (decl.value_kind == DeclValueKind::Enum) style.font_weight = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_FONT_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.font_style = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TEXT_ALIGN:
        if (decl.value_kind == DeclValueKind::Enum) style.text_align = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_WHITE_SPACE:
        if (decl.value_kind == DeclValueKind::Enum) style.white_space = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TEXT_DECORATION:
    case DONG_PROP_TEXT_DECORATION_LINE:
        if (decl.value_kind == DeclValueKind::Enum) style.text_decoration = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TEXT_OVERFLOW:
        if (decl.value_kind == DeclValueKind::Enum) style.text_overflow = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_WORD_BREAK:
        if (decl.value_kind == DeclValueKind::Enum) style.word_break = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_LETTER_SPACING:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().letter_spacing = resolveLengthPxCtx(len, style.font_size, ctx);
        } else if (eqIgnoreCase(trimSpace(raw), "normal")) {
            if (!style.hasDefaultRare()) style.rareMut().letter_spacing = 0.0f;
        }
        break;
    case DONG_PROP_WORD_SPACING:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().word_spacing = resolveLengthPxCtx(len, style.font_size, ctx);
        } else if (eqIgnoreCase(trimSpace(raw), "normal")) {
            if (!style.hasDefaultRare()) style.rareMut().word_spacing = 0.0f;
        }
        break;
    case DONG_PROP_TEXT_INDENT:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().text_indent = resolveLengthPxCtx(len, style.font_size, ctx);
        }
        break;
    case DONG_PROP_TEXT_TRANSFORM:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().text_transform = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_OVERFLOW_WRAP:
    case DONG_PROP_WORD_WRAP:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().overflow_wrap = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_VERTICAL_ALIGN:
        if (decl.value_kind == DeclValueKind::Enum) {
            style.rareMut().vertical_align = static_cast<uint8_t>(decl.v.enum_val);
        }
        break;
    case DONG_PROP_USER_SELECT:
        if (decl.value_kind == DeclValueKind::Enum) style.user_select = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_DIRECTION:
        if (decl.value_kind == DeclValueKind::Enum) style.direction = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_OUTLINE: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        if (parts.empty()) break;
        bool has_w = false, has_st = false, has_col = false;
        float wp = 0.0f;
        uint8_t ost = DONG_BORDER_STYLE_NONE;
        StyleColor ocol = style.color;
        for (std::string_view p : parts) {
            uint8_t st = 0;
            float w = 0.0f;
            StyleColor c{};
            if (!has_st && parseBorderStyleKeyword(p, &st)) { ost = st; has_st = true; }
            else if (!has_w && parseBorderWidthToken(p, style.font_size, ctx, &w)) { wp = w; has_w = true; }
            else if (!has_col && parseColorRgba8(p, &c)) { ocol = c; has_col = true; }
        }
        if (!has_w && has_st && ost != DONG_BORDER_STYLE_NONE && ost != DONG_BORDER_STYLE_HIDDEN) {
            wp = 3.0f;
        }
        StyleRareData& r = style.rareMut();
        r.outline_width = wp;
        r.outline_style = ost;
        if (has_col) r.outline_color = ocol;
        break;
    }
    case DONG_PROP_OUTLINE_WIDTH:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().outline_width = std::max(0.0f, resolveLengthPxCtx(len, style.font_size, ctx));
        } else if (!raw.empty()) {
            float wp = 0.0f;
            if (parseBorderWidthToken(raw, style.font_size, ctx, &wp)) {
                style.rareMut().outline_width = wp;
            }
        }
        break;
    case DONG_PROP_OUTLINE_OFFSET:
        if (decl.value_kind == DeclValueKind::Length) {
            style.rareMut().outline_offset = resolveLengthPxCtx(len, style.font_size, ctx);
        }
        break;
    case DONG_PROP_OUTLINE_COLOR:
        if (decl.value_kind == DeclValueKind::ColorRgba8) style.rareMut().outline_color = col;
        break;
    case DONG_PROP_OUTLINE_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().outline_style = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BORDER_COLLAPSE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().border_collapse = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TABLE_LAYOUT:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().table_layout = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_CAPTION_SIDE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().caption_side = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_LIST_STYLE_TYPE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().list_style_type = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_LIST_STYLE_POSITION:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().list_style_position = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_LIST_STYLE: {
        std::vector<std::string_view> parts;
        splitWhitespace(raw, parts);
        for (std::string_view p : parts) {
            uint16_t ev = 0;
            if (parseEnumValue(DONG_PROP_LIST_STYLE_TYPE, p, &ev)) {
                style.rareMut().list_style_type = static_cast<uint8_t>(ev);
            } else if (parseEnumValue(DONG_PROP_LIST_STYLE_POSITION, p, &ev)) {
                style.rareMut().list_style_position = static_cast<uint8_t>(ev);
            }
        }
        break;
    }
    case DONG_PROP_MIX_BLEND_MODE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().mix_blend_mode = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BACKGROUND_BLEND_MODE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().background_blend_mode = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_TRANSFORM_STYLE:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().transform_style = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BACKFACE_VISIBILITY:
        if (decl.value_kind == DeclValueKind::Enum) style.rareMut().backface_visibility = static_cast<uint8_t>(decl.v.enum_val);
        break;
    case DONG_PROP_BORDER_SPACING: {
        if (decl.value_kind == DeclValueKind::Length) {
            const float px = std::max(0.0f, resolveLengthPxCtx(len, style.font_size, ctx));
            StyleRareData& r = style.rareMut();
            r.border_spacing_x = px;
            r.border_spacing_y = px;
        } else if (!raw.empty()) {
            std::vector<std::string_view> parts;
            splitWhitespace(raw, parts);
            CompactLength l0{}, l1{};
            if (!parts.empty() && parseCompactLength(parts[0], &l0)) {
                const float x = std::max(0.0f, resolveLengthPxCtx(l0, style.font_size, ctx));
                float y = x;
                if (parts.size() >= 2 && parseCompactLength(parts[1], &l1)) {
                    y = std::max(0.0f, resolveLengthPxCtx(l1, style.font_size, ctx));
                }
                StyleRareData& r = style.rareMut();
                r.border_spacing_x = x;
                r.border_spacing_y = y;
            }
        }
        break;
    }
    case DONG_PROP_FILTER:
    case DONG_PROP_BACKDROP_FILTER: {
        const std::string_view t = trimSpace(raw);
        if (t.empty()) break;
        const bool is_backdrop = (decl.prop_id == DONG_PROP_BACKDROP_FILTER);
        if (eqIgnoreCase(t, "none")) {
            if (!style.hasDefaultRare()) {
                StyleRareData& r = style.rareMut();
                if (is_backdrop) r.backdrop_filters.clear();
                else r.filters.clear();
            }
            break;
        }
        std::vector<FilterRecord> parsed;
        size_t i = 0;
        const size_t n = t.size();
        while (i < n) {
            while (i < n && isAsciiSpace(t[i])) ++i;
            if (i >= n) break;
            const size_t ns = i;
            while (i < n && t[i] != '(' && !isAsciiSpace(t[i])) ++i;
            const std::string_view fn = t.substr(ns, i - ns);
            while (i < n && isAsciiSpace(t[i])) ++i;
            if (i >= n || t[i] != '(') break;
            ++i;
            const size_t as = i;
            int depth = 1;
            while (i < n && depth > 0) {
                if (t[i] == '(') ++depth;
                else if (t[i] == ')') --depth;
                ++i;
            }
            const size_t ae = (depth == 0) ? (i - 1) : i;
            const std::string_view arg = trimSpace(t.substr(as, ae - as));
            if (arg.empty()) continue;

            FilterRecord rec{};
            bool ok = false;
            auto parseUnitOrPct = [&](float& out_v) -> bool {
                float fv = 0.0f;
                std::string_view rest;
                if (!parseFloatExact(arg, &fv, &rest)) return false;
                rest = trimSpace(rest);
                if (rest == "%") { out_v = fv * 0.01f; return true; }
                if (rest.empty()) { out_v = fv; return true; }
                return false;
            };
            if (eqIgnoreCase(fn, "blur")) {
                CompactLength cl{};
                if (parseCompactLength(arg, &cl)) {
                    rec.kind = FilterRecord::Kind::Blur;
                    rec.amount = std::max(0.0f, resolveLengthPxCtx(cl, style.font_size, ctx));
                    ok = true;
                }
            } else if (eqIgnoreCase(fn, "brightness")) {
                rec.kind = FilterRecord::Kind::Brightness;
                ok = parseUnitOrPct(rec.amount);
            } else if (eqIgnoreCase(fn, "contrast")) {
                rec.kind = FilterRecord::Kind::Contrast;
                ok = parseUnitOrPct(rec.amount);
            } else if (eqIgnoreCase(fn, "grayscale")) {
                rec.kind = FilterRecord::Kind::Grayscale;
                ok = parseUnitOrPct(rec.amount);
            } else if (eqIgnoreCase(fn, "saturate")) {
                rec.kind = FilterRecord::Kind::Saturate;
                ok = parseUnitOrPct(rec.amount);
            } else if (eqIgnoreCase(fn, "sepia")) {
                rec.kind = FilterRecord::Kind::Sepia;
                ok = parseUnitOrPct(rec.amount);
            } else if (eqIgnoreCase(fn, "invert")) {
                rec.kind = FilterRecord::Kind::Invert;
                ok = parseUnitOrPct(rec.amount);
            } else if (eqIgnoreCase(fn, "opacity")) {
                rec.kind = FilterRecord::Kind::Opacity;
                ok = parseUnitOrPct(rec.amount);
            } else if (eqIgnoreCase(fn, "hue-rotate")) {
                rec.kind = FilterRecord::Kind::HueRotate;
                ok = parseAngleDeg(arg, &rec.amount);
            }
            if (ok) parsed.push_back(rec);
        }
        StyleRareData& r = style.rareMut();
        if (is_backdrop) r.backdrop_filters = std::move(parsed);
        else r.filters = std::move(parsed);
        break;
    }
    case DONG_PROP_TRANSITION:
    case DONG_PROP_TRANSITION_PROPERTY:
    case DONG_PROP_TRANSITION_DURATION:
    case DONG_PROP_TRANSITION_TIMING_FUNCTION:
    case DONG_PROP_TRANSITION_DELAY: {
        auto parseTimeSec = [](std::string_view sv, float& out_s) -> bool {
            sv = trimSpace(sv);
            float v = 0.0f;
            std::string_view rest;
            if (!parseFloatExact(sv, &v, &rest)) return false;
            rest = trimSpace(rest);
            if (eqIgnoreCase(rest, "ms")) { out_s = v * 0.001f; return true; }
            if (eqIgnoreCase(rest, "s")) { out_s = v; return true; }
            if (rest.empty() && v == 0.0f) { out_s = 0.0f; return true; }
            return false;
        };
        auto parseTimingFn = [](std::string_view sv, TimingFunctionV2& out_tf) -> bool {
            sv = trimSpace(sv);
            if (eqIgnoreCase(sv, "linear")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::Linear; return true; }
            if (eqIgnoreCase(sv, "ease")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::Ease; out_tf.x1 = 0.25f; out_tf.y1 = 0.1f; out_tf.x2 = 0.25f; out_tf.y2 = 1.0f; return true; }
            if (eqIgnoreCase(sv, "ease-in")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::EaseIn; out_tf.x1 = 0.42f; out_tf.y1 = 0.0f; out_tf.x2 = 1.0f; out_tf.y2 = 1.0f; return true; }
            if (eqIgnoreCase(sv, "ease-out")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::EaseOut; out_tf.x1 = 0.0f; out_tf.y1 = 0.0f; out_tf.x2 = 0.58f; out_tf.y2 = 1.0f; return true; }
            if (eqIgnoreCase(sv, "ease-in-out")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::EaseInOut; out_tf.x1 = 0.42f; out_tf.y1 = 0.0f; out_tf.x2 = 0.58f; out_tf.y2 = 1.0f; return true; }
            if (startsWithCI(sv, "cubic-bezier(") && sv.back() == ')') {
                std::vector<std::string_view> args;
                splitTopLevelComma(sv.substr(13, sv.size() - 14), args);
                if (args.size() == 4) {
                    float a = 0, b = 0, c = 0, d = 0;
                    if (parseFloatExact(args[0], &a) && parseFloatExact(args[1], &b) &&
                        parseFloatExact(args[2], &c) && parseFloatExact(args[3], &d)) {
                        out_tf = {};
                        out_tf.kind = TimingFunctionV2::Kind::CubicBezier;
                        out_tf.x1 = std::clamp(a, 0.0f, 1.0f);
                        out_tf.y1 = b;
                        out_tf.x2 = std::clamp(c, 0.0f, 1.0f);
                        out_tf.y2 = d;
                        return true;
                    }
                }
            }
            if (startsWithCI(sv, "steps(") && sv.back() == ')') {
                std::vector<std::string_view> args;
                splitTopLevelComma(sv.substr(6, sv.size() - 7), args);
                int32_t cnt = 1;
                if (!args.empty() && parseIntExact(args[0], &cnt) && cnt > 0) {
                    out_tf = {};
                    out_tf.kind = TimingFunctionV2::Kind::Steps;
                    out_tf.steps = static_cast<uint16_t>(std::min(cnt, 4096));
                    if (args.size() >= 2 && (eqIgnoreCase(trimSpace(args[1]), "start") ||
                                             eqIgnoreCase(trimSpace(args[1]), "jump-start"))) {
                        out_tf.step_start = 1;
                    }
                    return true;
                }
            }
            return false;
        };

        const std::string_view t = trimSpace(raw);
        if (t.empty()) break;
        std::vector<std::string_view> items;
        splitTopLevelComma(t, items);
        if (items.empty()) break;

        StyleRareData& r = style.rareMut();
        if (decl.prop_id == DONG_PROP_TRANSITION) {
            r.transition_spec = atoms.intern(t);
            r.transitions.clear();
            for (std::string_view item : items) {
                std::vector<std::string_view> toks;
                splitWhitespace(item, toks);
                TransitionSpecV2 ts{};
                int time_idx = 0;
                for (std::string_view tok : toks) {
                    float sec = 0.0f;
                    TimingFunctionV2 tf{};
                    if (parseTimeSec(tok, sec)) {
                        if (time_idx == 0) ts.duration_sec = std::max(0.0f, sec);
                        else if (time_idx == 1) ts.delay_sec = sec;
                        ++time_idx;
                    } else if (parseTimingFn(tok, tf)) {
                        ts.timing = tf;
                    } else if (eqIgnoreCase(tok, "none")) {
                        ts.none = true;
                        ts.all_props = false;
                    } else if (eqIgnoreCase(tok, "all")) {
                        ts.all_props = true;
                        ts.none = false;
                    } else {
                        const DongPropertyId pid = parsePropertyId(tok);
                        if (pid != DONG_PROP_NONE) {
                            ts.prop_id = pid;
                            ts.all_props = false;
                            ts.none = false;
                        }
                    }
                }
                if (!ts.none) r.transitions.push_back(ts);
            }
        } else {
            if (r.transitions.size() < items.size()) r.transitions.resize(items.size());
            for (size_t idx = 0; idx < items.size(); ++idx) {
                const std::string_view val = trimSpace(items[idx]);
                auto& ts = r.transitions[idx];
                if (decl.prop_id == DONG_PROP_TRANSITION_PROPERTY) {
                    if (eqIgnoreCase(val, "none")) { ts.none = true; ts.all_props = false; }
                    else if (eqIgnoreCase(val, "all")) { ts.all_props = true; ts.none = false; }
                    else { ts.prop_id = parsePropertyId(val); ts.all_props = false; ts.none = (ts.prop_id == DONG_PROP_NONE); }
                } else if (decl.prop_id == DONG_PROP_TRANSITION_DURATION) {
                    float sec = 0.0f;
                    if (parseTimeSec(val, sec)) ts.duration_sec = std::max(0.0f, sec);
                } else if (decl.prop_id == DONG_PROP_TRANSITION_DELAY) {
                    float sec = 0.0f;
                    if (parseTimeSec(val, sec)) ts.delay_sec = sec;
                } else if (decl.prop_id == DONG_PROP_TRANSITION_TIMING_FUNCTION) {
                    TimingFunctionV2 tf{};
                    if (parseTimingFn(val, tf)) ts.timing = tf;
                }
            }
        }
        break;
    }
    case DONG_PROP_ANIMATION:
    case DONG_PROP_ANIMATION_NAME:
    case DONG_PROP_ANIMATION_DURATION:
    case DONG_PROP_ANIMATION_TIMING_FUNCTION:
    case DONG_PROP_ANIMATION_DELAY:
    case DONG_PROP_ANIMATION_ITERATION_COUNT:
    case DONG_PROP_ANIMATION_DIRECTION:
    case DONG_PROP_ANIMATION_FILL_MODE:
    case DONG_PROP_ANIMATION_PLAY_STATE: {
        auto parseTimeSec = [](std::string_view sv, float& out_s) -> bool {
            sv = trimSpace(sv);
            float v = 0.0f;
            std::string_view rest;
            if (!parseFloatExact(sv, &v, &rest)) return false;
            rest = trimSpace(rest);
            if (eqIgnoreCase(rest, "ms")) { out_s = v * 0.001f; return true; }
            if (eqIgnoreCase(rest, "s")) { out_s = v; return true; }
            if (rest.empty() && v == 0.0f) { out_s = 0.0f; return true; }
            return false;
        };
        auto parseTimingFn = [](std::string_view sv, TimingFunctionV2& out_tf) -> bool {
            sv = trimSpace(sv);
            if (eqIgnoreCase(sv, "linear")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::Linear; return true; }
            if (eqIgnoreCase(sv, "ease")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::Ease; out_tf.x1 = 0.25f; out_tf.y1 = 0.1f; out_tf.x2 = 0.25f; out_tf.y2 = 1.0f; return true; }
            if (eqIgnoreCase(sv, "ease-in")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::EaseIn; out_tf.x1 = 0.42f; out_tf.y1 = 0.0f; out_tf.x2 = 1.0f; out_tf.y2 = 1.0f; return true; }
            if (eqIgnoreCase(sv, "ease-out")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::EaseOut; out_tf.x1 = 0.0f; out_tf.y1 = 0.0f; out_tf.x2 = 0.58f; out_tf.y2 = 1.0f; return true; }
            if (eqIgnoreCase(sv, "ease-in-out")) { out_tf = {}; out_tf.kind = TimingFunctionV2::Kind::EaseInOut; out_tf.x1 = 0.42f; out_tf.y1 = 0.0f; out_tf.x2 = 0.58f; out_tf.y2 = 1.0f; return true; }
            if (startsWithCI(sv, "cubic-bezier(") && sv.back() == ')') {
                std::vector<std::string_view> args;
                splitTopLevelComma(sv.substr(13, sv.size() - 14), args);
                if (args.size() == 4) {
                    float a = 0, b = 0, c = 0, d = 0;
                    if (parseFloatExact(args[0], &a) && parseFloatExact(args[1], &b) &&
                        parseFloatExact(args[2], &c) && parseFloatExact(args[3], &d)) {
                        out_tf = {};
                        out_tf.kind = TimingFunctionV2::Kind::CubicBezier;
                        out_tf.x1 = std::clamp(a, 0.0f, 1.0f);
                        out_tf.y1 = b;
                        out_tf.x2 = std::clamp(c, 0.0f, 1.0f);
                        out_tf.y2 = d;
                        return true;
                    }
                }
            }
            if (startsWithCI(sv, "steps(") && sv.back() == ')') {
                std::vector<std::string_view> args;
                splitTopLevelComma(sv.substr(6, sv.size() - 7), args);
                int32_t cnt = 1;
                if (!args.empty() && parseIntExact(args[0], &cnt) && cnt > 0) {
                    out_tf = {};
                    out_tf.kind = TimingFunctionV2::Kind::Steps;
                    out_tf.steps = static_cast<uint16_t>(std::min(cnt, 4096));
                    if (args.size() >= 2 && (eqIgnoreCase(trimSpace(args[1]), "start") ||
                                             eqIgnoreCase(trimSpace(args[1]), "jump-start"))) {
                        out_tf.step_start = 1;
                    }
                    return true;
                }
            }
            return false;
        };

        const std::string_view t = trimSpace(raw);
        if (t.empty()) break;
        std::vector<std::string_view> items;
        splitTopLevelComma(t, items);
        if (items.empty()) break;

        StyleRareData& r = style.rareMut();
        if (decl.prop_id == DONG_PROP_ANIMATION) {
            r.animation_spec = atoms.intern(t);
            r.animations.clear();
            if (eqIgnoreCase(t, "none")) break;
            for (std::string_view item : items) {
                std::vector<std::string_view> toks;
                splitWhitespace(item, toks);
                AnimationSpecV2 as{};
                int time_idx = 0;
                for (std::string_view tok : toks) {
                    float sec = 0.0f;
                    float num = 0.0f;
                    std::string_view rest;
                    TimingFunctionV2 tf{};
                    if (parseTimeSec(tok, sec)) {
                        if (time_idx == 0) as.duration_sec = std::max(0.0f, sec);
                        else if (time_idx == 1) as.delay_sec = sec;
                        ++time_idx;
                    } else if (parseTimingFn(tok, tf)) {
                        as.timing = tf;
                    } else if (eqIgnoreCase(tok, "infinite")) {
                        as.iteration_count = -1.0f;
                    } else if (eqIgnoreCase(tok, "normal")) {
                        as.direction = AnimationSpecV2::Direction::Normal;
                    } else if (eqIgnoreCase(tok, "reverse")) {
                        as.direction = AnimationSpecV2::Direction::Reverse;
                    } else if (eqIgnoreCase(tok, "alternate")) {
                        as.direction = AnimationSpecV2::Direction::Alternate;
                    } else if (eqIgnoreCase(tok, "alternate-reverse")) {
                        as.direction = AnimationSpecV2::Direction::AlternateReverse;
                    } else if (eqIgnoreCase(tok, "forwards")) {
                        as.fill_mode = AnimationSpecV2::FillMode::Forwards;
                    } else if (eqIgnoreCase(tok, "backwards")) {
                        as.fill_mode = AnimationSpecV2::FillMode::Backwards;
                    } else if (eqIgnoreCase(tok, "both")) {
                        as.fill_mode = AnimationSpecV2::FillMode::Both;
                    } else if (eqIgnoreCase(tok, "running")) {
                        as.play_state = AnimationSpecV2::PlayState::Running;
                    } else if (eqIgnoreCase(tok, "paused")) {
                        as.play_state = AnimationSpecV2::PlayState::Paused;
                    } else if (eqIgnoreCase(tok, "none")) {
                        if (as.name.empty()) as.name.clear();
                        else as.fill_mode = AnimationSpecV2::FillMode::None;
                    } else if (parseFloatExact(tok, &num, &rest) && trimSpace(rest).empty() && num >= 0.0f) {
                        as.iteration_count = num;
                    } else if (as.name.empty()) {
                        std::string_view nm = trimSpace(tok);
                        if (nm.size() >= 2 && ((nm.front() == '"' && nm.back() == '"') ||
                                               (nm.front() == '\'' && nm.back() == '\''))) {
                            nm = nm.substr(1, nm.size() - 2);
                        }
                        as.name.assign(nm);
                    }
                }
                if (!as.name.empty()) r.animations.push_back(std::move(as));
            }
        } else {
            if (r.animations.size() < items.size()) r.animations.resize(items.size());
            for (size_t idx = 0; idx < items.size(); ++idx) {
                const std::string_view val = trimSpace(items[idx]);
                auto& as = r.animations[idx];
                if (decl.prop_id == DONG_PROP_ANIMATION_NAME) {
                    if (eqIgnoreCase(val, "none")) {
                        as.name.clear();
                    } else {
                        std::string_view nm = val;
                        if (nm.size() >= 2 && ((nm.front() == '"' && nm.back() == '"') ||
                                               (nm.front() == '\'' && nm.back() == '\''))) {
                            nm = nm.substr(1, nm.size() - 2);
                        }
                        as.name.assign(nm);
                    }
                } else if (decl.prop_id == DONG_PROP_ANIMATION_DURATION) {
                    float sec = 0.0f;
                    if (parseTimeSec(val, sec)) as.duration_sec = std::max(0.0f, sec);
                } else if (decl.prop_id == DONG_PROP_ANIMATION_DELAY) {
                    float sec = 0.0f;
                    if (parseTimeSec(val, sec)) as.delay_sec = sec;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_TIMING_FUNCTION) {
                    TimingFunctionV2 tf{};
                    if (parseTimingFn(val, tf)) as.timing = tf;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_ITERATION_COUNT) {
                    float num = 0.0f;
                    std::string_view rest;
                    if (eqIgnoreCase(val, "infinite")) as.iteration_count = -1.0f;
                    else if (parseFloatExact(val, &num, &rest) && trimSpace(rest).empty() && num >= 0.0f) as.iteration_count = num;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_DIRECTION) {
                    if (eqIgnoreCase(val, "normal")) as.direction = AnimationSpecV2::Direction::Normal;
                    else if (eqIgnoreCase(val, "reverse")) as.direction = AnimationSpecV2::Direction::Reverse;
                    else if (eqIgnoreCase(val, "alternate")) as.direction = AnimationSpecV2::Direction::Alternate;
                    else if (eqIgnoreCase(val, "alternate-reverse")) as.direction = AnimationSpecV2::Direction::AlternateReverse;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_FILL_MODE) {
                    if (eqIgnoreCase(val, "none")) as.fill_mode = AnimationSpecV2::FillMode::None;
                    else if (eqIgnoreCase(val, "forwards")) as.fill_mode = AnimationSpecV2::FillMode::Forwards;
                    else if (eqIgnoreCase(val, "backwards")) as.fill_mode = AnimationSpecV2::FillMode::Backwards;
                    else if (eqIgnoreCase(val, "both")) as.fill_mode = AnimationSpecV2::FillMode::Both;
                } else if (decl.prop_id == DONG_PROP_ANIMATION_PLAY_STATE) {
                    if (eqIgnoreCase(val, "paused")) as.play_state = AnimationSpecV2::PlayState::Paused;
                    else if (eqIgnoreCase(val, "running")) as.play_state = AnimationSpecV2::PlayState::Running;
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

} // namespace

void applyDeclaration(const CSSDeclaration& decl,
                      std::string_view string_arena,
                      AtomTable& atoms,
                      ComputedStyleCore& style,
                      const StyleResolveContext* ctx) {
    applyDeclarationInternal(decl, string_arena, atoms, style, ctx, 0);
}

// ============================================================================
// AncestorBloomFilter
// ============================================================================

uint64_t AncestorBloomFilter::hashAtomMask(DongAtomId atom) noexcept {
    if (atom == DONG_ATOM_INVALID) return 0;
    const uint64_t h = splitmix64(static_cast<uint64_t>(atom));
    return (uint64_t{1} << (h & 63u)) | (uint64_t{1} << ((h >> 6) & 63u));
}

void AncestorBloomFilter::addElement(const DOMArena& arena, DongNodeHandle node) noexcept {
    const ElementData* e = arena.getElement(node);
    if (!e) return;
    if (e->tag != DONG_ATOM_INVALID) addAtom(e->tag);
    if (e->id_atom != DONG_ATOM_INVALID) addAtom(e->id_atom);
    for (DongAtomId cls : arena.classes(node)) {
        addAtom(cls);
    }
}

// ============================================================================
// Selector compiler & matcher
// ============================================================================

static bool parseSingleSelector(std::string_view text, AtomTable& atoms, CompiledSelector* out) {
    text = trimSpace(text);
    if (text.empty()) return false;

    std::vector<SelectorStep> ltr;
    uint32_t spec_id = 0, spec_cls = 0, spec_tag = 0;
    uint8_t pseudo_elem = DONG_PSEUDO_NONE;

    size_t i = 0;
    const size_t n = text.size();
    SelectorCombinator pending_comb = SelectorCombinator::None;

    while (i < n) {
        i = skipWsAndComments(text, i);
        if (i >= n) break;

        if (!ltr.empty() && pending_comb == SelectorCombinator::None) {
            pending_comb = SelectorCombinator::Descendant;
        }
        if (text[i] == '>' || text[i] == '+' || text[i] == '~') {
            if (text[i] == '>') pending_comb = SelectorCombinator::Child;
            else if (text[i] == '+') pending_comb = SelectorCombinator::NextSibling;
            else pending_comb = SelectorCombinator::SubsequentSibling;
            ++i;
            i = skipWsAndComments(text, i);
            if (i >= n) return false;
        }

        SelectorStep step{};
        step.combinator = pending_comb;
        pending_comb = SelectorCombinator::None;

        bool parsed_any = false;
        while (i < n) {
            const char c = text[i];
            if (isAsciiSpace(c) || c == '>' || c == '+' || c == '~') break;

            if (c == '*') {
                step.universal = 1;
                ++i;
                parsed_any = true;
            } else if (c == '#') {
                ++i;
                const size_t s = i;
                while (i < n && isIdentChar(text[i])) ++i;
                if (i == s) return false;
                step.id = atoms.intern(text.substr(s, i - s));
                if (spec_id < 255) ++spec_id;
                parsed_any = true;
            } else if (c == '.') {
                ++i;
                const size_t s = i;
                while (i < n && isIdentChar(text[i])) ++i;
                if (i == s) return false;
                step.classes.push_back(atoms.intern(text.substr(s, i - s)));
                if (spec_cls < 255) ++spec_cls;
                parsed_any = true;
            } else if (c == '[') {
                ++i;
                i = skipWsAndComments(text, i);
                const size_t ns = i;
                while (i < n && isIdentChar(text[i])) ++i;
                if (i == ns) return false;
                AttrSelector as{};
                as.name = atoms.internAsciiLower(text.substr(ns, i - ns));
                i = skipWsAndComments(text, i);
                if (i < n && text[i] != ']') {
                    if (text[i] == '=') { as.op = AttrMatchOp::Equals; ++i; }
                    else if (i + 1 < n && text[i + 1] == '=') {
                        if (text[i] == '^') as.op = AttrMatchOp::Prefix;
                        else if (text[i] == '$') as.op = AttrMatchOp::Suffix;
                        else if (text[i] == '*') as.op = AttrMatchOp::Substring;
                        else return false;
                        i += 2;
                    } else {
                        return false;
                    }
                    i = skipWsAndComments(text, i);
                    std::string_view val;
                    if (i < n && (text[i] == '"' || text[i] == '\'')) {
                        const char q = text[i++];
                        const size_t vs = i;
                        while (i < n && text[i] != q) ++i;
                        val = text.substr(vs, i - vs);
                        if (i < n) ++i;
                    } else {
                        const size_t vs = i;
                        while (i < n && !isAsciiSpace(text[i]) && text[i] != ']') ++i;
                        val = text.substr(vs, i - vs);
                    }
                    as.value = atoms.intern(val);
                    i = skipWsAndComments(text, i);
                }
                if (i >= n || text[i] != ']') return false;
                ++i;
                step.attrs.push_back(as);
                if (spec_cls < 255) ++spec_cls;
                parsed_any = true;
            } else if (c == ':') {
                ++i;
                bool is_double = false;
                if (i < n && text[i] == ':') {
                    is_double = true;
                    ++i;
                }
                const size_t ps = i;
                while (i < n && isIdentChar(text[i])) ++i;
                const std::string_view pname = text.substr(ps, i - ps);
                if (pname.empty()) return false;
                if (is_double) {
                    if (eqIgnoreCase(pname, "before")) pseudo_elem = DONG_PSEUDO_BEFORE;
                    else if (eqIgnoreCase(pname, "after")) pseudo_elem = DONG_PSEUDO_AFTER;
                    else if (eqIgnoreCase(pname, "marker")) pseudo_elem = DONG_PSEUDO_MARKER;
                    else if (eqIgnoreCase(pname, "placeholder")) pseudo_elem = DONG_PSEUDO_PLACEHOLDER;
                    else if (eqIgnoreCase(pname, "selection")) pseudo_elem = DONG_PSEUDO_SELECTION;
                    else if (eqIgnoreCase(pname, "backdrop")) pseudo_elem = DONG_PSEUDO_BACKDROP;
                    else return false;
                    if (spec_tag < 255) ++spec_tag;
                } else {
                    if (eqIgnoreCase(pname, "hover")) step.pseudo_mask |= kPseudoHover;
                    else if (eqIgnoreCase(pname, "focus")) step.pseudo_mask |= kPseudoFocus;
                    else if (eqIgnoreCase(pname, "active")) step.pseudo_mask |= kPseudoActive;
                    else if (eqIgnoreCase(pname, "disabled")) step.pseudo_mask |= kPseudoDisabled;
                    else if (eqIgnoreCase(pname, "checked")) step.pseudo_mask |= kPseudoChecked;
                    else if (eqIgnoreCase(pname, "first-child")) step.pseudo_mask |= kPseudoFirstChild;
                    else if (eqIgnoreCase(pname, "last-child")) step.pseudo_mask |= kPseudoLastChild;
                    else if (eqIgnoreCase(pname, "empty")) step.pseudo_mask |= kPseudoEmpty;
                    else if (eqIgnoreCase(pname, "root")) step.pseudo_mask |= kPseudoRoot;
                    else if (eqIgnoreCase(pname, "before")) pseudo_elem = DONG_PSEUDO_BEFORE;
                    else if (eqIgnoreCase(pname, "after")) pseudo_elem = DONG_PSEUDO_AFTER;
                    else return false;
                    if (spec_cls < 255) ++spec_cls;
                }
                parsed_any = true;
            } else if (isIdentChar(c)) {
                const size_t ts = i;
                while (i < n && isIdentChar(text[i])) ++i;
                step.tag = atoms.internAsciiLower(text.substr(ts, i - ts));
                if (spec_tag < 255) ++spec_tag;
                parsed_any = true;
            } else {
                return false;
            }
        }
        if (!parsed_any) return false;
        ltr.push_back(std::move(step));

        const size_t after = skipWsAndComments(text, i);
        if (after < n && text[after] != '>' && text[after] != '+' && text[after] != '~') {
            pending_comb = SelectorCombinator::Descendant;
        }
        i = after;
    }

    if (ltr.empty()) return false;

    // Reverse into right-to-left order.
    // The combinator linking steps[k] (right) to steps[k+1] (left) moves onto steps[k+1].
    CompiledSelector res{};
    res.steps.resize(ltr.size());
    for (size_t k = 0; k < ltr.size(); ++k) {
        const size_t src_idx = ltr.size() - 1 - k;
        res.steps[k] = std::move(ltr[src_idx]);
        if (k == 0) {
            res.steps[k].combinator = SelectorCombinator::None;
        } else {
            // In LTR, ltr[src_idx + 1] held the combinator between ltr[src_idx] and ltr[src_idx + 1].
            res.steps[k].combinator = ltr[src_idx + 1].combinator;
        }
    }

    // Build ancestor Bloom filter mask over ancestor steps (Descendant / Child chains).
    bool in_ancestor_chain = true;
    for (size_t k = 1; k < res.steps.size(); ++k) {
        const SelectorStep& st = res.steps[k];
        if (st.combinator == SelectorCombinator::Descendant ||
            st.combinator == SelectorCombinator::Child) {
            if (in_ancestor_chain) {
                if (st.tag != DONG_ATOM_INVALID) {
                    res.ancestor_bloom_mask |= AncestorBloomFilter::hashAtomMask(st.tag);
                }
                if (st.id != DONG_ATOM_INVALID) {
                    res.ancestor_bloom_mask |= AncestorBloomFilter::hashAtomMask(st.id);
                }
                for (DongAtomId cls : st.classes) {
                    res.ancestor_bloom_mask |= AncestorBloomFilter::hashAtomMask(cls);
                }
            }
        } else {
            // Sibling combinators refer to peers, not ancestors; stop adding to ancestor mask.
            in_ancestor_chain = false;
        }
    }

    res.specificity = (spec_id << 16) | (spec_cls << 8) | spec_tag;
    res.pseudo_element = pseudo_elem;
    *out = std::move(res);
    return true;
}

bool parseSelectorList(std::string_view text, AtomTable& atoms, std::vector<CompiledSelector>& out) {
    size_t i = 0;
    const size_t n = text.size();
    bool any = false;
    while (i < n) {
        const size_t start = i;
        char quote = '\0';
        int bracket = 0;
        while (i < n) {
            const char c = text[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < n) { i += 2; continue; }
                if (c == quote) quote = '\0';
                ++i;
                continue;
            }
            if (c == '"' || c == '\'') { quote = c; ++i; continue; }
            if (c == '[') { ++bracket; ++i; continue; }
            if (c == ']' && bracket > 0) { --bracket; ++i; continue; }
            if (c == ',' && bracket == 0) break;
            ++i;
        }
        CompiledSelector sel;
        if (parseSingleSelector(text.substr(start, i - start), atoms, &sel)) {
            out.push_back(std::move(sel));
            any = true;
        }
        if (i < n && text[i] == ',') ++i;
    }
    return any;
}

bool matchesSelector(const DOMArena& arena,
                     DongNodeHandle node,
                     const CompiledSelector& sel,
                     AncestorBloomFilter ancestor_bloom) noexcept {
    if (sel.steps.empty() || sel.pseudo_element != DONG_PSEUDO_NONE) return false;
    if (sel.ancestor_bloom_mask != 0 && ancestor_bloom.bits != 0 &&
        !ancestor_bloom.mayContain(sel.ancestor_bloom_mask)) {
        return false;
    }
    return matchStepRecursive(arena, node, sel, 0);
}

// ============================================================================
// CSS content string decoder & @font-face / @media helpers
// ============================================================================

namespace {

inline void appendCodepointUtf8(uint32_t cp, std::string& out) {
    if (cp == 0 || cp > 0x10FFFFu) return;
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

inline int hexDigitVal(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

inline std::string stripCssQuotes(std::string_view sv) {
    sv = trimSpace(sv);
    if (sv.size() >= 2 && ((sv.front() == '"' && sv.back() == '"') ||
                           (sv.front() == '\'' && sv.back() == '\''))) {
        sv = sv.substr(1, sv.size() - 2);
    }
    return std::string(sv);
}

inline std::string normalizeRelativePath(std::string_view base_dir, std::string_view rel) {
    std::string combined;
    if (!rel.empty() && (rel.front() == '/' || (rel.size() >= 2 && rel[1] == ':') ||
                         startsWithCI(rel, "http://") || startsWithCI(rel, "https://") ||
                         startsWithCI(rel, "data:"))) {
        combined.assign(rel);
    } else if (!base_dir.empty()) {
        combined.assign(base_dir);
        if (combined.back() != '/' && combined.back() != '\\') combined.push_back('/');
        combined.append(rel);
    } else {
        combined.assign(rel);
    }
    for (char& ch : combined) {
        if (ch == '\\') ch = '/';
    }
    std::vector<std::string_view> parts;
    size_t i = 0;
    const bool leading_slash = (!combined.empty() && combined.front() == '/');
    while (i < combined.size()) {
        while (i < combined.size() && combined[i] == '/') ++i;
        const size_t s = i;
        while (i < combined.size() && combined[i] != '/') ++i;
        if (i == s) break;
        const std::string_view seg = std::string_view(combined).substr(s, i - s);
        if (seg == ".") continue;
        if (seg == "..") {
            if (!parts.empty() && parts.back() != "..") parts.pop_back();
            else if (!leading_slash) parts.push_back(seg);
        } else {
            parts.push_back(seg);
        }
    }
    std::string out;
    if (leading_slash) out.push_back('/');
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out.push_back('/');
        out.append(parts[k]);
    }
    return out;
}

inline bool isSupportedFontUrl(std::string_view url) noexcept {
    // Strip ?query and #hash
    if (const size_t q = url.find_first_of("?#"); q != std::string_view::npos) {
        url = url.substr(0, q);
    }
    auto endsWithCI = [&](std::string_view suf) noexcept {
        return url.size() >= suf.size() && eqIgnoreCase(url.substr(url.size() - suf.size()), suf);
    };
    return endsWithCI(".ttf") || endsWithCI(".otf") || endsWithCI(".ttc") || endsWithCI(".otc");
}

inline std::string pickFontFaceSrcUrl(std::string_view src_val, std::string_view base_dir) {
    std::string best_url;
    std::string first_url;
    size_t i = 0;
    const size_t n = src_val.size();
    while (i < n) {
        if (i + 4 <= n && startsWithCI(src_val.substr(i, 4), "url(")) {
            i += 4;
            while (i < n && isAsciiSpace(src_val[i])) ++i;
            std::string_view u;
            if (i < n && (src_val[i] == '"' || src_val[i] == '\'')) {
                const char q = src_val[i++];
                const size_t s = i;
                while (i < n && src_val[i] != q) ++i;
                u = src_val.substr(s, i - s);
                if (i < n) ++i;
                while (i < n && src_val[i] != ')') ++i;
            } else {
                const size_t s = i;
                while (i < n && src_val[i] != ')') ++i;
                u = trimSpace(src_val.substr(s, i - s));
            }
            if (i < n && src_val[i] == ')') ++i;
            if (!u.empty() && !startsWithCI(u, "data:")) {
                const std::string resolved = normalizeRelativePath(base_dir, u);
                if (first_url.empty()) first_url = resolved;
                if (isSupportedFontUrl(u)) {
                    best_url = resolved;
                    break;
                }
            }
        } else {
            ++i;
        }
    }
    return !best_url.empty() ? best_url : first_url;
}

inline MediaQueryV2 parseMediaQueryHeader(std::string_view expr) {
    MediaQueryV2 mq{};
    std::vector<std::string_view> comma_parts;
    splitTopLevelComma(expr, comma_parts);
    if (comma_parts.empty()) {
        mq.branches.push_back(MediaConditionV2{});
        return mq;
    }
    for (std::string_view part : comma_parts) {
        part = trimSpace(part);
        MediaConditionV2 cond{};
        if (part.empty()) {
            mq.branches.push_back(cond);
            continue;
        }
        bool negated = false;
        if (startsWithCI(part, "not ") || startsWithCI(part, "not\t")) {
            negated = true;
            part = trimSpace(part.substr(4));
        } else if (startsWithCI(part, "only ") || startsWithCI(part, "only\t")) {
            part = trimSpace(part.substr(5));
        }

        // Check media type token before first '(' or 'and'
        size_t i = 0;
        const size_t n = part.size();
        while (i < n) {
            while (i < n && isAsciiSpace(part[i])) ++i;
            if (i >= n) break;
            if (part[i] == '(') {
                ++i;
                const size_t fs = i;
                int depth = 1;
                while (i < n && depth > 0) {
                    if (part[i] == '(') ++depth;
                    else if (part[i] == ')') --depth;
                    ++i;
                }
                const std::string_view feat = trimSpace(part.substr(fs, (depth == 0 ? i - 1 : i) - fs));
                const size_t colon = feat.find(':');
                if (colon != std::string_view::npos) {
                    const std::string_view fname = trimSpace(feat.substr(0, colon));
                    const std::string_view fval = trimSpace(feat.substr(colon + 1));
                    CompactLength cl{};
                    if (eqIgnoreCase(fname, "min-width") && parseCompactLength(fval, &cl)) {
                        const float px = (cl.unit() == LengthUnit::Em || cl.unit() == LengthUnit::Rem)
                                             ? cl.value() * 16.0f : cl.value();
                        cond.min_width = std::max(cond.min_width, px);
                    } else if (eqIgnoreCase(fname, "max-width") && parseCompactLength(fval, &cl)) {
                        const float px = (cl.unit() == LengthUnit::Em || cl.unit() == LengthUnit::Rem)
                                             ? cl.value() * 16.0f : cl.value();
                        cond.max_width = (cond.max_width < 0.0f) ? px : std::min(cond.max_width, px);
                    } else if (eqIgnoreCase(fname, "min-height") && parseCompactLength(fval, &cl)) {
                        const float px = (cl.unit() == LengthUnit::Em || cl.unit() == LengthUnit::Rem)
                                             ? cl.value() * 16.0f : cl.value();
                        cond.min_height = std::max(cond.min_height, px);
                    } else if (eqIgnoreCase(fname, "max-height") && parseCompactLength(fval, &cl)) {
                        const float px = (cl.unit() == LengthUnit::Em || cl.unit() == LengthUnit::Rem)
                                             ? cl.value() * 16.0f : cl.value();
                        cond.max_height = (cond.max_height < 0.0f) ? px : std::min(cond.max_height, px);
                    } else if (eqIgnoreCase(fname, "prefers-reduced-motion") && eqIgnoreCase(fval, "reduce")) {
                        cond.impossible = true;
                    } else if (eqIgnoreCase(fname, "prefers-color-scheme") && eqIgnoreCase(fval, "light")) {
                        // Default desktop/game rendering matches dark or unspecified; light-only queries don't fail unless needed.
                    }
                }
            } else {
                const size_t ts = i;
                while (i < n && !isAsciiSpace(part[i]) && part[i] != '(') ++i;
                const std::string_view tok = part.substr(ts, i - ts);
                if (eqIgnoreCase(tok, "print") || eqIgnoreCase(tok, "speech")) {
                    cond.impossible = true;
                }
            }
        }
        if (negated) {
            if (cond.min_width < 0.0f && cond.max_width < 0.0f &&
                cond.min_height < 0.0f && cond.max_height < 0.0f) {
                cond.impossible = !cond.impossible;
            }
        }
        mq.branches.push_back(cond);
    }
    return mq;
}

} // namespace

bool decodeCssContentString(std::string_view raw, bool& out_generates_box, std::string& out_utf8) {
    out_generates_box = false;
    out_utf8.clear();
    raw = trimSpace(raw);
    if (raw.empty() || eqIgnoreCase(raw, "none") || eqIgnoreCase(raw, "normal")) {
        return false;
    }
    size_t i = 0;
    const size_t n = raw.size();
    bool found_string = false;
    while (i < n) {
        while (i < n && isAsciiSpace(raw[i])) ++i;
        if (i >= n) break;
        if (raw[i] == '"' || raw[i] == '\'') {
            const char q = raw[i++];
            found_string = true;
            while (i < n && raw[i] != q) {
                if (raw[i] == '\\' && i + 1 < n) {
                    ++i;
                    if (raw[i] == '\n') {
                        ++i;
                    } else if (raw[i] == '\r') {
                        ++i;
                        if (i < n && raw[i] == '\n') ++i;
                    } else if (hexDigitVal(raw[i]) >= 0) {
                        uint32_t cp = 0;
                        int digits = 0;
                        while (i < n && digits < 6) {
                            const int hv = hexDigitVal(raw[i]);
                            if (hv < 0) break;
                            cp = (cp << 4) | static_cast<uint32_t>(hv);
                            ++digits;
                            ++i;
                        }
                        // CSS Syntax §4.3.7: consume one optional trailing whitespace char after hex escape.
                        if (i < n && raw[i] == '\r') {
                            ++i;
                            if (i < n && raw[i] == '\n') ++i;
                        } else if (i < n && isAsciiSpace(raw[i])) {
                            ++i;
                        }
                        appendCodepointUtf8(cp, out_utf8);
                    } else {
                        out_utf8.push_back(raw[i++]);
                    }
                } else {
                    out_utf8.push_back(raw[i++]);
                }
            }
            if (i < n && raw[i] == q) ++i;
        } else {
            // Skip unsupported tokens like attr(...) / counter(...)
            while (i < n && !isAsciiSpace(raw[i]) && raw[i] != '"' && raw[i] != '\'') ++i;
        }
    }
    out_generates_box = found_string;
    return found_string;
}

bool MediaQueryV2::matches(float vp_w, float vp_h) const noexcept {
    if (branches.empty()) return true;
    for (const MediaConditionV2& c : branches) {
        if (c.impossible) continue;
        if (c.min_width >= 0.0f && vp_w < c.min_width) continue;
        if (c.max_width >= 0.0f && vp_w > c.max_width) continue;
        if (c.min_height >= 0.0f && vp_h < c.min_height) continue;
        if (c.max_height >= 0.0f && vp_h > c.max_height) continue;
        return true;
    }
    return false;
}

// ============================================================================
// StyleSheetV2
// ============================================================================

void StyleSheetV2::clear() {
    rules_.clear();
    declarations_.clear();
    font_faces_.clear();
    keyframes_.clear();
    media_queries_.clear();
    custom_prop_entries_.clear();
    string_arena_.clear();
    by_id_.clear();
    by_class_.clear();
    by_tag_.clear();
    universal_.clear();
    root_custom_props_.clear();
}

const KeyframesRuleV2* StyleSheetV2::findKeyframes(std::string_view name) const noexcept {
    // Later @keyframes with the same name override earlier ones per CSS spec.
    for (size_t i = keyframes_.size(); i > 0u; --i) {
        if (keyframes_[i - 1u].name == name) {
            return &keyframes_[i - 1u];
        }
    }
    return nullptr;
}

void StyleSheetV2::indexRule(uint32_t rule_index) {
    const CompiledSelector& sel = rules_[rule_index].selector;
    if (const DongAtomId id = sel.keyId(); id != DONG_ATOM_INVALID) {
        by_id_[id].push_back(rule_index);
    } else if (const DongAtomId cls = sel.keyClass(); cls != DONG_ATOM_INVALID) {
        by_class_[cls].push_back(rule_index);
    } else if (const DongAtomId tag = sel.keyTag(); tag != DONG_ATOM_INVALID) {
        by_tag_[tag].push_back(rule_index);
    } else {
        universal_.push_back(rule_index);
    }
}

void StyleSheetV2::parse(std::string_view css_text, AtomTable& atoms, std::string_view base_dir) {
    uint32_t order = static_cast<uint32_t>(rules_.size());
    parseBlock(css_text, atoms, base_dir, UINT32_MAX, order);
}

void StyleSheetV2::parseBlock(std::string_view css_text,
                              AtomTable& atoms,
                              std::string_view base_dir,
                              uint32_t media_query_index,
                              uint32_t& order) {
    size_t i = 0;
    const size_t n = css_text.size();

    while (i < n) {
        i = skipWsAndComments(css_text, i);
        if (i >= n) break;

        // Find selector header up to '{' (or ';' for statement @-rules).
        const size_t head_start = i;
        char quote = '\0';
        while (i < n) {
            const char c = css_text[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < n) { i += 2; continue; }
                if (c == quote) quote = '\0';
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < n && css_text[i + 1] == '*') {
                i += 2;
                while (i + 1 < n && !(css_text[i] == '*' && css_text[i + 1] == '/')) ++i;
                i = (i + 1 < n) ? i + 2 : n;
                continue;
            }
            if (c == '"' || c == '\'') { quote = c; ++i; continue; }
            if (c == '{' || c == ';') break;
            ++i;
        }
        if (i >= n) break;
        const std::string_view head = trimSpace(css_text.substr(head_start, i - head_start));
        const char term = css_text[i++];
        if (term == ';') continue;

        // Extract balanced '{ ... }' block (respecting quotes, comments, nested braces).
        const size_t body_start = i;
        int depth = 1;
        quote = '\0';
        while (i < n && depth > 0) {
            const char c = css_text[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < n) { i += 2; continue; }
                if (c == quote) quote = '\0';
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < n && css_text[i + 1] == '*') {
                i += 2;
                while (i + 1 < n && !(css_text[i] == '*' && css_text[i + 1] == '/')) ++i;
                i = (i + 1 < n) ? i + 2 : n;
                continue;
            }
            if (c == '"' || c == '\'') { quote = c; ++i; continue; }
            if (c == '{') ++depth;
            else if (c == '}') --depth;
            ++i;
        }
        const size_t body_end = (depth == 0) ? (i - 1) : i;
        const std::string_view body = css_text.substr(body_start, body_end - body_start);

        if (head.empty()) continue;

        if (head.front() == '@') {
            if (startsWithCI(head, "@font-face")) {
                std::vector<RawDeclaration> raws;
                tokenizeDeclarations(body, raws);
                FontFaceRuleV2 ff{};
                for (const RawDeclaration& rd : raws) {
                    if (eqIgnoreCase(rd.name, "font-family")) {
                        ff.family = stripCssQuotes(rd.value);
                    } else if (eqIgnoreCase(rd.name, "src")) {
                        ff.src_url = pickFontFaceSrcUrl(rd.value, base_dir);
                    } else if (eqIgnoreCase(rd.name, "font-weight")) {
                        const std::string_view wv = trimSpace(rd.value);
                        int32_t wi = 0;
                        if (eqIgnoreCase(wv, "bold")) ff.weight = 700;
                        else if (eqIgnoreCase(wv, "normal")) ff.weight = 400;
                        else if (parseIntExact(wv, &wi) && wi >= 100 && wi <= 1000) {
                            ff.weight = static_cast<uint16_t>(wi);
                        }
                    } else if (eqIgnoreCase(rd.name, "font-style")) {
                        const std::string_view sv = trimSpace(rd.value);
                        if (eqIgnoreCase(sv, "italic") || eqIgnoreCase(sv, "oblique")) {
                            ff.italic = true;
                        }
                    }
                }
                if (!ff.family.empty() && !ff.src_url.empty()) {
                    font_faces_.push_back(std::move(ff));
                }
            } else if (startsWithCI(head, "@media")) {
                const std::string_view mq_expr = trimSpace(head.substr(6));
                const uint32_t mq_idx = static_cast<uint32_t>(media_queries_.size());
                media_queries_.push_back(parseMediaQueryHeader(mq_expr));
                parseBlock(body, atoms, base_dir, mq_idx, order);
            } else if (startsWithCI(head, "@keyframes") || startsWithCI(head, "@-webkit-keyframes")) {
                const size_t pref_len = startsWithCI(head, "@-webkit-keyframes") ? 18u : 10u;
                const std::string kf_name = stripCssQuotes(trimSpace(head.substr(pref_len)));
                if (!kf_name.empty()) {
                    KeyframesRuleV2 kf{};
                    kf.name = kf_name;
                    size_t ki = 0;
                    const size_t kn = body.size();
                    while (ki < kn) {
                        ki = skipWsAndComments(body, ki);
                        if (ki >= kn) break;
                        const size_t ks = ki;
                        while (ki < kn && body[ki] != '{') ++ki;
                        if (ki >= kn) break;
                        const std::string_view sel_str = trimSpace(body.substr(ks, ki - ks));
                        ++ki; // skip '{'
                        const size_t bs = ki;
                        int kd = 1;
                        while (ki < kn && kd > 0) {
                            if (body[ki] == '{') ++kd;
                            else if (body[ki] == '}') --kd;
                            ++ki;
                        }
                        const size_t be = (kd == 0) ? (ki - 1) : ki;
                        const std::string_view kbody = body.substr(bs, be - bs);
                        const uint32_t d_off = static_cast<uint32_t>(declarations_.size());
                        compileDeclarations(kbody, atoms, string_arena_, declarations_);
                        const uint32_t d_cnt = static_cast<uint32_t>(declarations_.size()) - d_off;
                        if (d_cnt > 0u) {
                            std::vector<std::string_view> stops;
                            splitTopLevelComma(sel_str, stops);
                            for (std::string_view st : stops) {
                                st = trimSpace(st);
                                float pct = -1.0f;
                                if (eqIgnoreCase(st, "from")) {
                                    pct = 0.0f;
                                } else if (eqIgnoreCase(st, "to")) {
                                    pct = 1.0f;
                                } else if (!st.empty() && st.back() == '%') {
                                    float v = 0.0f;
                                    if (parseFloatExact(st.substr(0, st.size() - 1), &v)) {
                                        pct = std::clamp(v * 0.01f, 0.0f, 1.0f);
                                    }
                                }
                                if (pct >= 0.0f) {
                                    kf.stops.push_back(KeyframeStopV2{pct, d_off, d_cnt});
                                }
                            }
                        }
                    }
                    if (!kf.stops.empty()) {
                        std::stable_sort(kf.stops.begin(), kf.stops.end(),
                                         [](const KeyframeStopV2& a, const KeyframeStopV2& b) {
                                             return a.offset < b.offset;
                                         });
                        keyframes_.push_back(std::move(kf));
                    }
                }
            }
            continue;
        }

        std::vector<CompiledSelector> sels;
        if (!parseSelectorList(head, atoms, sels)) continue;

        // Collect CSS custom properties (--var: value) for BOTH :root fallback AND element-scoped rules.
        uint32_t cp_off = static_cast<uint32_t>(custom_prop_entries_.size());
        uint16_t cp_cnt = 0;
        if (body.find("--") != std::string_view::npos) {
            bool collects_root_vars = false;
            if (media_query_index == UINT32_MAX) {
                for (const CompiledSelector& sel : sels) {
                    if (sel.steps.size() == 1 && sel.pseudo_element == DONG_PSEUDO_NONE) {
                        const SelectorStep& st = sel.steps[0];
                        const bool unqualified = st.id == DONG_ATOM_INVALID &&
                                                 st.classes.empty() && st.attrs.empty();
                        if (unqualified &&
                            ((st.pseudo_mask == kPseudoRoot) ||
                             (st.pseudo_mask == kPseudoNone &&
                              (st.universal || st.tag == static_cast<DongAtomId>(BuiltinAtom::Html))))) {
                            collects_root_vars = true;
                            break;
                        }
                    }
                }
            }
            std::vector<RawDeclaration> raws;
            tokenizeDeclarations(body, raws);
            for (const RawDeclaration& rd : raws) {
                if (rd.name.size() > 2 && rd.name[0] == '-' && rd.name[1] == '-') {
                    if (collects_root_vars) {
                        root_custom_props_[std::string(rd.name)] = std::string(rd.value);
                    }
                    CustomPropEntryV2 entry{};
                    entry.name_offset = static_cast<uint32_t>(string_arena_.size());
                    entry.name_len = static_cast<uint16_t>(std::min<size_t>(rd.name.size(), UINT16_MAX));
                    string_arena_.append(rd.name.data(), entry.name_len);
                    entry.val_offset = static_cast<uint32_t>(string_arena_.size());
                    entry.val_len = static_cast<uint32_t>(rd.value.size());
                    string_arena_.append(rd.value.data(), rd.value.size());
                    custom_prop_entries_.push_back(entry);
                    if (cp_cnt < UINT16_MAX) ++cp_cnt;
                }
            }
        }

        const uint32_t decl_off = static_cast<uint32_t>(declarations_.size());
        compileDeclarations(body, atoms, string_arena_, declarations_);
        const uint32_t decl_cnt = static_cast<uint32_t>(declarations_.size()) - decl_off;
        if (decl_cnt == 0 && cp_cnt == 0) continue;

        for (CompiledSelector& sel : sels) {
            const uint32_t ridx = static_cast<uint32_t>(rules_.size());
            CSSRuleV2 rule{};
            rule.selector = std::move(sel);
            rule.decl_offset = decl_off;
            rule.decl_count = decl_cnt;
            rule.source_order = order++;
            rule.media_query_index = media_query_index;
            rule.custom_prop_offset = cp_off;
            rule.custom_prop_count = cp_cnt;
            rules_.push_back(std::move(rule));
            indexRule(ridx);
        }
    }
}

void StyleSheetV2::collectMatchingRules(const DOMArena& arena,
                                        DongNodeHandle node,
                                        AncestorBloomFilter ancestor_bloom,
                                        std::vector<MatchedRule>& out,
                                        MatchStats* stats,
                                        float viewport_w,
                                        float viewport_h) const {
    out.clear();
    const ElementData* e = arena.getElement(node);
    if (!e) return;

    auto checkBucket = [&](const std::vector<uint32_t>& bucket) {
        for (uint32_t ridx : bucket) {
            const CSSRuleV2& r = rules_[ridx];
            if (stats) ++stats->candidates_checked;
            if (r.selector.pseudo_element != DONG_PSEUDO_NONE) continue;
            if (r.media_query_index != UINT32_MAX) {
                if (r.media_query_index >= media_queries_.size()) continue;
                const float vw = viewport_w > 0.0f ? viewport_w : 800.0f;
                const float vh = viewport_h > 0.0f ? viewport_h : 600.0f;
                if (!media_queries_[r.media_query_index].matches(vw, vh)) continue;
            }
            if (r.selector.ancestor_bloom_mask != 0 && ancestor_bloom.bits != 0 &&
                !ancestor_bloom.mayContain(r.selector.ancestor_bloom_mask)) {
                if (stats) ++stats->bloom_pruned;
                continue;
            }
            if (matchStepRecursive(arena, node, r.selector, 0)) {
                if (stats) ++stats->matched;
                out.push_back(MatchedRule{ridx, r.selector.specificity, r.source_order});
            }
        }
    };

    if (e->id_atom != DONG_ATOM_INVALID) {
        if (auto it = by_id_.find(e->id_atom); it != by_id_.end()) checkBucket(it->second);
    }
    for (DongAtomId cls : arena.classes(node)) {
        if (auto it = by_class_.find(cls); it != by_class_.end()) checkBucket(it->second);
    }
    if (e->tag != DONG_ATOM_INVALID) {
        if (auto it = by_tag_.find(e->tag); it != by_tag_.end()) checkBucket(it->second);
    }
    checkBucket(universal_);

    std::sort(out.begin(), out.end(), [](const MatchedRule& a, const MatchedRule& b) {
        if (a.specificity != b.specificity) return a.specificity < b.specificity;
        return a.source_order < b.source_order;
    });
}

void StyleSheetV2::collectMatchingPseudoRules(const DOMArena& arena,
                                              DongNodeHandle node,
                                              uint8_t pseudo_element,
                                              AncestorBloomFilter ancestor_bloom,
                                              std::vector<MatchedRule>& out,
                                              float viewport_w,
                                              float viewport_h) const {
    out.clear();
    if (pseudo_element == DONG_PSEUDO_NONE) return;
    const ElementData* e = arena.getElement(node);
    if (!e) return;

    auto checkBucket = [&](const std::vector<uint32_t>& bucket) {
        for (uint32_t ridx : bucket) {
            const CSSRuleV2& r = rules_[ridx];
            if (r.selector.pseudo_element != pseudo_element) continue;
            if (r.media_query_index != UINT32_MAX) {
                if (r.media_query_index >= media_queries_.size()) continue;
                const float vw = viewport_w > 0.0f ? viewport_w : 800.0f;
                const float vh = viewport_h > 0.0f ? viewport_h : 600.0f;
                if (!media_queries_[r.media_query_index].matches(vw, vh)) continue;
            }
            if (r.selector.ancestor_bloom_mask != 0 && ancestor_bloom.bits != 0 &&
                !ancestor_bloom.mayContain(r.selector.ancestor_bloom_mask)) {
                continue;
            }
            if (matchStepRecursive(arena, node, r.selector, 0)) {
                out.push_back(MatchedRule{ridx, r.selector.specificity, r.source_order});
            }
        }
    };

    if (e->id_atom != DONG_ATOM_INVALID) {
        if (auto it = by_id_.find(e->id_atom); it != by_id_.end()) checkBucket(it->second);
    }
    for (DongAtomId cls : arena.classes(node)) {
        if (auto it = by_class_.find(cls); it != by_class_.end()) checkBucket(it->second);
    }
    if (e->tag != DONG_ATOM_INVALID) {
        if (auto it = by_tag_.find(e->tag); it != by_tag_.end()) checkBucket(it->second);
    }
    checkBucket(universal_);

    std::sort(out.begin(), out.end(), [](const MatchedRule& a, const MatchedRule& b) {
        if (a.specificity != b.specificity) return a.specificity < b.specificity;
        return a.source_order < b.source_order;
    });
}

void StyleSheetV2::computeCascade(const DOMArena& arena,
                                  DongNodeHandle node,
                                  AncestorBloomFilter ancestor_bloom,
                                  AtomTable& atoms,
                                  ComputedStyleCore& out_style,
                                  PropertyBitset* out_set_mask,
                                  PropertyBitset* out_important_mask,
                                  MatchStats* stats) const {
    std::vector<MatchedRule> matched;
    collectMatchingRules(arena, node, ancestor_bloom, matched, stats);

    PropertyBitset local_imp{};
    PropertyBitset* imp = out_important_mask ? out_important_mask : &local_imp;

    StyleResolveContext rctx{};
    rctx.custom_props = root_custom_props_.empty() ? nullptr : &root_custom_props_;

    // Pass 1: normal declarations (in ascending specificity, source_order)
    for (const MatchedRule& mr : matched) {
        const CSSRuleV2& r = rules_[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const CSSDeclaration& d = declarations_[r.decl_offset + k];
            if (d.isImportant()) continue;
            if (out_set_mask) out_set_mask->set(d.prop_id);
            if (!imp->test(d.prop_id)) {
                applyDeclaration(d, string_arena_, atoms, out_style, &rctx);
            }
        }
    }
    // Pass 2: !important declarations override normal declarations
    for (const MatchedRule& mr : matched) {
        const CSSRuleV2& r = rules_[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const CSSDeclaration& d = declarations_[r.decl_offset + k];
            if (!d.isImportant()) continue;
            if (out_set_mask) out_set_mask->set(d.prop_id);
            imp->set(d.prop_id);
            applyDeclaration(d, string_arena_, atoms, out_style, &rctx);
        }
    }
}

} // namespace dong::dom
