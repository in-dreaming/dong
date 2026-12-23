#include "dong_runtime_v2.hpp"
#include "dong_parse_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace dong::core {

namespace {

inline bool isSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

inline char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
    return s;
}

bool eqCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

bool parseFloatWithRest(std::string_view s, float* out, std::string_view* rest = nullptr) noexcept {
    s = trim(s);
    if (s.empty()) return false;
    float v = 0.0f;
    size_t pos = 0;
    if (!parse::tryParseFloat(s, v, &pos) || pos == 0) return false;
    if (out) *out = v;
    if (rest) *rest = s.substr(pos);
    return true;
}

bool parseIntExact(std::string_view s, int32_t* out) noexcept {
    s = trim(s);
    if (s.empty()) return false;
    int val = 0;
    size_t pos = 0;
    if (!parse::tryParseInt(s, val, &pos, 10)) return false;
    if (!trim(s.substr(pos)).empty()) return false;
    if (out) *out = static_cast<int32_t>(val);
    return true;
}

void splitTopLevelTokens(std::string_view s, std::vector<std::string_view>& out) {
    out.clear();
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && isSpace(s[i])) ++i;
        if (i >= s.size()) break;
        const size_t start = i;
        int depth = 0;
        char quote = 0;
        while (i < s.size()) {
            const char c = s[i];
            if (quote != 0) {
                if (c == '\\' && i + 1 < s.size()) { i += 2; continue; }
                if (c == quote) quote = 0;
                ++i;
                continue;
            }
            if (c == '"' || c == '\'') { quote = c; ++i; continue; }
            if (c == '(') ++depth;
            else if (c == ')' && depth > 0) --depth;
            else if (depth == 0 && isSpace(c)) break;
            ++i;
        }
        out.push_back(s.substr(start, i - start));
    }
}

DongTaffyLength toTaffyLength(dom::CompactLength l,
                              float elem_font_size,
                              float root_font_size,
                              float vp_w,
                              float vp_h,
                              bool allow_auto = true) noexcept {
    switch (l.unit()) {
    case dom::LengthUnit::Px:
        return dong_taffy_px(l.value());
    case dom::LengthUnit::Percent:
        return dong_taffy_percent(l.value() * 0.01f);
    case dom::LengthUnit::MinContent:
        return DongTaffyLength{DONG_TAFFY_LENGTH_MIN_CONTENT, {0, 0, 0}, 0.0f};
    case dom::LengthUnit::MaxContent:
        return DongTaffyLength{DONG_TAFFY_LENGTH_MAX_CONTENT, {0, 0, 0}, 0.0f};
    case dom::LengthUnit::FitContent:
        return DongTaffyLength{DONG_TAFFY_LENGTH_FIT_CONTENT, {0, 0, 0}, 0.0f};
    case dom::LengthUnit::Unitless:
        return dong_taffy_px(l.value());
    case dom::LengthUnit::Em:
        return dong_taffy_px(l.value() * elem_font_size);
    case dom::LengthUnit::Rem:
        return dong_taffy_px(l.value() * root_font_size);
    case dom::LengthUnit::Vw:
        return dong_taffy_px((l.value() * 0.01f) * vp_w);
    case dom::LengthUnit::Vh:
        return dong_taffy_px((l.value() * 0.01f) * vp_h);
    case dom::LengthUnit::Vmin:
        return dong_taffy_px((l.value() * 0.01f) * std::min(vp_w, vp_h));
    case dom::LengthUnit::Vmax:
        return dong_taffy_px((l.value() * 0.01f) * std::max(vp_w, vp_h));
    case dom::LengthUnit::Auto:
    case dom::LengthUnit::None:
    default:
        return allow_auto ? dong_taffy_auto() : dong_taffy_px(0.0f);
    }
}

bool resolveGridTrackLength(std::string_view tok,
                            const dom::StyleResolveContext& rctx,
                            float elem_fs,
                            bool& out_is_pct,
                            bool& out_is_fr,
                            float& out_val) noexcept {
    tok = trim(tok);
    out_is_pct = false;
    out_is_fr = false;
    out_val = 0.0f;
    if (tok.empty()) return false;

    if (tok.size() >= 6 && eqCI(tok.substr(0, 5), "calc(") && tok.back() == ')') {
        dom::StyleResolveContext cctx = rctx;
        cctx.parent_font_size = elem_fs;
        dom::CompactLength cl{};
        if (dom::css_detail::parseLengthOrCalc(tok, DONG_PROP_WIDTH, elem_fs, &cctx, &cl)) {
            if (cl.isPercent()) {
                out_is_pct = true;
                out_val = cl.value() * 0.01f;
                return true;
            }
            const DongTaffyLength tl = toTaffyLength(
                cl, elem_fs, rctx.root_font_size, rctx.viewport_w, rctx.viewport_h, false);
            out_val = tl.value;
            return true;
        }
    }

    float v = 0.0f;
    std::string_view u;
    if (!parseFloatWithRest(tok, &v, &u)) return false;
    u = trim(u);
    if (u == "%") {
        out_is_pct = true;
        out_val = v * 0.01f;
        return true;
    }
    if (eqCI(u, "fr")) {
        out_is_fr = true;
        out_val = std::max(0.0f, v);
        return true;
    }
    if (u.empty() || eqCI(u, "px")) { out_val = v; return true; }
    if (eqCI(u, "rem")) { out_val = v * (rctx.root_font_size > 0.0f ? rctx.root_font_size : 16.0f); return true; }
    if (eqCI(u, "em")) { out_val = v * (elem_fs > 0.0f ? elem_fs : 16.0f); return true; }
    if (eqCI(u, "vw") || eqCI(u, "dvw") || eqCI(u, "svw") || eqCI(u, "lvw")) {
        out_val = (v * 0.01f) * rctx.viewport_w;
        return true;
    }
    if (eqCI(u, "vh") || eqCI(u, "dvh") || eqCI(u, "svh") || eqCI(u, "lvh")) {
        out_val = (v * 0.01f) * rctx.viewport_h;
        return true;
    }
    if (eqCI(u, "vmin")) { out_val = (v * 0.01f) * std::min(rctx.viewport_w, rctx.viewport_h); return true; }
    if (eqCI(u, "vmax")) { out_val = (v * 0.01f) * std::max(rctx.viewport_w, rctx.viewport_h); return true; }
    if (eqCI(u, "pt")) { out_val = v * (96.0f / 72.0f); return true; }
    if (eqCI(u, "pc")) { out_val = v * 16.0f; return true; }
    if (eqCI(u, "in")) { out_val = v * 96.0f; return true; }
    if (eqCI(u, "cm")) { out_val = v * (96.0f / 2.54f); return true; }
    if (eqCI(u, "mm")) { out_val = v * (96.0f / 25.4f); return true; }
    if (eqCI(u, "q")) { out_val = v * (96.0f / 101.6f); return true; }
    if (eqCI(u, "ch") || eqCI(u, "ex")) { out_val = v * 0.5f * (elem_fs > 0.0f ? elem_fs : 16.0f); return true; }
    return false;
}

DongTaffyTrackBound parseTrackBound(std::string_view s,
                                    const dom::StyleResolveContext& rctx,
                                    float elem_fs) noexcept {
    s = trim(s);
    if (eqCI(s, "auto")) return dong_taffy_bound_auto();
    if (eqCI(s, "min-content")) return dong_taffy_bound_min_content();
    if (eqCI(s, "max-content")) return dong_taffy_bound_max_content();
    bool is_pct = false, is_fr = false;
    float val = 0.0f;
    if (!resolveGridTrackLength(s, rctx, elem_fs, is_pct, is_fr, val)) {
        return dong_taffy_bound_auto();
    }
    if (is_pct) return dong_taffy_bound_percent(val);
    if (is_fr) return dong_taffy_bound_fr(val);
    return dong_taffy_bound_px(val);
}

DongTaffyTrackSizing parseSingleTrack(std::string_view tok,
                                      const dom::StyleResolveContext& rctx,
                                      float elem_fs) noexcept {
    tok = trim(tok);
    if (tok.size() > 8 && eqCI(tok.substr(0, 7), "minmax(") && tok.back() == ')') {
        const std::string_view inner = tok.substr(7, tok.size() - 8);
        int depth = 0;
        size_t comma = std::string_view::npos;
        for (size_t i = 0; i < inner.size(); ++i) {
            if (inner[i] == '(') ++depth;
            else if (inner[i] == ')' && depth > 0) --depth;
            else if (depth == 0 && inner[i] == ',') { comma = i; break; }
        }
        if (comma != std::string_view::npos) {
            return dong_taffy_track_minmax(
                parseTrackBound(inner.substr(0, comma), rctx, elem_fs),
                parseTrackBound(inner.substr(comma + 1), rctx, elem_fs));
        }
    }
    if (tok.size() > 13 && eqCI(tok.substr(0, 12), "fit-content(") && tok.back() == ')') {
        const std::string_view inner = tok.substr(12, tok.size() - 13);
        bool is_pct = false, is_fr = false;
        float val = 0.0f;
        if (resolveGridTrackLength(inner, rctx, elem_fs, is_pct, is_fr, val) && !is_fr) {
            const uint8_t fk = is_pct ? static_cast<uint8_t>(DONG_TAFFY_TRACK_FIT_CONTENT_PERCENT)
                                      : static_cast<uint8_t>(DONG_TAFFY_TRACK_FIT_CONTENT_PX);
            return DongTaffyTrackSizing{
                dong_taffy_bound_auto(),
                DongTaffyTrackBound{fk, {0, 0, 0}, val},
            };
        }
    }
    if (eqCI(tok, "auto")) return dong_taffy_track_auto();
    if (eqCI(tok, "min-content")) return dong_taffy_track_min_content();
    if (eqCI(tok, "max-content")) return dong_taffy_track_max_content();
    bool is_pct = false, is_fr = false;
    float val = 0.0f;
    if (!resolveGridTrackLength(tok, rctx, elem_fs, is_pct, is_fr, val)) {
        return dong_taffy_track_auto();
    }
    if (is_pct) return dong_taffy_track_percent(val);
    if (is_fr) return dong_taffy_track_fr(val);
    return dong_taffy_track_px(val);
}

void parseTrackList(std::string_view s,
                    const dom::StyleResolveContext& rctx,
                    float elem_fs,
                    std::vector<DongTaffyTrackSizing>& track_storage,
                    std::vector<DongTaffyGridTemplateComponent>& out_comps,
                    std::vector<uint32_t>& out_offsets) {
    track_storage.clear();
    out_comps.clear();
    out_offsets.clear();
    if (eqCI(trim(s), "none")) {
        return;
    }
    std::vector<std::string_view> tokens;
    splitTopLevelTokens(s, tokens);
    track_storage.reserve(tokens.size() * 4 + 4);
    out_offsets.reserve(tokens.size());
    for (std::string_view tok : tokens) {
        if (tok.size() > 8 && eqCI(tok.substr(0, 7), "repeat(") && tok.back() == ')') {
            const std::string_view inner = tok.substr(7, tok.size() - 8);
            int depth = 0;
            size_t comma = std::string_view::npos;
            for (size_t i = 0; i < inner.size(); ++i) {
                if (inner[i] == '(') ++depth;
                else if (inner[i] == ')' && depth > 0) --depth;
                else if (depth == 0 && inner[i] == ',') { comma = i; break; }
            }
            if (comma != std::string_view::npos) {
                const std::string_view rep = trim(inner.substr(0, comma));
                const std::string_view body = trim(inner.substr(comma + 1));
                std::vector<std::string_view> sub;
                splitTopLevelTokens(body, sub);
                if (!sub.empty()) {
                    const size_t offset = track_storage.size();
                    DongTaffyGridTemplateComponent comp{};
                    if (eqCI(rep, "auto-fill")) {
                        comp.kind = DONG_TAFFY_REPEAT_AUTO_FILL;
                    } else if (eqCI(rep, "auto-fit")) {
                        comp.kind = DONG_TAFFY_REPEAT_AUTO_FIT;
                    } else {
                        int32_t cnt = 0;
                        if (!parseIntExact(rep, &cnt) || cnt < 1) {
                            continue;
                        }
                        comp.kind = DONG_TAFFY_REPEAT_COUNT;
                        comp.repeat_count = static_cast<uint16_t>(std::min<int32_t>(cnt, UINT16_MAX));
                    }
                    for (std::string_view st : sub) {
                        track_storage.push_back(parseSingleTrack(st, rctx, elem_fs));
                    }
                    comp.track_count = sub.size();
                    out_comps.push_back(comp);
                    out_offsets.push_back(static_cast<uint32_t>(offset));
                    continue;
                }
            }
        }
        out_comps.push_back(dong_taffy_grid_single(parseSingleTrack(tok, rctx, elem_fs)));
        out_offsets.push_back(0u);
    }
}

DongTaffyGridPlacement parsePlacement(std::string_view s) noexcept {
    s = trim(s);
    if (s.empty() || eqCI(s, "auto")) return dong_taffy_placement_auto();
    if (s.size() > 5 && eqCI(s.substr(0, 4), "span") && isSpace(s[4])) {
        int32_t n = 1;
        if (parseIntExact(s.substr(4), &n) && n >= 1) {
            return dong_taffy_placement_span(static_cast<uint16_t>(n));
        }
    }
    int32_t line = 0;
    if (parseIntExact(s, &line) && line != 0) {
        return dong_taffy_placement_line(static_cast<int16_t>(line));
    }
    return dong_taffy_placement_auto();
}

uint8_t toTaffyDisplay(uint8_t d) noexcept {
    switch (d) {
    case DONG_DISPLAY_INLINE:
    case DONG_DISPLAY_INLINE_BLOCK:
    case DONG_DISPLAY_FLEX:
    case DONG_DISPLAY_INLINE_FLEX:
    case DONG_DISPLAY_TABLE:
    case DONG_DISPLAY_INLINE_TABLE:
    case DONG_DISPLAY_TABLE_ROW:
    case DONG_DISPLAY_TABLE_ROW_GROUP:
    case DONG_DISPLAY_TABLE_HEADER_GROUP:
    case DONG_DISPLAY_TABLE_FOOTER_GROUP:
        return DONG_TAFFY_DISPLAY_FLEX;
    case DONG_DISPLAY_GRID:
    case DONG_DISPLAY_INLINE_GRID:
        return DONG_TAFFY_DISPLAY_GRID;
    case DONG_DISPLAY_FLOW_ROOT:
        return DONG_TAFFY_DISPLAY_FLOW_ROOT;
    case DONG_DISPLAY_NONE:
    case DONG_DISPLAY_TABLE_COLUMN:
    case DONG_DISPLAY_TABLE_COLUMN_GROUP:
        return DONG_TAFFY_DISPLAY_NONE;
    default:
        return DONG_TAFFY_DISPLAY_BLOCK;
    }
}

bool isInlineDisplay(uint8_t d) noexcept {
    return d == DONG_DISPLAY_INLINE ||
           d == DONG_DISPLAY_INLINE_BLOCK ||
           d == DONG_DISPLAY_INLINE_FLEX ||
           d == DONG_DISPLAY_INLINE_GRID ||
           d == DONG_DISPLAY_INLINE_TABLE;
}

bool isAtomicInlineDisplay(uint8_t d) noexcept {
    return d == DONG_DISPLAY_INLINE_BLOCK ||
           d == DONG_DISPLAY_INLINE_FLEX ||
           d == DONG_DISPLAY_INLINE_GRID ||
           d == DONG_DISPLAY_INLINE_TABLE;
}

uint8_t toTaffyAlignItems(uint8_t a) noexcept {
    switch (a) {
    case DONG_ALIGN_ITEMS_NORMAL: return DONG_TAFFY_ALIGN_ITEMS_NORMAL;
    case DONG_ALIGN_ITEMS_START: return DONG_TAFFY_ALIGN_ITEMS_START;
    case DONG_ALIGN_ITEMS_END: return DONG_TAFFY_ALIGN_ITEMS_END;
    case DONG_ALIGN_ITEMS_FLEX_START: return DONG_TAFFY_ALIGN_ITEMS_FLEX_START;
    case DONG_ALIGN_ITEMS_FLEX_END: return DONG_TAFFY_ALIGN_ITEMS_FLEX_END;
    case DONG_ALIGN_ITEMS_CENTER: return DONG_TAFFY_ALIGN_ITEMS_CENTER;
    case DONG_ALIGN_ITEMS_BASELINE: return DONG_TAFFY_ALIGN_ITEMS_BASELINE;
    default: return DONG_TAFFY_ALIGN_ITEMS_STRETCH;
    }
}

uint8_t toTaffyAlignSelf(uint8_t a) noexcept {
    switch (a) {
    case DONG_ALIGN_SELF_START: return DONG_TAFFY_ALIGN_SELF_START;
    case DONG_ALIGN_SELF_END: return DONG_TAFFY_ALIGN_SELF_END;
    case DONG_ALIGN_SELF_FLEX_START: return DONG_TAFFY_ALIGN_SELF_FLEX_START;
    case DONG_ALIGN_SELF_FLEX_END: return DONG_TAFFY_ALIGN_SELF_FLEX_END;
    case DONG_ALIGN_SELF_CENTER: return DONG_TAFFY_ALIGN_SELF_CENTER;
    case DONG_ALIGN_SELF_BASELINE: return DONG_TAFFY_ALIGN_SELF_BASELINE;
    case DONG_ALIGN_SELF_STRETCH: return DONG_TAFFY_ALIGN_SELF_STRETCH;
    default: return DONG_TAFFY_ALIGN_SELF_AUTO;
    }
}

uint8_t toTaffyJustifyContent(uint8_t j) noexcept {
    switch (j) {
    case DONG_JUSTIFY_FLEX_END: return DONG_TAFFY_ALIGN_CONTENT_FLEX_END;
    case DONG_JUSTIFY_CENTER: return DONG_TAFFY_ALIGN_CONTENT_CENTER;
    case DONG_JUSTIFY_SPACE_BETWEEN: return DONG_TAFFY_ALIGN_CONTENT_SPACE_BETWEEN;
    case DONG_JUSTIFY_SPACE_AROUND: return DONG_TAFFY_ALIGN_CONTENT_SPACE_AROUND;
    case DONG_JUSTIFY_SPACE_EVENLY: return DONG_TAFFY_ALIGN_CONTENT_SPACE_EVENLY;
    case DONG_JUSTIFY_START: return DONG_TAFFY_ALIGN_CONTENT_START;
    case DONG_JUSTIFY_END: return DONG_TAFFY_ALIGN_CONTENT_END;
    default: return DONG_TAFFY_ALIGN_CONTENT_FLEX_START;
    }
}

