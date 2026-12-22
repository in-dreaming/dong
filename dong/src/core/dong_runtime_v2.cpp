#include "dong_runtime_v2.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>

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

bool parseFloatLocal(std::string_view s, float* out, std::string_view* rest = nullptr) noexcept {
    s = trim(s);
    if (s.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (s[i] == '-') { neg = true; ++i; }
    else if (s[i] == '+') { ++i; }
    double v = 0.0;
    bool saw = false;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
        saw = true;
        v = v * 10.0 + static_cast<double>(s[i] - '0');
        ++i;
    }
    if (i < s.size() && s[i] == '.') {
        ++i;
        double frac = 0.1;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            saw = true;
            v += static_cast<double>(s[i] - '0') * frac;
            frac *= 0.1;
            ++i;
        }
    }
    if (!saw) return false;
    if (out) *out = static_cast<float>(neg ? -v : v);
    if (rest) *rest = s.substr(i);
    return true;
}

bool parseIntLocal(std::string_view s, int32_t* out) noexcept {
    s = trim(s);
    if (s.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (s[i] == '-') { neg = true; ++i; }
    else if (s[i] == '+') { ++i; }
    if (i == s.size()) return false;
    int64_t v = 0;
    while (i < s.size()) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
        ++i;
    }
    if (neg) v = -v;
    if (out) *out = static_cast<int32_t>(v);
    return true;
}

bool isUaHiddenTag(DongAtomId tag) noexcept {
    using B = dom::BuiltinAtom;
    return tag == static_cast<DongAtomId>(B::Head) ||
           tag == static_cast<DongAtomId>(B::Style) ||
           tag == static_cast<DongAtomId>(B::Script) ||
           tag == static_cast<DongAtomId>(B::Meta) ||
           tag == static_cast<DongAtomId>(B::Link) ||
           tag == static_cast<DongAtomId>(B::Title) ||
           tag == static_cast<DongAtomId>(B::Template);
}

bool isGridRawProperty(DongPropertyId id) noexcept {
    return id == DONG_PROP_GRID_TEMPLATE_COLUMNS ||
           id == DONG_PROP_GRID_TEMPLATE_ROWS ||
           id == DONG_PROP_GRID_COLUMN ||
           id == DONG_PROP_GRID_ROW ||
           id == DONG_PROP_GRID_COLUMN_START ||
           id == DONG_PROP_GRID_COLUMN_END ||
           id == DONG_PROP_GRID_ROW_START ||
           id == DONG_PROP_GRID_ROW_END ||
           id == DONG_PROP_GRID_AUTO_FLOW ||
           id == DONG_PROP_GRID_AUTO_COLUMNS ||
           id == DONG_PROP_GRID_AUTO_ROWS ||
           id == DONG_PROP_GRID_AREA;
}

DongTaffyTrackBound parseTrackBound(std::string_view s) noexcept {
    s = trim(s);
    if (eqCI(s, "auto")) return dong_taffy_bound_auto();
    if (eqCI(s, "min-content")) return dong_taffy_bound_min_content();
    if (eqCI(s, "max-content")) return dong_taffy_bound_max_content();
    float v = 0.0f;
    std::string_view u;
    if (!parseFloatLocal(s, &v, &u)) return dong_taffy_bound_auto();
    u = trim(u);
    if (u == "%") return dong_taffy_bound_percent(v * 0.01f);
    if (eqCI(u, "fr")) return dong_taffy_bound_fr(v);
    return dong_taffy_bound_px(v);
}

DongTaffyTrackSizing parseSingleTrack(std::string_view tok) noexcept {
    tok = trim(tok);
    if (tok.size() > 8 && eqCI(tok.substr(0, 7), "minmax(") && tok.back() == ')') {
        const std::string_view inner = tok.substr(7, tok.size() - 8);
        const size_t comma = inner.find(',');
        if (comma != std::string_view::npos) {
            return dong_taffy_track_minmax(
                parseTrackBound(inner.substr(0, comma)),
                parseTrackBound(inner.substr(comma + 1)));
        }
    }
    if (eqCI(tok, "auto")) return dong_taffy_track_auto();
    if (eqCI(tok, "min-content")) return dong_taffy_track_min_content();
    if (eqCI(tok, "max-content")) return dong_taffy_track_max_content();
    float v = 0.0f;
    std::string_view u;
    if (!parseFloatLocal(tok, &v, &u)) return dong_taffy_track_auto();
    u = trim(u);
    if (u == "%") return dong_taffy_track_percent(v * 0.01f);
    if (eqCI(u, "fr")) return dong_taffy_track_fr(v);
    return dong_taffy_track_px(v);
}

void splitTopLevelTokens(std::string_view s, std::vector<std::string_view>& out) {
    out.clear();
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && isSpace(s[i])) ++i;
        if (i >= s.size()) break;
        const size_t start = i;
        int depth = 0;
        while (i < s.size() && (depth > 0 || !isSpace(s[i]))) {
            if (s[i] == '(') ++depth;
            else if (s[i] == ')' && depth > 0) --depth;
            ++i;
        }
        out.push_back(s.substr(start, i - start));
    }
}

void parseTrackList(std::string_view s,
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
    // Reserve worst-case to avoid realloc invalidation while building components.
    track_storage.reserve(tokens.size() * 4 + 4);
    out_offsets.reserve(tokens.size());
    for (std::string_view tok : tokens) {
        if (tok.size() > 8 && eqCI(tok.substr(0, 7), "repeat(") && tok.back() == ')') {
            const std::string_view inner = tok.substr(7, tok.size() - 8);
            const size_t comma = inner.find(',');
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
                        if (!parseIntLocal(rep, &cnt) || cnt < 1) {
                            continue;
                        }
                        comp.kind = DONG_TAFFY_REPEAT_COUNT;
                        comp.repeat_count = static_cast<uint16_t>(std::min<int32_t>(cnt, UINT16_MAX));
                    }
                    for (std::string_view st : sub) {
                        track_storage.push_back(parseSingleTrack(st));
                    }
                    comp.track_count = sub.size();
                    out_comps.push_back(comp);
                    out_offsets.push_back(static_cast<uint32_t>(offset));
                    continue;
                }
            }
        }
        out_comps.push_back(dong_taffy_grid_single(parseSingleTrack(tok)));
        out_offsets.push_back(0u);
    }
}

