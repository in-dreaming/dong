#include "style_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dong::dom {

namespace {

inline int hexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

inline std::string_view lowerInto(std::string_view sv, char* buf, size_t cap) noexcept {
    const size_t n = std::min(sv.size(), cap);
    for (size_t i = 0; i < n; ++i) buf[i] = css_detail::asciiLower(sv[i]);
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
        while (pos < s.size() && css_detail::isAsciiSpace(s[pos])) ++pos;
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
                lhs.px = lhs.num;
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
                    lhs.px = lhs.num;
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
                    lhs.px = lhs.num;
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
        if (pos + 5 <= s.size() && css_detail::startsWithCI(s.substr(pos, 5), "calc(")) {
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
        const size_t start = pos;
        bool has_digit = false;
        while (pos < s.size() && (s[pos] >= '0' && s[pos] <= '9')) { has_digit = true; ++pos; }
        if (pos < s.size() && s[pos] == '.') {
            ++pos;
            while (pos < s.size() && (s[pos] >= '0' && s[pos] <= '9')) { has_digit = true; ++pos; }
        }
        if (!has_digit) return {};
        float val = 0.0f;
        if (!css_detail::parseFloatExact(s.substr(start, pos - start), &val)) return {};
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
        } else if (css_detail::eqIgnoreCase(unit, "px")) {
            out.px = val;
        } else if (css_detail::eqIgnoreCase(unit, "pt")) {
            out.px = val * (96.0f / 72.0f);
        } else if (css_detail::eqIgnoreCase(unit, "in")) {
            out.px = val * 96.0f;
        } else if (css_detail::eqIgnoreCase(unit, "cm")) {
            out.px = val * (96.0f / 2.54f);
        } else if (css_detail::eqIgnoreCase(unit, "mm")) {
            out.px = val * (96.0f / 25.4f);
        } else if (css_detail::eqIgnoreCase(unit, "em")) {
            out.px = val * font_size;
        } else if (css_detail::eqIgnoreCase(unit, "rem")) {
            out.px = val * (ctx ? ctx->root_font_size : 16.0f);
        } else if (css_detail::eqIgnoreCase(unit, "vw")) {
            out.px = val * 0.01f * (ctx ? ctx->viewport_w : 800.0f);
        } else if (css_detail::eqIgnoreCase(unit, "vh")) {
            out.px = val * 0.01f * (ctx ? ctx->viewport_h : 600.0f);
        } else if (css_detail::eqIgnoreCase(unit, "vmin")) {
            const float vw = ctx ? ctx->viewport_w : 800.0f;
            const float vh = ctx ? ctx->viewport_h : 600.0f;
            out.px = val * 0.01f * std::min(vw, vh);
        } else if (css_detail::eqIgnoreCase(unit, "vmax")) {
            const float vw = ctx ? ctx->viewport_w : 800.0f;
            const float vh = ctx ? ctx->viewport_h : 600.0f;
            out.px = val * 0.01f * std::max(vw, vh);
        } else {
            return {};
        }
        return out;
    }
};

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

inline std::string normalizeRelativePath(std::string_view base_dir, std::string_view rel) {
    std::string combined;
    if (!rel.empty() && (rel.front() == '/' || (rel.size() >= 2 && rel[1] == ':') ||
                         css_detail::startsWithCI(rel, "http://") ||
                         css_detail::startsWithCI(rel, "https://") ||
                         css_detail::startsWithCI(rel, "data:"))) {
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
    if (const size_t q = url.find_first_of("?#"); q != std::string_view::npos) {
        url = url.substr(0, q);
    }
    auto endsWithCI = [&](std::string_view suf) noexcept {
        return url.size() >= suf.size() && css_detail::eqIgnoreCase(url.substr(url.size() - suf.size()), suf);
    };
    return endsWithCI(".ttf") || endsWithCI(".otf") || endsWithCI(".ttc") || endsWithCI(".otc");
}

template <typename T>
inline void expandBox4(const T* src, size_t count, T dst[4]) noexcept {
    if (count == 1) {
        dst[0] = dst[1] = dst[2] = dst[3] = src[0];
    } else if (count == 2) {
        dst[0] = dst[2] = src[0];
        dst[1] = dst[3] = src[1];
    } else if (count == 3) {
        dst[0] = src[0];
        dst[1] = dst[3] = src[1];
        dst[2] = src[2];
    } else if (count >= 4) {
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
        dst[3] = src[3];
    }
}

} // namespace

// ============================================================================
// css_detail cross-TU parsing primitives
// ============================================================================

namespace css_detail {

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

bool startsWithCI(std::string_view sv, std::string_view prefix) noexcept {
    return sv.size() >= prefix.size() && eqIgnoreCase(sv.substr(0, prefix.size()), prefix);
}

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
        ++i;
    }
}