uint8_t toTaffyAlignContent(uint8_t a) noexcept {
    switch (a) {
    case DONG_ALIGN_CONTENT_NORMAL: return DONG_TAFFY_ALIGN_CONTENT_NORMAL;
    case DONG_ALIGN_CONTENT_FLEX_START: return DONG_TAFFY_ALIGN_CONTENT_FLEX_START;
    case DONG_ALIGN_CONTENT_FLEX_END: return DONG_TAFFY_ALIGN_CONTENT_FLEX_END;
    case DONG_ALIGN_CONTENT_CENTER: return DONG_TAFFY_ALIGN_CONTENT_CENTER;
    case DONG_ALIGN_CONTENT_SPACE_BETWEEN: return DONG_TAFFY_ALIGN_CONTENT_SPACE_BETWEEN;
    case DONG_ALIGN_CONTENT_SPACE_AROUND: return DONG_TAFFY_ALIGN_CONTENT_SPACE_AROUND;
    case DONG_ALIGN_CONTENT_START: return DONG_TAFFY_ALIGN_CONTENT_START;
    case DONG_ALIGN_CONTENT_END: return DONG_TAFFY_ALIGN_CONTENT_END;
    default: return DONG_TAFFY_ALIGN_CONTENT_STRETCH;
    }
}

uint8_t toTaffyOverflow(uint8_t o) noexcept {
    switch (o) {
    case DONG_OVERFLOW_HIDDEN: return DONG_TAFFY_OVERFLOW_HIDDEN;
    case DONG_OVERFLOW_SCROLL:
    case DONG_OVERFLOW_AUTO: return DONG_TAFFY_OVERFLOW_SCROLL;
    case DONG_OVERFLOW_CLIP: return DONG_TAFFY_OVERFLOW_CLIP;
    default: return DONG_TAFFY_OVERFLOW_VISIBLE;
    }
}

bool isScrollContainerStyle(const dom::ComputedStyleCore& st) noexcept {
    return st.overflow_x == DONG_OVERFLOW_SCROLL || st.overflow_x == DONG_OVERFLOW_AUTO ||
           st.overflow_y == DONG_OVERFLOW_SCROLL || st.overflow_y == DONG_OVERFLOW_AUTO;
}

bool trackBoundEq(const DongTaffyTrackBound& a, const DongTaffyTrackBound& b) noexcept {
    return a.kind == b.kind && std::fabs(a.value - b.value) <= 1e-4f;
}

bool trackSizingEq(const DongTaffyTrackSizing& a, const DongTaffyTrackSizing& b) noexcept {
    return trackBoundEq(a.min, b.min) && trackBoundEq(a.max, b.max);
}

bool placementEq(const DongTaffyGridPlacement& a, const DongTaffyGridPlacement& b) noexcept {
    return a.kind == b.kind && a.value == b.value;
}

uint32_t decodeUtf8Cp(std::string_view s, size_t& pos) noexcept {
    if (pos >= s.size()) return 0;
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 < 0x80u) { ++pos; return b0; }
    if ((b0 & 0xE0u) == 0xC0u && pos + 1 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        if ((b1 & 0xC0u) == 0x80u) {
            pos += 2;
            return ((static_cast<uint32_t>(b0 & 0x1Fu)) << 6) | (b1 & 0x3Fu);
        }
    } else if ((b0 & 0xF0u) == 0xE0u && pos + 2 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            pos += 3;
            return ((static_cast<uint32_t>(b0 & 0x0Fu)) << 12) |
                   ((static_cast<uint32_t>(b1 & 0x3Fu)) << 6) | (b2 & 0x3Fu);
        }
    } else if ((b0 & 0xF8u) == 0xF0u && pos + 3 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        const uint8_t b3 = static_cast<uint8_t>(s[pos + 3]);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
            pos += 4;
            return ((static_cast<uint32_t>(b0 & 0x07u)) << 18) |
                   ((static_cast<uint32_t>(b1 & 0x3Fu)) << 12) |
                   ((static_cast<uint32_t>(b2 & 0x3Fu)) << 6) | (b3 & 0x3Fu);
        }
    }
    ++pos;
    return 0xFFFDu;
}

bool isCjkIdeograph(uint32_t cp) noexcept {
    return (cp >= 0x2E80u && cp <= 0x9FFFu) ||
           (cp >= 0xAC00u && cp <= 0xD7AFu) ||
           (cp >= 0xF900u && cp <= 0xFAFFu) ||
           (cp >= 0xFF00u && cp <= 0xFFEFu) ||
           (cp >= 0x20000u && cp <= 0x2FA1Fu);
}

float estimateCpWeight(uint32_t cp) noexcept {
    if (cp == ' ' || cp == '\t') return 0.32f;
    if (isCjkIdeograph(cp) || cp >= 0x1F300u) return 1.0f;
    if (cp == 'i' || cp == 'l' || cp == '1' || cp == '.' || cp == ',' || cp == ':' || cp == ';' || cp == '!') {
        return 0.30f;
    }
    if (cp == 'm' || cp == 'w' || cp == 'M' || cp == 'W') return 0.78f;
    if (cp >= 'A' && cp <= 'Z') return 0.64f;
    return 0.55f;
}

uint64_t fnvMix64(uint64_t h, const void* data, size_t len) noexcept {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

float resolveLineHeightPx(const dom::ComputedStyleCore& st) noexcept {
    const float fs = st.font_size > 0.0f ? st.font_size : 16.0f;
    if ((st.flags & dom::kStyleFlagHasLineHeight) != 0 && !st.line_height.isAuto()) {
        if ((st.flags & dom::kStyleFlagLineHeightNum) != 0 || st.line_height.unit() == dom::LengthUnit::Unitless) {
            return st.line_height.value() * fs;
        }
        if (st.line_height.isPercent()) {
            return (st.line_height.value() * 0.01f) * fs;
        }
        if (st.line_height.value() > 0.0f) {
            return st.line_height.value();
        }
    }
    return fs * 1.25f;
}

} // namespace

// ============================================================================
// GridStyleExtra equality & parsing (rem/em/vw/vh/var()/calc())
// ============================================================================

bool GridStyleExtra::operator==(const GridStyleExtra& o) const noexcept {
    if (has_grid != o.has_grid) return false;
    if (!has_grid) return true;
    if (auto_flow != o.auto_flow ||
        grid_area_name != o.grid_area_name ||
        !placementEq(grid_column.start, o.grid_column.start) ||
        !placementEq(grid_column.end, o.grid_column.end) ||
        !placementEq(grid_row.start, o.grid_row.start) ||
        !placementEq(grid_row.end, o.grid_row.end) ||
        col_tracks_storage.size() != o.col_tracks_storage.size() ||
        row_tracks_storage.size() != o.row_tracks_storage.size() ||
        template_columns.size() != o.template_columns.size() ||
        template_rows.size() != o.template_rows.size() ||
        auto_columns.size() != o.auto_columns.size() ||
        auto_rows.size() != o.auto_rows.size() ||
        template_areas.size() != o.template_areas.size()) {
        return false;
    }
    for (size_t i = 0; i < col_tracks_storage.size(); ++i) {
        if (!trackSizingEq(col_tracks_storage[i], o.col_tracks_storage[i])) return false;
    }
    for (size_t i = 0; i < row_tracks_storage.size(); ++i) {
        if (!trackSizingEq(row_tracks_storage[i], o.row_tracks_storage[i])) return false;
    }
    for (size_t i = 0; i < template_columns.size(); ++i) {
        if (template_columns[i].kind != o.template_columns[i].kind ||
            template_columns[i].repeat_count != o.template_columns[i].repeat_count ||
            template_columns[i].track_count != o.template_columns[i].track_count) {
            return false;
        }
        if (template_columns[i].kind == DONG_TAFFY_REPEAT_SINGLE &&
            !trackSizingEq(template_columns[i].single, o.template_columns[i].single)) {
            return false;
        }
    }
    for (size_t i = 0; i < template_rows.size(); ++i) {
        if (template_rows[i].kind != o.template_rows[i].kind ||
            template_rows[i].repeat_count != o.template_rows[i].repeat_count ||
            template_rows[i].track_count != o.template_rows[i].track_count) {
            return false;
        }
        if (template_rows[i].kind == DONG_TAFFY_REPEAT_SINGLE &&
            !trackSizingEq(template_rows[i].single, o.template_rows[i].single)) {
            return false;
        }
    }
    for (size_t i = 0; i < auto_columns.size(); ++i) {
        if (!trackSizingEq(auto_columns[i], o.auto_columns[i])) return false;
    }
    for (size_t i = 0; i < auto_rows.size(); ++i) {
        if (!trackSizingEq(auto_rows[i], o.auto_rows[i])) return false;
    }
    for (const auto& [k, v] : template_areas) {
        auto it = o.template_areas.find(k);
        if (it == o.template_areas.end()) return false;
        if (v.row_start != it->second.row_start || v.row_end != it->second.row_end ||
            v.col_start != it->second.col_start || v.col_end != it->second.col_end) {
            return false;
        }
    }
    return true;
}

void DongViewV2::applyGridRawDecl(uint32_t slot,
                                  DongPropertyId prop_id,
                                  std::string_view raw_value,
                                  const dom::StyleResolveContext& rctx,
                                  float elem_font_size) {
    std::string expanded_buf;
    if (raw_value.find("var(") != std::string_view::npos) {
        if (!rctx.custom_props) return;
        std::string cur(raw_value);
        for (int depth = 0; depth < 8 && cur.find("var(") != std::string::npos; ++depth) {
            std::string next;
            if (!dom::css_detail::substituteCssVars(cur, *rctx.custom_props, next)) break;
            cur.swap(next);
        }
        if (cur.find("var(") != std::string::npos) return;
        expanded_buf = std::move(cur);
        raw_value = trim(expanded_buf);
    }

    GridStyleExtra& g = grid_extras_[slot];
    g.has_grid = true;
    switch (prop_id) {
    case DONG_PROP_GRID_TEMPLATE_COLUMNS:
        parseTrackList(raw_value, rctx, elem_font_size,
                       g.col_tracks_storage, g.template_columns, g.col_track_offsets);
        break;
    case DONG_PROP_GRID_TEMPLATE_ROWS:
        parseTrackList(raw_value, rctx, elem_font_size,
                       g.row_tracks_storage, g.template_rows, g.row_track_offsets);
        break;
    case DONG_PROP_GRID_AUTO_COLUMNS: {
        std::vector<std::string_view> toks;
        splitTopLevelTokens(raw_value, toks);
        g.auto_columns.clear();
        for (auto t : toks) g.auto_columns.push_back(parseSingleTrack(t, rctx, elem_font_size));
        break;
    }
    case DONG_PROP_GRID_AUTO_ROWS: {
        std::vector<std::string_view> toks;
        splitTopLevelTokens(raw_value, toks);
        g.auto_rows.clear();
        for (auto t : toks) g.auto_rows.push_back(parseSingleTrack(t, rctx, elem_font_size));
        break;
    }
    case DONG_PROP_GRID_COLUMN: {
        const size_t slash = raw_value.find('/');
        if (slash != std::string_view::npos) {
            g.grid_column.start = parsePlacement(raw_value.substr(0, slash));
            g.grid_column.end = parsePlacement(raw_value.substr(slash + 1));
        } else {
            g.grid_column.start = parsePlacement(raw_value);
            g.grid_column.end = dong_taffy_placement_auto();
        }
        break;
    }
    case DONG_PROP_GRID_ROW: {
        const size_t slash = raw_value.find('/');
        if (slash != std::string_view::npos) {
            g.grid_row.start = parsePlacement(raw_value.substr(0, slash));
            g.grid_row.end = parsePlacement(raw_value.substr(slash + 1));
        } else {
            g.grid_row.start = parsePlacement(raw_value);
            g.grid_row.end = dong_taffy_placement_auto();
        }
        break;
    }
    case DONG_PROP_GRID_COLUMN_START: g.grid_column.start = parsePlacement(raw_value); break;
    case DONG_PROP_GRID_COLUMN_END: g.grid_column.end = parsePlacement(raw_value); break;
    case DONG_PROP_GRID_ROW_START: g.grid_row.start = parsePlacement(raw_value); break;
    case DONG_PROP_GRID_ROW_END: g.grid_row.end = parsePlacement(raw_value); break;
    case DONG_PROP_GRID_TEMPLATE_AREAS: {
        g.template_areas.clear();
        size_t pos = 0;
        int16_t row = 1;
        while (pos < raw_value.size()) {
            while (pos < raw_value.size() && raw_value[pos] != '"' && raw_value[pos] != '\'') ++pos;
            if (pos >= raw_value.size()) break;
            const char q = raw_value[pos++];
            const size_t s = pos;
            while (pos < raw_value.size() && raw_value[pos] != q) ++pos;
            const std::string_view row_str = raw_value.substr(s, pos - s);
            if (pos < raw_value.size()) ++pos;
            std::vector<std::string_view> cells;
            splitTopLevelTokens(row_str, cells);
            int16_t col = 1;
            for (std::string_view cell : cells) {
                if (!cell.empty() && cell[0] != '.') {
                    auto& area = g.template_areas[std::string(cell)];
                    if (area.row_start == 0) {
                        area.row_start = row;
                        area.row_end = static_cast<int16_t>(row + 1);
                        area.col_start = col;
                        area.col_end = static_cast<int16_t>(col + 1);
                    } else {
                        area.row_start = std::min(area.row_start, row);
                        area.row_end = std::max(area.row_end, static_cast<int16_t>(row + 1));
                        area.col_start = std::min(area.col_start, col);
                        area.col_end = std::max(area.col_end, static_cast<int16_t>(col + 1));
                    }
                }
                ++col;
            }
            ++row;
        }
        break;
    }
    case DONG_PROP_GRID_AREA: {
        const std::string_view trimmed = trim(raw_value);
        if (trimmed.find('/') != std::string_view::npos) {
            std::vector<std::string_view> parts;
            size_t start = 0;
            while (start <= trimmed.size()) {
                const size_t sl = trimmed.find('/', start);
                if (sl == std::string_view::npos) {
                    parts.push_back(trim(trimmed.substr(start)));
                    break;
                }
                parts.push_back(trim(trimmed.substr(start, sl - start)));
                start = sl + 1;
            }
            g.grid_area_name.clear();
            if (parts.size() >= 1) g.grid_row.start = parsePlacement(parts[0]);
            if (parts.size() >= 2) g.grid_column.start = parsePlacement(parts[1]);
            if (parts.size() >= 3) g.grid_row.end = parsePlacement(parts[2]);
            if (parts.size() >= 4) g.grid_column.end = parsePlacement(parts[3]);
        } else if (!trimmed.empty() && !eqCI(trimmed, "auto")) {
            g.grid_area_name.assign(trimmed);
        }
        break;
    }
    case DONG_PROP_GRID_AUTO_FLOW:
        if (eqCI(raw_value, "column")) g.auto_flow = DONG_TAFFY_GRID_FLOW_COLUMN;
        else if (eqCI(raw_value, "row dense") || eqCI(raw_value, "dense")) g.auto_flow = DONG_TAFFY_GRID_FLOW_ROW_DENSE;
        else if (eqCI(raw_value, "column dense")) g.auto_flow = DONG_TAFFY_GRID_FLOW_COLUMN_DENSE;
        else g.auto_flow = DONG_TAFFY_GRID_FLOW_ROW;
        break;
    default:
        break;
    }
}

// ============================================================================
// Multi-span Inline Formatting Context (IFC) & Measure Callbacks
// ============================================================================

const InlineRunV2* DongViewV2::inlineRunFor(DongNodeHandle node) const noexcept {
    if (!arena_.isAlive(node) || node.index >= inline_run_by_slot_.size()) return nullptr;
    const uint32_t idx1 = inline_run_by_slot_[node.index];
    if (idx1 == 0 || idx1 > inline_runs_.size()) return nullptr;
    return &inline_runs_[idx1 - 1u];
}

bool DongViewV2::isInlineRunSecondaryMember(DongNodeHandle node) const noexcept {
    if (!arena_.isAlive(node) || node.index >= inline_secondary_member_.size()) return false;
    return inline_secondary_member_[node.index] != 0;
}

DongTaffyNode DongViewV2::taffyNodeFor(DongNodeHandle node) const noexcept {
    if (!arena_.isAlive(node) || node.index >= taffy_nodes_.size()) return DONG_TAFFY_INVALID_NODE;
    return taffy_nodes_[node.index];
}

void DongViewV2::setMeasureCallback(DongMeasureTextCallback cb, void* user_data) {
    measure_cb_ = cb;
    measure_user_data_ = user_data;
    force_full_taffy_sync_ = true;
    layout_dirty_ = true;
}

void DongViewV2::setBaselineCallback(BaselineCallback cb, void* user_data) {
    baseline_cb_ = cb;
    baseline_user_data_ = user_data;
    force_full_taffy_sync_ = true;
    layout_dirty_ = true;
}