DongTaffyGridPlacement parsePlacement(std::string_view s) noexcept {
    s = trim(s);
    if (s.empty() || eqCI(s, "auto")) return dong_taffy_placement_auto();
    if (s.size() > 5 && eqCI(s.substr(0, 4), "span") && isSpace(s[4])) {
        int32_t n = 1;
        if (parseIntLocal(s.substr(4), &n) && n >= 1) {
            return dong_taffy_placement_span(static_cast<uint16_t>(n));
        }
    }
    int32_t line = 0;
    if (parseIntLocal(s, &line) && line != 0) {
        return dong_taffy_placement_line(static_cast<int16_t>(line));
    }
    return dong_taffy_placement_auto();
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

void inheritFromParent(const dom::ComputedStyleCore& parent, dom::ComputedStyleCore& child) noexcept {
    child.color = parent.color;
    child.font_size = parent.font_size;
    child.font_weight = parent.font_weight;
    child.font_style = parent.font_style;
    child.font_family_atom = parent.font_family_atom;
    child.text_align = parent.text_align;
    child.white_space = parent.white_space;
    child.word_break = parent.word_break;
    child.user_select = parent.user_select;
    child.visibility = parent.visibility;
    child.direction = parent.direction;
    child.pointer_events = parent.pointer_events;
    child.cursor = parent.cursor;
    child.line_height = parent.line_height;
    const uint16_t lh_bits = dom::kStyleFlagHasLineHeight | dom::kStyleFlagLineHeightNum;
    child.flags = static_cast<uint16_t>((child.flags & ~lh_bits) | (parent.flags & lh_bits));
}

void applyUaDefaults(const dom::DOMArena& arena,
                     DongNodeHandle handle,
                     const dom::ElementData& elem,
                     dom::AtomTable& atoms,
                     dom::ComputedStyleCore& style) {
    using B = dom::BuiltinAtom;
    const DongAtomId tag = elem.tag;
    if (isUaHiddenTag(tag)) {
        style.display = DONG_DISPLAY_NONE;
        return;
    }
    if (tag == static_cast<DongAtomId>(B::Dialog)) {
        if (!(elem.state_flags & dom::kElemStateOpen)) {
            style.display = DONG_DISPLAY_NONE;
        }
        return;
    }
    if (tag == static_cast<DongAtomId>(B::Html)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.width = dom::CompactLength::percent(100.0f);
        style.height = dom::CompactLength::percent(100.0f);
    } else if (tag == static_cast<DongAtomId>(B::Body)) {
        style.display = DONG_DISPLAY_BLOCK;
        for (int i = 0; i < 4; ++i) style.margin[i] = dom::CompactLength::px(8.0f);
    } else if (tag == static_cast<DongAtomId>(B::H1)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.font_size = 32.0f;
        style.font_weight = DONG_FONT_WEIGHT_700;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(21.44f);
    } else if (tag == static_cast<DongAtomId>(B::H2)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.font_size = 24.0f;
        style.font_weight = DONG_FONT_WEIGHT_700;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(19.92f);
    } else if (tag == static_cast<DongAtomId>(B::H3)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.font_size = 18.72f;
        style.font_weight = DONG_FONT_WEIGHT_700;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(18.72f);
    } else if (tag == static_cast<DongAtomId>(B::H4)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.font_size = 16.0f;
        style.font_weight = DONG_FONT_WEIGHT_700;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(21.28f);
    } else if (tag == static_cast<DongAtomId>(B::H5)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.font_size = 13.28f;
        style.font_weight = DONG_FONT_WEIGHT_700;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(22.17f);
    } else if (tag == static_cast<DongAtomId>(B::H6)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.font_size = 10.72f;
        style.font_weight = DONG_FONT_WEIGHT_700;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(24.97f);
    } else if (tag == static_cast<DongAtomId>(B::P) ||
               tag == static_cast<DongAtomId>(B::Figure) ||
               tag == static_cast<DongAtomId>(B::Dl)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(16.0f);
    } else if (tag == static_cast<DongAtomId>(B::Pre)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.font_family_atom = atoms.intern("monospace");
        style.white_space = DONG_WHITE_SPACE_PRE;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(13.0f);
    } else if (tag == static_cast<DongAtomId>(B::Code)) {
        style.display = DONG_DISPLAY_INLINE;
        style.font_family_atom = atoms.intern("monospace");
    } else if (tag == static_cast<DongAtomId>(B::Ul) ||
               tag == static_cast<DongAtomId>(B::Ol)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.margin[0] = style.margin[2] = dom::CompactLength::px(16.0f);
        style.padding[3] = dom::CompactLength::px(40.0f);
    } else if (tag == static_cast<DongAtomId>(B::Li)) {
        style.display = DONG_DISPLAY_LIST_ITEM;
    } else if (tag == static_cast<DongAtomId>(B::Span) ||
               tag == static_cast<DongAtomId>(B::Label) ||
               tag == static_cast<DongAtomId>(B::Sub) ||
               tag == static_cast<DongAtomId>(B::Sup)) {
        style.display = DONG_DISPLAY_INLINE;
    } else if (tag == static_cast<DongAtomId>(B::A)) {
        style.display = DONG_DISPLAY_INLINE;
        style.color = dom::StyleColor::fromRgba(0x00, 0x66, 0xCC, 0xFF);
        style.text_decoration = DONG_TEXT_DECO_UNDERLINE;
        style.cursor = DONG_CURSOR_POINTER;
    } else if (tag == static_cast<DongAtomId>(B::Strong) ||
               tag == static_cast<DongAtomId>(B::B)) {
        style.display = DONG_DISPLAY_INLINE;
        style.font_weight = DONG_FONT_WEIGHT_700;
    } else if (tag == static_cast<DongAtomId>(B::Em) ||
               tag == static_cast<DongAtomId>(B::I)) {
        style.display = DONG_DISPLAY_INLINE;
        style.font_style = DONG_FONT_STYLE_ITALIC;
    } else if (tag == static_cast<DongAtomId>(B::Small)) {
        style.display = DONG_DISPLAY_INLINE;
        style.font_size = std::max(8.0f, style.font_size * 0.833f);
    } else if (tag == static_cast<DongAtomId>(B::Img) ||
               tag == static_cast<DongAtomId>(B::Canvas) ||
               tag == static_cast<DongAtomId>(B::Svg) ||
               tag == static_cast<DongAtomId>(B::Video)) {
        style.display = DONG_DISPLAY_INLINE_BLOCK;
        std::string_view attr_v;
        float num = 0.0f;
        if (arena.getAttr(handle, static_cast<DongAtomId>(B::Width), &attr_v) == DONG_RESULT_OK &&
            parseFloatLocal(attr_v, &num) && num > 0.0f) {
            style.width = dom::CompactLength::px(num);
        }
        if (arena.getAttr(handle, static_cast<DongAtomId>(B::Height), &attr_v) == DONG_RESULT_OK &&
            parseFloatLocal(attr_v, &num) && num > 0.0f) {
            style.height = dom::CompactLength::px(num);
        }
    } else if (tag == static_cast<DongAtomId>(B::Button)) {
        style.display = DONG_DISPLAY_INLINE_FLEX;
        style.align_items = DONG_ALIGN_ITEMS_CENTER;
        style.justify_content = DONG_JUSTIFY_CENTER;
        style.padding[0] = style.padding[2] = dom::CompactLength::px(4.0f);
        style.padding[1] = style.padding[3] = dom::CompactLength::px(10.0f);
        for (int s = 0; s < 4; ++s) {
            style.setBorderWidthPx(s, 1.0f);
            style.setBorderStyle(s, DONG_BORDER_STYLE_SOLID);
            style.setBorderRadiusPx(s, 4.0f);
        }
        style.border_color = dom::StyleColor::fromRgba(0x88, 0x88, 0x88, 0xFF);
        style.background_color = dom::StyleColor::fromRgba(0xEF, 0xEF, 0xEF, 0xFF);
        style.color = dom::StyleColor::fromRgba(0x11, 0x11, 0x11, 0xFF);
        style.cursor = DONG_CURSOR_POINTER;
    } else if (tag == static_cast<DongAtomId>(B::Input) ||
               tag == static_cast<DongAtomId>(B::Select)) {
        style.display = DONG_DISPLAY_INLINE_BLOCK;
        style.width = dom::CompactLength::px(160.0f);
        style.height = dom::CompactLength::px(28.0f);
        style.padding[0] = style.padding[2] = dom::CompactLength::px(4.0f);
        style.padding[1] = style.padding[3] = dom::CompactLength::px(8.0f);
        for (int s = 0; s < 4; ++s) {
            style.setBorderWidthPx(s, 1.0f);
            style.setBorderStyle(s, DONG_BORDER_STYLE_SOLID);
            style.setBorderRadiusPx(s, 3.0f);
        }
        style.border_color = dom::StyleColor::fromRgba(0x88, 0x88, 0x88, 0xFF);
        style.background_color = dom::StyleColor::white();
        style.color = dom::StyleColor::fromRgba(0x11, 0x11, 0x11, 0xFF);
    } else if (tag == static_cast<DongAtomId>(B::Textarea)) {
        style.display = DONG_DISPLAY_INLINE_BLOCK;
        style.width = dom::CompactLength::px(200.0f);
        style.height = dom::CompactLength::px(64.0f);
        style.padding[0] = style.padding[2] = dom::CompactLength::px(6.0f);
        style.padding[1] = style.padding[3] = dom::CompactLength::px(8.0f);
        for (int s = 0; s < 4; ++s) {
            style.setBorderWidthPx(s, 1.0f);
            style.setBorderStyle(s, DONG_BORDER_STYLE_SOLID);
            style.setBorderRadiusPx(s, 3.0f);
        }
        style.border_color = dom::StyleColor::fromRgba(0x88, 0x88, 0x88, 0xFF);
        style.background_color = dom::StyleColor::white();
        style.color = dom::StyleColor::fromRgba(0x11, 0x11, 0x11, 0xFF);
    } else if (tag == static_cast<DongAtomId>(B::Hr)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.height = dom::CompactLength::px(1.0f);
        style.background_color = dom::StyleColor::fromRgba(0xCC, 0xCC, 0xCC, 0xFF);
        style.margin[0] = style.margin[2] = dom::CompactLength::px(8.0f);
    } else if (tag == static_cast<DongAtomId>(B::Table)) {
        style.display = DONG_DISPLAY_TABLE;
    } else if (tag == static_cast<DongAtomId>(B::Thead)) {
        style.display = DONG_DISPLAY_TABLE_HEADER_GROUP;
    } else if (tag == static_cast<DongAtomId>(B::Tbody)) {
        style.display = DONG_DISPLAY_TABLE_ROW_GROUP;
    } else if (tag == static_cast<DongAtomId>(B::Tfoot)) {
        style.display = DONG_DISPLAY_TABLE_FOOTER_GROUP;
    } else if (tag == static_cast<DongAtomId>(B::Tr)) {
        style.display = DONG_DISPLAY_TABLE_ROW;
    } else if (tag == static_cast<DongAtomId>(B::Td) ||
               tag == static_cast<DongAtomId>(B::Th)) {
        style.display = DONG_DISPLAY_TABLE_CELL;
        for (int i = 0; i < 4; ++i) style.padding[i] = dom::CompactLength::px(4.0f);
        if (tag == static_cast<DongAtomId>(B::Th)) style.font_weight = DONG_FONT_WEIGHT_700;
    } else if (tag == static_cast<DongAtomId>(B::Br)) {
        style.display = DONG_DISPLAY_BLOCK;
    }
}

bool readLocalTextFile(std::string_view href,
                       std::string_view resource_root,
                       std::string& out_content) {
    out_content.clear();
    href = trim(href);
    if (href.empty()) return false;
    if (href.size() >= 7 && (eqCI(href.substr(0, 7), "http://") || eqCI(href.substr(0, 8), "https://"))) {
        return false;
    }
    if (href.size() >= 7 && eqCI(href.substr(0, 7), "file://")) {
        href.remove_prefix(7);
    }
    if (const size_t q = href.find_first_of("?#"); q != std::string_view::npos) {
        href = href.substr(0, q);
    }
    if (href.empty()) return false;

    std::filesystem::path p(href);
    if (p.is_relative() && !resource_root.empty()) {
        p = (std::filesystem::path(resource_root) / p).lexically_normal();
    }
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz <= 0 || sz > 32 * 1024 * 1024) return false;
    out_content.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(out_content.data(), sz));
}

bool defaultEventBubbles(DongUiEventKind kind) noexcept {
    switch (kind) {
    case DONG_EVT_FOCUS:
    case DONG_EVT_BLUR:
    case DONG_EVT_MOUSE_ENTER:
    case DONG_EVT_MOUSE_LEAVE:
    case DONG_EVT_POINTER_ENTER:
    case DONG_EVT_POINTER_LEAVE:
        return false;
    default:
        return true;
    }
}

bool isFocusableTag(DongAtomId tag) noexcept {
    using B = dom::BuiltinAtom;
    return tag == static_cast<DongAtomId>(B::Button) ||
           tag == static_cast<DongAtomId>(B::Input) ||
           tag == static_cast<DongAtomId>(B::Textarea) ||
           tag == static_cast<DongAtomId>(B::Select) ||
           tag == static_cast<DongAtomId>(B::A);
}

bool isScrollContainerStyle(const dom::ComputedStyleCore& st) noexcept {
    return st.overflow_x == DONG_OVERFLOW_SCROLL || st.overflow_x == DONG_OVERFLOW_AUTO ||
           st.overflow_y == DONG_OVERFLOW_SCROLL || st.overflow_y == DONG_OVERFLOW_AUTO;
}

bool clipsOverflowStyle(const dom::ComputedStyleCore& st) noexcept {
    return st.overflow_x != DONG_OVERFLOW_VISIBLE || st.overflow_y != DONG_OVERFLOW_VISIBLE;
}

uint32_t decodeUtf8One(std::string_view s, size_t& pos) noexcept {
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

} // namespace

// ============================================================================
// DongViewV2 implementation
// ============================================================================

DongViewV2::DongViewV2(DongView* public_handle, uint32_t viewport_w, uint32_t viewport_h)
    : public_handle_(public_handle),
      viewport_w_(viewport_w ? viewport_w : 800u),
      viewport_h_(viewport_h ? viewport_h : 600u),
      taffy_(dong_taffy_create()) {
    if (taffy_) {
        dong_taffy_set_measure_fn(taffy_, &DongViewV2::taffyMeasureTrampoline);
    }
    scene_nodes_.emplace_back(); // slot 0 sentinel
    resetDocumentAndStyles();
}

DongViewV2::~DongViewV2() {
    if (taffy_) {
        dong_taffy_destroy(taffy_);
        taffy_ = nullptr;
    }
}

void DongViewV2::resetDocumentAndStyles() {
    arena_ = dom::DOMArena{};
    stylesheet_.clear();
    inline_styles_.clear();
    styles_.assign(1, dom::ComputedStyleCore{});
    grid_extras_.assign(1, GridStyleExtra{});
    has_style_.assign(1, 0);
    taffy_nodes_.assign(1, DONG_TAFFY_INVALID_NODE);
    cached_layouts_.assign(1, DongTaffyLayout{});
    has_layout_.assign(1, 0);
    abs_boxes_.assign(1, AbsBox{});
    scroll_offsets_.clear();
    anon_row_bindings_.clear();
    measure_contexts_.clear();
    focused_node_ = DONG_NODE_HANDLE_INVALID;
    modal_dialog_ = DONG_NODE_HANDLE_INVALID;
    hovered_node_ = DONG_NODE_HANDLE_INVALID;
    active_node_ = DONG_NODE_HANDLE_INVALID;
    mouse_buttons_ = 0;
    root_font_size_ = 16.0f;
    has_link_stylesheets_ = false;
    loaded_link_stylesheets_ = false;
    listeners_.clear();
    pending_events_.clear();
    poll_queue_.clear();

    document_ = arena_.createDocument();
    root_ = DONG_NODE_HANDLE_INVALID;
    styles_dirty_ = true;
    layout_dirty_ = true;
    dirty_ = true;
}

void DongViewV2::refreshRootHandle() {
    root_ = DONG_NODE_HANDLE_INVALID;
    for (DongNodeHandle c = arena_.firstChild(document_);
         arena_.isAlive(c);
         c = arena_.nextSibling(c)) {
        if (arena_.nodeKind(c) == DONG_NODE_ELEMENT) {
            root_ = c;
            break;
        }
    }
}