bool parseFloatExact(std::string_view sv, float* out, std::string_view* rest) noexcept {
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

bool parseAngleDeg(std::string_view tok, float* out_deg) noexcept {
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

bool isColorProperty(DongPropertyId prop) noexcept {
    switch (prop) {
    case DONG_PROP_COLOR:
    case DONG_PROP_BACKGROUND_COLOR:
    case DONG_PROP_BORDER_COLOR:
    case DONG_PROP_BORDER_TOP_COLOR:
    case DONG_PROP_BORDER_RIGHT_COLOR:
    case DONG_PROP_BORDER_BOTTOM_COLOR:
    case DONG_PROP_BORDER_LEFT_COLOR:
    case DONG_PROP_BORDER_INLINE_START_COLOR:
    case DONG_PROP_BORDER_INLINE_END_COLOR:
    case DONG_PROP_BORDER_BLOCK_START_COLOR:
    case DONG_PROP_BORDER_BLOCK_END_COLOR:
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
    case DONG_PROP_TEXT_DECORATION_THICKNESS:
    case DONG_PROP_BORDER_WIDTH:
    case DONG_PROP_BORDER_TOP_WIDTH:
    case DONG_PROP_BORDER_RIGHT_WIDTH:
    case DONG_PROP_BORDER_BOTTOM_WIDTH:
    case DONG_PROP_BORDER_LEFT_WIDTH:
    case DONG_PROP_BORDER_INLINE_START_WIDTH:
    case DONG_PROP_BORDER_INLINE_END_WIDTH:
    case DONG_PROP_BORDER_BLOCK_START_WIDTH:
    case DONG_PROP_BORDER_BLOCK_END_WIDTH:
    case DONG_PROP_BORDER_RADIUS:
    case DONG_PROP_BORDER_TOP_LEFT_RADIUS:
    case DONG_PROP_BORDER_TOP_RIGHT_RADIUS:
    case DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS:
    case DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS:
    case DONG_PROP_OUTLINE_WIDTH:
    case DONG_PROP_OUTLINE_OFFSET:
    case DONG_PROP_PERSPECTIVE:
        return true;
    default:
        return false;
    }
}

float resolveLengthPxCtx(CompactLength l,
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
    if (ctx && ctx->out_used_pct_calc) {
        *ctx->out_used_pct_calc = true;
    }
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

bool parseLengthOrCalc(std::string_view tok,
                       DongPropertyId prop_id,
                       float font_size,
                       const StyleResolveContext* ctx,
                       CompactLength* out_len) {
    if (parseCompactLength(tok, out_len)) return true;
    return tryEvalCalcToLength(tok, prop_id, font_size, ctx, out_len);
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

bool parsePosKeywordOrPct(std::string_view tok, bool is_y, float* out_norm) noexcept {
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

bool parseBorderStyleKeyword(std::string_view tok, uint8_t* out_style) noexcept {
    uint16_t ev = 0;
    if (parseEnumKeyword(DONG_PROP_BORDER_STYLE, tok, &ev)) {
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
    if (parseLengthOrCalc(tok, DONG_PROP_BORDER_WIDTH, cur_font_size, ctx, &len) &&
        (len.isPx() || len.unit() == LengthUnit::Em || len.unit() == LengthUnit::Rem ||
         len.unit() == LengthUnit::Vw || len.unit() == LengthUnit::Vh ||
         len.unit() == LengthUnit::Vmin || len.unit() == LengthUnit::Vmax)) {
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
        if (len_cnt < 4 && parseLengthOrCalc(t, DONG_PROP_BOX_SHADOW, cur_font_size, ctx, &l) &&
            !l.isAuto() && !l.isNone() && !l.isPercent()) {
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

void syncTransformMatrixFromScalars(StyleRareData& r) noexcept {
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float rad = r.transform_rotate * kDegToRad;
    const float cs = std::cos(rad);
    const float sn = std::sin(rad);
    const float tkx = std::tan(r.transform_skew_x * kDegToRad);
    const float tky = std::tan(r.transform_skew_y * kDegToRad);
    const float sx = r.transform_sx;
    const float sy = r.transform_sy;

    const float k00 = sx;
    const float k01 = tkx * sy;
    const float k10 = tky * sx;
    const float k11 = sy;

    r.transform_matrix[0] = cs * k00 - sn * k10;
    r.transform_matrix[1] = sn * k00 + cs * k10;
    r.transform_matrix[2] = cs * k01 - sn * k11;
    r.transform_matrix[3] = sn * k01 + cs * k11;
    r.transform_matrix[4] = r.transform_tx_pct ? 0.0f : r.transform_tx;
    r.transform_matrix[5] = r.transform_ty_pct ? 0.0f : r.transform_ty;
    r.transform_e_pct[0] = r.transform_tx_pct ? (r.transform_tx * 0.01f) : 0.0f;
    r.transform_e_pct[1] = 0.0f;
    r.transform_f_pct[0] = 0.0f;
    r.transform_f_pct[1] = r.transform_ty_pct ? (r.transform_ty * 0.01f) : 0.0f;

    const bool is_identity =
        std::fabs(r.transform_matrix[0] - 1.0f) < 1e-5f &&
        std::fabs(r.transform_matrix[1]) < 1e-5f &&
        std::fabs(r.transform_matrix[2]) < 1e-5f &&
        std::fabs(r.transform_matrix[3] - 1.0f) < 1e-5f &&
        std::fabs(r.transform_matrix[4]) < 1e-5f &&
        std::fabs(r.transform_matrix[5]) < 1e-5f &&
        std::fabs(r.transform_e_pct[0]) < 1e-5f &&
        std::fabs(r.transform_f_pct[1]) < 1e-5f;
    r.has_transform_matrix = is_identity ? 0u : 1u;
}

void parseTransformValue(std::string_view raw,
                         float cur_font_size,
                         const StyleResolveContext* ctx,
                         StyleRareData& r) {
    r.transform_matrix[0] = 1.0f;
    r.transform_matrix[1] = 0.0f;
    r.transform_matrix[2] = 0.0f;
    r.transform_matrix[3] = 1.0f;
    r.transform_matrix[4] = 0.0f;
    r.transform_matrix[5] = 0.0f;
    r.transform_e_pct[0] = 0.0f;
    r.transform_e_pct[1] = 0.0f;
    r.transform_f_pct[0] = 0.0f;
    r.transform_f_pct[1] = 0.0f;
    r.has_transform_matrix = 0;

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

    // 2D 3x2 affine matrix M = [a, b, c, d, e, f] with % translation basis:
    // e(W, H) = e_px + e_w * W + e_h * H
    // f(W, H) = f_px + f_w * W + f_h * H
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0;
    double e_px = 0.0, f_px = 0.0;
    double e_w = 0.0, e_h = 0.0;
    double f_w = 0.0, f_h = 0.0;
    bool parsed_any = false;

    auto mulRightAffine = [&](double oa, double ob, double oc, double od, double oe, double of) {
        e_px += a * oe + c * of;
        f_px += b * oe + d * of;
        const double na = a * oa + c * ob;
        const double nb = b * oa + d * ob;
        const double nc = a * oc + c * od;
        const double nd = b * oc + d * od;
        a = na; b = nb; c = nc; d = nd;
        parsed_any = true;
    };

    auto mulRightTranslate = [&](double tx_px, double tx_w_frac, double ty_px, double ty_h_frac) {
        e_px += a * tx_px + c * ty_px;
        e_w  += a * tx_w_frac;
        e_h  += c * ty_h_frac;
        f_px += b * tx_px + d * ty_px;
        f_w  += b * tx_w_frac;
        f_h  += d * ty_h_frac;
        parsed_any = true;
    };

    auto parseTranslateAxis = [&](std::string_view tok, DongPropertyId axis_prop,
                                  double& out_px, double& out_pct_frac) -> bool {
        out_px = 0.0;
        out_pct_frac = 0.0;
        CompactLength l{};
        if (!parseLengthOrCalc(tok, axis_prop, cur_font_size, ctx, &l)) return false;
        if (l.isPercent()) {
            out_pct_frac = static_cast<double>(l.value()) * 0.01;
        } else {
            out_px = static_cast<double>(resolveLengthPxCtx(l, cur_font_size, ctx));
        }
        return true;
    };

    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;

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

        if (eqIgnoreCase(fname, "matrix")) {
            if (args.size() == 6) {
                float m[6]{};
                bool ok = true;
                for (int k = 0; k < 6; ++k) {
                    if (!parseFloatExact(args[static_cast<size_t>(k)], &m[k])) { ok = false; break; }
                }
                if (ok) {
                    mulRightAffine(m[0], m[1], m[2], m[3], m[4], m[5]);
                }
            }
        } else if (eqIgnoreCase(fname, "translate") || eqIgnoreCase(fname, "translate3d")) {
            double tx_px = 0.0, tx_w = 0.0, ty_px = 0.0, ty_h = 0.0;
            if (parseTranslateAxis(args[0], DONG_PROP_LEFT, tx_px, tx_w)) {
                if (args.size() >= 2) {
                    (void)parseTranslateAxis(args[1], DONG_PROP_TOP, ty_px, ty_h);
                }
                mulRightTranslate(tx_px, tx_w, ty_px, ty_h);
            }
        } else if (eqIgnoreCase(fname, "translatex")) {
            double tx_px = 0.0, tx_w = 0.0;
            if (parseTranslateAxis(args[0], DONG_PROP_LEFT, tx_px, tx_w)) {
                mulRightTranslate(tx_px, tx_w, 0.0, 0.0);
            }
        } else if (eqIgnoreCase(fname, "translatey")) {
            double ty_px = 0.0, ty_h = 0.0;
            if (parseTranslateAxis(args[0], DONG_PROP_TOP, ty_px, ty_h)) {
                mulRightTranslate(0.0, 0.0, ty_px, ty_h);
            }
        } else if (eqIgnoreCase(fname, "scale") || eqIgnoreCase(fname, "scale3d")) {
            float sx = 1.0f, sy = 1.0f;
            if (parseFloatExact(args[0], &sx)) {
                sy = (args.size() >= 2 && parseFloatExact(args[1], &sy)) ? sy : sx;
                mulRightAffine(sx, 0.0, 0.0, sy, 0.0, 0.0);
            }
        } else if (eqIgnoreCase(fname, "scalex")) {
            float sx = 1.0f;
            if (parseFloatExact(args[0], &sx)) {
                mulRightAffine(sx, 0.0, 0.0, 1.0, 0.0, 0.0);
            }
        } else if (eqIgnoreCase(fname, "scaley")) {
            float sy = 1.0f;
            if (parseFloatExact(args[0], &sy)) {
                mulRightAffine(1.0, 0.0, 0.0, sy, 0.0, 0.0);
            }
        } else if (eqIgnoreCase(fname, "rotate") || eqIgnoreCase(fname, "rotatez")) {
            float deg = 0.0f;
            if (parseAngleDeg(args[0], &deg)) {
                const double rad = static_cast<double>(deg) * kDegToRad;
                const double cs = std::cos(rad);
                const double sn = std::sin(rad);
                mulRightAffine(cs, sn, -sn, cs, 0.0, 0.0);
            }
        } else if (eqIgnoreCase(fname, "skew")) {
            float dx = 0.0f, dy = 0.0f;
            if (parseAngleDeg(args[0], &dx)) {
                if (args.size() >= 2) (void)parseAngleDeg(args[1], &dy);
                mulRightAffine(1.0, std::tan(static_cast<double>(dy) * kDegToRad),
                               std::tan(static_cast<double>(dx) * kDegToRad), 1.0, 0.0, 0.0);
            }
        } else if (eqIgnoreCase(fname, "skewx")) {
            float deg = 0.0f;
            if (parseAngleDeg(args[0], &deg)) {
                mulRightAffine(1.0, 0.0, std::tan(static_cast<double>(deg) * kDegToRad), 1.0, 0.0, 0.0);
            }
        } else if (eqIgnoreCase(fname, "skewy")) {
            float deg = 0.0f;
            if (parseAngleDeg(args[0], &deg)) {
                mulRightAffine(1.0, std::tan(static_cast<double>(deg) * kDegToRad), 0.0, 1.0, 0.0, 0.0);
            }
        }
    }

    if (!parsed_any) return;

    r.transform_matrix[0] = static_cast<float>(a);
    r.transform_matrix[1] = static_cast<float>(b);
    r.transform_matrix[2] = static_cast<float>(c);
    r.transform_matrix[3] = static_cast<float>(d);
    r.transform_matrix[4] = static_cast<float>(e_px);
    r.transform_matrix[5] = static_cast<float>(f_px);
    r.transform_e_pct[0] = static_cast<float>(e_w);
    r.transform_e_pct[1] = static_cast<float>(e_h);
    r.transform_f_pct[0] = static_cast<float>(f_w);
    r.transform_f_pct[1] = static_cast<float>(f_h);
    r.has_transform_matrix = 1u;

    // Synchronize scalar decomposition fields for PainterV2 / AnimationControllerV2 compatibility:
    // Reconstructs [a, b; c, d] = R(rotate) * [sx, tan(skew_x)*sy; 0, sy].
    const bool pure_linear_identity =
        std::fabs(a - 1.0) < 1e-6 && std::fabs(b) < 1e-6 &&
        std::fabs(c) < 1e-6 && std::fabs(d - 1.0) < 1e-6;
    if (std::fabs(e_h) < 1e-6 && std::fabs(f_w) < 1e-6) {
        if (std::fabs(e_w) > 1e-6 && std::fabs(e_px) < 1e-6) {
            r.transform_tx = static_cast<float>(e_w * 100.0);
            r.transform_tx_pct = 1;
        } else {
            r.transform_tx = static_cast<float>(e_px);
            r.transform_tx_pct = 0;
        }
        if (std::fabs(f_h) > 1e-6 && std::fabs(f_px) < 1e-6) {
            r.transform_ty = static_cast<float>(f_h * 100.0);
            r.transform_ty_pct = 1;
        } else {
            r.transform_ty = static_cast<float>(f_px);
            r.transform_ty_pct = 0;
        }
    } else {
        r.transform_tx = static_cast<float>(e_px);
        r.transform_ty = static_cast<float>(f_px);
        r.transform_tx_pct = 0;
        r.transform_ty_pct = 0;
    }
    if (pure_linear_identity && std::fabs(e_h) < 1e-6 && std::fabs(f_w) < 1e-6) {
        return;
    }

    const double sx = std::hypot(a, b);
    if (sx < 1e-7) {
        r.transform_sx = 0.0f;
        r.transform_sy = static_cast<float>(std::hypot(c, d));
        r.transform_rotate = 0.0f;
        r.transform_skew_x = 0.0f;
        r.transform_skew_y = 0.0f;
    } else {
        const double cs = a / sx;
        const double sn = b / sx;
        const double sy = -sn * c + cs * d;
        const double shear = cs * c + sn * d; // = tan(skew_x) * sy
        r.transform_sx = static_cast<float>(sx);
        r.transform_sy = static_cast<float>(sy);
        r.transform_rotate = static_cast<float>(std::atan2(b, a) * kRadToDeg);
        r.transform_skew_x = (std::fabs(sy) > 1e-7)
                                 ? static_cast<float>(std::atan(shear / sy) * kRadToDeg)
                                 : 0.0f;
        r.transform_skew_y = 0.0f;
    }
}

void parseBorderImageSliceValue(std::string_view raw, StyleRareData& r, bool allow_fill_reset) {
    std::vector<std::string_view> toks;
    splitWhitespace(raw, toks);
    if (toks.empty()) return;

    float vals[4]{};
    uint8_t pcts[4]{};
    size_t cnt = 0;
    bool saw_fill = false;

    for (std::string_view t : toks) {
        if (eqIgnoreCase(t, "fill")) {
            saw_fill = true;
            continue;
        }
        if (cnt >= 4) continue;
        float v = 0.0f;
        std::string_view unit;
        if (parseFloatExact(t, &v, &unit)) {
            unit = trimSpace(unit);
            if (unit.empty()) {
                vals[cnt] = std::max(0.0f, v);
                pcts[cnt] = 0u;
                ++cnt;
            } else if (unit == "%") {
                vals[cnt] = std::max(0.0f, v);
                pcts[cnt] = 1u;
                ++cnt;
            }
        }
    }

    if (cnt > 0) {
        expandBox4(vals, cnt, r.border_image_slice);
        expandBox4(pcts, cnt, r.border_image_slice_pct);
    }
    if (saw_fill) {
        r.border_image_fill = 1u;
    } else if (allow_fill_reset) {
        r.border_image_fill = 0u;
    }
}

void parseBorderImageWidthValue(std::string_view raw,
                                float cur_font_size,
                                const StyleResolveContext* ctx,
                                StyleRareData& r) {
    std::vector<std::string_view> toks;
    splitWhitespace(raw, toks);
    if (toks.empty()) return;

    float vals[4]{};
    uint8_t units[4]{};
    size_t cnt = 0;

    for (std::string_view t : toks) {
        if (cnt >= 4) break;
        if (eqIgnoreCase(t, "auto")) {
            vals[cnt] = 0.0f;
            units[cnt] = 3u;
            ++cnt;
            continue;
        }
        float fv = 0.0f;
        std::string_view rest;
        if (parseFloatExact(t, &fv, &rest) && trimSpace(rest).empty()) {
            vals[cnt] = std::max(0.0f, fv);
            units[cnt] = 0u; // multiple of border-width
            ++cnt;
            continue;
        }
        CompactLength cl{};
        if (parseLengthOrCalc(t, DONG_PROP_BORDER_WIDTH, cur_font_size, ctx, &cl)) {
            if (cl.isPercent()) {
                vals[cnt] = std::max(0.0f, cl.value());
                units[cnt] = 2u;
                ++cnt;
            } else if (!cl.isAuto() && !cl.isNone()) {
                vals[cnt] = std::max(0.0f, resolveLengthPxCtx(cl, cur_font_size, ctx));
                units[cnt] = 1u;
                ++cnt;
            }
        }
    }

    if (cnt > 0) {
        expandBox4(vals, cnt, r.border_image_width);
        expandBox4(units, cnt, r.border_image_width_unit);
    }
}

void parseBorderImageRepeatValue(std::string_view raw, StyleRareData& r) {
    std::vector<std::string_view> toks;
    splitWhitespace(raw, toks);
    if (toks.empty()) return;
    uint16_t h = 0, v = 0;
    if (parseEnumKeyword(DONG_PROP_BORDER_IMAGE_REPEAT, toks[0], &h)) {
        r.border_image_repeat_h = static_cast<uint8_t>(h);
        if (toks.size() >= 2 && parseEnumKeyword(DONG_PROP_BORDER_IMAGE_REPEAT, toks[1], &v)) {
            r.border_image_repeat_v = static_cast<uint8_t>(v);
        } else {
            r.border_image_repeat_v = static_cast<uint8_t>(h);
        }
    }
}

void parseBorderImageShorthand(std::string_view raw,
                               AtomTable& atoms,
                               float cur_font_size,
                               const StyleResolveContext* ctx,
                               StyleRareData& r) {
    // Reset to CSS Backgrounds 3 §6 initial values before applying shorthand components.
    r.border_image_source = DONG_ATOM_INVALID;
    for (int k = 0; k < 4; ++k) {
        r.border_image_slice[k] = 100.0f;
        r.border_image_slice_pct[k] = 1u;
        r.border_image_width[k] = 1.0f;
        r.border_image_width_unit[k] = 0u;
    }
    r.border_image_repeat_h = DONG_BORDER_IMAGE_REPEAT_STRETCH;
    r.border_image_repeat_v = DONG_BORDER_IMAGE_REPEAT_STRETCH;
    r.border_image_fill = 0u;

    raw = trimSpace(raw);
    if (raw.empty() || eqIgnoreCase(raw, "none")) return;

    // Split top-level '/' sections: [before_slash] [/ width_part [/ outset_part]]
    std::vector<std::string_view> slash_parts;
    {
        size_t i = 0;
        const size_t n = raw.size();
        while (i <= n) {
            const size_t start = i;
            int paren = 0;
            char quote = '\0';
            while (i < n) {
                const char c = raw[i];
                if (quote != '\0') {
                    if (c == '\\' && i + 1 < n) { i += 2; continue; }
                    if (c == quote) quote = '\0';
                } else if (c == '\'' || c == '"') {
                    quote = c;
                } else if (c == '(') {
                    ++paren;
                } else if (c == ')' && paren > 0) {
                    --paren;
                } else if (c == '/' && paren == 0) {
                    break;
                }
                ++i;
            }
            slash_parts.push_back(trimSpace(raw.substr(start, i - start)));
            if (i >= n) break;
            ++i;
        }
    }

    std::vector<std::string_view> slice_tokens;
    std::vector<std::string_view> repeat_tokens;

    auto classifyToken = [&](std::string_view tok) {
        if (eqIgnoreCase(tok, "none")) {
            r.border_image_source = DONG_ATOM_INVALID;
            return;
        }
        if (eqIgnoreCase(tok, "fill")) {
            r.border_image_fill = 1u;
            return;
        }
        uint16_t rep = 0;
        if (parseEnumKeyword(DONG_PROP_BORDER_IMAGE_REPEAT, tok, &rep)) {
            repeat_tokens.push_back(tok);
            return;
        }
        if (startsWithCI(tok, "url(") || startsWithCI(tok, "linear-gradient(") ||
            startsWithCI(tok, "repeating-linear-gradient(") ||
            startsWithCI(tok, "radial-gradient(") ||
            startsWithCI(tok, "repeating-radial-gradient(") ||
            startsWithCI(tok, "conic-gradient(") ||
            startsWithCI(tok, "repeating-conic-gradient(")) {
            r.border_image_source = atoms.intern(tok);
            return;
        }
        float v = 0.0f;
        std::string_view unit;
        if (parseFloatExact(tok, &v, &unit)) {
            unit = trimSpace(unit);
            if (unit.empty() || unit == "%") {
                slice_tokens.push_back(tok);
            }
        }
    };

    if (!slash_parts.empty()) {
        std::vector<std::string_view> toks;
        splitWhitespace(slash_parts[0], toks);
        for (std::string_view t : toks) classifyToken(t);
    }

    if (slash_parts.size() >= 2) {
        // Middle/last slash section may carry trailing repeat/source tokens after width/outset.
        for (size_t sp = 1; sp < slash_parts.size(); ++sp) {
            std::vector<std::string_view> toks;
            splitWhitespace(slash_parts[sp], toks);
            std::string width_acc;
            for (std::string_view t : toks) {
                uint16_t rep = 0;
                if (parseEnumKeyword(DONG_PROP_BORDER_IMAGE_REPEAT, t, &rep) ||
                    startsWithCI(t, "url(") || eqIgnoreCase(t, "fill")) {
                    classifyToken(t);
                } else if (sp == 1) {
                    if (!width_acc.empty()) width_acc.push_back(' ');
                    width_acc.append(t);
                }
            }
            if (sp == 1 && !width_acc.empty()) {
                parseBorderImageWidthValue(width_acc, cur_font_size, ctx, r);
            }
        }
    }

    if (!slice_tokens.empty()) {
        std::string joined;
        for (size_t k = 0; k < slice_tokens.size(); ++k) {
            if (k > 0) joined.push_back(' ');
            joined.append(slice_tokens[k]);
        }
        parseBorderImageSliceValue(joined, r, false);
    }

    if (!repeat_tokens.empty()) {
        uint16_t h = 0, v = 0;
        if (parseEnumKeyword(DONG_PROP_BORDER_IMAGE_REPEAT, repeat_tokens[0], &h)) {
            r.border_image_repeat_h = static_cast<uint8_t>(h);
            if (repeat_tokens.size() >= 2 &&
                parseEnumKeyword(DONG_PROP_BORDER_IMAGE_REPEAT, repeat_tokens[1], &v)) {
                r.border_image_repeat_v = static_cast<uint8_t>(v);
            } else {
                r.border_image_repeat_v = static_cast<uint8_t>(h);
            }
        }
    }
}

void parseObjectPositionValue(std::string_view raw,
                              float cur_font_size,
                              const StyleResolveContext* ctx,
                              StyleRareData& r) {
    std::vector<std::string_view> parts;
    splitWhitespace(raw, parts);
    if (parts.empty()) return;

    auto isYOnlyKeyword = [](std::string_view tok) noexcept {
        return eqIgnoreCase(tok, "top") || eqIgnoreCase(tok, "bottom");
    };
    auto isXOnlyKeyword = [](std::string_view tok) noexcept {
        return eqIgnoreCase(tok, "left") || eqIgnoreCase(tok, "right");
    };
    auto parseAxis = [&](std::string_view tok, bool is_y, float& out_val, uint8_t& out_pct) -> bool {
        if (eqIgnoreCase(tok, "center")) { out_val = 50.0f; out_pct = 1u; return true; }
        if (!is_y && eqIgnoreCase(tok, "left")) { out_val = 0.0f; out_pct = 1u; return true; }
        if (!is_y && eqIgnoreCase(tok, "right")) { out_val = 100.0f; out_pct = 1u; return true; }
        if (is_y && eqIgnoreCase(tok, "top")) { out_val = 0.0f; out_pct = 1u; return true; }
        if (is_y && eqIgnoreCase(tok, "bottom")) { out_val = 100.0f; out_pct = 1u; return true; }
        CompactLength cl{};
        if (parseLengthOrCalc(tok, is_y ? DONG_PROP_TOP : DONG_PROP_LEFT, cur_font_size, ctx, &cl)) {
            if (cl.isPercent()) {
                out_val = cl.value();
                out_pct = 1u;
                return true;
            }
            if (!cl.isAuto() && !cl.isNone()) {
                out_val = resolveLengthPxCtx(cl, cur_font_size, ctx);
                out_pct = 0u;
                return true;
            }
        }
        return false;
    };

    if (parts.size() == 1) {
        if (isYOnlyKeyword(parts[0])) {
            r.object_pos_x = 50.0f;
            r.object_pos_x_pct = 1u;
            (void)parseAxis(parts[0], true, r.object_pos_y, r.object_pos_y_pct);
        } else {
            (void)parseAxis(parts[0], false, r.object_pos_x, r.object_pos_x_pct);
            r.object_pos_y = 50.0f;
            r.object_pos_y_pct = 1u;
        }
    } else {
        std::string_view p0 = parts[0];
        std::string_view p1 = parts[1];
        if (isYOnlyKeyword(p0) || isXOnlyKeyword(p1)) {
            std::swap(p0, p1);
        }
        (void)parseAxis(p0, false, r.object_pos_x, r.object_pos_x_pct);
        (void)parseAxis(p1, true, r.object_pos_y, r.object_pos_y_pct);
    }
}

bool parseTimeSec(std::string_view sv, float& out_s) noexcept {
    sv = trimSpace(sv);
    float v = 0.0f;
    std::string_view rest;
    if (!parseFloatExact(sv, &v, &rest)) return false;
    rest = trimSpace(rest);
    if (eqIgnoreCase(rest, "ms")) { out_s = v * 0.001f; return true; }
    if (eqIgnoreCase(rest, "s")) { out_s = v; return true; }
    if (rest.empty() && v == 0.0f) { out_s = 0.0f; return true; }
    return false;
}

bool parseTimingFn(std::string_view sv, TimingFunctionV2& out_tf) {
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
}

std::string stripCssQuotes(std::string_view sv) {
    sv = trimSpace(sv);
    if (sv.size() >= 2 && ((sv.front() == '"' && sv.back() == '"') ||
                           (sv.front() == '\'' && sv.back() == '\''))) {
        sv = sv.substr(1, sv.size() - 2);
    }
    return std::string(sv);
}

std::string pickFontFaceSrcUrl(std::string_view src_val, std::string_view base_dir) {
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

MediaQueryV2 parseMediaQueryHeader(std::string_view expr) {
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
        if (startsWithCI(part, "not ") || startsWithCI(part, "not\t") || startsWithCI(part, "not(")) {
            cond.negated = true;
            part = trimSpace(part.substr(3));
        } else if (startsWithCI(part, "only ") || startsWithCI(part, "only\t")) {
            part = trimSpace(part.substr(5));
        }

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
                std::string_view feat = trimSpace(part.substr(fs, (depth == 0 ? i - 1 : i) - fs));
                bool local_not = false;
                if (startsWithCI(feat, "not ") || startsWithCI(feat, "not\t") || startsWithCI(feat, "not(")) {
                    local_not = true;
                    feat = trimSpace(feat.substr(3));
                    if (feat.size() >= 2 && feat.front() == '(' && feat.back() == ')') {
                        feat = trimSpace(feat.substr(1, feat.size() - 2));
                    }
                }
                if (local_not) cond.negated = !cond.negated;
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
                    } else if (eqIgnoreCase(fname, "prefers-color-scheme")) {
                        if (eqIgnoreCase(fval, "dark")) {
                            if (cond.color_scheme == 1u) cond.impossible = true;
                            else cond.color_scheme = 2u;
                        } else if (eqIgnoreCase(fval, "light")) {
                            if (cond.color_scheme == 2u) cond.impossible = true;
                            else cond.color_scheme = 1u;
                        } else {
                            cond.impossible = true;
                        }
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
        mq.branches.push_back(cond);
    }
    return mq;
}

} // namespace css_detail

// ============================================================================
// Public parsing APIs
// ============================================================================

DongPropertyId parsePropertyId(std::string_view name) noexcept {
    name = css_detail::trimSpace(name);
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

bool parseEnumKeyword(DongPropertyId prop, std::string_view val, uint16_t* out) noexcept {
    if (!out) return false;
    val = css_detail::trimSpace(val);
    char buf[36];
    if (val.empty() || val.size() > sizeof(buf)) return false;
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
    case DONG_PROP_FLOAT:
        if (lv == "none") return ret(DONG_FLOAT_NONE);
        if (lv == "left" || lv == "inline-start") return ret(DONG_FLOAT_LEFT);
        if (lv == "right" || lv == "inline-end") return ret(DONG_FLOAT_RIGHT);
        return false;
    case DONG_PROP_CLEAR:
        if (lv == "none") return ret(DONG_CLEAR_NONE);
        if (lv == "left" || lv == "inline-start") return ret(DONG_CLEAR_LEFT);
        if (lv == "right" || lv == "inline-end") return ret(DONG_CLEAR_RIGHT);
        if (lv == "both") return ret(DONG_CLEAR_BOTH);
        return false;
    case DONG_PROP_ISOLATION:
        if (lv == "auto") return ret(DONG_ISOLATION_AUTO);
        if (lv == "isolate") return ret(DONG_ISOLATION_ISOLATE);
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
        if (lv == "start" || lv == "left") return ret(DONG_JUSTIFY_START);
        if (lv == "end" || lv == "right") return ret(DONG_JUSTIFY_END);
        return false;
    case DONG_PROP_ALIGN_ITEMS:
    case DONG_PROP_JUSTIFY_ITEMS:
        if (lv == "stretch") return ret(DONG_ALIGN_ITEMS_STRETCH);
        if (lv == "normal" || lv == "auto") return ret(DONG_ALIGN_ITEMS_NORMAL);
        if (lv == "flex-start") return ret(DONG_ALIGN_ITEMS_FLEX_START);
        if (lv == "flex-end") return ret(DONG_ALIGN_ITEMS_FLEX_END);
        if (lv == "center") return ret(DONG_ALIGN_ITEMS_CENTER);
        if (lv == "baseline") return ret(DONG_ALIGN_ITEMS_BASELINE);
        if (lv == "start" || lv == "self-start" || lv == "left") return ret(DONG_ALIGN_ITEMS_START);
        if (lv == "end" || lv == "self-end" || lv == "right") return ret(DONG_ALIGN_ITEMS_END);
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
    case DONG_PROP_JUSTIFY_SELF:
        if (lv == "auto" || lv == "normal") return ret(DONG_ALIGN_SELF_AUTO);
        if (lv == "stretch") return ret(DONG_ALIGN_SELF_STRETCH);
        if (lv == "flex-start") return ret(DONG_ALIGN_SELF_FLEX_START);
        if (lv == "flex-end") return ret(DONG_ALIGN_SELF_FLEX_END);
        if (lv == "center") return ret(DONG_ALIGN_SELF_CENTER);
        if (lv == "baseline") return ret(DONG_ALIGN_SELF_BASELINE);
        if (lv == "start" || lv == "self-start" || lv == "left") return ret(DONG_ALIGN_SELF_START);
        if (lv == "end" || lv == "self-end" || lv == "right") return ret(DONG_ALIGN_SELF_END);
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
    case DONG_PROP_OVERSCROLL_BEHAVIOR:
    case DONG_PROP_OVERSCROLL_BEHAVIOR_X:
    case DONG_PROP_OVERSCROLL_BEHAVIOR_Y:
        if (lv == "auto") return ret(DONG_OVERSCROLL_AUTO);
        if (lv == "contain") return ret(DONG_OVERSCROLL_CONTAIN);
        if (lv == "none") return ret(DONG_OVERSCROLL_NONE);
        return false;
    case DONG_PROP_SCROLL_BEHAVIOR:
        if (lv == "auto") return ret(DONG_SCROLL_BEHAVIOR_AUTO);
        if (lv == "smooth") return ret(DONG_SCROLL_BEHAVIOR_SMOOTH);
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
    case DONG_PROP_TOUCH_ACTION:
        if (lv == "auto") return ret(DONG_TOUCH_ACTION_AUTO);
        if (lv == "none") return ret(DONG_TOUCH_ACTION_NONE);
        if (lv == "pan-x") return ret(DONG_TOUCH_ACTION_PAN_X);
        if (lv == "pan-y") return ret(DONG_TOUCH_ACTION_PAN_Y);
        if (lv == "manipulation") return ret(DONG_TOUCH_ACTION_MANIPULATION);
        return false;
    case DONG_PROP_APPEARANCE:
    case DONG_PROP_WEBKIT_APPEARANCE:
        if (lv == "none") return ret(DONG_APPEARANCE_NONE);
        if (lv == "auto" || lv == "textfield" || lv == "button" || lv == "menulist") {
            return ret(DONG_APPEARANCE_AUTO);
        }
        return false;
    case DONG_PROP_RESIZE:
        if (lv == "none") return ret(DONG_RESIZE_NONE);
        if (lv == "both") return ret(DONG_RESIZE_BOTH);
        if (lv == "horizontal" || lv == "inline") return ret(DONG_RESIZE_HORIZONTAL);
        if (lv == "vertical" || lv == "block") return ret(DONG_RESIZE_VERTICAL);
        return false;
    case DONG_PROP_COLOR_SCHEME:
        if (lv == "normal") return ret(DONG_COLOR_SCHEME_NORMAL);
        if (lv == "light" || lv == "only light") return ret(DONG_COLOR_SCHEME_LIGHT);
        if (lv == "dark" || lv == "only dark" || lv == "dark light" || lv == "light dark") {
            return ret(DONG_COLOR_SCHEME_DARK);
        }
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
    case DONG_PROP_FONT_VARIANT:
        if (lv == "normal") return ret(DONG_FONT_VARIANT_NORMAL);
        if (lv == "small-caps") return ret(DONG_FONT_VARIANT_SMALL_CAPS);
        return false;
    case DONG_PROP_TEXT_ALIGN:
        if (lv == "left") return ret(DONG_TEXT_ALIGN_LEFT);
        if (lv == "right") return ret(DONG_TEXT_ALIGN_RIGHT);
        if (lv == "center") return ret(DONG_TEXT_ALIGN_CENTER);
        if (lv == "justify") return ret(DONG_TEXT_ALIGN_JUSTIFY);
        if (lv == "start") return ret(DONG_TEXT_ALIGN_START);
        if (lv == "end") return ret(DONG_TEXT_ALIGN_END);
        return false;
    case DONG_PROP_TEXT_ALIGN_LAST:
        if (lv == "auto") return ret(DONG_TEXT_ALIGN_LAST_AUTO);
        if (lv == "left") return ret(DONG_TEXT_ALIGN_LAST_LEFT);
        if (lv == "right") return ret(DONG_TEXT_ALIGN_LAST_RIGHT);
        if (lv == "center") return ret(DONG_TEXT_ALIGN_LAST_CENTER);
        if (lv == "justify") return ret(DONG_TEXT_ALIGN_LAST_JUSTIFY);
        if (lv == "start") return ret(DONG_TEXT_ALIGN_LAST_START);
        if (lv == "end") return ret(DONG_TEXT_ALIGN_LAST_END);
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
    case DONG_PROP_HYPHENS:
        if (lv == "none") return ret(DONG_HYPHENS_NONE);
        if (lv == "manual") return ret(DONG_HYPHENS_MANUAL);
        if (lv == "auto") return ret(DONG_HYPHENS_AUTO);
        return false;
    case DONG_PROP_UNICODE_BIDI:
        if (lv == "normal") return ret(DONG_UNICODE_BIDI_NORMAL);
        if (lv == "embed") return ret(DONG_UNICODE_BIDI_EMBED);
        if (lv == "isolate") return ret(DONG_UNICODE_BIDI_ISOLATE);
        if (lv == "bidi-override") return ret(DONG_UNICODE_BIDI_BIDI_OVERRIDE);
        if (lv == "isolate-override") return ret(DONG_UNICODE_BIDI_ISOLATE_OVERRIDE);
        if (lv == "plaintext") return ret(DONG_UNICODE_BIDI_PLAINTEXT);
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
        if (lv == "not-allowed" || lv == "no-drop") return ret(DONG_CURSOR_NOT_ALLOWED);
        if (lv == "crosshair") return ret(DONG_CURSOR_CROSSHAIR);
        if (lv == "wait" || lv == "progress") return ret(DONG_CURSOR_WAIT);
        if (lv == "help") return ret(DONG_CURSOR_HELP);
        if (lv == "e-resize") return ret(DONG_CURSOR_E_RESIZE);
        if (lv == "w-resize") return ret(DONG_CURSOR_W_RESIZE);
        if (lv == "n-resize") return ret(DONG_CURSOR_N_RESIZE);
        if (lv == "s-resize") return ret(DONG_CURSOR_S_RESIZE);
        if (lv == "grab") return ret(DONG_CURSOR_GRAB);
        if (lv == "grabbing") return ret(DONG_CURSOR_GRABBING);
        if (lv == "ne-resize" || lv == "nesw-resize") return ret(DONG_CURSOR_NE_RESIZE);
        if (lv == "nw-resize" || lv == "nwse-resize") return ret(DONG_CURSOR_NW_RESIZE);
        if (lv == "se-resize") return ret(DONG_CURSOR_SE_RESIZE);
        if (lv == "sw-resize") return ret(DONG_CURSOR_SW_RESIZE);
        if (lv == "ew-resize") return ret(DONG_CURSOR_EW_RESIZE);
        if (lv == "ns-resize") return ret(DONG_CURSOR_NS_RESIZE);
        if (lv == "col-resize") return ret(DONG_CURSOR_COL_RESIZE);
        if (lv == "row-resize") return ret(DONG_CURSOR_ROW_RESIZE);
        if (lv == "zoom-in") return ret(DONG_CURSOR_ZOOM_IN);
        if (lv == "zoom-out") return ret(DONG_CURSOR_ZOOM_OUT);
        if (lv == "none") return ret(DONG_CURSOR_NONE);
        return false;
    case DONG_PROP_BORDER_STYLE:
    case DONG_PROP_BORDER_TOP_STYLE:
    case DONG_PROP_BORDER_RIGHT_STYLE:
    case DONG_PROP_BORDER_BOTTOM_STYLE:
    case DONG_PROP_BORDER_LEFT_STYLE:
    case DONG_PROP_BORDER_INLINE_START_STYLE:
    case DONG_PROP_BORDER_INLINE_END_STYLE:
    case DONG_PROP_BORDER_BLOCK_START_STYLE:
    case DONG_PROP_BORDER_BLOCK_END_STYLE:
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
    case DONG_PROP_TEXT_DECORATION_LINE: {
        if (lv == "none") return ret(DONG_TEXT_DECO_NONE);
        uint16_t mask = 0;
        if (lv.find("underline") != std::string_view::npos) mask |= DONG_TEXT_DECO_UNDERLINE;
        if (lv.find("overline") != std::string_view::npos) mask |= DONG_TEXT_DECO_OVERLINE;
        if (lv.find("line-through") != std::string_view::npos) mask |= DONG_TEXT_DECO_LINE_THROUGH;
        return mask != 0 ? ret(mask) : false;
    }
    case DONG_PROP_TEXT_DECORATION:
        if (lv == "none") return ret(DONG_TEXT_DECO_NONE);
        if (lv == "underline") return ret(DONG_TEXT_DECO_UNDERLINE);
        if (lv == "overline") return ret(DONG_TEXT_DECO_OVERLINE);
        if (lv == "line-through") return ret(DONG_TEXT_DECO_LINE_THROUGH);
        return false;
    case DONG_PROP_TEXT_DECORATION_STYLE:
        if (lv == "solid") return ret(DONG_TEXT_DECO_STYLE_SOLID);
        if (lv == "double") return ret(DONG_TEXT_DECO_STYLE_DOUBLE);
        if (lv == "dotted") return ret(DONG_TEXT_DECO_STYLE_DOTTED);
        if (lv == "dashed") return ret(DONG_TEXT_DECO_STYLE_DASHED);
        if (lv == "wavy") return ret(DONG_TEXT_DECO_STYLE_WAVY);
        return false;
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
        if (lv == "lower-alpha" || lv == "lower-latin") return ret(DONG_LIST_STYLE_LOWER_ALPHA);
        if (lv == "upper-alpha" || lv == "upper-latin") return ret(DONG_LIST_STYLE_UPPER_ALPHA);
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
        if (lv == "color-dodge") return ret(DONG_BLEND_COLOR_DODGE);
        if (lv == "color-burn") return ret(DONG_BLEND_COLOR_BURN);
        if (lv == "hard-light") return ret(DONG_BLEND_HARD_LIGHT);
        if (lv == "soft-light") return ret(DONG_BLEND_SOFT_LIGHT);
        if (lv == "difference") return ret(DONG_BLEND_DIFFERENCE);
        if (lv == "exclusion") return ret(DONG_BLEND_EXCLUSION);
        if (lv == "hue") return ret(DONG_BLEND_HUE);
        if (lv == "saturation") return ret(DONG_BLEND_SATURATION);
        if (lv == "color") return ret(DONG_BLEND_COLOR);
        if (lv == "luminosity") return ret(DONG_BLEND_LUMINOSITY);
        if (lv == "plus-lighter") return ret(DONG_BLEND_PLUS_LIGHTER);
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
    case DONG_PROP_MASK_REPEAT:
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
    case DONG_PROP_MASK_MODE:
        if (lv == "alpha") return ret(DONG_MASK_MODE_ALPHA);
        if (lv == "luminance" || lv == "match-source") return ret(DONG_MASK_MODE_LUMINANCE);
        return false;
    case DONG_PROP_MASK_CLIP:
        if (lv == "border-box") return ret(DONG_MASK_CLIP_BORDER_BOX);
        if (lv == "padding-box") return ret(DONG_MASK_CLIP_PADDING_BOX);
        if (lv == "content-box") return ret(DONG_MASK_CLIP_CONTENT_BOX);
        return false;
    case DONG_PROP_BORDER_IMAGE_REPEAT:
        if (lv == "stretch") return ret(DONG_BORDER_IMAGE_REPEAT_STRETCH);
        if (lv == "repeat") return ret(DONG_BORDER_IMAGE_REPEAT_REPEAT);
        if (lv == "round") return ret(DONG_BORDER_IMAGE_REPEAT_ROUND);
        if (lv == "space") return ret(DONG_BORDER_IMAGE_REPEAT_SPACE);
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

bool parseColorRgba8(std::string_view text, StyleColor* out_color) noexcept {
    if (!out_color) return false;
    text = css_detail::trimSpace(text);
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

    if ((text.size() > 5) && (css_detail::eqIgnoreCase(text.substr(0, 4), "rgb(") ||
                              css_detail::eqIgnoreCase(text.substr(0, 5), "rgba(")) &&
        text.back() == ')') {
        const bool has_a = (text[3] == 'a' || text[3] == 'A');
        std::string_view inner = text.substr(has_a ? 5 : 4, text.size() - (has_a ? 6 : 5));
        float vals[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        int count = 0;
        while (!inner.empty() && count < 4) {
            while (!inner.empty() && (css_detail::isAsciiSpace(inner.front()) ||
                                      inner.front() == ',' || inner.front() == '/')) {
                inner.remove_prefix(1);
            }
            if (inner.empty()) break;
            std::string_view rest;
            if (!css_detail::parseFloatExact(inner, &vals[count], &rest)) return false;
            if (!rest.empty() && rest.front() == '%') {
                vals[count] = (count < 3) ? vals[count] * 2.55f : vals[count] * 0.01f;
                rest.remove_prefix(1);
            }
            inner = rest;
            ++count;
        }
        if (count < 3) return false;
        *out_color = StyleColor::fromRgba(css_detail::clampByte(vals[0]),
                                          css_detail::clampByte(vals[1]),
                                          css_detail::clampByte(vals[2]),
                                          css_detail::clampByte(count == 4 ? vals[3] * 255.0f : 255.0f));
        return true;
    }

    if ((text.size() > 5) && (css_detail::eqIgnoreCase(text.substr(0, 4), "hsl(") ||
                              css_detail::eqIgnoreCase(text.substr(0, 5), "hsla(")) &&
        text.back() == ')') {
        const bool has_a = (text[3] == 'a' || text[3] == 'A');
        std::string_view inner = text.substr(has_a ? 5 : 4, text.size() - (has_a ? 6 : 5));
        float vals[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        int count = 0;
        while (!inner.empty() && count < 4) {
            while (!inner.empty() && (css_detail::isAsciiSpace(inner.front()) ||
                                      inner.front() == ',' || inner.front() == '/')) {
                inner.remove_prefix(1);
            }
            if (inner.empty()) break;
            std::string_view rest;
            if (!css_detail::parseFloatExact(inner, &vals[count], &rest)) return false;
            if (count == 0) {
                if (css_detail::startsWithCI(rest, "deg")) rest.remove_prefix(3);
                else if (css_detail::startsWithCI(rest, "rad")) { vals[0] *= (180.0f / 3.14159265358979323846f); rest.remove_prefix(3); }
                else if (css_detail::startsWithCI(rest, "turn")) { vals[0] *= 360.0f; rest.remove_prefix(4); }
                else if (css_detail::startsWithCI(rest, "grad")) { vals[0] *= 0.9f; rest.remove_prefix(4); }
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
        *out_color = StyleColor::fromRgba(css_detail::clampByte((r + m) * 255.0f),
                                          css_detail::clampByte((g + m) * 255.0f),
                                          css_detail::clampByte((b + m) * 255.0f),
                                          css_detail::clampByte(a * 255.0f));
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
    text = css_detail::trimSpace(text);
    if (text.empty()) return false;
    if (css_detail::eqIgnoreCase(text, "auto")) {
        *out_len = CompactLength::autoLen();
        return true;
    }
    if (css_detail::eqIgnoreCase(text, "none")) {
        *out_len = CompactLength::noneLen();
        return true;
    }
    if (css_detail::eqIgnoreCase(text, "min-content")) {
        *out_len = CompactLength::make(0.0f, LengthUnit::MinContent);
        return true;
    }
    if (css_detail::eqIgnoreCase(text, "max-content")) {
        *out_len = CompactLength::make(0.0f, LengthUnit::MaxContent);
        return true;
    }
    if (css_detail::eqIgnoreCase(text, "fit-content")) {
        *out_len = CompactLength::make(0.0f, LengthUnit::FitContent);
        return true;
    }

    float val = 0.0f;
    std::string_view unit_sv;
    if (!css_detail::parseFloatExact(text, &val, &unit_sv)) return false;
    unit_sv = css_detail::trimSpace(unit_sv);
    if (unit_sv.empty()) {
        *out_len = CompactLength::make(val, val == 0.0f ? LengthUnit::Px : LengthUnit::Unitless);
        return true;
    }
    if (css_detail::eqIgnoreCase(unit_sv, "px")) { *out_len = CompactLength::px(val); return true; }
    if (unit_sv == "%") { *out_len = CompactLength::percent(val); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "pt")) { *out_len = CompactLength::px(val * (96.0f / 72.0f)); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "in")) { *out_len = CompactLength::px(val * 96.0f); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "cm")) { *out_len = CompactLength::px(val * (96.0f / 2.54f)); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "mm")) { *out_len = CompactLength::px(val * (96.0f / 25.4f)); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "em")) { *out_len = CompactLength::make(val, LengthUnit::Em); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "rem")) { *out_len = CompactLength::make(val, LengthUnit::Rem); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "vw")) { *out_len = CompactLength::make(val, LengthUnit::Vw); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "vh")) { *out_len = CompactLength::make(val, LengthUnit::Vh); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "vmin")) { *out_len = CompactLength::make(val, LengthUnit::Vmin); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "vmax")) { *out_len = CompactLength::make(val, LengthUnit::Vmax); return true; }
    if (css_detail::eqIgnoreCase(unit_sv, "fr")) { *out_len = CompactLength::make(val, LengthUnit::Fr); return true; }
    return false;
}

void tokenizeDeclarations(std::string_view block, std::vector<RawDeclaration>& out) {
    size_t i = 0;
    const size_t n = block.size();

    while (i < n) {
        i = css_detail::skipWsAndComments(block, i);
        if (i >= n) break;

        const size_t decl_start = i;
        size_t colon_pos = std::string_view::npos;
        int paren_depth = 0;
        char quote = '\0';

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
        std::string_view name = css_detail::trimSpace(block.substr(decl_start, colon_pos - decl_start));
        std::string_view value = css_detail::trimSpace(block.substr(colon_pos + 1, decl_end - (colon_pos + 1)));
        if (name.empty() || value.empty()) continue;

        bool important = false;
        if (value.size() >= 10) {
            size_t end = value.size();
            if (end >= 9 && css_detail::eqIgnoreCase(value.substr(end - 9), "important")) {
                size_t bang = end - 9;
                while (bang > 0 && css_detail::isAsciiSpace(value[bang - 1])) --bang;
                if (bang > 0 && value[bang - 1] == '!') {
                    important = true;
                    value = css_detail::trimSpace(value.substr(0, bang - 1));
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

        if (css_detail::eqIgnoreCase(raw.value, "initial")) {
            d.value_kind = DeclValueKind::GlobalKeyword;
            d.v.enum_val = 0;
        } else if (css_detail::eqIgnoreCase(raw.value, "inherit")) {
            d.value_kind = DeclValueKind::GlobalKeyword;
            d.v.enum_val = 1;
        } else if (css_detail::eqIgnoreCase(raw.value, "unset")) {
            d.value_kind = DeclValueKind::GlobalKeyword;
            d.v.enum_val = 2;
        } else if (css_detail::eqIgnoreCase(raw.value, "revert")) {
            d.value_kind = DeclValueKind::GlobalKeyword;
            d.v.enum_val = 3;
        } else if (uint16_t ev = 0; parseEnumKeyword(id, raw.value, &ev)) {
            d.value_kind = DeclValueKind::Enum;
            d.v.enum_val = ev;
        } else if (StyleColor col; css_detail::isColorProperty(id) && parseColorRgba8(raw.value, &col)) {
            d.value_kind = DeclValueKind::ColorRgba8;
            d.v.rgba8 = col.rgba8;
        } else if (CompactLength len; css_detail::isLengthProperty(id) && parseCompactLength(raw.value, &len)) {
            d.value_kind = DeclValueKind::Length;
            d.v.compact_len = len.bits;
        } else if (id == DONG_PROP_OPACITY || id == DONG_PROP_FLEX_GROW ||
                   id == DONG_PROP_FLEX_SHRINK || id == DONG_PROP_ASPECT_RATIO) {
            float fv = 0.0f;
            std::string_view rest;
            bool parsed_ok = false;
            if (css_detail::parseFloatExact(raw.value, &fv, &rest)) {
                rest = css_detail::trimSpace(rest);
                if (rest.empty()) {
                    parsed_ok = (id != DONG_PROP_ASPECT_RATIO) || (fv > 0.0f && std::isfinite(fv));
                } else if (id == DONG_PROP_ASPECT_RATIO && rest.front() == '/') {
                    float denom = 0.0f;
                    std::string_view rest2;
                    if (css_detail::parseFloatExact(css_detail::trimSpace(rest.substr(1)), &denom, &rest2) &&
                        css_detail::trimSpace(rest2).empty() && fv > 0.0f && denom > 0.0f) {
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
        } else if (id == DONG_PROP_Z_INDEX || id == DONG_PROP_ORDER ||
                   id == DONG_PROP_WEBKIT_LINE_CLAMP) {
            int32_t iv = 0;
            if (css_detail::parseIntExact(raw.value, &iv)) {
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

bool decodeCssContentString(std::string_view raw, bool& out_generates_box, std::string& out_utf8) {
    out_generates_box = false;
    out_utf8.clear();
    raw = css_detail::trimSpace(raw);
    if (raw.empty() || css_detail::eqIgnoreCase(raw, "none") || css_detail::eqIgnoreCase(raw, "normal")) {
        return false;
    }
    size_t i = 0;
    const size_t n = raw.size();
    bool found_string = false;
    while (i < n) {
        while (i < n && css_detail::isAsciiSpace(raw[i])) ++i;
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
                    } else if (hexDigit(raw[i]) >= 0) {
                        uint32_t cp = 0;
                        int digits = 0;
                        while (i < n && digits < 6) {
                            const int hv = hexDigit(raw[i]);
                            if (hv < 0) break;
                            cp = (cp << 4) | static_cast<uint32_t>(hv);
                            ++digits;
                            ++i;
                        }
                        if (i < n && raw[i] == '\r') {
                            ++i;
                            if (i < n && raw[i] == '\n') ++i;
                        } else if (i < n && css_detail::isAsciiSpace(raw[i])) {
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
            while (i < n && !css_detail::isAsciiSpace(raw[i]) && raw[i] != '"' && raw[i] != '\'') ++i;
        }
    }
    out_generates_box = found_string;
    return found_string;
}

bool MediaQueryV2::matches(float vp_w, float vp_h, bool prefer_dark) const noexcept {
    if (branches.empty()) return true;
    for (const MediaConditionV2& c : branches) {
        bool pos = !c.impossible;
        if (pos && c.min_width >= 0.0f && vp_w < c.min_width) pos = false;
        if (pos && c.max_width >= 0.0f && vp_w > c.max_width) pos = false;
        if (pos && c.min_height >= 0.0f && vp_h < c.min_height) pos = false;
        if (pos && c.max_height >= 0.0f && vp_h > c.max_height) pos = false;
        if (pos && c.color_scheme != 0u) {
            const bool want_dark = (c.color_scheme == 2u);
            if (want_dark != prefer_dark) pos = false;
        }
        const bool branch_ok = c.negated ? !pos : pos;
        if (branch_ok) return true;
    }
    return false;
}

} // namespace dong::dom