void DongViewV2::measureMultiSpanIfcRun(InlineRunV2& run,
                                        float known_w,
                                        float known_h,
                                        float avail_w,
                                        DongTaffyAvailableSpaceKind w_kind,
                                        DongTaffySize* out_size,
                                        bool populate_span_offsets) {
    if (!out_size) return;
    out_size->width = 0.0f;
    out_size->height = 0.0f;

    if (measure_handles_inline_runs_ && measure_cb_ && arena_.isAlive(run.anchor_node)) {
        measure_cb_(measure_user_data_, public_handle_, run.anchor_node,
                    known_w, known_h, avail_w, std::numeric_limits<float>::quiet_NaN(),
                    static_cast<uint32_t>(w_kind),
                    static_cast<uint32_t>(DONG_TAFFY_AVAILABLE_MAX_CONTENT),
                    &out_size->width, &out_size->height);
        run.measured_width = out_size->width;
        run.measured_height = out_size->height;
        return;
    }

    const dom::ComputedStyleCore default_st{};
    const dom::ComputedStyleCore& block_st =
        (run.container_slot < has_style_.size() && has_style_[run.container_slot])
            ? styles_[run.container_slot]
            : default_st;
    const bool allow_wrap = (block_st.white_space != DONG_WHITE_SPACE_NOWRAP &&
                             block_st.white_space != DONG_WHITE_SPACE_PRE);
    const bool preserve_ws = (block_st.white_space == DONG_WHITE_SPACE_PRE ||
                              block_st.white_space == DONG_WHITE_SPACE_PRE_WRAP ||
                              block_st.white_space == DONG_WHITE_SPACE_BREAK_SPACES);

    float wrap_limit = std::numeric_limits<float>::infinity();
    if (allow_wrap) {
        if (!std::isnan(known_w) && known_w > 0.0f) {
            wrap_limit = known_w;
        } else if (w_kind == DONG_TAFFY_AVAILABLE_DEFINITE && !std::isnan(avail_w) && avail_w > 0.0f) {
            wrap_limit = avail_w;
        } else if (w_kind == DONG_TAFFY_AVAILABLE_MIN_CONTENT) {
            wrap_limit = 0.0f;
        }
    }

    struct Seg {
        size_t item_idx = 0;
        float w = 0.0f;
        float lh = 16.0f;
        bool is_space = false;
        bool is_newline = false;
    };
    std::vector<Seg> segs;
    segs.reserve(run.items.size() * 4u);

    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    for (size_t idx = 0; idx < run.items.size(); ++idx) {
        InlineSpanRunItemV2& it = run.items[idx];
        if (it.is_line_break) {
            const float lh = resolveLineHeightPx(block_st);
            segs.push_back(Seg{idx, 0.0f, lh, false, true});
            continue;
        }
        const std::string_view slice =
            (it.text_byte_offset + it.text_byte_len <= run.combined_text.size())
                ? std::string_view(run.combined_text.data() + it.text_byte_offset, it.text_byte_len)
                : std::string_view{};
        if (slice.empty()) continue;

        const dom::ComputedStyleCore* span_st_ptr = styleFor(it.style_node);
        const dom::ComputedStyleCore& span_st = span_st_ptr ? *span_st_ptr : block_st;
        const float fs = span_st.font_size > 0.0f ? span_st.font_size : 16.0f;
        const float lh_default = resolveLineHeightPx(span_st);

        float span_full_w = 0.0f;
        float span_lh = lh_default;
        if (measure_cb_ && arena_.isAlive(it.node)) {
            measure_cb_(measure_user_data_, public_handle_, it.node,
                        nan_f, nan_f, nan_f, nan_f,
                        static_cast<uint32_t>(DONG_TAFFY_AVAILABLE_MAX_CONTENT),
                        static_cast<uint32_t>(DONG_TAFFY_AVAILABLE_MAX_CONTENT),
                        &span_full_w, &span_lh);
            if (span_lh <= 0.0f) span_lh = lh_default;
        }

        // Split slice into word / space / CJK / newline tokens and distribute measured span width
        // proportionally by typographic glyph weight.
        struct RawTok {
            float weight = 0.0f;
            bool is_space = false;
            bool is_newline = false;
        };
        std::vector<RawTok> toks;
        float total_weight = 0.0f;
        size_t p = 0;
        while (p < slice.size()) {
            const uint32_t cp = decodeUtf8Cp(slice, p);
            if (cp == '\n') {
                toks.push_back(RawTok{0.0f, false, true});
                continue;
            }
            if (cp == '\r') continue;
            const bool sp = (cp == ' ' || cp == '\t');
            const float w = estimateCpWeight(cp) * fs +
                            (span_st.hasDefaultRare() ? 0.0f : span_st.rare().letter_spacing) +
                            (sp && !span_st.hasDefaultRare() ? span_st.rare().word_spacing : 0.0f);
            const float cw = std::max(0.0f, w);
            total_weight += cw;
            if (sp) {
                if (!preserve_ws && !toks.empty() && toks.back().is_space) {
                    continue;
                }
                toks.push_back(RawTok{cw, true, false});
            } else if (isCjkIdeograph(cp)) {
                toks.push_back(RawTok{cw, false, false});
            } else {
                if (!toks.empty() && !toks.back().is_space && !toks.back().is_newline) {
                    toks.back().weight += cw;
                } else {
                    toks.push_back(RawTok{cw, false, false});
                }
            }
        }
        const float scale = (span_full_w > 0.0f && total_weight > 0.0f)
                                ? (span_full_w / total_weight)
                                : 1.0f;
        for (const RawTok& rt : toks) {
            segs.push_back(Seg{idx, rt.weight * scale, span_lh, rt.is_space, rt.is_newline});
        }
    }

    if (populate_span_offsets) {
        for (auto& it : run.items) {
            it.rel_x = 1e30f;
            it.rel_y = 1e30f;
            it.width = 0.0f;
            it.height = 0.0f;
        }
    }
    std::vector<float> item_max_x(run.items.size(), 0.0f);
    std::vector<float> item_max_y(run.items.size(), 0.0f);

    const float first_indent = block_st.hasDefaultRare() ? 0.0f : std::max(0.0f, block_st.rare().text_indent);
    float line_x = first_indent;
    float line_y = 0.0f;
    float line_h = resolveLineHeightPx(block_st);
    float max_line_w = 0.0f;
    float first_line_h = 0.0f;
    bool line_has_content = false;
    uint32_t line_count = 0;

    auto finishLine = [&]() {
        max_line_w = std::max(max_line_w, line_x);
        if (line_count == 0) first_line_h = line_h;
        line_y += line_h;
        ++line_count;
        line_x = 0.0f;
        line_h = resolveLineHeightPx(block_st);
        line_has_content = false;
    };

    const uint32_t max_lines =
        (!block_st.hasDefaultRare() && block_st.rare().line_clamp > 0)
            ? static_cast<uint32_t>(block_st.rare().line_clamp)
            : UINT32_MAX;

    for (const Seg& sg : segs) {
        if (line_count >= max_lines) break;
        if (sg.is_newline) {
            if (populate_span_offsets && sg.item_idx < run.items.size()) {
                auto& it = run.items[sg.item_idx];
                it.rel_x = line_x;
                it.rel_y = line_y;
                it.width = 0.0f;
                it.height = sg.lh;
            }
            line_h = std::max(line_h, sg.lh);
            finishLine();
            continue;
        }
        if (sg.is_space && !preserve_ws && !line_has_content) {
            continue;
        }
        if (allow_wrap && line_has_content && !sg.is_space && (line_x + sg.w > wrap_limit + 0.05f)) {
            finishLine();
            if (line_count >= max_lines) break;
        }
        const float sx = line_x;
        const float sy = line_y;
        line_x += sg.w;
        line_h = std::max(line_h, sg.lh);
        if (!sg.is_space || preserve_ws) {
            line_has_content = true;
        }
        if (populate_span_offsets && sg.item_idx < run.items.size()) {
            auto& it = run.items[sg.item_idx];
            it.rel_x = std::min(it.rel_x, sx);
            it.rel_y = std::min(it.rel_y, sy);
            item_max_x[sg.item_idx] = std::max(item_max_x[sg.item_idx], sx + sg.w);
            item_max_y[sg.item_idx] = std::max(item_max_y[sg.item_idx], sy + sg.lh);
        }
    }
    if (line_has_content || line_count == 0) {
        if (!segs.empty()) {
            finishLine();
        }
    }

    if (populate_span_offsets) {
        for (size_t i = 0; i < run.items.size(); ++i) {
            auto& it = run.items[i];
            if (it.rel_x > 1e29f) {
                it.rel_x = 0.0f;
                it.rel_y = 0.0f;
                it.width = 0.0f;
                it.height = 0.0f;
            } else {
                it.width = std::max(0.0f, item_max_x[i] - it.rel_x);
                it.height = std::max(0.0f, item_max_y[i] - it.rel_y);
            }
        }
    }

    out_size->width = (!std::isnan(known_w) && known_w > 0.0f) ? known_w : max_line_w;
    out_size->height = (!std::isnan(known_h) && known_h > 0.0f) ? known_h : line_y;
    run.measured_width = out_size->width;
    run.measured_height = out_size->height;
    run.first_baseline = (first_line_h > 0.0f) ? (first_line_h * 0.8f) : (out_size->height * 0.8f);
}

void DongViewV2::taffyMeasureTrampoline(void* node_context,
                                        float known_w,
                                        float known_h,
                                        float avail_w,
                                        float avail_h,
                                        DongTaffyAvailableSpaceKind w_kind,
                                        DongTaffyAvailableSpaceKind h_kind,
                                        DongTaffySize* out_size) {
    if (!out_size) return;
    out_size->width = 0.0f;
    out_size->height = 0.0f;
    if (!node_context) return;
    const auto* ctx = static_cast<const TaffyMeasureCtx*>(node_context);
    if (!ctx->view) return;

    if (ctx->ifc_run_id != 0 && ctx->ifc_run_id <= ctx->view->inline_runs_.size()) {
        InlineRunV2& run = ctx->view->inline_runs_[ctx->ifc_run_id - 1u];
        ctx->view->measureMultiSpanIfcRun(run, known_w, known_h, avail_w, w_kind, out_size, true);
        return;
    }

    if (ctx->view->measure_cb_) {
        ctx->view->measure_cb_(ctx->view->measure_user_data_,
                               ctx->view->public_handle_,
                               ctx->node,
                               known_w, known_h, avail_w, avail_h,
                               static_cast<uint32_t>(w_kind),
                               static_cast<uint32_t>(h_kind),
                               &out_size->width,
                               &out_size->height);
        return;
    }

    // Deterministic typographic fallback for standalone headless layout tests without a measure_cb_.
    if (ctx->view->arena_.nodeKind(ctx->node) == DONG_NODE_TEXT) {
        std::string_view tv;
        if (ctx->view->arena_.getText(ctx->node, &tv) == DONG_RESULT_OK && !tv.empty()) {
            const DongNodeHandle par = ctx->view->arena_.parent(ctx->node);
            const dom::ComputedStyleCore* pst = ctx->view->styleFor(par);
            const float fs = (pst && pst->font_size > 0.0f) ? pst->font_size : 16.0f;
            const float lh = pst ? resolveLineHeightPx(*pst) : (fs * 1.25f);
            float w = 0.0f;
            for (size_t p = 0; p < tv.size(); ) {
                const uint32_t cp = decodeUtf8Cp(tv, p);
                w += estimateCpWeight(cp) * fs;
            }
            const float limit = !std::isnan(known_w) && known_w > 0.0f ? known_w
                              : (w_kind == DONG_TAFFY_AVAILABLE_DEFINITE && avail_w > 0.0f ? avail_w : 0.0f);
            if (limit > 0.0f && w > limit) {
                const float lines = std::max(1.0f, std::ceil(w / limit));
                out_size->width = !std::isnan(known_w) ? known_w : std::min(w, limit);
                out_size->height = lines * lh;
            } else {
                out_size->width = !std::isnan(known_w) ? known_w : w;
                out_size->height = lh;
            }
        }
    }
}

float DongViewV2::taffyBaselineTrampoline(void* node_context,
                                          float measured_w,
                                          float measured_h) {
    if (!node_context) return -1.0f;
    const auto* ctx = static_cast<const TaffyMeasureCtx*>(node_context);
    if (!ctx->view) return -1.0f;

    if (ctx->ifc_run_id != 0 && ctx->ifc_run_id <= ctx->view->inline_runs_.size()) {
        const InlineRunV2& run = ctx->view->inline_runs_[ctx->ifc_run_id - 1u];
        if (ctx->view->baseline_cb_ && ctx->view->arena_.isAlive(run.anchor_node)) {
            const float b = ctx->view->baseline_cb_(
                ctx->view->baseline_user_data_, ctx->view->public_handle_,
                run.anchor_node, measured_w, measured_h);
            if (b >= 0.0f) return b;
        }
        return (run.first_baseline > 0.0f) ? run.first_baseline : (measured_h * 0.8f);
    }

    if (ctx->view->baseline_cb_) {
        const float b = ctx->view->baseline_cb_(
            ctx->view->baseline_user_data_, ctx->view->public_handle_,
            ctx->node, measured_w, measured_h);
        if (b >= 0.0f) return b;
    }
    if (ctx->view->arena_.nodeKind(ctx->node) == DONG_NODE_TEXT && measured_h > 0.0f) {
        return measured_h * 0.8f;
    }
    return -1.0f;
}

// ============================================================================
// Taffy Style Mapping & Persistent Node Sync
// ============================================================================

void DongViewV2::fillTaffyStyle(uint32_t slot, DongTaffyStyle& out) {
    dong_taffy_style_init(&out);
    if (slot >= has_style_.size() || !has_style_[slot]) return;
    const dom::ComputedStyleCore& st = styles_[slot];
    const float fs = st.font_size > 0.0f ? st.font_size : 16.0f;
    const float rfs = root_font_size_ > 0.0f ? root_font_size_ : 16.0f;
    const float vw = static_cast<float>(viewport_w_);
    const float vh = static_cast<float>(viewport_h_);
    auto len = [&](dom::CompactLength l, bool allow_auto) noexcept {
        return toTaffyLength(l, fs, rfs, vw, vh, allow_auto);
    };

    out.display = toTaffyDisplay(st.display);
    out.box_sizing = (st.box_sizing == DONG_BOX_SIZING_BORDER_BOX)
                         ? DONG_TAFFY_BOX_SIZING_BORDER_BOX
                         : DONG_TAFFY_BOX_SIZING_CONTENT_BOX;
    out.overflow_x = toTaffyOverflow(st.overflow_x);
    out.overflow_y = toTaffyOverflow(st.overflow_y);
    // Taffy maps FIXED -> Position::Absolute; viewport attachment is handled via fixed_viewport_root_tn_.
    out.position = st.position;

    if (st.display == DONG_DISPLAY_TABLE || st.display == DONG_DISPLAY_INLINE_TABLE ||
        st.display == DONG_DISPLAY_TABLE_ROW_GROUP ||
        st.display == DONG_DISPLAY_TABLE_HEADER_GROUP ||
        st.display == DONG_DISPLAY_TABLE_FOOTER_GROUP) {
        out.flex_direction = DONG_TAFFY_FLEX_COLUMN;
        out.flex_wrap = DONG_TAFFY_FLEX_NOWRAP;
        out.align_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
        out.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_START;
    } else if (st.display == DONG_DISPLAY_TABLE_ROW) {
        out.flex_direction = DONG_TAFFY_FLEX_ROW;
        out.flex_wrap = DONG_TAFFY_FLEX_NOWRAP;
        out.align_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
        out.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_START;
    } else if (st.display == DONG_DISPLAY_INLINE_BLOCK) {
        // An inline-block is a vertical block container internally and an atomic inline item externally.
        out.flex_direction = DONG_TAFFY_FLEX_COLUMN;
        out.flex_wrap = DONG_TAFFY_FLEX_NOWRAP;
        out.align_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
        out.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_START;
    } else if (st.display == DONG_DISPLAY_INLINE) {
        out.flex_direction = DONG_TAFFY_FLEX_ROW;
        out.flex_wrap = DONG_TAFFY_FLEX_WRAP;
        out.align_items = DONG_TAFFY_ALIGN_ITEMS_BASELINE;
        if (st.text_align == DONG_TEXT_ALIGN_CENTER) {
            out.justify_content = DONG_TAFFY_ALIGN_CONTENT_CENTER;
        } else if (st.text_align == DONG_TEXT_ALIGN_RIGHT || st.text_align == DONG_TEXT_ALIGN_END) {
            out.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_END;
        } else {
            out.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_START;
        }
    } else {
        out.flex_direction = (st.flex_direction == DONG_FLEX_DIR_COLUMN) ? DONG_TAFFY_FLEX_COLUMN
                           : (st.flex_direction == DONG_FLEX_DIR_ROW_REVERSE) ? DONG_TAFFY_FLEX_ROW_REVERSE
                           : (st.flex_direction == DONG_FLEX_DIR_COLUMN_REVERSE) ? DONG_TAFFY_FLEX_COLUMN_REVERSE
                           : DONG_TAFFY_FLEX_ROW;
        out.flex_wrap = (st.flex_wrap == DONG_FLEX_WRAP_WRAP) ? DONG_TAFFY_FLEX_WRAP
                      : (st.flex_wrap == DONG_FLEX_WRAP_WRAP_REVERSE) ? DONG_TAFFY_FLEX_WRAP_REVERSE
                      : DONG_TAFFY_FLEX_NOWRAP;
        out.align_items = toTaffyAlignItems(st.align_items);
        out.justify_content = toTaffyJustifyContent(st.justify_content);
    }

    out.align_self = toTaffyAlignSelf(st.align_self);
    if (out.align_self == DONG_TAFFY_ALIGN_SELF_AUTO && isAtomicInlineDisplay(st.display)) {
        // Honor CSS vertical-align on inline-block / inline-flex / inline-grid boxes inside inline line wrappers.
        const uint8_t valign = st.hasDefaultRare() ? DONG_VERTICAL_ALIGN_BASELINE : st.rare().vertical_align;
        switch (valign) {
        case DONG_VERTICAL_ALIGN_TOP:
        case DONG_VERTICAL_ALIGN_TEXT_TOP:
            out.align_self = DONG_TAFFY_ALIGN_SELF_FLEX_START;
            break;
        case DONG_VERTICAL_ALIGN_MIDDLE:
            out.align_self = DONG_TAFFY_ALIGN_SELF_CENTER;
            break;
        case DONG_VERTICAL_ALIGN_BOTTOM:
        case DONG_VERTICAL_ALIGN_TEXT_BOTTOM:
            out.align_self = DONG_TAFFY_ALIGN_SELF_FLEX_END;
            break;
        case DONG_VERTICAL_ALIGN_BASELINE:
        default:
            out.align_self = DONG_TAFFY_ALIGN_SELF_AUTO; // inherits BASELINE from anonymous line row
            break;
        }
    }
    out.align_content = toTaffyAlignContent(st.align_content);
    out.flex_grow = (st.display == DONG_DISPLAY_TABLE_CELL && st.width.isAuto() && st.flex_grow == 0.0f)
                        ? 1.0f
                        : st.flex_grow;
    out.flex_shrink = st.flex_shrink;
    out.flex_basis = len(st.flex_basis, true);

    out.size.width = len(st.width, true);
    out.size.height = len(st.height, true);
    out.margin.top = len(st.margin[0], true);
    out.margin.right = len(st.margin[1], true);
    out.margin.bottom = len(st.margin[2], true);
    out.margin.left = len(st.margin[3], true);
    out.padding.top = len(st.padding[0], false);
    out.padding.right = len(st.padding[1], false);
    out.padding.bottom = len(st.padding[2], false);
    out.padding.left = len(st.padding[3], false);
    if (const dom::ElementData* el = arena_.elementBySlot(slot);
        el && el->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Summary)) {
        if (out.padding.left.kind == DONG_TAFFY_LENGTH_PX) {
            out.padding.left.value += 16.0f;
        } else {
            out.padding.left = dong_taffy_px(16.0f);
        }
    }
    out.gap.width = len(st.column_gap, false);
    out.gap.height = len(st.row_gap, false);

    auto borderSide = [&](int s) -> DongTaffyLength {
        const uint8_t bs = st.borderStyle(s);
        if (bs == DONG_BORDER_STYLE_NONE || bs == DONG_BORDER_STYLE_HIDDEN || bs == DONG_BORDER_STYLE_UNSET) {
            return dong_taffy_px(0.0f);
        }
        return dong_taffy_px(st.borderWidthPx(s));
    };
    out.border.top = borderSide(0);
    out.border.right = borderSide(1);
    out.border.bottom = borderSide(2);
    out.border.left = borderSide(3);

    if (!st.hasDefaultRare()) {
        const dom::StyleRareData& r = st.rare();
        out.min_size.width = len(r.min_width, true);
        out.min_size.height = len(r.min_height, true);
        out.max_size.width = len(r.max_width, true);
        out.max_size.height = len(r.max_height, true);
        out.inset.top = len(r.inset[0], true);
        out.inset.right = len(r.inset[1], true);
        out.inset.bottom = len(r.inset[2], true);
        out.inset.left = len(r.inset[3], true);
        if (r.aspect_ratio > 0.0f) out.aspect_ratio = r.aspect_ratio;
        if (r.has_justify_items) out.justify_items = toTaffyAlignItems(r.justify_items);
        if (r.has_justify_self) out.justify_self = toTaffyAlignSelf(r.justify_self);
    }

    if (slot < grid_extras_.size() && grid_extras_[slot].has_grid) {
        auto& g = grid_extras_[slot];
        for (size_t i = 0; i < g.template_columns.size(); ++i) {
            auto& comp = g.template_columns[i];
            if (comp.kind != DONG_TAFFY_REPEAT_SINGLE && i < g.col_track_offsets.size()) {
                comp.tracks = g.col_tracks_storage.data() + g.col_track_offsets[i];
            }
        }
        for (size_t i = 0; i < g.template_rows.size(); ++i) {
            auto& comp = g.template_rows[i];
            if (comp.kind != DONG_TAFFY_REPEAT_SINGLE && i < g.row_track_offsets.size()) {
                comp.tracks = g.row_tracks_storage.data() + g.row_track_offsets[i];
            }
        }
        out.grid_template_columns = g.template_columns.empty() ? nullptr : g.template_columns.data();
        out.grid_template_columns_len = g.template_columns.size();
        out.grid_template_rows = g.template_rows.empty() ? nullptr : g.template_rows.data();
        out.grid_template_rows_len = g.template_rows.size();
        out.grid_auto_columns = g.auto_columns.empty() ? nullptr : g.auto_columns.data();
        out.grid_auto_columns_len = g.auto_columns.size();
        out.grid_auto_rows = g.auto_rows.empty() ? nullptr : g.auto_rows.data();
        out.grid_auto_rows_len = g.auto_rows.size();
        out.grid_column = g.grid_column;
        out.grid_row = g.grid_row;
        out.grid_auto_flow = g.auto_flow;
        if (!g.grid_area_name.empty()) {
            uint32_t p = arena_.headerBySlot(slot) ? arena_.headerBySlot(slot)->parent : 0u;
            while (p != 0u && p < has_style_.size() && has_style_[p] &&
                   styles_[p].display == DONG_DISPLAY_CONTENTS) {
                const dom::NodeHeader* ph = arena_.headerBySlot(p);
                p = ph ? ph->parent : 0u;
            }
            if (p != 0u && p < grid_extras_.size() && !grid_extras_[p].template_areas.empty()) {
                if (auto it = grid_extras_[p].template_areas.find(g.grid_area_name);
                    it != grid_extras_[p].template_areas.end()) {
                    out.grid_row.start = dong_taffy_placement_line(it->second.row_start);
                    out.grid_row.end = dong_taffy_placement_line(it->second.row_end);
                    out.grid_column.start = dong_taffy_placement_line(it->second.col_start);
                    out.grid_column.end = dong_taffy_placement_line(it->second.col_end);
                }
            }
        }
    }
}