DongResult DongViewV2::resize(uint32_t viewport_w, uint32_t viewport_h) {
    const uint32_t nw = viewport_w ? viewport_w : 1u;
    const uint32_t nh = viewport_h ? viewport_h : 1u;
    if (nw != viewport_w_ || nh != viewport_h_) {
        viewport_w_ = nw;
        viewport_h_ = nh;
        styles_dirty_ = true;
        layout_dirty_ = true;
        dirty_ = true;
    } else {
        layout_dirty_ = true;
        dirty_ = true;
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::setResourceRoot(std::string_view root_utf8) {
    resource_root_.assign(root_utf8);
    if (has_link_stylesheets_ && !loaded_link_stylesheets_ && arena_.isAlive(document_)) {
        collectStylesheetsFromDom();
        markStylesDirty();
    }
    return DONG_RESULT_OK;
}

void DongViewV2::collectStylesheetsRecursive(DongNodeHandle node) {
    if (!arena_.isAlive(node)) return;
    const DongNodeKind kind = arena_.nodeKind(node);
    if (kind == DONG_NODE_ELEMENT) {
        const dom::ElementData* e = arena_.getElement(node);
        if (e) {
            using B = dom::BuiltinAtom;
            if (e->tag == static_cast<DongAtomId>(B::Link)) {
                std::string_view rel_v;
                std::string_view href_v;
                if (arena_.getAttr(node, static_cast<DongAtomId>(B::Rel), &rel_v) == DONG_RESULT_OK &&
                    arena_.getAttr(node, static_cast<DongAtomId>(B::Href), &href_v) == DONG_RESULT_OK &&
                    !href_v.empty()) {
                    // Case-insensitive token check for "stylesheet" in rel attribute.
                    bool is_sheet = false;
                    std::vector<std::string_view> rel_toks;
                    splitTopLevelTokens(rel_v, rel_toks);
                    for (std::string_view t : rel_toks) {
                        if (eqCI(t, "stylesheet")) { is_sheet = true; break; }
                    }
                    if (is_sheet) {
                        has_link_stylesheets_ = true;
                        std::string css_content;
                        if (readLocalTextFile(href_v, resource_root_, css_content) && !css_content.empty()) {
                            stylesheet_.parse(css_content, arena_.atoms());
                            loaded_link_stylesheets_ = true;
                        }
                    }
                }
            } else if (e->tag == static_cast<DongAtomId>(B::Style)) {
                std::string combined;
                for (DongNodeHandle ch = arena_.firstChild(node);
                     arena_.isAlive(ch);
                     ch = arena_.nextSibling(ch)) {
                    if (arena_.nodeKind(ch) != DONG_NODE_TEXT) continue;
                    std::string_view tv;
                    if (arena_.getText(ch, &tv) == DONG_RESULT_OK) {
                        combined.append(tv);
                    }
                }
                if (!combined.empty()) {
                    stylesheet_.parse(combined, arena_.atoms());
                }
            }
        }
    }
    for (DongNodeHandle c = arena_.firstChild(node);
         arena_.isAlive(c);
         c = arena_.nextSibling(c)) {
        collectStylesheetsRecursive(c);
    }
}

void DongViewV2::collectStylesheetsFromDom() {
    stylesheet_.clear();
    has_link_stylesheets_ = false;
    loaded_link_stylesheets_ = false;
    collectStylesheetsRecursive(document_);
}

DongResult DongViewV2::loadHtml(std::string_view html_utf8) {
    resetDocumentAndStyles();
    // Parse directly into a fresh arena (zero intermediate DOM tree).
    DongNodeHandle parsed_doc = DONG_NODE_HANDLE_INVALID;
    const dom::ParseResult res =
        dom::parseHtmlIntoArena(html_utf8, arena_, nullptr, &inline_styles_, &parsed_doc);
    if (!res.ok || !arena_.isAlive(parsed_doc)) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    // Replace empty initial document with parsed document.
    arena_.destroyNode(document_);
    document_ = parsed_doc;
    refreshRootHandle();
    collectStylesheetsFromDom();
    styles_dirty_ = true;
    layout_dirty_ = true;
    dirty_ = true;
    return DONG_RESULT_OK;
}

void DongViewV2::ensureStyleSlots(uint32_t slot) {
    if (slot >= styles_.size()) {
        styles_.resize(static_cast<size_t>(slot) + 1);
        grid_extras_.resize(static_cast<size_t>(slot) + 1);
        has_style_.resize(static_cast<size_t>(slot) + 1, 0);
    }
}

void DongViewV2::ensureLayoutSlots(uint32_t slot) {
    if (slot >= taffy_nodes_.size()) {
        taffy_nodes_.resize(static_cast<size_t>(slot) + 1, DONG_TAFFY_INVALID_NODE);
        cached_layouts_.resize(static_cast<size_t>(slot) + 1, DongTaffyLayout{});
        has_layout_.resize(static_cast<size_t>(slot) + 1, 0);
        abs_boxes_.resize(static_cast<size_t>(slot) + 1, AbsBox{});
    }
}

const dom::ComputedStyleCore* DongViewV2::styleFor(DongNodeHandle node) const noexcept {
    if (!arena_.isAlive(node) || node.index >= has_style_.size() || !has_style_[node.index]) {
        return nullptr;
    }
    return &styles_[node.index];
}

dom::ComputedStyleCore* DongViewV2::ensureStyleFor(DongNodeHandle node) {
    if (!arena_.isAlive(node)) return nullptr;
    ensureStyleSlots(node.index);
    has_style_[node.index] = 1;
    arena_.setStyleIndex(node, node.index);
    return &styles_[node.index];
}

void DongViewV2::clearNodeCaches(uint32_t slot) noexcept {
    if (slot < has_style_.size()) {
        has_style_[slot] = 0;
        styles_[slot] = dom::ComputedStyleCore{};
        grid_extras_[slot] = GridStyleExtra{};
    }
    if (slot < has_layout_.size()) {
        has_layout_[slot] = 0;
        taffy_nodes_[slot] = DONG_TAFFY_INVALID_NODE;
        cached_layouts_[slot] = DongTaffyLayout{};
        abs_boxes_[slot] = AbsBox{};
    }
    scroll_offsets_.erase(slot);
}

void DongViewV2::applyGridRawDecl(uint32_t slot,
                                  DongPropertyId prop_id,
                                  std::string_view raw_value) {
    GridStyleExtra& g = grid_extras_[slot];
    g.has_grid = true;
    switch (prop_id) {
    case DONG_PROP_GRID_TEMPLATE_COLUMNS:
        parseTrackList(raw_value, g.col_tracks_storage, g.template_columns, g.col_track_offsets);
        break;
    case DONG_PROP_GRID_TEMPLATE_ROWS:
        parseTrackList(raw_value, g.row_tracks_storage, g.template_rows, g.row_track_offsets);
        break;
    case DONG_PROP_GRID_AUTO_COLUMNS: {
        std::vector<std::string_view> toks;
        splitTopLevelTokens(raw_value, toks);
        g.auto_columns.clear();
        for (auto t : toks) g.auto_columns.push_back(parseSingleTrack(t));
        break;
    }
    case DONG_PROP_GRID_AUTO_ROWS: {
        std::vector<std::string_view> toks;
        splitTopLevelTokens(raw_value, toks);
        g.auto_rows.clear();
        for (auto t : toks) g.auto_rows.push_back(parseSingleTrack(t));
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

void DongViewV2::recomputeSubtreeStyles(uint32_t slot,
                                        uint32_t parent_style_slot,
                                        dom::AncestorBloomFilter ancestor_bloom) {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return;

    if (hdr->kind == DONG_NODE_DOCUMENT || hdr->kind == DONG_NODE_DOCUMENT_FRAGMENT) {
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            recomputeSubtreeStyles(c, parent_style_slot, ancestor_bloom);
            c = next;
        }
        return;
    }

    if (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT) {
        return;
    }

    ensureStyleSlots(slot);
    dom::ComputedStyleCore style{};
    float parent_fs = 16.0f;
    if (parent_style_slot != 0 && parent_style_slot < has_style_.size() &&
        has_style_[parent_style_slot]) {
        inheritFromParent(styles_[parent_style_slot], style);
        parent_fs = styles_[parent_style_slot].font_size;
    }

    const DongNodeHandle handle = arena_.handleBySlot(slot);
    const dom::ElementData* elem = arena_.elementBySlot(slot);
    if (elem) {
        applyUaDefaults(arena_, handle, *elem, arena_.atoms(), style);
    }

    GridStyleExtra& g = grid_extras_[slot];
    g = GridStyleExtra{};

    std::vector<dom::MatchedRule> matched;
    stylesheet_.collectMatchingRules(arena_, handle, ancestor_bloom, matched);

    dom::PropertyBitset imp_mask{};
    const auto& decls = stylesheet_.declarations();
    const std::string_view sheet_str = stylesheet_.stringArena();

    dom::StyleResolveContext rctx{};
    rctx.parent_font_size = parent_fs;
    rctx.root_font_size = root_font_size_;
    rctx.viewport_w = static_cast<float>(viewport_w_);
    rctx.viewport_h = static_cast<float>(viewport_h_);
    rctx.custom_props = stylesheet_.customProps().empty() ? nullptr : &stylesheet_.customProps();

    auto applyDeclWithExtras = [&](const dom::CSSDeclaration& d, std::string_view arena_str) {
        const std::string_view raw =
            (d.value_kind == dom::DeclValueKind::RawString &&
             d.raw_offset <= arena_str.size() &&
             d.v.raw_len <= arena_str.size() - d.raw_offset)
                ? arena_str.substr(d.raw_offset, d.v.raw_len)
                : std::string_view{};
        if (isGridRawProperty(d.prop_id) && !raw.empty()) {
            applyGridRawDecl(slot, d.prop_id, raw);
        } else {
            dom::applyDeclaration(d, arena_str, arena_.atoms(), style, &rctx);
        }
    };

    // Pass 1: stylesheet normal rules
    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (!d.isImportant()) applyDeclWithExtras(d, sheet_str);
        }
    }
    // Pass 2: stylesheet !important rules
    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (d.isImportant()) {
                imp_mask.set(d.prop_id);
                applyDeclWithExtras(d, sheet_str);
            }
        }
    }
    // Pass 3: inline style="" / typed ABI overrides (normal, then !important)
    if (elem && elem->inline_style_offset != 0) {
        const dom::InlineDeclRange ir = inline_styles_.range(elem->inline_style_offset);
        for (uint32_t k = 0; k < ir.count; ++k) {
            const dom::CSSDeclaration& d = inline_styles_.decls[ir.offset + k];
            if (!d.isImportant() && !imp_mask.test(d.prop_id)) {
                applyDeclWithExtras(d, inline_styles_.string_arena);
            }
        }
        for (uint32_t k = 0; k < ir.count; ++k) {
            const dom::CSSDeclaration& d = inline_styles_.decls[ir.offset + k];
            if (d.isImportant()) applyDeclWithExtras(d, inline_styles_.string_arena);
        }
    }

    if (elem && elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) &&
        style.font_size > 0.0f) {
        root_font_size_ = style.font_size;
    }

    styles_[slot] = std::move(style);
    has_style_[slot] = 1;
    // Bind style slot directly into DOMArena so PainterV2 can read stylesData() with zero copies!
    arena_.setStyleIndex(handle, slot);

    dom::AncestorBloomFilter child_bloom = ancestor_bloom;
    child_bloom.addElement(arena_, handle);

    for (uint32_t c = hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        const uint32_t next = ch ? ch->next_sibling : 0;
        recomputeSubtreeStyles(c, slot, child_bloom);
        c = next;
    }
}