DongTaffyNode DongViewV2::ensureSlotTaffyNode(uint32_t slot,
                                              const DongTaffyStyle& ts,
                                              bool needs_measure_ctx,
                                              const std::vector<DongTaffyNode>& children,
                                              bool force_style) {
    ensureLayoutSlots(slot);
    const DongNodeHandle handle = arena_.handleBySlot(slot);
    if (needs_measure_ctx) {
        if (!slot_measure_ctx_[slot]) {
            slot_measure_ctx_[slot] = std::make_unique<TaffyMeasureCtx>();
        }
        slot_measure_ctx_[slot]->view = this;
        slot_measure_ctx_[slot]->node = handle;
        slot_measure_ctx_[slot]->ifc_run_id = 0;
    }

    DongTaffyNode tn = taffy_nodes_[slot];
    if (tn == DONG_TAFFY_INVALID_NODE) {
        if (needs_measure_ctx && children.empty()) {
            tn = dong_taffy_new_leaf_with_context(taffy_, &ts, slot_measure_ctx_[slot].get());
            taffy_has_context_[slot] = 1;
            taffy_children_cache_[slot].clear();
        } else if (children.empty()) {
            tn = dong_taffy_new_leaf(taffy_, &ts);
            taffy_has_context_[slot] = 0;
            taffy_children_cache_[slot].clear();
        } else {
            tn = dong_taffy_new_with_children(taffy_, &ts, children.data(), children.size());
            taffy_has_context_[slot] = 0;
            taffy_children_cache_[slot] = children;
        }
        taffy_nodes_[slot] = tn;
        taffy_style_dirty_[slot] = 0;
        return tn;
    }

    const bool want_ctx = (needs_measure_ctx && children.empty());
    if (want_ctx != (taffy_has_context_[slot] != 0)) {
        (void)dong_taffy_set_node_context(
            taffy_, tn, want_ctx ? static_cast<void*>(slot_measure_ctx_[slot].get()) : nullptr);
        taffy_has_context_[slot] = want_ctx ? 1u : 0u;
    }

    if (force_style || taffy_style_dirty_[slot] != 0) {
        (void)dong_taffy_set_style(taffy_, tn, &ts);
        taffy_style_dirty_[slot] = 0;
    }

    if (children != taffy_children_cache_[slot]) {
        (void)dong_taffy_set_children(taffy_, tn,
                                      children.empty() ? nullptr : children.data(),
                                      children.size());
        taffy_children_cache_[slot] = children;
    }
    return tn;
}

// ============================================================================
// Native <table> 2D Grid Mapping (<caption>, <colgroup>/<col>, border-collapse)
// ============================================================================

DongTaffyNode DongViewV2::syncTableSubtree(uint32_t slot,
                                           DongTaffyStyle& ts,
                                           std::vector<DongTaffyNode>* splice_into,
                                           bool force_sync) {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return DONG_TAFFY_INVALID_NODE;

    struct RowCollect {
        uint32_t row_slot = 0;
        uint32_t group_slot = 0;
        std::vector<uint32_t> cells;
    };

    std::vector<RowCollect> head_rows;
    std::vector<RowCollect> body_rows;
    std::vector<RowCollect> foot_rows;
    std::vector<uint32_t> top_captions;
    std::vector<uint32_t> bottom_captions;
    std::vector<dom::CompactLength> col_specs;
    TableLayoutBinding binding{};
    binding.table_slot = slot;

    const dom::ComputedStyleCore& tbl_st = styles_[slot];
    const uint8_t tbl_cap_side = tbl_st.hasDefaultRare() ? DONG_CAPTION_SIDE_TOP : tbl_st.rare().caption_side;

    auto readColSpanAttr = [&](uint32_t col_slot) -> uint16_t {
        int32_t sp = 1;
        std::string_view sv;
        if (const DongAtomId span_atom = arena_.atoms().find("span");
            span_atom != DONG_ATOM_INVALID &&
            arena_.getAttr(arena_.handleBySlot(col_slot), span_atom, &sv) == DONG_RESULT_OK) {
            (void)parseIntExact(sv, &sp);
        }
        return static_cast<uint16_t>(std::clamp<int32_t>(sp, 1, 64));
    };

    auto readColWidth = [&](uint32_t col_slot) -> dom::CompactLength {
        if (col_slot < has_style_.size() && has_style_[col_slot]) {
            const auto cw = styles_[col_slot].width;
            if (!cw.isAuto() && !cw.isNone()) return cw;
        }
        std::string_view wv;
        if (arena_.getAttr(arena_.handleBySlot(col_slot),
                           static_cast<DongAtomId>(dom::BuiltinAtom::Width), &wv) == DONG_RESULT_OK) {
            dom::CompactLength cl{};
            if (dom::parseCompactLength(wv, &cl)) return cl;
            float px = 0.0f;
            if (parse::tryParseFloat(trim(wv), px) && px > 0.0f) return dom::CompactLength::px(px);
        }
        return dom::CompactLength::autoLen();
    };

    auto collectCellsFromRow = [&](uint32_t row_slot, uint32_t group_slot, std::vector<RowCollect>& dst) {
        if (row_slot < has_style_.size() && has_style_[row_slot] &&
            styles_[row_slot].display == DONG_DISPLAY_NONE) {
            releaseSlotTaffyNodes(row_slot);
            return;
        }
        const dom::NodeHeader* rh = arena_.headerBySlot(row_slot);
        if (!rh) return;
        RowCollect rc{};
        rc.row_slot = row_slot;
        rc.group_slot = group_slot;
        for (uint32_t c = rh->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            if (ch && ch->kind == DONG_NODE_ELEMENT && c < has_style_.size() && has_style_[c]) {
                const uint8_t cd = styles_[c].display;
                if (cd != DONG_DISPLAY_NONE) {
                    const dom::ElementData* ce = arena_.elementBySlot(c);
                    if (cd == DONG_DISPLAY_TABLE_CELL ||
                        (ce && (ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Td) ||
                                ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Th)))) {
                        rc.cells.push_back(c);
                    }
                } else {
                    releaseSlotTaffyNodes(c);
                }
            }
            c = next;
        }
        (void)arena_.clearDirty(arena_.handleBySlot(row_slot), dom::kNodeFlagDirtyLayout);
        if (!rc.cells.empty()) {
            dst.push_back(std::move(rc));
        }
    };

    auto collectRowsFromGroup = [&](uint32_t group_slot, std::vector<RowCollect>& dst) {
        if (group_slot < has_style_.size() && has_style_[group_slot] &&
            styles_[group_slot].display == DONG_DISPLAY_NONE) {
            releaseSlotTaffyNodes(group_slot);
            return;
        }
        const dom::NodeHeader* gh = arena_.headerBySlot(group_slot);
        if (!gh) return;
        TableGroupLayout grp{};
        grp.slot = group_slot;
        for (uint32_t c = gh->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            if (ch && ch->kind == DONG_NODE_ELEMENT) {
                const size_t before = dst.size();
                collectCellsFromRow(c, group_slot, dst);
                if (dst.size() > before) grp.child_slots.push_back(c);
            }
            c = next;
        }
        (void)arena_.clearDirty(arena_.handleBySlot(group_slot), dom::kNodeFlagDirtyLayout);
        if (!grp.child_slots.empty()) {
            binding.groups.push_back(std::move(grp));
        }
    };

    for (uint32_t c = hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        const uint32_t next = ch ? ch->next_sibling : 0;
        if (ch && ch->kind == DONG_NODE_ELEMENT && c < has_style_.size() && has_style_[c]) {
            const uint8_t d = styles_[c].display;
            const dom::ElementData* ce = arena_.elementBySlot(c);
            if (d == DONG_DISPLAY_NONE) {
                releaseSlotTaffyNodes(c);
            } else if (d == DONG_DISPLAY_TABLE_CAPTION ||
                       (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Caption))) {
                const uint8_t cside = styles_[c].hasDefaultRare()
                                          ? tbl_cap_side
                                          : styles_[c].rare().caption_side;
                if (cside == DONG_CAPTION_SIDE_BOTTOM) bottom_captions.push_back(c);
                else top_captions.push_back(c);
            } else if (d == DONG_DISPLAY_TABLE_COLUMN_GROUP ||
                       (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Colgroup))) {
                bool saw_inner_col = false;
                for (uint32_t cc = ch->first_child; cc != 0; ) {
                    const dom::NodeHeader* cch = arena_.headerBySlot(cc);
                    const dom::ElementData* cce = arena_.elementBySlot(cc);
                    if (cce && cce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Col)) {
                        saw_inner_col = true;
                        const uint16_t sp = readColSpanAttr(cc);
                        const dom::CompactLength cw = readColWidth(cc);
                        for (uint16_t k = 0; k < sp && col_specs.size() < 64u; ++k) col_specs.push_back(cw);
                    }
                    cc = cch ? cch->next_sibling : 0;
                }
                if (!saw_inner_col) {
                    const uint16_t sp = readColSpanAttr(c);
                    const dom::CompactLength cw = readColWidth(c);
                    for (uint16_t k = 0; k < sp && col_specs.size() < 64u; ++k) col_specs.push_back(cw);
                }
            } else if (d == DONG_DISPLAY_TABLE_COLUMN ||
                       (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Col))) {
                const uint16_t sp = readColSpanAttr(c);
                const dom::CompactLength cw = readColWidth(c);
                for (uint16_t k = 0; k < sp && col_specs.size() < 64u; ++k) col_specs.push_back(cw);
            } else if (d == DONG_DISPLAY_TABLE_HEADER_GROUP) {
                collectRowsFromGroup(c, head_rows);
            } else if (d == DONG_DISPLAY_TABLE_ROW_GROUP) {
                collectRowsFromGroup(c, body_rows);
            } else if (d == DONG_DISPLAY_TABLE_FOOTER_GROUP) {
                collectRowsFromGroup(c, foot_rows);
            } else if (d == DONG_DISPLAY_TABLE_ROW) {
                collectCellsFromRow(c, 0u, body_rows);
            }
        }
        c = next;
    }

    std::vector<RowCollect> all_rows;
    all_rows.reserve(head_rows.size() + body_rows.size() + foot_rows.size());
    for (auto& r : head_rows) all_rows.push_back(std::move(r));
    for (auto& r : body_rows) all_rows.push_back(std::move(r));
    for (auto& r : foot_rows) all_rows.push_back(std::move(r));

    if (all_rows.empty() && top_captions.empty() && bottom_captions.empty()) {
        std::vector<DongTaffyNode> empty_children;
        const DongTaffyNode empty_tn = ensureSlotTaffyNode(slot, ts, false, empty_children, force_sync);
        (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyLayout);
        if (splice_into && empty_tn != DONG_TAFFY_INVALID_NODE) splice_into->push_back(empty_tn);
        return empty_tn;
    }

    struct PlacedCell {
        uint32_t slot = 0;
        uint16_t row = 0;
        uint16_t col = 0;
        uint16_t rowspan = 1;
        uint16_t colspan = 1;
    };

    std::vector<PlacedCell> placed;
    std::vector<std::vector<uint8_t>> occupied;
    uint16_t num_cols = static_cast<uint16_t>(std::min<size_t>(col_specs.size(), 64u));
    uint16_t cell_rows = static_cast<uint16_t>(all_rows.size());
    occupied.resize(cell_rows);

    for (uint16_t r = 0; r < all_rows.size(); ++r) {
        TableGroupLayout rgl{};
        rgl.slot = all_rows[r].row_slot;
        rgl.child_slots = all_rows[r].cells;
        binding.rows.push_back(std::move(rgl));

        uint16_t col = 0;
        for (uint32_t cell_slot : all_rows[r].cells) {
            auto& occ_row = occupied[r];
            while (col < occ_row.size() && occ_row[col] != 0u) ++col;

            int32_t cs = 1, rs = 1;
            const DongNodeHandle ch = arena_.handleBySlot(cell_slot);
            std::string_view attr_v;
            if (arena_.getAttr(ch, static_cast<DongAtomId>(dom::BuiltinAtom::Colspan), &attr_v) == DONG_RESULT_OK) {
                (void)parseIntExact(attr_v, &cs);
            }
            if (arena_.getAttr(ch, static_cast<DongAtomId>(dom::BuiltinAtom::Rowspan), &attr_v) == DONG_RESULT_OK) {
                (void)parseIntExact(attr_v, &rs);
            }
            const uint16_t colspan = static_cast<uint16_t>(std::clamp<int32_t>(cs, 1, 64));
            const uint16_t rowspan = static_cast<uint16_t>(std::clamp<int32_t>(rs, 1, 64));

            const uint16_t end_row = static_cast<uint16_t>(r + rowspan);
            const uint16_t end_col = static_cast<uint16_t>(col + colspan);
            if (end_row > occupied.size()) occupied.resize(end_row);
            for (uint16_t rr = r; rr < end_row; ++rr) {
                if (occupied[rr].size() < end_col) occupied[rr].resize(end_col, 0u);
                for (uint16_t cc = col; cc < end_col; ++cc) occupied[rr][cc] = 1u;
            }
            num_cols = std::max(num_cols, end_col);
            cell_rows = std::max(cell_rows, end_row);
            placed.push_back(PlacedCell{cell_slot, r, col, rowspan, colspan});
            col = end_col;
        }
    }

    if (num_cols == 0u) {
        num_cols = (!top_captions.empty() || !bottom_captions.empty()) ? 1u : 0u;
    }
    if (num_cols == 0u) {
        std::vector<DongTaffyNode> empty_children;
        const DongTaffyNode empty_tn = ensureSlotTaffyNode(slot, ts, false, empty_children, force_sync);
        (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyLayout);
        if (splice_into && empty_tn != DONG_TAFFY_INVALID_NODE) splice_into->push_back(empty_tn);
        return empty_tn;
    }

    const uint8_t bcollapse = tbl_st.hasDefaultRare() ? DONG_BORDER_COLLAPSE_SEPARATE : tbl_st.rare().border_collapse;
    const uint8_t tlayout = tbl_st.hasDefaultRare() ? DONG_TABLE_LAYOUT_AUTO : tbl_st.rare().table_layout;
    const float bsx = tbl_st.hasDefaultRare() ? 2.0f : tbl_st.rare().border_spacing_x;
    const float bsy = tbl_st.hasDefaultRare() ? 2.0f : tbl_st.rare().border_spacing_y;

    // CSS 2.2 §17.6.2 border-collapse: collapse interior border deduplication (idempotent via base_styles_).
    for (const auto& pc : placed) {
        if (pc.slot < styles_.size() && pc.slot < base_styles_.size()) {
            for (int s = 0; s < 4; ++s) {
                styles_[pc.slot].border_width_16[s] = base_styles_[pc.slot].border_width_16[s];
            }
        }
    }
    if (bcollapse == DONG_BORDER_COLLAPSE_COLLAPSE && !placed.empty()) {
        std::vector<int32_t> cell_grid(static_cast<size_t>(cell_rows) * num_cols, -1);
        for (size_t idx = 0; idx < placed.size(); ++idx) {
            const auto& pc = placed[idx];
            for (uint16_t rr = pc.row; rr < pc.row + pc.rowspan && rr < cell_rows; ++rr) {
                for (uint16_t cc = pc.col; cc < pc.col + pc.colspan && cc < num_cols; ++cc) {
                    cell_grid[static_cast<size_t>(rr) * num_cols + cc] = static_cast<int32_t>(idx);
                }
            }
        }
        auto visBorder = [&](uint32_t s_slot, int side) -> float {
            if (s_slot >= has_style_.size() || !has_style_[s_slot]) return 0.0f;
            const auto& st = styles_[s_slot];
            const uint8_t bs = st.borderStyle(side);
            if (bs == DONG_BORDER_STYLE_NONE || bs == DONG_BORDER_STYLE_HIDDEN || bs == DONG_BORDER_STYLE_UNSET) {
                return 0.0f;
            }
            return st.borderWidthPx(side);
        };
        const float tbl_bw[4] = {visBorder(slot, 0), visBorder(slot, 1), visBorder(slot, 2), visBorder(slot, 3)};

        for (size_t idx = 0; idx < placed.size(); ++idx) {
            const auto& pc = placed[idx];
            if (pc.col > 0) {
                const int32_t left_idx = cell_grid[static_cast<size_t>(pc.row) * num_cols + (pc.col - 1)];
                if (left_idx >= 0 && static_cast<size_t>(left_idx) != idx) {
                    const uint32_t lslot = placed[static_cast<size_t>(left_idx)].slot;
                    const float lw = visBorder(lslot, 1);
                    const float rw = visBorder(pc.slot, 3);
                    if (lw >= rw && lw > 0.0f) styles_[pc.slot].setBorderWidthPx(3, 0.0f);
                    else if (rw > lw) styles_[lslot].setBorderWidthPx(1, 0.0f);
                }
            } else if (tbl_bw[3] > 0.0f && tbl_bw[3] >= visBorder(pc.slot, 3)) {
                styles_[pc.slot].setBorderWidthPx(3, 0.0f);
            }
            if (pc.col + pc.colspan >= num_cols && tbl_bw[1] > 0.0f && tbl_bw[1] >= visBorder(pc.slot, 1)) {
                styles_[pc.slot].setBorderWidthPx(1, 0.0f);
            }
            if (pc.row > 0) {
                const int32_t top_idx = cell_grid[static_cast<size_t>(pc.row - 1) * num_cols + pc.col];
                if (top_idx >= 0 && static_cast<size_t>(top_idx) != idx) {
                    const uint32_t tslot = placed[static_cast<size_t>(top_idx)].slot;
                    const float tw = visBorder(tslot, 2);
                    const float bw = visBorder(pc.slot, 0);
                    if (tw >= bw && tw > 0.0f) styles_[pc.slot].setBorderWidthPx(0, 0.0f);
                    else if (bw > tw) styles_[tslot].setBorderWidthPx(2, 0.0f);
                }
            } else if (top_captions.empty() && tbl_bw[0] > 0.0f && tbl_bw[0] >= visBorder(pc.slot, 0)) {
                styles_[pc.slot].setBorderWidthPx(0, 0.0f);
            }
            if (bottom_captions.empty() && pc.row + pc.rowspan >= cell_rows &&
                tbl_bw[2] > 0.0f && tbl_bw[2] >= visBorder(pc.slot, 2)) {
                styles_[pc.slot].setBorderWidthPx(2, 0.0f);
            }
        }
    }

    ts.display = DONG_TAFFY_DISPLAY_GRID;
    ts.align_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
    ts.justify_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
    ts.justify_content = DONG_TAFFY_ALIGN_CONTENT_STRETCH;
    ts.align_content = DONG_TAFFY_ALIGN_CONTENT_START;

    if (bcollapse == DONG_BORDER_COLLAPSE_COLLAPSE) {
        ts.gap.width = dong_taffy_px(0.0f);
        ts.gap.height = dong_taffy_px(0.0f);
    } else {
        ts.gap.width = dong_taffy_px(std::max(0.0f, bsx));
        ts.gap.height = dong_taffy_px(std::max(0.0f, bsy));
        if (bsx > 0.0f) {
            if (ts.padding.left.kind == DONG_TAFFY_LENGTH_PX) ts.padding.left.value += bsx;
            if (ts.padding.right.kind == DONG_TAFFY_LENGTH_PX) ts.padding.right.value += bsx;
        }
        if (bsy > 0.0f) {
            if (ts.padding.top.kind == DONG_TAFFY_LENGTH_PX) ts.padding.top.value += bsy;
            if (ts.padding.bottom.kind == DONG_TAFFY_LENGTH_PX) ts.padding.bottom.value += bsy;
        }
    }

    // Initialize explicit column widths from <colgroup>/<col> specs first, then single-column cell widths.
    std::vector<dom::CompactLength> col_explicit_w(num_cols, dom::CompactLength::autoLen());
    for (uint16_t c = 0; c < num_cols && c < col_specs.size(); ++c) {
        if (!col_specs[c].isAuto() && !col_specs[c].isNone()) {
            col_explicit_w[c] = col_specs[c];
        }
    }
    for (const auto& pc : placed) {
        if (pc.colspan == 1u && pc.col < num_cols && pc.slot < has_style_.size() && has_style_[pc.slot]) {
            const auto& cw = styles_[pc.slot].width;
            if (!cw.isAuto() && !cw.isNone() && col_explicit_w[pc.col].isAuto()) {
                col_explicit_w[pc.col] = cw;
            }
        }
    }

    const float fs = tbl_st.font_size > 0.0f ? tbl_st.font_size : 16.0f;
    const float rfs = root_font_size_ > 0.0f ? root_font_size_ : 16.0f;
    const float vw = static_cast<float>(viewport_w_);
    const float vh = static_cast<float>(viewport_h_);

    std::vector<DongTaffyGridTemplateComponent> col_comps(num_cols);
    for (uint16_t c = 0; c < num_cols; ++c) {
        const auto cw = col_explicit_w[c];
        if (!cw.isAuto() && !cw.isNone()) {
            const DongTaffyLength tl = toTaffyLength(cw, fs, rfs, vw, vh, true);
            if (tl.kind == DONG_TAFFY_LENGTH_PERCENT) {
                col_comps[c] = dong_taffy_grid_single(dong_taffy_track_percent(tl.value));
            } else if (tl.kind == DONG_TAFFY_LENGTH_PX) {
                col_comps[c] = dong_taffy_grid_single(dong_taffy_track_px(tl.value));
            } else {
                col_comps[c] = dong_taffy_grid_single(dong_taffy_track_auto());
            }
        } else if (tlayout == DONG_TABLE_LAYOUT_FIXED) {
            col_comps[c] = dong_taffy_grid_single(
                dong_taffy_track_minmax(dong_taffy_bound_px(0.0f), dong_taffy_bound_fr(1.0f)));
        } else {
            col_comps[c] = dong_taffy_grid_single(dong_taffy_track_auto());
        }
    }

    const uint16_t top_cap_rows = static_cast<uint16_t>(top_captions.size());
    const uint16_t bot_cap_rows = static_cast<uint16_t>(bottom_captions.size());
    const uint16_t total_rows = static_cast<uint16_t>(top_cap_rows + cell_rows + bot_cap_rows);
    std::vector<DongTaffyGridTemplateComponent> row_comps(
        total_rows, dong_taffy_grid_single(dong_taffy_track_auto()));

    ts.grid_template_columns = col_comps.data();
    ts.grid_template_columns_len = col_comps.size();
    ts.grid_template_rows = row_comps.data();
    ts.grid_template_rows_len = row_comps.size();

    std::vector<DongTaffyNode> grid_items;
    grid_items.reserve(placed.size() + top_captions.size() + bottom_captions.size());

    auto syncCaption = [&](uint32_t cap_slot, uint16_t row_idx_1based) {
        const DongTaffyNode ctn = syncTaffySubtree(cap_slot, nullptr, false, force_sync);
        if (ctn == DONG_TAFFY_INVALID_NODE) return;
        DongTaffyStyle cts{};
        fillTaffyStyle(cap_slot, cts);
        cts.display = DONG_TAFFY_DISPLAY_BLOCK;
        cts.grid_column.start = dong_taffy_placement_line(1);
        cts.grid_column.end = dong_taffy_placement_span(num_cols);
        cts.grid_row.start = dong_taffy_placement_line(static_cast<int16_t>(row_idx_1based));
        cts.grid_row.end = dong_taffy_placement_span(1);
        (void)dong_taffy_set_style(taffy_, ctn, &cts);
        grid_items.push_back(ctn);
    };

    for (uint16_t i = 0; i < top_cap_rows; ++i) {
        syncCaption(top_captions[i], static_cast<uint16_t>(i + 1u));
    }

    for (const auto& pc : placed) {
        const DongTaffyNode ctn = syncTaffySubtree(pc.slot, nullptr, false, force_sync);
        if (ctn == DONG_TAFFY_INVALID_NODE) continue;
        DongTaffyStyle cts{};
        fillTaffyStyle(pc.slot, cts);
        cts.display = (cts.display == DONG_TAFFY_DISPLAY_NONE) ? DONG_TAFFY_DISPLAY_NONE : DONG_TAFFY_DISPLAY_BLOCK;
        cts.flex_grow = 0.0f;
        cts.size.width = dong_taffy_auto();
        if (cts.size.height.kind == DONG_TAFFY_LENGTH_PX) {
            if (cts.min_size.height.kind != DONG_TAFFY_LENGTH_PX ||
                cts.min_size.height.value < cts.size.height.value) {
                cts.min_size.height = cts.size.height;
            }
            cts.size.height = dong_taffy_auto();
        }
        cts.grid_column.start = dong_taffy_placement_line(static_cast<int16_t>(pc.col + 1));
        cts.grid_column.end = dong_taffy_placement_span(pc.colspan);
        cts.grid_row.start = dong_taffy_placement_line(static_cast<int16_t>(top_cap_rows + pc.row + 1));
        cts.grid_row.end = dong_taffy_placement_span(pc.rowspan);
        (void)dong_taffy_set_style(taffy_, ctn, &cts);
        grid_items.push_back(ctn);
    }

    for (uint16_t i = 0; i < bot_cap_rows; ++i) {
        syncCaption(bottom_captions[i], static_cast<uint16_t>(top_cap_rows + cell_rows + i + 1u));
    }

    const DongTaffyNode tn = ensureSlotTaffyNode(slot, ts, false, grid_items, true);
    table_bindings_.push_back(std::move(binding));
    (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyLayout);
    if (splice_into && tn != DONG_TAFFY_INVALID_NODE) splice_into->push_back(tn);
    return tn;
}

// ============================================================================
// Persistent Taffy Subtree Sync + Unified Multi-Span IFC + Single inline-block
// ============================================================================

DongTaffyNode DongViewV2::syncTaffySubtree(uint32_t slot,
                                           std::vector<DongTaffyNode>* splice_into,
                                           bool parent_is_flex,
                                           bool force_sync) {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return DONG_TAFFY_INVALID_NODE;
    ensureLayoutSlots(slot);

    if (hdr->kind == DONG_NODE_TEXT) {
        std::string_view tv;
        if (arena_.getText(arena_.handleBySlot(slot), &tv) == DONG_RESULT_OK) {
            bool all_ws = true;
            for (char c : tv) {
                if (!isSpace(c)) { all_ws = false; break; }
            }
            if (all_ws) {
                bool preserve = false;
                if (hdr->parent != 0 && hdr->parent < has_style_.size() && has_style_[hdr->parent]) {
                    const uint8_t ws = styles_[hdr->parent].white_space;
                    preserve = (ws == DONG_WHITE_SPACE_PRE ||
                                ws == DONG_WHITE_SPACE_PRE_WRAP ||
                                ws == DONG_WHITE_SPACE_BREAK_SPACES);
                }
                if (!preserve) {
                    bool keep_inline_space = false;
                    if (hdr->parent != 0 && hdr->parent < has_style_.size() && has_style_[hdr->parent]) {
                        const uint8_t pdisp = styles_[hdr->parent].display;
                        const bool p_flex_or_grid =
                            (pdisp == DONG_DISPLAY_FLEX || pdisp == DONG_DISPLAY_INLINE_FLEX ||
                             pdisp == DONG_DISPLAY_GRID || pdisp == DONG_DISPLAY_INLINE_GRID);
                        if (!p_flex_or_grid && hdr->prev_sibling != 0 && hdr->next_sibling != 0) {
                            auto isInlineSibling = [&](uint32_t sib) noexcept -> bool {
                                const dom::NodeHeader* sh = arena_.headerBySlot(sib);
                                if (!sh) return false;
                                if (sh->kind == DONG_NODE_TEXT) return true;
                                if ((sh->kind == DONG_NODE_ELEMENT || sh->kind == DONG_NODE_PSEUDO_ELEMENT) &&
                                    sib < has_style_.size() && has_style_[sib]) {
                                    const auto& ss = styles_[sib];
                                    return ss.display != DONG_DISPLAY_NONE &&
                                           ss.position != DONG_POSITION_ABSOLUTE &&
                                           ss.position != DONG_POSITION_FIXED &&
                                           isInlineDisplay(ss.display);
                                }
                                return false;
                            };
                            keep_inline_space = isInlineSibling(hdr->prev_sibling) &&
                                                isInlineSibling(hdr->next_sibling);
                        }
                    }
                    if (!keep_inline_space) {
                        releaseSlotTaffyNodes(slot);
                        (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyLayout);
                        return DONG_TAFFY_INVALID_NODE;
                    }
                }
            }
        }

        const bool was_dirty = force_sync || ((hdr->flags & dom::kNodeFlagDirtyLayout) != 0);
        const bool had_node = (taffy_nodes_[slot] != DONG_TAFFY_INVALID_NODE);
        DongTaffyStyle ts{};
        dong_taffy_style_init(&ts);
        std::vector<DongTaffyNode> no_children;
        const DongTaffyNode tn = ensureSlotTaffyNode(slot, ts, true, no_children, !had_node);
        if (had_node && was_dirty && tn != DONG_TAFFY_INVALID_NODE) {
            (void)dong_taffy_mark_dirty(taffy_, tn);
        }
        (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyLayout);
        if (splice_into && tn != DONG_TAFFY_INVALID_NODE) splice_into->push_back(tn);
        return tn;
    }

    if (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_TAFFY_INVALID_NODE;
    }

    if (slot < has_style_.size() && has_style_[slot] &&
        styles_[slot].display == DONG_DISPLAY_CONTENTS && splice_into != nullptr) {
        releaseSlotTaffyNodes(slot);
        (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyLayout);
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            (void)syncTaffySubtree(c, splice_into, parent_is_flex, force_sync);
            c = next;
        }
        return DONG_TAFFY_INVALID_NODE;
    }

    DongTaffyStyle ts{};
    fillTaffyStyle(slot, ts);
    if (ts.display == DONG_TAFFY_DISPLAY_NONE) {
        releaseSlotTaffyNodes(slot);
        (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyLayout);
        return DONG_TAFFY_INVALID_NODE;
    }

    const bool is_fixed_self =
        (slot < has_style_.size() && has_style_[slot] && styles_[slot].position == DONG_POSITION_FIXED);
    if ((taffy_was_fixed_[slot] != 0) != is_fixed_self) {
        taffy_was_fixed_[slot] = is_fixed_self ? 1u : 0u;
        taffy_style_dirty_[slot] = 1;
        if (!is_fixed_self && fixed_viewport_root_tn_ != DONG_TAFFY_INVALID_NODE &&
            taffy_nodes_[slot] != DONG_TAFFY_INVALID_NODE) {
            (void)dong_taffy_remove_child(taffy_, fixed_viewport_root_tn_, taffy_nodes_[slot]);
            auto& fc = fixed_viewport_children_cache_;
            fc.erase(std::remove(fc.begin(), fc.end(), taffy_nodes_[slot]), fc.end());
        }
    }

    if (slot < has_style_.size() && has_style_[slot] &&
        (styles_[slot].display == DONG_DISPLAY_TABLE || styles_[slot].display == DONG_DISPLAY_INLINE_TABLE)) {
        std::vector<DongTaffyNode>* dst = is_fixed_self ? nullptr : splice_into;
        const DongTaffyNode tn = syncTableSubtree(slot, ts, dst, force_sync);
        if (is_fixed_self && tn != DONG_TAFFY_INVALID_NODE) {
            fixed_root_slots_.push_back(slot);
        }
        return tn;
    }

    const uint8_t css_disp = (slot < has_style_.size() && has_style_[slot]) ? styles_[slot].display : DONG_DISPLAY_BLOCK;
    const bool is_block_container =
        (ts.display == DONG_TAFFY_DISPLAY_BLOCK ||
         ts.display == DONG_TAFFY_DISPLAY_FLOW_ROOT ||
         css_disp == DONG_DISPLAY_INLINE_BLOCK);

    const bool out_of_flow_self =
        (ts.position == DONG_POSITION_ABSOLUTE || ts.position == DONG_POSITION_FIXED);
    const bool flex_item_role = (parent_is_flex && !is_fixed_self && !out_of_flow_self);
    if ((taffy_was_flex_item_[slot] != 0) != flex_item_role) {
        taffy_was_flex_item_[slot] = flex_item_role ? 1u : 0u;
        taffy_style_dirty_[slot] = 1;
    }
    if (flex_item_role && (ts.display == DONG_TAFFY_DISPLAY_BLOCK || ts.display == DONG_TAFFY_DISPLAY_FLOW_ROOT)) {
        ts.display = DONG_TAFFY_DISPLAY_FLEX;
        ts.flex_direction = DONG_TAFFY_FLEX_COLUMN;
        ts.flex_wrap = DONG_TAFFY_FLEX_NOWRAP;
        ts.align_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
    }
    const bool child_parent_is_flex = (ts.display == DONG_TAFFY_DISPLAY_FLEX && !is_block_container);

    const dom::ElementData* self_elem = arena_.elementBySlot(slot);
    const bool is_leaf_control =
        self_elem && (self_elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea) ||
                      self_elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Select) ||
                      self_elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video) ||
                      self_elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input));
    const bool is_closed_details =
        self_elem && self_elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Details) &&
        (self_elem->state_flags & dom::kElemStateOpen) == 0u;
    uint32_t closed_details_summary = 0u;
    if (is_closed_details) {
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const dom::ElementData* ce = arena_.elementBySlot(c);
            if (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Summary)) {
                closed_details_summary = c;
                break;
            }
            c = ch ? ch->next_sibling : 0;
        }
    }

    std::vector<DongTaffyNode> child_nodes;
    size_t used_anon_rows = 0;
    size_t used_ifc_leaves = 0;

    if (is_leaf_control) {
        // Replaced controls (<input>, <textarea>, <select>, <video>) render via dedicated painter paths.
    } else if (is_closed_details) {
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            if (c == closed_details_summary) {
                (void)syncTaffySubtree(c, &child_nodes, false, force_sync);
            } else {
                releaseSlotTaffyNodes(c);
            }
            c = next;
        }
    } else if (!is_block_container) {
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            const dom::ElementData* ce = arena_.elementBySlot(c);
            if (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Br)) {
                DongTaffyStyle br_st{};
                dong_taffy_style_init(&br_st);
                br_st.display = DONG_TAFFY_DISPLAY_BLOCK;
                br_st.size.width = dong_taffy_percent(1.0f);
                br_st.size.height = dong_taffy_px(0.0f);
                std::vector<DongTaffyNode> empty_ch;
                const DongTaffyNode br_tn = ensureSlotTaffyNode(c, br_st, false, empty_ch, false);
                (void)arena_.clearDirty(arena_.handleBySlot(c), dom::kNodeFlagDirtyLayout);
                if (br_tn != DONG_TAFFY_INVALID_NODE) child_nodes.push_back(br_tn);
            } else {
                (void)syncTaffySubtree(c, &child_nodes, child_parent_is_flex, force_sync);
            }
            c = next;
        }
    } else {
        // Block Formatting Context + True Multi-Span Inline Formatting Context (IFC) grouping:
        // - Consecutive pure-inline text & inline elements (<p>text <b>bold</b> <span>tag</span></p>, <br>)
        //   collapse into a unified multi-span InlineRunV2 paragraph leaf so Taffy wraps across spans!
        // - Any inline sequence containing atomic inline boxes (inline-block / inline-flex / inline-grid / <img>)
        //   — including a SINGLE inline-block child inside a BLOCK container — wraps inside a persistent
        //   anonymous flex-row-wrap line container with BASELINE alignment so inline-block shrinks-to-fit!
        struct LinePart {
            bool is_ifc = false;
            InlineRunV2 ifc_run;
            uint64_t ifc_hash = 0;
            bool ifc_has_inline_elem = false;
            bool ifc_any_dirty = false;
            DongTaffyNode atomic_tn = DONG_TAFFY_INVALID_NODE;
            uint32_t atomic_slot = 0;
        };
        std::vector<LinePart> line_parts;

        auto isReplacedInlineImg = [&](uint32_t s) noexcept -> bool {
            const dom::ElementData* e = arena_.elementBySlot(s);
            if (!e) return false;
            return e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img) ||
                   e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input) ||
                   e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Button) ||
                   e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Select) ||
                   e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea) ||
                   e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Canvas) ||
                   e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Svg) ||
                   e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video);
        };

        auto isPureInlineElement = [&](uint32_t s) noexcept -> bool {
            const dom::NodeHeader* h = arena_.headerBySlot(s);
            if (!h || (h->kind != DONG_NODE_ELEMENT && h->kind != DONG_NODE_PSEUDO_ELEMENT)) return false;
            if (s >= has_style_.size() || !has_style_[s]) return false;
            const auto& cs = styles_[s];
            if (cs.display == DONG_DISPLAY_NONE) return false;
            if (cs.position == DONG_POSITION_ABSOLUTE || cs.position == DONG_POSITION_FIXED) return false;
            if (const dom::ElementData* e = arena_.elementBySlot(s);
                e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Br)) {
                return true;
            }
            if (isReplacedInlineImg(s)) return false;
            if (cs.display != DONG_DISPLAY_INLINE) return false;
            // Verify inline element doesn't wrap nested block/atomic-inline boxes.
            for (uint32_t gc = h->first_child; gc != 0; ) {
                const dom::NodeHeader* gh = arena_.headerBySlot(gc);
                if (gh && (gh->kind == DONG_NODE_ELEMENT || gh->kind == DONG_NODE_PSEUDO_ELEMENT)) {
                    if (isReplacedInlineImg(gc)) return false;
                    if (gc < has_style_.size() && has_style_[gc]) {
                        const auto& gs = styles_[gc];
                        const dom::ElementData* ge = arena_.elementBySlot(gc);
                        const bool is_br = ge && ge->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Br);
                        if (gs.display != DONG_DISPLAY_NONE &&
                            gs.display != DONG_DISPLAY_CONTENTS &&
                            gs.display != DONG_DISPLAY_INLINE && !is_br) {
                            return false;
                        }
                    }
                }
                gc = gh ? gh->next_sibling : 0;
            }
            return true;
        };

        auto ensureCurrentIfcPart = [&]() -> LinePart& {
            if (line_parts.empty() || !line_parts.back().is_ifc) {
                LinePart lp{};
                lp.is_ifc = true;
                lp.ifc_run.container_slot = slot;
                lp.ifc_hash = 14695981039346656037ull;
                line_parts.push_back(std::move(lp));
            }
            return line_parts.back();
        };

        auto appendPureInlineToIfc = [&](auto& self_fn, uint32_t cur_s, uint32_t style_s) -> void {
            const dom::NodeHeader* h = arena_.headerBySlot(cur_s);
            if (!h) return;
            ensureLayoutSlots(cur_s);
            if ((h->flags & dom::kNodeFlagDirtyLayout) != 0) {
                ensureCurrentIfcPart().ifc_any_dirty = true;
            }
            if (h->kind == DONG_NODE_TEXT) {
                std::string_view tv;
                if (arena_.getText(arena_.handleBySlot(cur_s), &tv) != DONG_RESULT_OK || tv.empty()) {
                    (void)arena_.clearDirty(arena_.handleBySlot(cur_s), dom::kNodeFlagDirtyLayout);
                    return;
                }
                bool all_ws = true;
                for (char ch_c : tv) {
                    if (!isSpace(ch_c)) { all_ws = false; break; }
                }
                const uint8_t ws_mode = (style_s < has_style_.size() && has_style_[style_s])
                                            ? styles_[style_s].white_space
                                            : DONG_WHITE_SPACE_NORMAL;
                const bool preserve = (ws_mode == DONG_WHITE_SPACE_PRE ||
                                       ws_mode == DONG_WHITE_SPACE_PRE_WRAP ||
                                       ws_mode == DONG_WHITE_SPACE_BREAK_SPACES);
                LinePart& lp = ensureCurrentIfcPart();
                if (all_ws && !preserve && lp.ifc_run.items.empty() && h->next_sibling == 0) {
                    releaseSlotTaffyNodes(cur_s);
                    (void)arena_.clearDirty(arena_.handleBySlot(cur_s), dom::kNodeFlagDirtyLayout);
                    return;
                }
                if (all_ws && !preserve && lp.ifc_run.combined_text.empty() && h->prev_sibling == 0) {
                    // Trim leading formatting whitespace before first inline content in block container.
                    bool has_following_inline = false;
                    for (uint32_t ns = h->next_sibling; ns != 0; ) {
                        const dom::NodeHeader* nh = arena_.headerBySlot(ns);
                        if (nh && (nh->kind == DONG_NODE_ELEMENT || nh->kind == DONG_NODE_PSEUDO_ELEMENT)) {
                            has_following_inline = true;
                            break;
                        }
                        ns = nh ? nh->next_sibling : 0;
                    }
                    if (!has_following_inline || cur_s == hdr->first_child) {
                        releaseSlotTaffyNodes(cur_s);
                        (void)arena_.clearDirty(arena_.handleBySlot(cur_s), dom::kNodeFlagDirtyLayout);
                        return;
                    }
                }
                const uint32_t off = static_cast<uint32_t>(lp.ifc_run.combined_text.size());
                if (all_ws && !preserve) {
                    lp.ifc_run.combined_text.push_back(' ');
                } else {
                    lp.ifc_run.combined_text.append(tv.data(), tv.size());
                }
                const uint32_t len = static_cast<uint32_t>(lp.ifc_run.combined_text.size()) - off;
                InlineSpanRunItemV2 item{};
                item.node = arena_.handleBySlot(cur_s);
                item.style_node = arena_.handleBySlot(style_s);
                item.text_byte_offset = off;
                item.text_byte_len = len;
                if (!arena_.isAlive(lp.ifc_run.anchor_node)) {
                    lp.ifc_run.anchor_node = item.node;
                }
                lp.ifc_run.items.push_back(item);
                lp.ifc_hash = fnvMix64(lp.ifc_hash, lp.ifc_run.combined_text.data() + off, len);
                if (style_s < has_style_.size() && has_style_[style_s]) {
                    const auto& sst = styles_[style_s];
                    lp.ifc_hash = fnvMix64(lp.ifc_hash, &sst.font_size, sizeof(sst.font_size));
                    lp.ifc_hash = fnvMix64(lp.ifc_hash, &sst.font_weight, sizeof(sst.font_weight));
                    lp.ifc_hash = fnvMix64(lp.ifc_hash, &sst.font_style, sizeof(sst.font_style));
                    lp.ifc_hash = fnvMix64(lp.ifc_hash, &sst.font_family_atom, sizeof(sst.font_family_atom));
                    lp.ifc_hash = fnvMix64(lp.ifc_hash, &sst.line_height, sizeof(sst.line_height));
                }
                (void)arena_.clearDirty(arena_.handleBySlot(cur_s), dom::kNodeFlagDirtyLayout);
                return;
            }

            if (const dom::ElementData* e = arena_.elementBySlot(cur_s);
                e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Br)) {
                LinePart& lp = ensureCurrentIfcPart();
                lp.ifc_has_inline_elem = true;
                const uint32_t off = static_cast<uint32_t>(lp.ifc_run.combined_text.size());
                lp.ifc_run.combined_text.push_back('\n');
                InlineSpanRunItemV2 item{};
                item.node = arena_.handleBySlot(cur_s);
                item.style_node = arena_.handleBySlot(style_s);
                item.text_byte_offset = off;
                item.text_byte_len = 1u;
                item.is_line_break = 1u;
                if (!arena_.isAlive(lp.ifc_run.anchor_node)) {
                    lp.ifc_run.anchor_node = item.node;
                }
                lp.ifc_run.items.push_back(item);
                const char nl = '\n';
                lp.ifc_hash = fnvMix64(lp.ifc_hash, &nl, 1);
                releaseSlotTaffyNodes(cur_s);
                (void)arena_.clearDirty(arena_.handleBySlot(cur_s), dom::kNodeFlagDirtyLayout);
                return;
            }

            // Pure display: inline element (<b>, <span>, <a>, ::before, ::after, etc.)
            LinePart& lp = ensureCurrentIfcPart();
            lp.ifc_has_inline_elem = true;
            releaseSlotTaffyNodes(cur_s);
            for (uint32_t gc = h->first_child; gc != 0; ) {
                const dom::NodeHeader* gh = arena_.headerBySlot(gc);
                const uint32_t gnext = gh ? gh->next_sibling : 0;
                self_fn(self_fn, gc, cur_s);
                gc = gnext;
            }
            (void)arena_.clearDirty(arena_.handleBySlot(cur_s), dom::kNodeFlagDirtyLayout);
        };

        auto materializeIfcPart = [&](LinePart& lp, uint32_t& out_run_id) -> DongTaffyNode {
            out_run_id = 0;
            // Trim trailing pure-whitespace text item if it was only formatting indent at end of block.
            if (!lp.ifc_run.items.empty()) {
                const uint8_t bws = (slot < has_style_.size() && has_style_[slot])
                                        ? styles_[slot].white_space
                                        : DONG_WHITE_SPACE_NORMAL;
                const bool preserve = (bws == DONG_WHITE_SPACE_PRE ||
                                       bws == DONG_WHITE_SPACE_PRE_WRAP ||
                                       bws == DONG_WHITE_SPACE_BREAK_SPACES);
                if (!preserve && lp.ifc_run.items.size() == 1 && !lp.ifc_run.items[0].is_line_break &&
                    lp.ifc_run.combined_text == " " && line_parts.size() == 1) {
                    return DONG_TAFFY_INVALID_NODE;
                }
            }
            if (lp.ifc_run.items.empty()) return DONG_TAFFY_INVALID_NODE;

            // Fast-path: single direct text node with no inline element wrappers -> use slot's own Taffy leaf.
            if (lp.ifc_run.items.size() == 1 && !lp.ifc_has_inline_elem &&
                !lp.ifc_run.items[0].is_line_break) {
                const uint32_t tslot = lp.ifc_run.items[0].node.index;
                lp.ifc_run.run_id = static_cast<uint32_t>(inline_runs_.size() + 1u);
                out_run_id = lp.ifc_run.run_id;
                inline_runs_.push_back(lp.ifc_run);
                ensureLayoutSlots(tslot);
                inline_run_by_slot_[tslot] = out_run_id;
                inline_secondary_member_[tslot] = 0;
                if (inline_run_by_slot_[slot] == 0) inline_run_by_slot_[slot] = out_run_id;

                const bool had_tn = (taffy_nodes_[tslot] != DONG_TAFFY_INVALID_NODE);
                DongTaffyStyle lts{};
                dong_taffy_style_init(&lts);
                std::vector<DongTaffyNode> no_ch;
                const DongTaffyNode tn = ensureSlotTaffyNode(tslot, lts, true, no_ch, !had_tn);
                if (had_tn && (force_sync || lp.ifc_any_dirty) && tn != DONG_TAFFY_INVALID_NODE) {
                    (void)dong_taffy_mark_dirty(taffy_, tn);
                }
                return tn;
            }

            // Multi-span unified IFC paragraph leaf!
            for (const auto& item : lp.ifc_run.items) {
                if (item.node.index != lp.ifc_run.anchor_node.index) {
                    releaseSlotTaffyNodes(item.node.index);
                }
            }
            if (arena_.isAlive(lp.ifc_run.anchor_node)) {
                releaseSlotTaffyNodes(lp.ifc_run.anchor_node.index);
            }

            lp.ifc_run.run_id = static_cast<uint32_t>(inline_runs_.size() + 1u);
            out_run_id = lp.ifc_run.run_id;
            inline_runs_.push_back(std::move(lp.ifc_run));
            const InlineRunV2& stored = inline_runs_.back();
            if (inline_run_by_slot_[slot] == 0) inline_run_by_slot_[slot] = out_run_id;
            for (size_t k = 0; k < stored.items.size(); ++k) {
                const uint32_t islot = stored.items[k].node.index;
                const uint32_t sslot = stored.items[k].style_node.index;
                ensureLayoutSlots(std::max(islot, sslot));
                inline_run_by_slot_[islot] = out_run_id;
                inline_secondary_member_[islot] = (k == 0) ? 0u : 1u;
                if (sslot != slot) {
                    inline_run_by_slot_[sslot] = out_run_id;
                }
            }

            auto& leaves = slot_ifc_leaves_[slot];
            if (used_ifc_leaves >= leaves.size()) {
                leaves.emplace_back();
            }
            PersistentIfcLeaf& leaf = leaves[used_ifc_leaves++];
            if (!leaf.ctx) leaf.ctx = std::make_unique<TaffyMeasureCtx>();
            leaf.ctx->view = this;
            leaf.ctx->node = stored.anchor_node;
            leaf.ctx->ifc_run_id = out_run_id;
            leaf.run_id = out_run_id;

            DongTaffyStyle lts{};
            dong_taffy_style_init(&lts);
            if (leaf.tn == DONG_TAFFY_INVALID_NODE) {
                leaf.tn = dong_taffy_new_leaf_with_context(taffy_, &lts, leaf.ctx.get());
                leaf.content_hash = lp.ifc_hash;
                leaf.dirty_this_pass = true;
            } else if (force_sync || lp.ifc_any_dirty || leaf.content_hash != lp.ifc_hash) {
                leaf.content_hash = lp.ifc_hash;
                leaf.dirty_this_pass = true;
                (void)dong_taffy_mark_dirty(taffy_, leaf.tn);
            } else {
                leaf.dirty_this_pass = false;
            }
            return leaf.tn;
        };

        auto flushInlineLine = [&]() {
            if (line_parts.empty()) return;
            std::vector<DongTaffyNode> run_tns;
            std::vector<uint32_t> run_child_slots;
            std::vector<uint32_t> run_ifc_ids;
            bool has_atomic_inline = false;

            for (auto& lp : line_parts) {
                if (lp.is_ifc) {
                    uint32_t rid = 0;
                    const DongTaffyNode itn = materializeIfcPart(lp, rid);
                    if (itn != DONG_TAFFY_INVALID_NODE) {
                        run_tns.push_back(itn);
                        if (rid != 0) {
                            const auto& sr = inline_runs_[rid - 1u];
                            if (sr.items.size() == 1 && !lp.ifc_has_inline_elem &&
                                !sr.items[0].is_line_break) {
                                run_child_slots.push_back(sr.items[0].node.index);
                            } else {
                                run_ifc_ids.push_back(rid);
                            }
                        }
                    }
                } else if (lp.atomic_tn != DONG_TAFFY_INVALID_NODE) {
                    has_atomic_inline = true;
                    run_tns.push_back(lp.atomic_tn);
                    run_child_slots.push_back(lp.atomic_slot);
                }
            }
            line_parts.clear();
            if (run_tns.empty()) return;

            const uint8_t ta = (slot < has_style_.size() && has_style_[slot])
                                   ? styles_[slot].text_align
                                   : DONG_TEXT_ALIGN_LEFT;
            const bool parent_aligns_inline =
                (ta == DONG_TEXT_ALIGN_CENTER || ta == DONG_TEXT_ALIGN_RIGHT || ta == DONG_TEXT_ALIGN_END);

            // Wrap whenever 2+ items share the inline line OR any atomic inline-block is present
            // (so a single inline-block child shrinks-to-fit instead of stretching 100% in BLOCK!)
            // OR parent text-align centers/right-aligns a single multi-span IFC block.
            if (run_tns.size() == 1 && !has_atomic_inline && !(parent_aligns_inline && !run_ifc_ids.empty())) {
                child_nodes.push_back(run_tns[0]);
                if (!run_ifc_ids.empty()) {
                    // Record direct IFC leaf binding with anon_tn = leaf tn so readback maps its spans!
                    AnonRowBinding direct_b{};
                    direct_b.anon_tn = DONG_TAFFY_INVALID_NODE;
                    direct_b.ifc_run_ids = std::move(run_ifc_ids);
                    anon_row_bindings_.push_back(std::move(direct_b));
                }
                return;
            }

            DongTaffyStyle row_st{};
            dong_taffy_style_init(&row_st);
            row_st.display = DONG_TAFFY_DISPLAY_FLEX;
            row_st.flex_direction = DONG_TAFFY_FLEX_ROW;
            row_st.flex_wrap = DONG_TAFFY_FLEX_WRAP;
            // Preserve CSS alphabetic BASELINE alignment even when inline-block shares a line with text!
            row_st.align_items = DONG_TAFFY_ALIGN_ITEMS_BASELINE;
            if (ta == DONG_TEXT_ALIGN_CENTER) {
                row_st.justify_content = DONG_TAFFY_ALIGN_CONTENT_CENTER;
            } else if (ta == DONG_TEXT_ALIGN_RIGHT || ta == DONG_TEXT_ALIGN_END) {
                row_st.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_END;
            }

            auto& arows = slot_anon_rows_[slot];
            if (used_anon_rows >= arows.size()) {
                arows.emplace_back();
            }
            PersistentAnonRow& prow = arows[used_anon_rows++];
            if (prow.tn == DONG_TAFFY_INVALID_NODE) {
                prow.tn = dong_taffy_new_with_children(taffy_, &row_st, run_tns.data(), run_tns.size());
                prow.children = run_tns;
                prow.align_items = row_st.align_items;
                prow.justify_content = row_st.justify_content;
            } else {
                if (force_sync || prow.align_items != row_st.align_items ||
                    prow.justify_content != row_st.justify_content) {
                    (void)dong_taffy_set_style(taffy_, prow.tn, &row_st);
                    prow.align_items = row_st.align_items;
                    prow.justify_content = row_st.justify_content;
                }
                if (prow.children != run_tns) {
                    (void)dong_taffy_set_children(taffy_, prow.tn, run_tns.data(), run_tns.size());
                    prow.children = run_tns;
                }
            }

            if (prow.tn != DONG_TAFFY_INVALID_NODE) {
                AnonRowBinding binding{};
                binding.anon_tn = prow.tn;
                binding.child_slots = std::move(run_child_slots);
                binding.ifc_run_ids = std::move(run_ifc_ids);
                anon_row_bindings_.push_back(std::move(binding));
                child_nodes.push_back(prow.tn);
            } else {
                for (DongTaffyNode rt : run_tns) child_nodes.push_back(rt);
            }
        };

        auto processBlockChild = [&](auto& self_fn, uint32_t c) -> void {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            if (!ch) return;
            if (ch->kind == DONG_NODE_COMMENT) return;

            // Splice display: contents children directly into this block container's inline/block flow.
            if ((ch->kind == DONG_NODE_ELEMENT || ch->kind == DONG_NODE_PSEUDO_ELEMENT) &&
                c < has_style_.size() && has_style_[c] &&
                styles_[c].display == DONG_DISPLAY_CONTENTS) {
                releaseSlotTaffyNodes(c);
                (void)arena_.clearDirty(arena_.handleBySlot(c), dom::kNodeFlagDirtyLayout);
                for (uint32_t gc = ch->first_child; gc != 0; ) {
                    const dom::NodeHeader* gh = arena_.headerBySlot(gc);
                    const uint32_t gnext = gh ? gh->next_sibling : 0;
                    self_fn(self_fn, gc);
                    gc = gnext;
                }
                return;
            }

            if (ch->kind == DONG_NODE_TEXT || isPureInlineElement(c)) {
                appendPureInlineToIfc(appendPureInlineToIfc, c, slot);
                return;
            }

            bool is_atomic_inline = false;
            if ((ch->kind == DONG_NODE_ELEMENT || ch->kind == DONG_NODE_PSEUDO_ELEMENT) &&
                c < has_style_.size() && has_style_[c]) {
                const auto& cs = styles_[c];
                const bool oof = (cs.position == DONG_POSITION_ABSOLUTE || cs.position == DONG_POSITION_FIXED);
                if (!oof && cs.display != DONG_DISPLAY_NONE &&
                    isInlineDisplay(cs.display)) {
                    is_atomic_inline = true;
                }
            }

            if (is_atomic_inline) {
                std::vector<DongTaffyNode> sub;
                (void)syncTaffySubtree(c, &sub, true, force_sync);
                for (DongTaffyNode stn : sub) {
                    LinePart lp{};
                    lp.is_ifc = false;
                    lp.atomic_tn = stn;
                    lp.atomic_slot = c;
                    line_parts.push_back(std::move(lp));
                }
            } else {
                flushInlineLine();
                (void)syncTaffySubtree(c, &child_nodes, false, force_sync);
            }
        };

        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            processBlockChild(processBlockChild, c);
            c = next;
        }
        flushInlineLine();
    }

    // Release any excess persistent anonymous row or IFC leaf nodes no longer used on this slot.
    if (used_anon_rows < slot_anon_rows_[slot].size()) {
        for (size_t i = used_anon_rows; i < slot_anon_rows_[slot].size(); ++i) {
            if (slot_anon_rows_[slot][i].tn != DONG_TAFFY_INVALID_NODE) {
                (void)dong_taffy_remove(taffy_, slot_anon_rows_[slot][i].tn);
            }
        }
        slot_anon_rows_[slot].resize(used_anon_rows);
    }
    if (used_ifc_leaves < slot_ifc_leaves_[slot].size()) {
        for (size_t i = used_ifc_leaves; i < slot_ifc_leaves_[slot].size(); ++i) {
            if (slot_ifc_leaves_[slot][i].tn != DONG_TAFFY_INVALID_NODE) {
                (void)dong_taffy_remove(taffy_, slot_ifc_leaves_[slot][i].tn);
            }
        }
        slot_ifc_leaves_[slot].resize(used_ifc_leaves);
    }

    const dom::ElementData* elem = arena_.elementBySlot(slot);
    const bool is_replaced_img =
        child_nodes.empty() && elem &&
        elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img);
    if (is_replaced_img) {
        ts.item_is_replaced = 1;
    }

    const bool was_dirty = force_sync || ((hdr->flags & dom::kNodeFlagDirtyLayout) != 0);
    const bool had_node = (taffy_nodes_[slot] != DONG_TAFFY_INVALID_NODE);
    const DongTaffyNode tn = ensureSlotTaffyNode(slot, ts, is_replaced_img, child_nodes, force_sync);
    if (is_replaced_img && had_node && was_dirty && tn != DONG_TAFFY_INVALID_NODE) {
        (void)dong_taffy_mark_dirty(taffy_, tn);
    }
    (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyLayout);

    if (is_fixed_self) {
        if (tn != DONG_TAFFY_INVALID_NODE) {
            fixed_root_slots_.push_back(slot);
        }
    } else if (splice_into && tn != DONG_TAFFY_INVALID_NODE) {
        splice_into->push_back(tn);
    }
    return tn;
}