DongResult DongViewV2::recomputeStyles() {
    refreshRootHandle();
    root_font_size_ = 16.0f;
    dom::AncestorBloomFilter empty_bloom;
    recomputeSubtreeStyles(document_.index, 0u, empty_bloom);
    styles_dirty_ = false;
    layout_dirty_ = true;
    return DONG_RESULT_OK;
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
    if (!ctx->view || !ctx->view->measure_cb_) return;
    ctx->view->measure_cb_(ctx->view->measure_user_data_,
                           ctx->view->public_handle_,
                           ctx->node,
                           known_w, known_h, avail_w, avail_h,
                           static_cast<uint32_t>(w_kind),
                           static_cast<uint32_t>(h_kind),
                           &out_size->width,
                           &out_size->height);
}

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
    out.position = st.position;

    if (st.display == DONG_DISPLAY_TABLE || st.display == DONG_DISPLAY_INLINE_TABLE ||
        st.display == DONG_DISPLAY_TABLE_ROW_GROUP ||
        st.display == DONG_DISPLAY_TABLE_HEADER_GROUP ||
        st.display == DONG_DISPLAY_TABLE_FOOTER_GROUP) {
        out.flex_direction = DONG_TAFFY_FLEX_COLUMN;
    } else if (st.display == DONG_DISPLAY_TABLE_ROW) {
        out.flex_direction = DONG_TAFFY_FLEX_ROW;
    } else if (st.display == DONG_DISPLAY_INLINE || st.display == DONG_DISPLAY_INLINE_BLOCK) {
        out.flex_direction = DONG_TAFFY_FLEX_ROW;
    } else {
        out.flex_direction = (st.flex_direction == DONG_FLEX_DIR_COLUMN) ? DONG_TAFFY_FLEX_COLUMN
                           : (st.flex_direction == DONG_FLEX_DIR_ROW_REVERSE) ? DONG_TAFFY_FLEX_ROW_REVERSE
                           : (st.flex_direction == DONG_FLEX_DIR_COLUMN_REVERSE) ? DONG_TAFFY_FLEX_COLUMN_REVERSE
                           : DONG_TAFFY_FLEX_ROW;
    }
    if (st.display == DONG_DISPLAY_INLINE || st.display == DONG_DISPLAY_INLINE_BLOCK) {
        out.flex_wrap = DONG_TAFFY_FLEX_WRAP;
        out.align_items = DONG_TAFFY_ALIGN_ITEMS_CENTER;
        if (st.text_align == DONG_TEXT_ALIGN_CENTER) {
            out.justify_content = DONG_TAFFY_ALIGN_CONTENT_CENTER;
        } else if (st.text_align == DONG_TEXT_ALIGN_RIGHT || st.text_align == DONG_TEXT_ALIGN_END) {
            out.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_END;
        } else {
            out.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_START;
        }
    } else {
        out.flex_wrap = (st.flex_wrap == DONG_FLEX_WRAP_WRAP) ? DONG_TAFFY_FLEX_WRAP
                      : (st.flex_wrap == DONG_FLEX_WRAP_WRAP_REVERSE) ? DONG_TAFFY_FLEX_WRAP_REVERSE
                      : DONG_TAFFY_FLEX_NOWRAP;
        out.align_items = toTaffyAlignItems(st.align_items);
        out.justify_content = toTaffyJustifyContent(st.justify_content);
    }
    out.align_self = toTaffyAlignSelf(st.align_self);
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
    out.gap.width = len(st.column_gap, false);
    out.gap.height = len(st.row_gap, false);

    // Border widths apply when border-style is visible (neither None nor Hidden).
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
    }

    if (slot < grid_extras_.size() && grid_extras_[slot].has_grid) {
        // Re-link repeat component pointers to contiguous storage (safe against earlier resizes).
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
    }
}