// ============================================================================
// Reconcile % inside calc() against true laid-out parent basis
// ============================================================================

void DongViewV2::reconcilePercentCalcStyles(bool& out_any_updated) {
    out_any_updated = false;
    const auto* root_vars = stylesheet_.customProps().empty() ? nullptr : &stylesheet_.customProps();

    for (uint32_t slot = 1; slot < static_cast<uint32_t>(slot_has_pct_calc_.size()); ++slot) {
        if (!slot_has_pct_calc_[slot] || slot >= has_style_.size() || !has_style_[slot]) continue;
        const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
        if (!hdr || hdr->kind != DONG_NODE_ELEMENT) continue;

        float true_w = static_cast<float>(viewport_w_);
        float true_h = static_cast<float>(viewport_h_);
        const auto& st = styles_[slot];
        if (st.position != DONG_POSITION_FIXED) {
            uint32_t cb_slot = hdr->parent;
            if (st.position == DONG_POSITION_ABSOLUTE) {
                while (cb_slot != 0) {
                    if (cb_slot < has_style_.size() && has_style_[cb_slot] &&
                        styles_[cb_slot].display != DONG_DISPLAY_CONTENTS &&
                        styles_[cb_slot].position != DONG_POSITION_STATIC) {
                        break;
                    }
                    const dom::NodeHeader* ph = arena_.headerBySlot(cb_slot);
                    cb_slot = ph ? ph->parent : 0;
                }
            } else {
                while (cb_slot != 0 && cb_slot < has_style_.size() && has_style_[cb_slot] &&
                       styles_[cb_slot].display == DONG_DISPLAY_CONTENTS) {
                    const dom::NodeHeader* ph = arena_.headerBySlot(cb_slot);
                    cb_slot = ph ? ph->parent : 0;
                }
            }
            if (cb_slot != 0 && cb_slot < taffy_nodes_.size() &&
                taffy_nodes_[cb_slot] != DONG_TAFFY_INVALID_NODE) {
                DongTaffyLayout pl{};
                if (dong_taffy_get_layout(taffy_, taffy_nodes_[cb_slot], &pl) == DONG_TAFFY_OK) {
                    if (st.position == DONG_POSITION_ABSOLUTE) {
                        // Absolutely positioned containing block is ancestor's padding box.
                        true_w = std::max(0.0f, pl.size.width - pl.border.left - pl.border.right);
                        true_h = std::max(0.0f, pl.size.height - pl.border.top - pl.border.bottom);
                    } else {
                        // In-flow containing block is parent's content box.
                        true_w = std::max(0.0f, pl.size.width - pl.padding.left - pl.padding.right -
                                                    pl.border.left - pl.border.right);
                        true_h = std::max(0.0f, pl.size.height - pl.padding.top - pl.padding.bottom -
                                                    pl.border.top - pl.border.bottom);
                    }
                }
            }
        }

        if (std::fabs(true_w - slot_calc_basis_w_[slot]) <= 0.5f &&
            std::fabs(true_h - slot_calc_basis_h_[slot]) <= 0.5f) {
            continue;
        }

        dom::AncestorBloomFilter bloom{};
        uint32_t p_style_slot = 0;
        for (uint32_t anc = hdr->parent; anc != 0; ) {
            const dom::NodeHeader* ah = arena_.headerBySlot(anc);
            if (ah && ah->kind == DONG_NODE_ELEMENT) {
                if (p_style_slot == 0) p_style_slot = anc;
                bloom.addElement(arena_, arena_.handleBySlot(anc));
            }
            anc = ah ? ah->parent : 0;
        }

        // Collect custom properties down ancestor chain if any.
        std::unordered_map<std::string, std::string> anc_vars;
        const std::unordered_map<std::string, std::string>* inherited_vars = root_vars;
        if (root_vars && !root_vars->empty()) anc_vars = *root_vars;
        std::vector<uint32_t> anc_chain;
        for (uint32_t anc = hdr->parent; anc != 0; ) {
            const dom::NodeHeader* ah = arena_.headerBySlot(anc);
            if (ah && ah->kind == DONG_NODE_ELEMENT) anc_chain.push_back(anc);
            anc = ah ? ah->parent : 0;
        }
        std::reverse(anc_chain.begin(), anc_chain.end());
        for (uint32_t anc : anc_chain) {
            std::string_view isv;
            if (arena_.getAttr(arena_.handleBySlot(anc),
                               static_cast<DongAtomId>(dom::BuiltinAtom::Style), &isv) == DONG_RESULT_OK &&
                isv.find("--") != std::string_view::npos) {
                std::vector<dom::RawDeclaration> raws;
                dom::tokenizeDeclarations(isv, raws);
                for (const auto& rd : raws) {
                    if (rd.name.size() > 2 && rd.name[0] == '-' && rd.name[1] == '-') {
                        anc_vars[std::string(rd.name)] = std::string(rd.value);
                    }
                }
            }
        }
        if (!anc_vars.empty()) inherited_vars = &anc_vars;

        const std::unordered_map<std::string, std::string>* child_vars = nullptr;
        std::unordered_map<std::string, std::string> local_vars;
        (void)computeSingleElementStyle(slot, p_style_slot, bloom, inherited_vars,
                                        child_vars, local_vars, true_w, true_h);
        if (slot < taffy_nodes_.size() && taffy_nodes_[slot] != DONG_TAFFY_INVALID_NODE) {
            DongTaffyStyle updated{};
            fillTaffyStyle(slot, updated);
            if (taffy_was_flex_item_[slot] &&
                (updated.display == DONG_TAFFY_DISPLAY_BLOCK ||
                 updated.display == DONG_TAFFY_DISPLAY_FLOW_ROOT)) {
                updated.display = DONG_TAFFY_DISPLAY_FLEX;
                updated.flex_direction = DONG_TAFFY_FLEX_COLUMN;
                updated.flex_wrap = DONG_TAFFY_FLEX_NOWRAP;
                updated.align_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
            }
            (void)dong_taffy_set_style(taffy_, taffy_nodes_[slot], &updated);
            taffy_style_dirty_[slot] = 0;
            out_any_updated = true;
        }
    }
}

// ============================================================================
// Readback, AbsBox Construction & Scroll Extents
// ============================================================================

void DongViewV2::readbackTaffyLayouts(uint32_t slot) {
    if (slot >= taffy_nodes_.size()) return;
    const DongTaffyNode tn = taffy_nodes_[slot];
    if (tn != DONG_TAFFY_INVALID_NODE) {
        DongTaffyLayout lay{};
        if (dong_taffy_get_layout(taffy_, tn, &lay) == DONG_TAFFY_OK) {
            cached_layouts_[slot] = lay;
            has_layout_[slot] = 1;
        }
    }
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return;
    for (uint32_t c = hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        const uint32_t next = ch ? ch->next_sibling : 0;
        readbackTaffyLayouts(c);
        c = next;
    }
}

void DongViewV2::computeSubtreeScrollExtents(uint32_t slot,
                                             float origin_x,
                                             float origin_y,
                                             float& max_right,
                                             float& max_bottom) const noexcept {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return;
    for (uint32_t c = hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        const uint32_t next = ch ? ch->next_sibling : 0;
        // position: fixed descendants live in viewport space and never inflate scroll extents!
        if (c < has_style_.size() && has_style_[c] && styles_[c].position == DONG_POSITION_FIXED) {
            c = next;
            continue;
        }
        if (c < abs_boxes_.size() && abs_boxes_[c].valid && !abs_boxes_[c].is_fixed) {
            const AbsBox& b = abs_boxes_[c];
            max_right = std::max(max_right, (b.x + b.w) - origin_x);
            max_bottom = std::max(max_bottom, (b.y + b.h) - origin_y);
            const bool nested_scroll =
                (c < has_style_.size() && has_style_[c] && isScrollContainerStyle(styles_[c]));
            if (!nested_scroll) {
                computeSubtreeScrollExtents(c, origin_x, origin_y, max_right, max_bottom);
            }
        } else if (c < has_style_.size() && has_style_[c] &&
                   styles_[c].display == DONG_DISPLAY_CONTENTS) {
            computeSubtreeScrollExtents(c, origin_x, origin_y, max_right, max_bottom);
        }
        c = next;
    }
}

void DongViewV2::buildAbsoluteBoxesRecursive(uint32_t slot,
                                             float parent_x,
                                             float parent_y,
                                             bool in_fixed_subtree) {
    if (slot >= abs_boxes_.size()) return;
    // Skip viewport-fixed roots during normal DOM walk; they are built from (0, 0) separately.
    if (!in_fixed_subtree && slot < has_style_.size() && has_style_[slot] &&
        styles_[slot].position == DONG_POSITION_FIXED &&
        (!arena_.isAlive(root_) || slot != root_.index)) {
        return;
    }

    float abs_x = parent_x;
    float abs_y = parent_y;
    if (slot < has_layout_.size() && has_layout_[slot]) {
        const DongTaffyLayout& tl = cached_layouts_[slot];
        abs_x = parent_x + tl.location.x;
        abs_y = parent_y + tl.location.y;
        AbsBox box{};
        box.x = abs_x;
        box.y = abs_y;
        box.w = tl.size.width;
        box.h = tl.size.height;
        box.padding[0] = tl.padding.top;
        box.padding[1] = tl.padding.right;
        box.padding[2] = tl.padding.bottom;
        box.padding[3] = tl.padding.left;
        box.border[0] = tl.border.top;
        box.border[1] = tl.border.right;
        box.border[2] = tl.border.bottom;
        box.border[3] = tl.border.left;
        box.content_w = tl.content_size.width;
        box.content_h = tl.content_size.height;
        box.valid = 1;
        box.is_fixed = in_fixed_subtree ? 1u : 0u;
        abs_boxes_[slot] = box;
    }
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return;
    for (uint32_t c = hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        const uint32_t next = ch ? ch->next_sibling : 0;
        buildAbsoluteBoxesRecursive(c, abs_x, abs_y, in_fixed_subtree);
        c = next;
    }

    const bool is_root_slot = (arena_.isAlive(root_) && slot == root_.index);
    if (slot < abs_boxes_.size() && abs_boxes_[slot].valid &&
        slot < has_style_.size() && has_style_[slot] &&
        (isScrollContainerStyle(styles_[slot]) || is_root_slot)) {
        AbsBox& box = abs_boxes_[slot];
        const float pad_ox = is_root_slot ? 0.0f : (box.x + box.border[3]);
        const float pad_oy = is_root_slot ? 0.0f : (box.y + box.border[0]);
        float max_r = box.content_w;
        float max_b = box.content_h;
        computeSubtreeScrollExtents(slot, pad_ox, pad_oy, max_r, max_b);
        box.content_w = std::max(box.content_w, max_r);
        box.content_h = std::max(box.content_h, max_b);
        const float vp_w = is_root_slot
                               ? static_cast<float>(viewport_w_)
                               : std::max(0.0f, box.w - box.border[3] - box.border[1]);
        const float vp_h = is_root_slot
                               ? static_cast<float>(viewport_h_)
                               : std::max(0.0f, box.h - box.border[0] - box.border[2]);
        const bool can_x = is_root_slot ? isRootAxisScrollable(false) : true;
        const bool can_y = is_root_slot ? isRootAxisScrollable(true) : true;
        const float max_sx = can_x ? std::max(0.0f, box.content_w - vp_w) : 0.0f;
        const float max_sy = can_y ? std::max(0.0f, box.content_h - vp_h) : 0.0f;
        if (auto it = scroll_offsets_.find(slot); it != scroll_offsets_.end()) {
            it->second.first = std::clamp(it->second.first, 0.0f, max_sx);
            it->second.second = std::clamp(it->second.second, 0.0f, max_sy);
            box.scroll_x = it->second.first;
            box.scroll_y = it->second.second;
        }
    }
}