DongTaffyNode DongViewV2::syncTaffySubtree(uint32_t slot,
                                           std::vector<DongTaffyNode>* splice_into,
                                           bool parent_is_flex) {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return DONG_TAFFY_INVALID_NODE;
    ensureLayoutSlots(slot);

    if (hdr->kind == DONG_NODE_TEXT) {
        if (!measure_cb_) return DONG_TAFFY_INVALID_NODE;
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
                    taffy_nodes_[slot] = DONG_TAFFY_INVALID_NODE;
                    return DONG_TAFFY_INVALID_NODE;
                }
            }
        }
        DongTaffyStyle ts;
        dong_taffy_style_init(&ts);
        measure_contexts_.push_back(TaffyMeasureCtx{this, arena_.handleBySlot(slot)});
        const DongTaffyNode tn = dong_taffy_new_leaf_with_context(taffy_, &ts, &measure_contexts_.back());
        taffy_nodes_[slot] = tn;
        if (splice_into && tn != DONG_TAFFY_INVALID_NODE) splice_into->push_back(tn);
        return tn;
    }

    if (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_TAFFY_INVALID_NODE;
    }

    // display: contents generates no Taffy box; splice its children directly into parent.
    if (slot < has_style_.size() && has_style_[slot] &&
        styles_[slot].display == DONG_DISPLAY_CONTENTS && splice_into != nullptr) {
        taffy_nodes_[slot] = DONG_TAFFY_INVALID_NODE;
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            (void)syncTaffySubtree(c, splice_into, parent_is_flex);
            c = next;
        }
        return DONG_TAFFY_INVALID_NODE;
    }

    DongTaffyStyle ts;
    fillTaffyStyle(slot, ts);
    if (ts.display == DONG_TAFFY_DISPLAY_NONE) {
        taffy_nodes_[slot] = DONG_TAFFY_INVALID_NODE;
        return DONG_TAFFY_INVALID_NODE;
    }

    const bool is_block_container =
        (ts.display == DONG_TAFFY_DISPLAY_BLOCK || ts.display == DONG_TAFFY_DISPLAY_FLOW_ROOT);

    // CSS Flexbox §9.2: a block-level flex item shrinks to fit its content width rather than
    // greedily expanding to 100% of the flex container's available width (as Taffy's Block
    // layout otherwise does when width is auto). Use column-flex with stretch alignment so
    // vertical block stacking is preserved while outer sizing follows flex-item shrink-to-fit.
    const bool out_of_flow_self =
        (ts.position == DONG_POSITION_ABSOLUTE || ts.position == DONG_POSITION_FIXED);
    if (parent_is_flex && is_block_container && !out_of_flow_self) {
        ts.display = DONG_TAFFY_DISPLAY_FLEX;
        ts.flex_direction = DONG_TAFFY_FLEX_COLUMN;
        ts.flex_wrap = DONG_TAFFY_FLEX_NOWRAP;
        ts.align_items = DONG_TAFFY_ALIGN_ITEMS_STRETCH;
    }
    const bool child_parent_is_flex = (ts.display == DONG_TAFFY_DISPLAY_FLEX);

    std::vector<DongTaffyNode> child_nodes;
    if (!is_block_container) {
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            (void)syncTaffySubtree(c, &child_nodes, child_parent_is_flex);
            c = next;
        }
    } else {
        // Group consecutive runs of 2+ inline / inline-block / text children inside a block
        // container into an anonymous Taffy flex-row-wrap wrapper so they flow horizontally.
        struct RunEntry {
            DongTaffyNode tn;
            uint32_t slot;
            bool is_inline_block;
        };
        std::vector<RunEntry> inline_run;
        const bool parent_aligns_inline =
            (slot < has_style_.size() && has_style_[slot] &&
             (styles_[slot].text_align == DONG_TEXT_ALIGN_CENTER ||
              styles_[slot].text_align == DONG_TEXT_ALIGN_RIGHT ||
              styles_[slot].text_align == DONG_TEXT_ALIGN_END));

        auto flushInlineRun = [&]() {
            if (inline_run.empty()) return;
            if (inline_run.size() == 1 && !(inline_run[0].is_inline_block && parent_aligns_inline)) {
                child_nodes.push_back(inline_run[0].tn);
            } else {
                DongTaffyStyle row_st{};
                dong_taffy_style_init(&row_st);
                row_st.display = DONG_TAFFY_DISPLAY_FLEX;
                row_st.flex_direction = DONG_TAFFY_FLEX_ROW;
                row_st.flex_wrap = DONG_TAFFY_FLEX_WRAP;
                bool any_inline_block = false;
                for (const auto& re : inline_run) {
                    if (re.is_inline_block) { any_inline_block = true; break; }
                }
                row_st.align_items = any_inline_block ? DONG_TAFFY_ALIGN_ITEMS_FLEX_START
                                                      : DONG_TAFFY_ALIGN_ITEMS_CENTER;
                if (slot < has_style_.size() && has_style_[slot]) {
                    const uint8_t ta = styles_[slot].text_align;
                    if (ta == DONG_TEXT_ALIGN_CENTER) {
                        row_st.justify_content = DONG_TAFFY_ALIGN_CONTENT_CENTER;
                    } else if (ta == DONG_TEXT_ALIGN_RIGHT || ta == DONG_TEXT_ALIGN_END) {
                        row_st.justify_content = DONG_TAFFY_ALIGN_CONTENT_FLEX_END;
                    }
                }
                std::vector<DongTaffyNode> run_tns;
                run_tns.reserve(inline_run.size());
                AnonRowBinding binding{};
                binding.child_slots.reserve(inline_run.size());
                for (const auto& re : inline_run) {
                    run_tns.push_back(re.tn);
                    binding.child_slots.push_back(re.slot);
                }
                const DongTaffyNode anon = dong_taffy_new_with_children(
                    taffy_, &row_st, run_tns.data(), run_tns.size());
                if (anon != DONG_TAFFY_INVALID_NODE) {
                    binding.anon_tn = anon;
                    anon_row_bindings_.push_back(std::move(binding));
                    child_nodes.push_back(anon);
                } else {
                    for (DongTaffyNode rt : run_tns) child_nodes.push_back(rt);
                }
            }
            inline_run.clear();
        };

        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            bool child_is_inline = false;
            bool child_is_ib = false;
            if (ch) {
                if (ch->kind == DONG_NODE_TEXT) {
                    child_is_inline = true;
                } else if (ch->kind == DONG_NODE_ELEMENT && c < has_style_.size() && has_style_[c]) {
                    const dom::ComputedStyleCore& cs = styles_[c];
                    const bool out_of_flow =
                        (cs.position == DONG_POSITION_ABSOLUTE || cs.position == DONG_POSITION_FIXED);
                    if (!out_of_flow && isInlineDisplay(cs.display)) {
                        child_is_inline = true;
                        child_is_ib = (cs.display == DONG_DISPLAY_INLINE_BLOCK ||
                                       cs.display == DONG_DISPLAY_INLINE_FLEX ||
                                       cs.display == DONG_DISPLAY_INLINE_GRID);
                    }
                }
            }
            if (child_is_inline) {
                std::vector<DongTaffyNode> sub;
                (void)syncTaffySubtree(c, &sub, true);
                for (DongTaffyNode stn : sub) {
                    inline_run.push_back(RunEntry{stn, c, child_is_ib});
                }
            } else {
                flushInlineRun();
                (void)syncTaffySubtree(c, &child_nodes, child_parent_is_flex);
            }
            c = next;
        }
        flushInlineRun();
    }

    DongTaffyNode tn = DONG_TAFFY_INVALID_NODE;
    if (child_nodes.empty()) {
        const dom::ElementData* elem = arena_.elementBySlot(slot);
        const bool is_replaced_img =
            elem && measure_cb_ &&
            elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Img);
        if (is_replaced_img) {
            ts.item_is_replaced = 1;
            measure_contexts_.push_back(TaffyMeasureCtx{this, arena_.handleBySlot(slot)});
            tn = dong_taffy_new_leaf_with_context(taffy_, &ts, &measure_contexts_.back());
        } else {
            tn = dong_taffy_new_leaf(taffy_, &ts);
        }
    } else {
        tn = dong_taffy_new_with_children(taffy_, &ts, child_nodes.data(), child_nodes.size());
    }
    taffy_nodes_[slot] = tn;
    if (splice_into && tn != DONG_TAFFY_INVALID_NODE) splice_into->push_back(tn);
    return tn;
}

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
        if (c < abs_boxes_.size() && abs_boxes_[c].valid) {
            const AbsBox& b = abs_boxes_[c];
            max_right = std::max(max_right, (b.x + b.w) - origin_x);
            max_bottom = std::max(max_bottom, (b.y + b.h) - origin_y);
            // Don't recurse past nested scroll containers (their overflow is their own).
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

void DongViewV2::buildAbsoluteBoxesRecursive(uint32_t slot, float parent_x, float parent_y) {
    if (slot >= abs_boxes_.size()) return;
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
        abs_boxes_[slot] = box;
    }
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return;
    for (uint32_t c = hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        const uint32_t next = ch ? ch->next_sibling : 0;
        buildAbsoluteBoxesRecursive(c, abs_x, abs_y);
        c = next;
    }

    // Clamp & apply persisted scroll offsets for scroll containers now that children are positioned.
    if (slot < abs_boxes_.size() && abs_boxes_[slot].valid &&
        slot < has_style_.size() && has_style_[slot] &&
        isScrollContainerStyle(styles_[slot])) {
        AbsBox& box = abs_boxes_[slot];
        const float pad_ox = box.x + box.border[3];
        const float pad_oy = box.y + box.border[0];
        float max_r = box.content_w;
        float max_b = box.content_h;
        computeSubtreeScrollExtents(slot, pad_ox, pad_oy, max_r, max_b);
        box.content_w = std::max(box.content_w, max_r);
        box.content_h = std::max(box.content_h, max_b);
        const float vp_w = std::max(0.0f, box.w - box.border[3] - box.border[1]);
        const float vp_h = std::max(0.0f, box.h - box.border[0] - box.border[2]);
        const float max_sx = std::max(0.0f, box.content_w - vp_w);
        const float max_sy = std::max(0.0f, box.content_h - vp_h);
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
    if (styles_dirty_) recomputeStyles();
    refreshRootHandle();

    dong_taffy_clear(taffy_);
    measure_contexts_.clear();
    anon_row_bindings_.clear();
    std::fill(taffy_nodes_.begin(), taffy_nodes_.end(), DONG_TAFFY_INVALID_NODE);
    std::fill(has_layout_.begin(), has_layout_.end(), 0);
    std::fill(abs_boxes_.begin(), abs_boxes_.end(), AbsBox{});

    if (!arena_.isAlive(root_)) {
        layout_dirty_ = false;
        return DONG_RESULT_OK;
    }

    const DongTaffyNode root_tn = syncTaffySubtree(root_.index);
    if (root_tn == DONG_TAFFY_INVALID_NODE) {
        layout_dirty_ = false;
        return DONG_RESULT_OK;
    }
    const DongTaffyResult r = dong_taffy_compute_layout(
        taffy_, root_tn, static_cast<float>(viewport_w_), static_cast<float>(viewport_h_));
    if (r != DONG_TAFFY_OK) return DONG_RESULT_ERR_INTERNAL;

    readbackTaffyLayouts(root_.index);

    // Fold anonymous inline-row offsets back into wrapped DOM children's parent-relative locations.
    for (const AnonRowBinding& b : anon_row_bindings_) {
        DongTaffyLayout anon_lay{};
        if (dong_taffy_get_layout(taffy_, b.anon_tn, &anon_lay) == DONG_TAFFY_OK) {
            for (uint32_t cs : b.child_slots) {
                if (cs < has_layout_.size() && has_layout_[cs]) {
                    cached_layouts_[cs].location.x += anon_lay.location.x;
                    cached_layouts_[cs].location.y += anon_lay.location.y;
                }
            }
        }
    }

    buildAbsoluteBoxesRecursive(root_.index, 0.0f, 0.0f);
    layout_dirty_ = false;
    return DONG_RESULT_OK;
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

void DongViewV2::setMeasureCallback(DongMeasureTextCallback cb, void* user_data) {
    measure_cb_ = cb;
    measure_user_data_ = user_data;
    layout_dirty_ = true;
}

// ============================================================================
// Inline style overrides
// ============================================================================

DongResult DongViewV2::setInlineStyleDecl(DongNodeHandle node,
                                          DongPropertyId prop_id,
                                          const dom::CSSDeclaration& decl,
                                          std::string_view raw_value) {
    if (prop_id == DONG_PROP_NONE || prop_id >= DONG_PROP_COUNT) {
        return DONG_RESULT_ERR_INVALID_PROPERTY;
    }
    dom::ElementData* e = arena_.getElement(node);
    if (!e) {
        const DongResult vr = arena_.validateHandle(node);
        return vr != DONG_RESULT_OK ? vr : DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    inline_styles_.setOrReplaceInline(e->inline_style_offset, prop_id, decl, raw_value);
    styles_dirty_ = true;
    layout_dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::unsetInlineStyle(DongNodeHandle node, DongPropertyId prop_id) {
    if (prop_id == DONG_PROP_NONE || prop_id >= DONG_PROP_COUNT) {
        return DONG_RESULT_ERR_INVALID_PROPERTY;
    }
    dom::ElementData* e = arena_.getElement(node);
    if (!e) {
        const DongResult vr = arena_.validateHandle(node);
        return vr != DONG_RESULT_OK ? vr : DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    if (e->inline_style_offset != 0) {
        const dom::InlineDeclRange ir = inline_styles_.range(e->inline_style_offset);
        for (uint32_t i = 0; i < ir.count; ++i) {
            if (inline_styles_.decls[ir.offset + i].prop_id == prop_id) {
                inline_styles_.decls[ir.offset + i].prop_id = DONG_PROP_NONE;
                break;
            }
        }
    }
    styles_dirty_ = true;
    layout_dirty_ = true;
    return DONG_RESULT_OK;
}

// ============================================================================
// Focus & modal dialog (strictly per-View)
// ============================================================================

DongResult DongViewV2::setModalDialog(DongNodeHandle dialog_node) {
    if (dialog_node.index == 0 && dialog_node.generation == 0) {
        if (arena_.isAlive(modal_dialog_)) {
            arena_.setStateFlag(modal_dialog_, dom::kElemStateOpen, false);
            styles_dirty_ = true;
            layout_dirty_ = true;
        }
        modal_dialog_ = DONG_NODE_HANDLE_INVALID;
        return DONG_RESULT_OK;
    }
    const DongResult vr = arena_.validateHandle(dialog_node);
    if (vr != DONG_RESULT_OK) return vr;
    if (!arena_.getElement(dialog_node)) return DONG_RESULT_ERR_TYPE_MISMATCH;
    if (arena_.isAlive(modal_dialog_) &&
        (modal_dialog_.index != dialog_node.index || modal_dialog_.generation != dialog_node.generation)) {
        arena_.setStateFlag(modal_dialog_, dom::kElemStateOpen, false);
    }
    modal_dialog_ = dialog_node;
    arena_.setStateFlag(dialog_node, dom::kElemStateOpen, true);
    styles_dirty_ = true;
    layout_dirty_ = true;
    return DONG_RESULT_OK;
}

bool DongViewV2::isBlockedByModal(DongNodeHandle target) const noexcept {
    if (!arena_.isAlive(modal_dialog_)) return false;
    if (!arena_.isAlive(target)) return true;
    DongNodeHandle cur = target;
    while (arena_.isAlive(cur)) {
        if (cur.index == modal_dialog_.index && cur.generation == modal_dialog_.generation) {
            return false;
        }
        cur = arena_.parent(cur);
    }
    return true;
}

DongResult DongViewV2::setFocus(DongNodeHandle node) {
    if (node.index != 0 || node.generation != 0) {
        const DongResult vr = arena_.validateHandle(node);
        if (vr != DONG_RESULT_OK) return vr;
        if (!arena_.getElement(node)) return DONG_RESULT_ERR_TYPE_MISMATCH;
        if (isBlockedByModal(node)) return DONG_RESULT_ERR_READ_ONLY;
    }
    if (focused_node_.index == node.index && focused_node_.generation == node.generation) {
        return DONG_RESULT_OK;
    }
    const DongNodeHandle prev = focused_node_;
    const uint64_t my_epoch = ++focus_epoch_;
    if (arena_.isAlive(prev)) {
        arena_.setStateFlag(prev, dom::kElemStateFocus, false);
        DongUiEvent blur{};
        blur.kind = DONG_EVT_BLUR;
        blur.target = prev;
        blur.related_target = node;
        dispatchEvent(blur, nullptr);
    }
    // Abort if a re-entrant setFocus() ran during BLUR dispatch or target was destroyed.
    if (focus_epoch_ != my_epoch) {
        return DONG_RESULT_OK;
    }
    if (node.index != 0 || node.generation != 0) {
        if (!arena_.isAlive(node) || isBlockedByModal(node)) {
            focused_node_ = DONG_NODE_HANDLE_INVALID;
            styles_dirty_ = true;
            return DONG_RESULT_OK;
        }
    }
    focused_node_ = node;
    if (arena_.isAlive(node)) {
        arena_.setStateFlag(node, dom::kElemStateFocus, true);
        DongUiEvent focus{};
        focus.kind = DONG_EVT_FOCUS;
        focus.target = node;
        focus.related_target = prev;
        dispatchEvent(focus, nullptr);
    }
    styles_dirty_ = true;
    return DONG_RESULT_OK;
}

// ============================================================================
// Single-pass Capture -> Target -> Bubble Event Dispatcher
// ============================================================================

DongResult DongViewV2::setEventCallback(DongUiEventCallback cb, void* user_data) {
    event_cb_ = cb;
    event_user_data_ = user_data;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::addEventListener(DongNodeHandle node,
                                        DongUiEventKind kind,
                                        uint8_t phase_mask,
                                        uint64_t* out_listener_id) {
    if (!out_listener_id) return DONG_RESULT_ERR_INVALID_ARG;
    if ((phase_mask & ~0x07u) != 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = arena_.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    const uint64_t id = next_listener_id_++;
    listeners_.push_back(EventListenerV2{id, node, kind, phase_mask, 0});
    *out_listener_id = id;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::removeEventListener(DongNodeHandle node, uint64_t listener_id) {
    for (size_t i = 0; i < listeners_.size(); ++i) {
        if (listeners_[i].id == listener_id &&
            listeners_[i].node.index == node.index &&
            listeners_[i].node.generation == node.generation) {
            listeners_.erase(listeners_.begin() + static_cast<std::ptrdiff_t>(i));
            return DONG_RESULT_OK;
        }
    }
    return DONG_RESULT_ERR_NOT_FOUND;
}

DongResult DongViewV2::enqueueEvent(const DongUiEvent& evt) {
    pending_events_.push_back(evt);
    return DONG_RESULT_OK;
}

DongResult DongViewV2::tickEvents() {
    std::vector<DongUiEvent> batch;
    batch.swap(pending_events_);
    for (const DongUiEvent& e : batch) {
        dispatchEvent(e, nullptr);
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::pollEvents(DongSpan_UiEvent out_events, uint32_t* out_count) {
    if (!out_count) return DONG_RESULT_ERR_INVALID_ARG;
    if (out_events.len > 0 && !out_events.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    const size_t n = std::min(out_events.len, poll_queue_.size());
    for (size_t i = 0; i < n; ++i) {
        out_events.ptr[i] = poll_queue_[i];
    }
    if (n > 0) {
        poll_queue_.erase(poll_queue_.begin(), poll_queue_.begin() + static_cast<std::ptrdiff_t>(n));
    }
    *out_count = static_cast<uint32_t>(n);
    return DONG_RESULT_OK;
}

DongResult DongViewV2::dispatchEvent(const DongUiEvent& evt, uint8_t* out_action_flags) {
    if (out_action_flags) *out_action_flags = DONG_EVT_ACTION_NONE;
    const DongResult vr = arena_.validateHandle(evt.target);
    if (vr != DONG_RESULT_OK) return vr;
    if (isBlockedByModal(evt.target)) {
        if (out_action_flags) {
            *out_action_flags = DONG_EVT_ACTION_PREVENT_DEFAULT | DONG_EVT_ACTION_STOP_PROPAGATION;
        }
        return DONG_RESULT_OK;
    }

    // Build path [root/doc, ..., parent, target] once.
    std::vector<DongNodeHandle> path;
    DongNodeHandle cur = evt.target;
    while (arena_.isAlive(cur)) {
        path.push_back(cur);
        cur = arena_.parent(cur);
    }
    std::reverse(path.begin(), path.end());

    DongUiEvent e = evt;
    const bool bubbles = (evt.flags & DONG_EVT_FLAG_BUBBLES) != 0 || defaultEventBubbles(evt.kind);
    if (bubbles) e.flags |= DONG_EVT_FLAG_BUBBLES;

    uint8_t agg_actions = DONG_EVT_ACTION_NONE;
    bool stopped = false;
    bool stopped_immediate = false;
    bool any_listener_invoked = false;

    auto listenerStillRegistered = [&](uint64_t id) -> bool {
        for (const auto& cur_l : listeners_) {
            if (cur_l.id == id) return true;
        }
        return false;
    };

    auto fireOnNode = [&](DongNodeHandle node, DongEventPhase phase, uint8_t required_mask) {
        if (!arena_.isAlive(node)) return;
        e.current_target = node;
        e.phase = phase;
        // Snapshot matching listeners so unlisten/listen mutations during callback cannot skip or invoke new entries.
        std::vector<EventListenerV2> snapshot;
        for (const auto& l : listeners_) {
            if (l.node.index != node.index || l.node.generation != node.generation) continue;
            if (l.kind != e.kind && l.kind != DONG_EVT_NONE) continue;
            if ((l.phase_mask & required_mask) == 0) continue;
            snapshot.push_back(l);
        }
        for (const EventListenerV2& l : snapshot) {
            if (!arena_.isAlive(node) || !listenerStillRegistered(l.id)) continue;
            any_listener_invoked = true;
            if (event_cb_) {
                const uint8_t act = event_cb_(event_user_data_, public_handle_, &e);
                agg_actions |= act;
                if (act & DONG_EVT_ACTION_PREVENT_DEFAULT) e.flags |= DONG_EVT_FLAG_PREVENTED;
                if (act & DONG_EVT_ACTION_STOP_PROPAGATION) {
                    e.flags |= DONG_EVT_FLAG_STOPPED;
                    stopped = true;
                }
                if (act & DONG_EVT_ACTION_STOP_IMMEDIATE) {
                    e.flags |= DONG_EVT_FLAG_STOPPED_IMMEDIATE | DONG_EVT_FLAG_STOPPED;
                    stopped = true;
                    stopped_immediate = true;
                    return;
                }
            } else {
                poll_queue_.push_back(e);
            }
        }
    };

    // 1. Capture phase: path[0 .. n-2]
    for (size_t i = 0; i + 1 < path.size() && !stopped; ++i) {
        fireOnNode(path[i], DONG_EVT_PHASE_CAPTURING, DONG_EVT_MASK_CAPTURE);
        if (stopped_immediate) break;
    }

    // 2. Target phase: path.back()
    if (!stopped && !path.empty()) {
        fireOnNode(path.back(), DONG_EVT_PHASE_AT_TARGET, DONG_EVT_MASK_TARGET);
    }

    // 3. Bubble phase: path[n-2 .. 0]
    if (!stopped && bubbles && path.size() > 1) {
        for (size_t i = path.size() - 1; i > 0 && !stopped; --i) {
            fireOnNode(path[i - 1], DONG_EVT_PHASE_BUBBLING, DONG_EVT_MASK_BUBBLE);
            if (stopped_immediate) break;
        }
    }

    // Deliver once at AT_TARGET when no matching node listeners are registered.
    if (!any_listener_invoked && arena_.isAlive(evt.target)) {
        e.current_target = evt.target;
        e.phase = DONG_EVT_PHASE_AT_TARGET;
        if (event_cb_) {
            agg_actions |= event_cb_(event_user_data_, public_handle_, &e);
        } else {
            poll_queue_.push_back(e);
        }
    }

    if (out_action_flags) *out_action_flags = agg_actions;
    return DONG_RESULT_OK;
}

// ============================================================================
// SceneGraphV2 fast-path
// ============================================================================

bool DongViewV2::isSceneHandleValid(DongSceneNodeHandle h) const noexcept {
    return h.index != 0 && h.generation != 0 && h.index < scene_nodes_.size() &&
           scene_nodes_[h.index].alive && scene_nodes_[h.index].generation == h.generation;
}

DongResult DongViewV2::sceneCreateNode(DongSceneNodeHandle parent, DongSceneNodeHandle* out_node) {
    if (!out_node) return DONG_RESULT_ERR_INVALID_ARG;
    const bool has_parent = (parent.index != 0 || parent.generation != 0);
    if (has_parent) {
        if (parent.index == 0 || parent.generation == 0) return DONG_RESULT_ERR_INVALID_HANDLE;
        if (!isSceneHandleValid(parent)) return DONG_RESULT_ERR_STALE_HANDLE;
    }

    uint32_t slot = 0;
    if (!scene_free_slots_.empty()) {
        slot = scene_free_slots_.back();
        scene_free_slots_.pop_back();
    } else {
        slot = static_cast<uint32_t>(scene_nodes_.size());
        scene_nodes_.emplace_back();
    }
    SceneNodeV2& n = scene_nodes_[slot];
    const uint32_t next_gen = (n.generation + 1u == 0u) ? 1u : (n.generation + 1u);
    n = SceneNodeV2{};
    n.generation = next_gen;
    n.alive = 1;
    n.parent_slot = has_parent ? parent.index : 0;
    if (has_parent) {
        scene_nodes_[parent.index].children.push_back(slot);
    }
    *out_node = DongSceneNodeHandle{slot, next_gen};
    return DONG_RESULT_OK;
}

void DongViewV2::destroySceneSlotRecursive(uint32_t root_slot) {
    if (root_slot == 0 || root_slot >= scene_nodes_.size() || !scene_nodes_[root_slot].alive) return;
    std::vector<uint32_t> stack;
    stack.push_back(root_slot);
    while (!stack.empty()) {
        const uint32_t slot = stack.back();
        stack.pop_back();
        if (slot == 0 || slot >= scene_nodes_.size() || !scene_nodes_[slot].alive) continue;
        for (uint32_t c : scene_nodes_[slot].children) {
            stack.push_back(c);
        }
        if (!scene_nodes_[slot].name.empty()) {
            auto it = scene_name_map_.find(scene_nodes_[slot].name);
            if (it != scene_name_map_.end() && it->second == slot) {
                scene_name_map_.erase(it);
            }
        }
        const uint32_t gen = scene_nodes_[slot].generation;
        scene_nodes_[slot] = SceneNodeV2{};
        scene_nodes_[slot].generation = (gen + 1u == 0u) ? 1u : (gen + 1u);
        scene_free_slots_.push_back(slot);
    }
}

DongResult DongViewV2::sceneDestroyNode(DongSceneNodeHandle node) {
    if (!isSceneHandleValid(node)) return DONG_RESULT_ERR_STALE_HANDLE;
    const uint32_t par = scene_nodes_[node.index].parent_slot;
    if (par != 0 && par < scene_nodes_.size() && scene_nodes_[par].alive) {
        auto& pc = scene_nodes_[par].children;
        pc.erase(std::remove(pc.begin(), pc.end(), node.index), pc.end());
    }
    destroySceneSlotRecursive(node.index);
    return DONG_RESULT_OK;
}

void DongViewV2::sceneClear() {
    scene_free_slots_.clear();
    scene_name_map_.clear();
    for (uint32_t slot = 1; slot < static_cast<uint32_t>(scene_nodes_.size()); ++slot) {
        const uint32_t gen = scene_nodes_[slot].generation;
        scene_nodes_[slot] = SceneNodeV2{};
        // Preserve bumped generation across clear so stale handles can never alias new nodes.
        scene_nodes_[slot].generation = (gen + 1u == 0u) ? 1u : (gen + 1u);
        scene_free_slots_.push_back(slot);
    }
    scene_nodes_[0] = SceneNodeV2{};
}

DongResult DongViewV2::sceneFindByName(std::string_view name, DongSceneNodeHandle* out_node) const {
    if (!out_node) return DONG_RESULT_ERR_INVALID_ARG;
    auto it = scene_name_map_.find(std::string(name));
    if (it == scene_name_map_.end()) return DONG_RESULT_ERR_NOT_FOUND;
    const uint32_t slot = it->second;
    if (slot == 0 || slot >= scene_nodes_.size() || !scene_nodes_[slot].alive) {
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    *out_node = DongSceneNodeHandle{slot, scene_nodes_[slot].generation};
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sceneSetF32(DongSceneNodeHandle node, DongScenePropId prop_id, float value) {
    if (!isSceneHandleValid(node)) return DONG_RESULT_ERR_STALE_HANDLE;
    SceneNodeV2& n = scene_nodes_[node.index];
    switch (prop_id) {
    case DONG_SCENE_PROP_X: n.x = value; break;
    case DONG_SCENE_PROP_Y: n.y = value; break;
    case DONG_SCENE_PROP_WIDTH: n.width = value; break;
    case DONG_SCENE_PROP_HEIGHT: n.height = value; break;
    case DONG_SCENE_PROP_Z_ORDER: n.z_order = value; break;
    case DONG_SCENE_PROP_BORDER_WIDTH: n.border_width = value; break;
    case DONG_SCENE_PROP_BORDER_TOP_WIDTH: n.border_top_width = value; break;
    case DONG_SCENE_PROP_BORDER_RIGHT_WIDTH: n.border_right_width = value; break;
    case DONG_SCENE_PROP_BORDER_BOTTOM_WIDTH: n.border_bottom_width = value; break;
    case DONG_SCENE_PROP_BORDER_LEFT_WIDTH: n.border_left_width = value; break;
    case DONG_SCENE_PROP_BORDER_RADIUS: n.border_radius = value; break;
    case DONG_SCENE_PROP_OPACITY: n.opacity = value; break;
    case DONG_SCENE_PROP_FONT_SIZE: n.font_size = value; break;
    case DONG_SCENE_PROP_LINE_HEIGHT: n.line_height = value; break;
    default: return DONG_RESULT_ERR_INVALID_PROPERTY;
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sceneSetColor(DongSceneNodeHandle node,
                                     DongScenePropId prop_id,
                                     DongColorRgba8 rgba8) {
    if (!isSceneHandleValid(node)) return DONG_RESULT_ERR_STALE_HANDLE;
    SceneNodeV2& n = scene_nodes_[node.index];
    switch (prop_id) {
    case DONG_SCENE_PROP_BACKGROUND_COLOR: n.background_color = rgba8; break;
    case DONG_SCENE_PROP_BORDER_COLOR: n.border_color = rgba8; break;
    case DONG_SCENE_PROP_BORDER_TOP_COLOR: n.border_top_color = rgba8; break;
    case DONG_SCENE_PROP_BORDER_RIGHT_COLOR: n.border_right_color = rgba8; break;
    case DONG_SCENE_PROP_BORDER_BOTTOM_COLOR: n.border_bottom_color = rgba8; break;
    case DONG_SCENE_PROP_BORDER_LEFT_COLOR: n.border_left_color = rgba8; break;
    case DONG_SCENE_PROP_TEXT_COLOR: n.text_color = rgba8; break;
    default: return DONG_RESULT_ERR_INVALID_PROPERTY;
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sceneSetText(DongSceneNodeHandle node,
                                    DongScenePropId prop_id,
                                    std::string_view text) {
    if (!isSceneHandleValid(node)) return DONG_RESULT_ERR_STALE_HANDLE;
    SceneNodeV2& n = scene_nodes_[node.index];
    switch (prop_id) {
    case DONG_SCENE_PROP_TEXT: n.text.assign(text); break;
    case DONG_SCENE_PROP_NAME:
        if (!n.name.empty()) {
            auto it = scene_name_map_.find(n.name);
            if (it != scene_name_map_.end() && it->second == node.index) {
                scene_name_map_.erase(it);
            }
        }
        n.name.assign(text);
        if (!n.name.empty()) scene_name_map_[n.name] = node.index;
        break;
    case DONG_SCENE_PROP_FONT_FAMILY: n.font_family.assign(text); break;
    case DONG_SCENE_PROP_FONT_WEIGHT: n.font_weight.assign(text); break;
    case DONG_SCENE_PROP_TEXT_ALIGN: n.text_align.assign(text); break;
    case DONG_SCENE_PROP_IMAGE_SRC: n.image_src.assign(text); break;
    default: return DONG_RESULT_ERR_INVALID_PROPERTY;
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sceneSetBool(DongSceneNodeHandle node,
                                    DongScenePropId prop_id,
                                    DongBool value) {
    if (!isSceneHandleValid(node)) return DONG_RESULT_ERR_STALE_HANDLE;
    if (prop_id != DONG_SCENE_PROP_VISIBLE) return DONG_RESULT_ERR_INVALID_PROPERTY;
    if (value != 0 && value != 1) return DONG_RESULT_ERR_INVALID_ARG;
    scene_nodes_[node.index].visible = value;
    return DONG_RESULT_OK;
}

const SceneNodeV2* DongViewV2::sceneGetNode(DongSceneNodeHandle node) const noexcept {
    if (!isSceneHandleValid(node)) return nullptr;
    return &scene_nodes_[node.index];
}

// ============================================================================
// DirectDraw quad streaming
// ============================================================================

void DongViewV2::directDrawClear() {
    direct_quads_.clear();
    direct_batches_.clear();
    dirty_ = true;
}

DongResult DongViewV2::directDrawQuads(int32_t layer_z,
                                       uint32_t clip_id,
                                       DongReadSpan_QuadInstance quads) {
    if (quads.len > 0 && !quads.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    if (quads.len == 0) return DONG_RESULT_OK;
    const uint32_t off = static_cast<uint32_t>(direct_quads_.size());
    direct_quads_.insert(direct_quads_.end(), quads.ptr, quads.ptr + quads.len);
    direct_batches_.push_back(
        DirectDrawBatchV2{layer_z, clip_id, off, static_cast<uint32_t>(quads.len)});
    dirty_ = true;
    return DONG_RESULT_OK;
}

// ============================================================================
// AbsBox, scroll offsets, hit-testing & input interaction
// ============================================================================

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
        const float vp_w = std::max(0.0f, b.w - b.border[3] - b.border[1]);
        const float vp_h = std::max(0.0f, b.h - b.border[0] - b.border[2]);
        const float max_sx = std::max(0.0f, b.content_w - vp_w);
        const float max_sy = std::max(0.0f, b.content_h - vp_h);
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

DongNodeHandle DongViewV2::hitTestRecursive(uint32_t slot,
                                            float test_x,
                                            float test_y,
                                            float inherited_tx,
                                            float inherited_ty,
                                            bool ignore_transparent_root) const noexcept {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return DONG_NODE_HANDLE_INVALID;
    if (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_NODE_HANDLE_INVALID;
    }
    if (slot >= has_style_.size() || !has_style_[slot]) return DONG_NODE_HANDLE_INVALID;
    const dom::ComputedStyleCore& st = styles_[slot];
    if (st.display == DONG_DISPLAY_NONE || st.opacity == 0 ||
        st.visibility != DONG_VISIBILITY_VISIBLE) {
        return DONG_NODE_HANDLE_INVALID;
    }

    auto collectChildrenRev = [&](std::vector<uint32_t>& out) {
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            out.push_back(c);
            c = ch ? ch->next_sibling : 0;
        }
        std::reverse(out.begin(), out.end());
    };

    if (st.display == DONG_DISPLAY_CONTENTS) {
        std::vector<uint32_t> rev;
        collectChildrenRev(rev);
        for (uint32_t c : rev) {
            const DongNodeHandle h =
                hitTestRecursive(c, test_x, test_y, inherited_tx, inherited_ty, ignore_transparent_root);
            if (h.index != 0) return h;
        }
        return DONG_NODE_HANDLE_INVALID;
    }

    if (slot >= abs_boxes_.size() || !abs_boxes_[slot].valid) {
        return DONG_NODE_HANDLE_INVALID;
    }
    const AbsBox& box = abs_boxes_[slot];
    float tx = 0.0f, ty = 0.0f;
    if (!st.hasDefaultRare()) {
        const auto& r = st.rare();
        tx = r.transform_tx_pct ? (r.transform_tx * 0.01f * box.w) : r.transform_tx;
        ty = r.transform_ty_pct ? (r.transform_ty * 0.01f * box.h) : r.transform_ty;
    }
    const float total_tx = inherited_tx + tx;
    const float total_ty = inherited_ty + ty;
    const float bx = box.x + total_tx;
    const float by = box.y + total_ty;

    bool allow_children = true;
    if (clipsOverflowStyle(st)) {
        const float cx = bx + box.border[3];
        const float cy = by + box.border[0];
        const float cw = std::max(0.0f, box.w - box.border[3] - box.border[1]);
        const float ch = std::max(0.0f, box.h - box.border[0] - box.border[2]);
        if (test_x < cx || test_x >= cx + cw || test_y < cy || test_y >= cy + ch) {
            allow_children = false;
        }
    }

    if (allow_children) {
        float child_x = test_x;
        float child_y = test_y;
        if (isScrollContainerStyle(st)) {
            child_x += box.scroll_x;
            child_y += box.scroll_y;
        }
        std::vector<uint32_t> rev;
        collectChildrenRev(rev);
        for (uint32_t c : rev) {
            const DongNodeHandle h =
                hitTestRecursive(c, child_x, child_y, total_tx, total_ty, ignore_transparent_root);
            if (h.index != 0) return h;
        }
    }

    if (st.pointer_events == DONG_POINTER_EVENTS_NONE) {
        return DONG_NODE_HANDLE_INVALID;
    }
    if (test_x >= bx && test_x < bx + box.w && test_y >= by && test_y < by + box.h) {
        if (ignore_transparent_root) {
            const dom::ElementData* elem = arena_.elementBySlot(slot);
            if (elem && (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) ||
                         elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body))) {
                const bool has_bg = !st.background_color.isTransparent();
                const bool has_grad = !st.hasDefaultRare() && !st.rare().gradient_stops.empty();
                const bool has_img = !st.hasDefaultRare() &&
                                     st.rare().background_image != DONG_ATOM_INVALID;
                bool has_border = false;
                for (int s = 0; s < 4; ++s) {
                    const uint8_t bs = st.borderStyle(s);
                    if (st.borderWidthPx(s) > 0.0f &&
                        bs != DONG_BORDER_STYLE_NONE && bs != DONG_BORDER_STYLE_HIDDEN &&
                        bs != DONG_BORDER_STYLE_UNSET) {
                        has_border = true;
                        break;
                    }
                }
                if (!has_bg && !has_grad && !has_img && !has_border) {
                    return DONG_NODE_HANDLE_INVALID;
                }
            }
        }
        return arena_.handleBySlot(slot);
    }
    return DONG_NODE_HANDLE_INVALID;
}

DongResult DongViewV2::hitTest(int32_t x,
                               int32_t y,
                               bool ignore_transparent_root,
                               DongNodeHandle* out_node) const {
    if (!out_node) return DONG_RESULT_ERR_INVALID_ARG;
    *out_node = DONG_NODE_HANDLE_INVALID;
    if (!arena_.isAlive(root_)) return DONG_RESULT_OK;
    *out_node = hitTestRecursive(root_.index,
                                 static_cast<float>(x),
                                 static_cast<float>(y),
                                 0.0f, 0.0f,
                                 ignore_transparent_root);
    return DONG_RESULT_OK;
}

void DongViewV2::setChainStateFlag(DongNodeHandle leaf, dom::ElementStateFlags flag, bool enabled) {
    DongNodeHandle cur = leaf;
    while (arena_.isAlive(cur)) {
        if (arena_.nodeKind(cur) == DONG_NODE_ELEMENT) {
            arena_.setStateFlag(cur, flag, enabled);
        }
        cur = arena_.parent(cur);
    }
}

DongResult DongViewV2::sendMouseMove(int32_t x, int32_t y) {
    if (styles_dirty_ || layout_dirty_) {
        (void)computeLayout();
    }
    last_mouse_x_ = x;
    last_mouse_y_ = y;

    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    (void)hitTest(x, y, false, &hit);

    const bool hover_changed =
        (hit.index != hovered_node_.index || hit.generation != hovered_node_.generation);
    if (hover_changed) {
        const DongNodeHandle prev = hovered_node_;
        if (arena_.isAlive(prev)) {
            setChainStateFlag(prev, dom::kElemStateHover, false);
        }
        hovered_node_ = hit;
        if (arena_.isAlive(hit)) {
            setChainStateFlag(hit, dom::kElemStateHover, true);
        }
        markStylesDirty();

        if (arena_.isAlive(prev)) {
            DongUiEvent le{};
            le.kind = DONG_EVT_MOUSE_LEAVE;
            le.flags = DONG_EVT_FLAG_TRUSTED;
            le.target = prev;
            le.related_target = hit;
            le.x = static_cast<float>(x);
            le.y = static_cast<float>(y);
            le.button = -1;
            le.buttons = mouse_buttons_;
            (void)dispatchEvent(le, nullptr);
        }
        if (arena_.isAlive(hit)) {
            DongUiEvent ee{};
            ee.kind = DONG_EVT_MOUSE_ENTER;
            ee.flags = DONG_EVT_FLAG_TRUSTED;
            ee.target = hit;
            ee.related_target = prev;
            ee.x = static_cast<float>(x);
            ee.y = static_cast<float>(y);
            ee.button = -1;
            ee.buttons = mouse_buttons_;
            (void)dispatchEvent(ee, nullptr);
        }
    }

    if (arena_.isAlive(hit)) {
        DongUiEvent mv{};
        mv.kind = DONG_EVT_MOUSE_MOVE;
        mv.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        mv.target = hit;
        mv.x = static_cast<float>(x);
        mv.y = static_cast<float>(y);
        if (const AbsBox* b = absBoxFor(hit)) {
            mv.offset_x = mv.x - b->x;
            mv.offset_y = mv.y - b->y;
        }
        mv.button = -1;
        mv.buttons = mouse_buttons_;
        (void)dispatchEvent(mv, nullptr);
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendMouseButton(int32_t button, int32_t pressed, int32_t x, int32_t y) {
    if (styles_dirty_ || layout_dirty_) {
        (void)computeLayout();
    }
    last_mouse_x_ = x;
    last_mouse_y_ = y;

    if (button >= 0 && button < 8) {
        const uint8_t bit = static_cast<uint8_t>(1u << button);
        if (pressed) mouse_buttons_ |= bit;
        else mouse_buttons_ &= static_cast<uint8_t>(~bit);
    }

    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    (void)hitTest(x, y, false, &hit);

    auto makeMouseEvt = [&](DongUiEventKind kind, DongNodeHandle target) {
        DongUiEvent e{};
        e.kind = kind;
        e.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        e.target = target;
        e.x = static_cast<float>(x);
        e.y = static_cast<float>(y);
        if (const AbsBox* b = absBoxFor(target)) {
            e.offset_x = e.x - b->x;
            e.offset_y = e.y - b->y;
        }
        e.button = static_cast<int8_t>(std::clamp<int32_t>(button, -1, 4));
        e.buttons = mouse_buttons_;
        return e;
    };

    if (pressed) {
        if (arena_.isAlive(active_node_)) {
            setChainStateFlag(active_node_, dom::kElemStateActive, false);
        }
        active_node_ = hit;
        if (arena_.isAlive(hit)) {
            setChainStateFlag(hit, dom::kElemStateActive, true);
            markStylesDirty();

            // Update focus to nearest focusable ancestor (or clear if none).
            DongNodeHandle focus_cand = DONG_NODE_HANDLE_INVALID;
            for (DongNodeHandle cur = hit; arena_.isAlive(cur); cur = arena_.parent(cur)) {
                const dom::ElementData* e = arena_.getElement(cur);
                if (!e) continue;
                std::string_view ti;
                if (isFocusableTag(e->tag) ||
                    arena_.getAttr(cur, arena_.atoms().find("tabindex"), &ti) == DONG_RESULT_OK) {
                    focus_cand = cur;
                    break;
                }
            }
            if (focus_cand.index != focused_node_.index ||
                focus_cand.generation != focused_node_.generation) {
                (void)setFocus(focus_cand);
            }

            (void)dispatchEvent(makeMouseEvt(DONG_EVT_MOUSE_DOWN, hit), nullptr);
        } else {
            (void)setFocus(DONG_NODE_HANDLE_INVALID);
        }
    } else {
        const DongNodeHandle prev_active = active_node_;
        if (arena_.isAlive(hit)) {
            (void)dispatchEvent(makeMouseEvt(DONG_EVT_MOUSE_UP, hit), nullptr);
        }
        if (arena_.isAlive(prev_active)) {
            setChainStateFlag(prev_active, dom::kElemStateActive, false);
            markStylesDirty();
            auto isDescendantOrEq = [&](DongNodeHandle anc, DongNodeHandle node) noexcept -> bool {
                for (DongNodeHandle cur = node; arena_.isAlive(cur); cur = arena_.parent(cur)) {
                    if (cur.index == anc.index && cur.generation == anc.generation) return true;
                }
                return false;
            };
            if (arena_.isAlive(hit) &&
                (isDescendantOrEq(prev_active, hit) || isDescendantOrEq(hit, prev_active))) {
                (void)dispatchEvent(makeMouseEvt(DONG_EVT_CLICK, hit), nullptr);
            }
        }
        active_node_ = DONG_NODE_HANDLE_INVALID;
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendMouseWheel(int32_t x, int32_t y, float delta_x, float delta_y) {
    if (styles_dirty_ || layout_dirty_) {
        (void)computeLayout();
    }
    last_mouse_x_ = x;
    last_mouse_y_ = y;

    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    (void)hitTest(x, y, false, &hit);
    if (!arena_.isAlive(hit)) hit = root_;

    // Walk up from hit node to find the nearest scroll container with remaining scroll range.
    // Convention: positive delta_y scrolls down (scroll_y increases).
    DongNodeHandle scrolled_node = DONG_NODE_HANDLE_INVALID;
    for (DongNodeHandle cur = hit; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        const dom::ComputedStyleCore* st = styleFor(cur);
        const AbsBox* box = absBoxFor(cur);
        if (!st || !box) continue;
        if (!isScrollContainerStyle(*st)) continue;
        const float vp_w = std::max(0.0f, box->w - box->border[3] - box->border[1]);
        const float vp_h = std::max(0.0f, box->h - box->border[0] - box->border[2]);
        const float max_sx = std::max(0.0f, box->content_w - vp_w);
        const float max_sy = std::max(0.0f, box->content_h - vp_h);
        if (max_sx <= 0.5f && max_sy <= 0.5f) continue;

        const auto [old_x, old_y] = scrollOffset(cur.index);
        const float new_x = std::clamp(old_x + delta_x, 0.0f, max_sx);
        const float new_y = std::clamp(old_y + delta_y, 0.0f, max_sy);
        if (std::fabs(new_x - old_x) > 1e-4f || std::fabs(new_y - old_y) > 1e-4f) {
            setScrollOffset(cur.index, new_x, new_y);
            scrolled_node = cur;
            break;
        }
    }

    if (arena_.isAlive(hit)) {
        DongUiEvent we{};
        we.kind = DONG_EVT_WHEEL;
        we.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        we.target = hit;
        we.x = static_cast<float>(x);
        we.y = static_cast<float>(y);
        we.delta_x = delta_x;
        we.delta_y = delta_y;
        we.button = -1;
        we.buttons = mouse_buttons_;
        (void)dispatchEvent(we, nullptr);
    }

    if (arena_.isAlive(scrolled_node)) {
        DongUiEvent se{};
        se.kind = DONG_EVT_SCROLL;
        se.flags = DONG_EVT_FLAG_TRUSTED;
        se.target = scrolled_node;
        se.delta_x = delta_x;
        se.delta_y = delta_y;
        se.button = -1;
        se.buttons = mouse_buttons_;
        (void)dispatchEvent(se, nullptr);
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendKey(uint32_t key_code, int32_t pressed) {
    DongNodeHandle target = arena_.isAlive(focused_node_) ? focused_node_ : root_;
    if (!arena_.isAlive(target)) return DONG_RESULT_OK;

    DongUiEvent ke{};
    ke.kind = pressed ? DONG_EVT_KEY_DOWN : DONG_EVT_KEY_UP;
    ke.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
    ke.target = target;
    ke.key_code = key_code;
    ke.button = -1;
    ke.buttons = mouse_buttons_;
    uint8_t actions = DONG_EVT_ACTION_NONE;
    (void)dispatchEvent(ke, &actions);

    // Basic backspace editing on focused <input>/<textarea> when default wasn't prevented.
    if (pressed && !(actions & DONG_EVT_ACTION_PREVENT_DEFAULT) &&
        key_code == DONG_KEY_BACKSPACE && arena_.isAlive(focused_node_)) {
        const dom::ElementData* e = arena_.getElement(focused_node_);
        if (e && (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input) ||
                  e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea))) {
            const DongAtomId val_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Value);
            std::string_view cur_val;
            if (arena_.getAttr(focused_node_, val_atom, &cur_val) == DONG_RESULT_OK && !cur_val.empty()) {
                size_t new_len = cur_val.size() - 1;
                while (new_len > 0 && (static_cast<uint8_t>(cur_val[new_len]) & 0xC0u) == 0x80u) {
                    --new_len;
                }
                const std::string updated(cur_val.substr(0, new_len));
                arena_.setAttr(focused_node_, val_atom, updated);
                markLayoutDirty();
            }
        }
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendText(std::string_view text_utf8) {
    if (text_utf8.empty()) return DONG_RESULT_OK;
    DongNodeHandle target = arena_.isAlive(focused_node_) ? focused_node_ : root_;
    if (!arena_.isAlive(target)) return DONG_RESULT_OK;

    // Append text to focused <input>/<textarea> value attribute.
    if (arena_.isAlive(focused_node_)) {
        const dom::ElementData* e = arena_.getElement(focused_node_);
        if (e && (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input) ||
                  e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea))) {
            const DongAtomId val_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Value);
            std::string_view cur_val;
            std::string updated;
            if (arena_.getAttr(focused_node_, val_atom, &cur_val) == DONG_RESULT_OK) {
                updated.assign(cur_val);
            }
            updated.append(text_utf8);
            arena_.setAttr(focused_node_, val_atom, updated);
            markLayoutDirty();
        }
    }

    size_t pos = 0;
    while (pos < text_utf8.size()) {
        const uint32_t cp = decodeUtf8One(text_utf8, pos);
        if (cp == 0) break;
        DongUiEvent te{};
        te.kind = DONG_EVT_TEXT_INPUT;
        te.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        te.target = target;
        te.codepoint_or_id = cp;
        te.button = -1;
        te.buttons = mouse_buttons_;
        (void)dispatchEvent(te, nullptr);
    }
    return DONG_RESULT_OK;
}

} // namespace dong::core

// ============================================================================
// Lifecycle C exports
// ============================================================================

extern "C" {

DONG_API DongView* dong_view_v2_create(uint32_t viewport_w, uint32_t viewport_h) {
    return new (std::nothrow) DongView(viewport_w, viewport_h);
}

DONG_API void dong_view_v2_destroy(DongView* view) {
    delete view;
}

DONG_API DongResult dong_view_v2_resize(DongView* view, uint32_t viewport_w, uint32_t viewport_h) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.resize(viewport_w, viewport_h);
}

DONG_API DongResult dong_view_v2_load_html(DongView* view, DongStringView html_utf8) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    if (html_utf8.len > 0 && !html_utf8.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string_view sv = (html_utf8.len == 0) ? std::string_view{}
                                                     : std::string_view(html_utf8.ptr, html_utf8.len);
    return view->impl.loadHtml(sv);
}

DONG_API DongResult dong_view_v2_layout(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.computeLayout();
}

DONG_API DongResult dong_view_v2_get_layout(const DongView* view,
                                            DongNodeHandle node,
                                            DongTaffyLayout* out_layout) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.getLayout(node, out_layout);
}

DONG_API DongResult dong_view_v2_set_measure_callback(DongView* view,
                                                      DongMeasureTextCallback cb,
                                                      void* user_data) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    view->impl.setMeasureCallback(cb, user_data);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_view_v2_tick_events(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.tickEvents();
}

DONG_API DongResult dong_view_v2_set_modal_dialog(DongView* view, DongNodeHandle dialog_node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.setModalDialog(dialog_node);
}

DONG_API DongResult dong_view_v2_get_modal_dialog(const DongView* view, DongNodeHandle* out_node) {
    if (!view || !out_node) return DONG_RESULT_ERR_INVALID_ARG;
    *out_node = view->impl.modalDialog();
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_view_v2_set_focus(DongView* view, DongNodeHandle node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.setFocus(node);
}

DONG_API DongResult dong_view_v2_get_focus(const DongView* view, DongNodeHandle* out_node) {
    if (!view || !out_node) return DONG_RESULT_ERR_INVALID_ARG;
    *out_node = view->impl.focusedNode();
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_view_v2_set_resource_root(DongView* view, DongStringView root_utf8) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    if (root_utf8.len > 0 && !root_utf8.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string_view sv = (root_utf8.len == 0) ? std::string_view{}
                                                     : std::string_view(root_utf8.ptr, root_utf8.len);
    return view->impl.setResourceRoot(sv);
}

DONG_API DongResult dong_view_v2_get_resource_root(const DongView* view, DongStringView* out_root) {
    if (!view || !out_root) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string_view sv = view->impl.resourceRoot();
    out_root->ptr = sv.empty() ? nullptr : sv.data();
    out_root->len = sv.size();
    return DONG_RESULT_OK;
}

DONG_API DongBool dong_view_v2_is_dirty(const DongView* view) {
    if (!view) return DONG_FALSE;
    return view->impl.isDirty() ? DONG_TRUE : DONG_FALSE;
}

DONG_API void dong_view_v2_mark_dirty(DongView* view) {
    if (view) view->impl.markDirty();
}

DONG_API DongResult dong_view_v2_hit_test(const DongView* view,
                                          int32_t x,
                                          int32_t y,
                                          DongBool ignore_transparent_root,
                                          DongNodeHandle* out_node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.hitTest(x, y, ignore_transparent_root != 0, out_node);
}

DONG_API DongResult dong_view_v2_send_mouse_move(DongView* view, int32_t x, int32_t y) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sendMouseMove(x, y);
}

DONG_API DongResult dong_view_v2_send_mouse_button(DongView* view,
                                                   int32_t button,
                                                   int32_t pressed,
                                                   int32_t x,
                                                   int32_t y) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sendMouseButton(button, pressed, x, y);
}

DONG_API DongResult dong_view_v2_send_mouse_wheel(DongView* view,
                                                  int32_t x,
                                                  int32_t y,
                                                  float delta_x,
                                                  float delta_y) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sendMouseWheel(x, y, delta_x, delta_y);
}

DONG_API DongResult dong_view_v2_send_key(DongView* view, uint32_t key_code, int32_t pressed) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sendKey(key_code, pressed);
}

DONG_API DongResult dong_view_v2_send_text(DongView* view, DongStringView text_utf8) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    if (text_utf8.len > 0 && !text_utf8.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string_view sv = (text_utf8.len == 0) ? std::string_view{}
                                                     : std::string_view(text_utf8.ptr, text_utf8.len);
    return view->impl.sendText(sv);
}

} // extern "C"