DongResult DongViewV2::computeLayout() {
    if (!taffy_) return DONG_RESULT_ERR_INTERNAL;
    purgeDeadSlotCaches();

    // Check for any direct DOMArena mutations that set dirty flags without calling markStylesDirty/markLayoutDirty.
    bool any_arena_style_dirty = false;
    bool any_arena_layout_dirty = false;
    const size_t check_limit = std::max(styles_.size(), taffy_nodes_.size()) + 16u;
    for (uint32_t s = 1; s < static_cast<uint32_t>(check_limit); ++s) {
        const dom::NodeHeader* h = arena_.headerBySlot(s);
        if (!h) continue;
        if ((h->flags & dom::kNodeFlagDirtyStyle) != 0) any_arena_style_dirty = true;
        if ((h->flags & dom::kNodeFlagDirtyLayout) != 0) any_arena_layout_dirty = true;
    }

    if (styles_dirty_ || any_arena_style_dirty) {
        (void)recomputeStyles();
    }
    if (any_arena_layout_dirty) {
        layout_dirty_ = true;
    }
    refreshRootHandle();

    // Fast-path: if styles were paint-only (e.g. :hover background-color) and layout is completely clean,
    // skip Taffy recomputation and preserve all cached layouts and AbsBoxes untouched!
    if (!layout_dirty_ && !force_full_taffy_sync_ && had_initial_layout_) {
        return DONG_RESULT_OK;
    }

    anon_row_bindings_.clear();
    table_bindings_.clear();
    fixed_root_slots_.clear();
    inline_runs_.clear();
    std::fill(inline_run_by_slot_.begin(), inline_run_by_slot_.end(), 0u);
    std::fill(inline_secondary_member_.begin(), inline_secondary_member_.end(), 0u);
    std::fill(has_layout_.begin(), has_layout_.end(), 0u);
    std::fill(abs_boxes_.begin(), abs_boxes_.end(), AbsBox{});

    if (!arena_.isAlive(root_)) {
        layout_dirty_ = false;
        force_full_taffy_sync_ = false;
        return DONG_RESULT_OK;
    }

    const bool force_sync = force_full_taffy_sync_ || !had_initial_layout_;
    const DongTaffyNode root_tn = syncTaffySubtree(root_.index, nullptr, false, force_sync);
    force_full_taffy_sync_ = false;
    if (root_tn == DONG_TAFFY_INVALID_NODE) {
        layout_dirty_ = false;
        return DONG_RESULT_OK;
    }

    ++layout_pass_count_;
    const DongTaffyResult r = dong_taffy_compute_layout(
        taffy_, root_tn, static_cast<float>(viewport_w_), static_cast<float>(viewport_h_));
    if (r != DONG_TAFFY_OK) return DONG_RESULT_ERR_INTERNAL;

    // Layout viewport-fixed roots inside persistent viewport-sized container (0, 0, viewport_w_, viewport_h_).
    auto computeFixedViewportLayout = [&]() -> bool {
        if (fixed_root_slots_.empty()) {
            if (fixed_viewport_root_tn_ != DONG_TAFFY_INVALID_NODE &&
                !fixed_viewport_children_cache_.empty()) {
                (void)dong_taffy_set_children(taffy_, fixed_viewport_root_tn_, nullptr, 0);
                fixed_viewport_children_cache_.clear();
            }
            return true;
        }
        std::vector<DongTaffyNode> fixed_tns;
        fixed_tns.reserve(fixed_root_slots_.size());
        for (uint32_t fs_slot : fixed_root_slots_) {
            if (fs_slot < taffy_nodes_.size() && taffy_nodes_[fs_slot] != DONG_TAFFY_INVALID_NODE) {
                fixed_tns.push_back(taffy_nodes_[fs_slot]);
            }
        }
        if (fixed_tns.empty()) return true;

        DongTaffyStyle vp_st{};
        dong_taffy_style_init(&vp_st);
        vp_st.display = DONG_TAFFY_DISPLAY_BLOCK;
        vp_st.position = DONG_TAFFY_POSITION_RELATIVE;
        vp_st.size.width = dong_taffy_px(static_cast<float>(viewport_w_));
        vp_st.size.height = dong_taffy_px(static_cast<float>(viewport_h_));

        if (fixed_viewport_root_tn_ == DONG_TAFFY_INVALID_NODE) {
            fixed_viewport_root_tn_ = dong_taffy_new_with_children(
                taffy_, &vp_st, fixed_tns.data(), fixed_tns.size());
            fixed_viewport_children_cache_ = fixed_tns;
            fixed_vp_last_w_ = viewport_w_;
            fixed_vp_last_h_ = viewport_h_;
        } else {
            if (fixed_vp_last_w_ != viewport_w_ || fixed_vp_last_h_ != viewport_h_) {
                (void)dong_taffy_set_style(taffy_, fixed_viewport_root_tn_, &vp_st);
                fixed_vp_last_w_ = viewport_w_;
                fixed_vp_last_h_ = viewport_h_;
            }
            if (fixed_viewport_children_cache_ != fixed_tns) {
                (void)dong_taffy_set_children(
                    taffy_, fixed_viewport_root_tn_, fixed_tns.data(), fixed_tns.size());
                fixed_viewport_children_cache_ = fixed_tns;
            }
        }
        return dong_taffy_compute_layout(
                   taffy_, fixed_viewport_root_tn_,
                   static_cast<float>(viewport_w_),
                   static_cast<float>(viewport_h_)) == DONG_TAFFY_OK;
    };
    if (!computeFixedViewportLayout()) return DONG_RESULT_ERR_INTERNAL;

    // Reconcile % inside calc() against true laid-out containing block basis, plus flex aspect-ratio transfer.
    bool need_second_pass = false;
    reconcilePercentCalcStyles(need_second_pass);

    for (uint32_t slot = 1; slot < static_cast<uint32_t>(taffy_nodes_.size()); ++slot) {
        const DongTaffyNode tn = taffy_nodes_[slot];
        if (tn == DONG_TAFFY_INVALID_NODE || slot >= has_style_.size() || !has_style_[slot]) continue;
        const dom::ComputedStyleCore& st = styles_[slot];
        if (st.hasDefaultRare() || st.rare().aspect_ratio <= 0.0f) continue;
        const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
        if (!hdr || hdr->parent == 0) continue;
        uint32_t p = hdr->parent;
        while (p != 0 && p < has_style_.size() && has_style_[p] &&
               styles_[p].display == DONG_DISPLAY_CONTENTS) {
            const dom::NodeHeader* ph = arena_.headerBySlot(p);
            p = ph ? ph->parent : 0;
        }
        if (p == 0 || p >= has_style_.size() || !has_style_[p]) continue;
        const dom::ComputedStyleCore& pst = styles_[p];
        if (pst.display != DONG_DISPLAY_FLEX && pst.display != DONG_DISPLAY_INLINE_FLEX) continue;
        const bool is_row = (pst.flex_direction == DONG_FLEX_DIR_ROW ||
                             pst.flex_direction == DONG_FLEX_DIR_ROW_REVERSE);
        DongTaffyLayout lay{};
        if (dong_taffy_get_layout(taffy_, tn, &lay) != DONG_TAFFY_OK) continue;
        const float ar = st.rare().aspect_ratio;
        const bool border_box = (st.box_sizing == DONG_BOX_SIZING_BORDER_BOX);
        const float pb_w = lay.padding.left + lay.padding.right + lay.border.left + lay.border.right;
        const float pb_h = lay.padding.top + lay.padding.bottom + lay.border.top + lay.border.bottom;
        if (is_row && st.height.isAuto() && lay.size.width > 0.0f) {
            const float target_h = border_box
                                       ? (lay.size.width / ar)
                                       : (std::max(0.0f, lay.size.width - pb_w) / ar + pb_h);
            const float eff_h = std::max(lay.size.height, target_h);
            if (eff_h > lay.size.height + 0.5f) {
                DongTaffyStyle updated{};
                fillTaffyStyle(slot, updated);
                if (updated.display == DONG_TAFFY_DISPLAY_BLOCK ||
                    updated.display == DONG_TAFFY_DISPLAY_FLOW_ROOT) {
                    updated.display = DONG_TAFFY_DISPLAY_FLEX;
                    updated.flex_direction = DONG_TAFFY_FLEX_COLUMN;
                    updated.flex_wrap = DONG_TAFFY_FLEX_NOWRAP;
                    updated.align_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
                }
                const float style_h = border_box ? eff_h : std::max(0.0f, eff_h - pb_h);
                updated.min_size.height = dong_taffy_px(style_h);
                if (dong_taffy_set_style(taffy_, tn, &updated) == DONG_TAFFY_OK) {
                    need_second_pass = true;
                }
            }
        } else if (!is_row && st.width.isAuto() && lay.size.height > 0.0f) {
            const float target_w = border_box
                                       ? (lay.size.height * ar)
                                       : (std::max(0.0f, lay.size.height - pb_h) * ar + pb_w);
            const float eff_w = std::max(lay.size.width, target_w);
            if (eff_w > lay.size.width + 0.5f) {
                DongTaffyStyle updated{};
                fillTaffyStyle(slot, updated);
                const float style_w = border_box ? eff_w : std::max(0.0f, eff_w - pb_w);
                updated.min_size.width = dong_taffy_px(style_w);
                if (dong_taffy_set_style(taffy_, tn, &updated) == DONG_TAFFY_OK) {
                    need_second_pass = true;
                }
            }
        }
    }

    if (need_second_pass) {
        const DongTaffyResult r2 = dong_taffy_compute_layout(
            taffy_, root_tn, static_cast<float>(viewport_w_), static_cast<float>(viewport_h_));
        if (r2 != DONG_TAFFY_OK) return DONG_RESULT_ERR_INTERNAL;
        if (!computeFixedViewportLayout()) return DONG_RESULT_ERR_INTERNAL;
    }

    readbackTaffyLayouts(root_.index);

    // Populate per-span layouts for multi-span IFC runs and fold anonymous inline-row offsets.
    for (auto& lf_vec : slot_ifc_leaves_) {
        for (PersistentIfcLeaf& lf : lf_vec) {
            if (lf.tn == DONG_TAFFY_INVALID_NODE || lf.run_id == 0 || lf.run_id > inline_runs_.size()) {
                continue;
            }
            DongTaffyLayout lf_lay{};
            if (dong_taffy_get_layout(taffy_, lf.tn, &lf_lay) != DONG_TAFFY_OK) continue;
            InlineRunV2& run = inline_runs_[lf.run_id - 1u];
            // Recompute final span offsets only when dirty or laid-out paragraph width changed;
            // reuse cached span coordinates with zero measure_cb_ calls on clean IFC subtrees!
            if (!lf.dirty_this_pass && lf.cached_width >= 0.0f &&
                std::fabs(lf_lay.size.width - lf.cached_width) <= 0.5f &&
                lf.cached_run.items.size() == run.items.size()) {
                for (size_t i = 0; i < run.items.size(); ++i) {
                    run.items[i].rel_x = lf.cached_run.items[i].rel_x;
                    run.items[i].rel_y = lf.cached_run.items[i].rel_y;
                    run.items[i].width = lf.cached_run.items[i].width;
                    run.items[i].height = lf.cached_run.items[i].height;
                }
                run.measured_width = lf.cached_run.measured_width;
                run.measured_height = lf.cached_run.measured_height;
                run.first_baseline = lf.cached_run.first_baseline;
            } else {
                if (lf_lay.size.width > 0.0f) {
                    DongTaffySize final_sz{};
                    measureMultiSpanIfcRun(run, lf_lay.size.width, std::numeric_limits<float>::quiet_NaN(),
                                           lf_lay.size.width, DONG_TAFFY_AVAILABLE_DEFINITE, &final_sz, true);
                }
                lf.cached_width = lf_lay.size.width;
                lf.cached_run = run;
                lf.dirty_this_pass = false;
            }
            for (const auto& item : run.items) {
                const uint32_t islot = item.node.index;
                if (islot != 0 && islot < cached_layouts_.size()) {
                    DongTaffyLayout il{};
                    il.location.x = lf_lay.location.x + item.rel_x;
                    il.location.y = lf_lay.location.y + item.rel_y;
                    il.size.width = item.width;
                    il.size.height = item.height;
                    il.content_size = il.size;
                    // Relative to immediate DOM parent if nested inside <b>/<span>!
                    if (item.style_node.index != run.container_slot &&
                        item.style_node.index != 0 && item.style_node.index < cached_layouts_.size()) {
                        cached_layouts_[islot] = il;
                        has_layout_[islot] = 1;
                    } else {
                        cached_layouts_[islot] = il;
                        has_layout_[islot] = 1;
                    }
                }
            }
            // Synthesize union layouts for inline wrapper elements (<b>, <span>, <a>) inside this IFC run,
            // and convert their child text nodes' cached_layouts_ to be relative to the inline element!
            for (const auto& item : run.items) {
                const uint32_t sslot = item.style_node.index;
                if (sslot == 0 || sslot == run.container_slot || sslot >= cached_layouts_.size()) continue;
                if (has_layout_[sslot]) continue;
                float min_x = 1e30f, min_y = 1e30f, max_x = -1e30f, max_y = -1e30f;
                bool any = false;
                for (const auto& it2 : run.items) {
                    if (it2.style_node.index == sslot) {
                        const float x0 = lf_lay.location.x + it2.rel_x;
                        const float y0 = lf_lay.location.y + it2.rel_y;
                        min_x = std::min(min_x, x0);
                        min_y = std::min(min_y, y0);
                        max_x = std::max(max_x, x0 + it2.width);
                        max_y = std::max(max_y, y0 + it2.height);
                        any = true;
                    }
                }
                if (any) {
                    DongTaffyLayout el_lay{};
                    el_lay.location.x = min_x;
                    el_lay.location.y = min_y;
                    el_lay.size.width = std::max(0.0f, max_x - min_x);
                    el_lay.size.height = std::max(0.0f, max_y - min_y);
                    el_lay.content_size = el_lay.size;
                    cached_layouts_[sslot] = el_lay;
                    has_layout_[sslot] = 1;
                    for (const auto& it2 : run.items) {
                        if (it2.style_node.index == sslot && it2.node.index < cached_layouts_.size()) {
                            cached_layouts_[it2.node.index].location.x -= min_x;
                            cached_layouts_[it2.node.index].location.y -= min_y;
                        }
                    }
                }
            }
        }
    }

    for (const AnonRowBinding& b : anon_row_bindings_) {
        if (b.anon_tn == DONG_TAFFY_INVALID_NODE) continue;
        DongTaffyLayout anon_lay{};
        if (dong_taffy_get_layout(taffy_, b.anon_tn, &anon_lay) == DONG_TAFFY_OK) {
            for (uint32_t cs : b.child_slots) {
                if (cs < has_layout_.size() && has_layout_[cs]) {
                    cached_layouts_[cs].location.x += anon_lay.location.x;
                    cached_layouts_[cs].location.y += anon_lay.location.y;
                }
            }
            for (uint32_t rid : b.ifc_run_ids) {
                if (rid == 0 || rid > inline_runs_.size()) continue;
                const InlineRunV2& run = inline_runs_[rid - 1u];
                std::vector<uint32_t> shifted_styles;
                for (const auto& item : run.items) {
                    const uint32_t sslot = item.style_node.index;
                    if (sslot != 0 && sslot != run.container_slot) {
                        if (std::find(shifted_styles.begin(), shifted_styles.end(), sslot) == shifted_styles.end()) {
                            shifted_styles.push_back(sslot);
                            if (sslot < has_layout_.size() && has_layout_[sslot]) {
                                cached_layouts_[sslot].location.x += anon_lay.location.x;
                                cached_layouts_[sslot].location.y += anon_lay.location.y;
                            }
                        }
                    } else if (item.node.index < has_layout_.size() && has_layout_[item.node.index]) {
                        cached_layouts_[item.node.index].location.x += anon_lay.location.x;
                        cached_layouts_[item.node.index].location.y += anon_lay.location.y;
                    }
                }
            }
        }
    }

    buildAbsoluteBoxesRecursive(root_.index, 0.0f, 0.0f, false);
    for (uint32_t fs_slot : fixed_root_slots_) {
        buildAbsoluteBoxesRecursive(fs_slot, 0.0f, 0.0f, true);
    }

    auto synthesizeUnionBox = [&](uint32_t target_slot, const std::vector<uint32_t>& members) {
        if (target_slot == 0u || target_slot >= abs_boxes_.size()) return;
        float min_x = 1e30f, min_y = 1e30f, max_x = -1e30f, max_y = -1e30f;
        uint8_t fixed_flag = 0;
        bool any = false;
        for (uint32_t m : members) {
            if (m < abs_boxes_.size() && abs_boxes_[m].valid) {
                const AbsBox& b = abs_boxes_[m];
                min_x = std::min(min_x, b.x);
                min_y = std::min(min_y, b.y);
                max_x = std::max(max_x, b.x + b.w);
                max_y = std::max(max_y, b.y + b.h);
                fixed_flag = b.is_fixed;
                any = true;
            }
        }
        if (any) {
            AbsBox ub{};
            ub.x = min_x;
            ub.y = min_y;
            ub.w = std::max(0.0f, max_x - min_x);
            ub.h = std::max(0.0f, max_y - min_y);
            ub.content_w = ub.w;
            ub.content_h = ub.h;
            ub.valid = 1;
            ub.is_fixed = fixed_flag;
            abs_boxes_[target_slot] = ub;
        }
    };
    for (const auto& tb : table_bindings_) {
        for (const auto& row : tb.rows) synthesizeUnionBox(row.slot, row.child_slots);
        for (const auto& grp : tb.groups) synthesizeUnionBox(grp.slot, grp.child_slots);
    }

    if (arena_.isAlive(modal_dialog_) && modal_dialog_.index < abs_boxes_.size() &&
        abs_boxes_[modal_dialog_.index].valid) {
        const AbsBox& mb = abs_boxes_[modal_dialog_.index];
        bool has_explicit_inset = false;
        if (modal_dialog_.index < has_style_.size() && has_style_[modal_dialog_.index]) {
            const auto& st = styles_[modal_dialog_.index];
            if (!st.hasDefaultRare()) {
                const auto& r = st.rare();
                has_explicit_inset = (!r.inset[0].isAuto() || !r.inset[1].isAuto() ||
                                      !r.inset[2].isAuto() || !r.inset[3].isAuto());
            }
        }
        if (!has_explicit_inset) {
            const float target_x = std::max(0.0f, (static_cast<float>(viewport_w_) - mb.w) * 0.5f);
            const float target_y = std::max(0.0f, (static_cast<float>(viewport_h_) - mb.h) * 0.5f);
            const float dx = target_x - mb.x;
            const float dy = target_y - mb.y;
            if (std::fabs(dx) > 0.5f || std::fabs(dy) > 0.5f) {
                shiftSubtreeAbsBoxes(modal_dialog_.index, dx, dy);
            }
        }
    }

    // Clear kNodeFlagDirtyLayout across all live DOM slots (including document_ and display:none subtrees
    // like <head>/<style>/<option>) so subsequent incremental style passes only see post-layout mutations.
    const size_t clear_limit = std::max(styles_.size(), taffy_nodes_.size()) + 16u;
    for (uint32_t s = 1; s < static_cast<uint32_t>(clear_limit); ++s) {
        if (const dom::NodeHeader* h = arena_.headerBySlot(s);
            h && (h->flags & dom::kNodeFlagDirtyLayout) != 0) {
            (void)arena_.clearDirty(arena_.handleBySlot(s), dom::kNodeFlagDirtyLayout);
        }
    }

    had_initial_layout_ = true;
    layout_dirty_ = false;
    return DONG_RESULT_OK;
}

void DongViewV2::shiftSubtreeAbsBoxes(uint32_t slot, float dx, float dy) noexcept {
    if (slot == 0u || slot >= abs_boxes_.size()) return;
    if (abs_boxes_[slot].valid) {
        abs_boxes_[slot].x += dx;
        abs_boxes_[slot].y += dy;
    }
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return;
    for (uint32_t c = hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        shiftSubtreeAbsBoxes(c, dx, dy);
        c = ch ? ch->next_sibling : 0;
    }
}

DongResult DongViewV2::getLayout(DongNodeHandle node, DongTaffyLayout* out_layout) const {
    if (!out_layout) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = arena_.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    if (node.index >= has_layout_.size() || !has_layout_[node.index]) {
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    *out_layout = cached_layouts_[node.index];
    return DONG_RESULT_OK;
}

const DongViewV2::AbsBox* DongViewV2::absBoxFor(DongNodeHandle node) const noexcept {
    if (!arena_.isAlive(node)) return nullptr;
    return absBoxBySlot(node.index);
}

const DongViewV2::AbsBox* DongViewV2::absBoxBySlot(uint32_t slot) const noexcept {
    if (slot >= abs_boxes_.size() || !abs_boxes_[slot].valid) return nullptr;
    return &abs_boxes_[slot];
}

void DongViewV2::setScrollOffset(uint32_t slot, float sx, float sy) {
    if (slot == 0) return;
    if (slot < abs_boxes_.size() && abs_boxes_[slot].valid) {
        const AbsBox& b = abs_boxes_[slot];
        const bool is_root_slot = (arena_.isAlive(root_) && slot == root_.index);
        const float vp_w = is_root_slot
                               ? static_cast<float>(viewport_w_)
                               : std::max(0.0f, b.w - b.border[3] - b.border[1]);
        const float vp_h = is_root_slot
                               ? static_cast<float>(viewport_h_)
                               : std::max(0.0f, b.h - b.border[0] - b.border[2]);
        const bool can_x = is_root_slot ? isRootAxisScrollable(false) : true;
        const bool can_y = is_root_slot ? isRootAxisScrollable(true) : true;
        const float max_sx = can_x ? std::max(0.0f, b.content_w - vp_w) : 0.0f;
        const float max_sy = can_y ? std::max(0.0f, b.content_h - vp_h) : 0.0f;
        sx = std::clamp(sx, 0.0f, max_sx);
        sy = std::clamp(sy, 0.0f, max_sy);
        abs_boxes_[slot].scroll_x = sx;
        abs_boxes_[slot].scroll_y = sy;
    } else {
        sx = std::max(0.0f, sx);
        sy = std::max(0.0f, sy);
    }
    scroll_offsets_[slot] = {sx, sy};
    dirty_ = true;
}

std::pair<float, float> DongViewV2::scrollOffset(uint32_t slot) const noexcept {
    if (auto it = scroll_offsets_.find(slot); it != scroll_offsets_.end()) {
        return it->second;
    }
    return {0.0f, 0.0f};
}

} // namespace dong::core
