#include "dong_runtime_v2.hpp"
#include "../../include/dong_platform.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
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
           id == DONG_PROP_GRID_TEMPLATE_AREAS ||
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
    if (!parent.hasDefaultRare()) {
        const auto& pr = parent.rare();
        const bool need_rare =
            pr.letter_spacing != 0.0f ||
            pr.word_spacing != 0.0f ||
            pr.text_indent != 0.0f ||
            pr.text_transform != DONG_TEXT_TRANSFORM_NONE ||
            pr.overflow_wrap != DONG_OVERFLOW_WRAP_NORMAL ||
            !pr.text_shadows.empty() ||
            pr.list_style_type != DONG_LIST_STYLE_NONE ||
            pr.list_style_position != DONG_LIST_STYLE_OUTSIDE;
        if (need_rare) {
            auto& cr = child.rareMut();
            cr.letter_spacing = pr.letter_spacing;
            cr.word_spacing = pr.word_spacing;
            cr.text_indent = pr.text_indent;
            cr.text_transform = pr.text_transform;
            cr.overflow_wrap = pr.overflow_wrap;
            cr.text_shadows = pr.text_shadows;
            cr.text_shadow = pr.text_shadow;
            cr.list_style_type = pr.list_style_type;
            cr.list_style_position = pr.list_style_position;
        }
    }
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
            return;
        }
        style.display = DONG_DISPLAY_BLOCK;
        style.background_color = dom::StyleColor::white();
        style.color = dom::StyleColor::black();
        for (int s = 0; s < 4; ++s) {
            style.padding[s] = dom::CompactLength::px(16.0f);
            style.setBorderWidthPx(s, 2.0f);
            style.setBorderStyle(s, DONG_BORDER_STYLE_SOLID);
        }
        style.border_color = dom::StyleColor::fromRgba(0x22, 0x22, 0x22, 0xFF);
        return;
    }
    if (tag == static_cast<DongAtomId>(B::Details)) {
        style.display = DONG_DISPLAY_BLOCK;
        return;
    }
    if (tag == static_cast<DongAtomId>(B::Summary)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.cursor = DONG_CURSOR_POINTER;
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
        style.rareMut().list_style_type =
            (tag == static_cast<DongAtomId>(B::Ol)) ? DONG_LIST_STYLE_DECIMAL : DONG_LIST_STYLE_DISC;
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
        if (tag == static_cast<DongAtomId>(B::Video)) {
            style.width = dom::CompactLength::px(300.0f);
            style.height = dom::CompactLength::px(150.0f);
            style.background_color = dom::StyleColor::black();
        }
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
    } else if (tag == static_cast<DongAtomId>(B::Input)) {
        std::string_view input_type;
        (void)arena.getAttr(handle, static_cast<DongAtomId>(B::Type), &input_type);
        const bool is_cb = eqCI(trim(input_type), "checkbox");
        const bool is_rad = eqCI(trim(input_type), "radio");
        style.display = DONG_DISPLAY_INLINE_BLOCK;
        if (is_cb || is_rad) {
            style.width = dom::CompactLength::px(16.0f);
            style.height = dom::CompactLength::px(16.0f);
            for (int s = 0; s < 4; ++s) {
                style.setBorderWidthPx(s, 1.5f);
                style.setBorderStyle(s, DONG_BORDER_STYLE_SOLID);
                if (is_rad) style.setBorderRadiusPercent(s, 50.0f);
                else style.setBorderRadiusPx(s, 3.0f);
            }
            style.border_color = dom::StyleColor::fromRgba(0x88, 0x88, 0x88, 0xFF);
            style.background_color = dom::StyleColor::white();
            style.color = dom::StyleColor::fromRgba(0x1E, 0x88, 0xE5, 0xFF);
            style.cursor = DONG_CURSOR_POINTER;
        } else {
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
        }
    } else if (tag == static_cast<DongAtomId>(B::Select)) {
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
        style.cursor = DONG_CURSOR_POINTER;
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
    } else if (tag == static_cast<DongAtomId>(B::Option) ||
               tag == static_cast<DongAtomId>(B::Optgroup)) {
        style.display = DONG_DISPLAY_NONE;
    } else if (tag == static_cast<DongAtomId>(B::Br)) {
        style.display = DONG_DISPLAY_BLOCK;
    }
}

bool readLocalTextFile(std::string_view href,
                       std::string_view resource_root,
                       std::string& out_content,
                       std::string* out_resolved_path = nullptr) {
    out_content.clear();
    if (out_resolved_path) out_resolved_path->clear();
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

    const bool is_abs = (!href.empty() && (href[0] == '/' || href[0] == '\\')) ||
                        (href.size() >= 2u && href[1] == ':');
    std::string resolved;
    if (!is_abs && !resource_root.empty()) {
        resolved.assign(resource_root);
        if (!resolved.empty() && resolved.back() != '/' && resolved.back() != '\\') {
            resolved.push_back('/');
        }
        resolved.append(href);
    } else {
        resolved.assign(href);
    }
    if (out_resolved_path) *out_resolved_path = resolved;
    if (DongPlatform* plat = dong_platform_get()) {
        if (DongFileSystem* fs = dong_platform_get_file_system(plat)) {
            DongFileData fd{};
            if (dong_fs_read_all(fs, resolved.c_str(), &fd) == DONG_FS_OK &&
                fd.data && fd.size > 0 && fd.size <= 32u * 1024u * 1024u) {
                out_content.assign(static_cast<const char*>(fd.data), fd.size);
                dong_fs_free_data(fs, &fd);
                return true;
            }
            if (fd.data) dong_fs_free_data(fs, &fd);
        }
    }
#if !defined(__wasm__)
    FILE* f = std::fopen(resolved.c_str(), "rb");
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const long sz = std::ftell(f);
    if (sz <= 0 || sz > 32 * 1024 * 1024) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    out_content.resize(static_cast<size_t>(sz));
    const size_t n = std::fread(out_content.data(), 1u, static_cast<size_t>(sz), f);
    std::fclose(f);
    out_content.resize(n);
    return n > 0u;
#else
    return false;
#endif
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
        dong_taffy_set_baseline_fn(taffy_, &DongViewV2::taffyBaselineTrampoline);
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
    video_ctrl_.reset();
    anim_ctrl_.reset();
    arena_ = dom::DOMArena{};
    stylesheet_.clear();
    inline_styles_.clear();
    styles_.assign(1, dom::ComputedStyleCore{});
    base_styles_.clear();
    grid_extras_.assign(1, GridStyleExtra{});
    has_style_.assign(1, 0);
    taffy_nodes_.assign(1, DONG_TAFFY_INVALID_NODE);
    cached_layouts_.assign(1, DongTaffyLayout{});
    has_layout_.assign(1, 0);
    abs_boxes_.assign(1, AbsBox{});
    scroll_offsets_.clear();
    anon_row_bindings_.clear();
    table_bindings_.clear();
    measure_contexts_.clear();
    watched_css_paths_.clear();
    focused_node_ = DONG_NODE_HANDLE_INVALID;
    modal_dialog_ = DONG_NODE_HANDLE_INVALID;
    hovered_node_ = DONG_NODE_HANDLE_INVALID;
    active_node_ = DONG_NODE_HANDLE_INVALID;
    open_select_ = DONG_NODE_HANDLE_INVALID;
    select_highlight_idx_ = -1;
    caret_pos_ = 0;
    sel_anchor_ = 0;
    mouse_buttons_ = 0;
    root_font_size_ = 16.0f;
    has_link_stylesheets_ = false;
    loaded_link_stylesheets_ = false;
    video_dom_dirty_ = true;
    had_initial_cascade_ = false;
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
    video_dom_dirty_ = true;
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
                        std::string resolved_css_path;
                        if (readLocalTextFile(href_v, resource_root_, css_content, &resolved_css_path) &&
                            !css_content.empty()) {
                            if (!resolved_css_path.empty()) {
                                watched_css_paths_.push_back(resolved_css_path);
                                if (live_reloader_.isEnabled()) {
                                    live_reloader_.addWatchedAsset(resolved_css_path);
                                }
                            }
                            std::string_view base_dir;
                            if (const size_t slash = href_v.find_last_of("/\\");
                                slash != std::string_view::npos) {
                                base_dir = href_v.substr(0, slash);
                            }
                            stylesheet_.parse(css_content, arena_.atoms(), base_dir);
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
    ++font_faces_epoch_;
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

void DongViewV2::syncPseudoElement(DongNodeHandle host,
                                   uint32_t host_slot,
                                   uint8_t pseudo_kind,
                                   dom::AncestorBloomFilter ancestor_bloom,
                                   const dom::StyleResolveContext& rctx) {
    const DongAtomId pseudo_tag =
        arena_.atoms().intern(pseudo_kind == DONG_PSEUDO_BEFORE ? "::before" : "::after");

    // Locate existing materialized pseudo child if present.
    DongNodeHandle existing = DONG_NODE_HANDLE_INVALID;
    if (pseudo_kind == DONG_PSEUDO_BEFORE) {
        const DongNodeHandle fc = arena_.firstChild(host);
        if (arena_.isAlive(fc) && arena_.nodeKind(fc) == DONG_NODE_PSEUDO_ELEMENT) {
            if (const dom::ElementData* pe = arena_.getElement(fc); pe && pe->tag == pseudo_tag) {
                existing = fc;
            }
        }
    } else {
        const DongNodeHandle lc = arena_.lastChild(host);
        if (arena_.isAlive(lc) && arena_.nodeKind(lc) == DONG_NODE_PSEUDO_ELEMENT) {
            if (const dom::ElementData* pe = arena_.getElement(lc); pe && pe->tag == pseudo_tag) {
                existing = lc;
            }
        }
    }

    auto removeExisting = [&]() {
        if (arena_.isAlive(existing)) {
            clearNodeCaches(existing.index);
            (void)arena_.destroyNode(existing);
        }
    };

    if (host_slot >= has_style_.size() || !has_style_[host_slot] ||
        styles_[host_slot].display == DONG_DISPLAY_NONE) {
        removeExisting();
        return;
    }

    std::vector<dom::MatchedRule> matched;
    stylesheet_.collectMatchingPseudoRules(
        arena_, host, pseudo_kind, ancestor_bloom, matched,
        static_cast<float>(viewport_w_), static_cast<float>(viewport_h_));
    if (matched.empty()) {
        removeExisting();
        return;
    }

    dom::ComputedStyleCore pstyle{};
    inheritFromParent(styles_[host_slot], pstyle);
    pstyle.display = DONG_DISPLAY_INLINE;
    pstyle.flags |= dom::kStyleFlagIsPseudo;

    dom::StyleResolveContext pctx = rctx;
    pctx.parent_font_size = styles_[host_slot].font_size;

    const auto& decls = stylesheet_.declarations();
    const std::string_view sheet_str = stylesheet_.stringArena();
    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (!d.isImportant()) {
                dom::applyDeclaration(d, sheet_str, arena_.atoms(), pstyle, &pctx);
            }
        }
    }
    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (d.isImportant()) {
                dom::applyDeclaration(d, sheet_str, arena_.atoms(), pstyle, &pctx);
            }
        }
    }

    if (pstyle.display == DONG_DISPLAY_NONE || pstyle.hasDefaultRare() ||
        pstyle.rare().content_atom == DONG_ATOM_INVALID) {
        removeExisting();
        return;
    }

    const std::string_view content_raw = arena_.atoms().resolve(pstyle.rare().content_atom);
    bool generates_box = false;
    std::string decoded_utf8;
    if (!dom::decodeCssContentString(content_raw, generates_box, decoded_utf8) || !generates_box) {
        removeExisting();
        return;
    }

    // CSS 2.2 §9.7 blockification: absolute/fixed positioning turns inline into block.
    if ((pstyle.position == DONG_POSITION_ABSOLUTE || pstyle.position == DONG_POSITION_FIXED) &&
        pstyle.display == DONG_DISPLAY_INLINE) {
        pstyle.display = DONG_DISPLAY_BLOCK;
    }

    DongNodeHandle pseudo = existing;
    if (!arena_.isAlive(pseudo)) {
        pseudo = arena_.createPseudoElement(pseudo_tag);
        if (!arena_.isAlive(pseudo)) return;
        if (pseudo_kind == DONG_PSEUDO_BEFORE) {
            const DongNodeHandle fc = arena_.firstChild(host);
            if (arena_.isAlive(fc)) (void)arena_.insertBefore(host, pseudo, fc);
            else (void)arena_.appendChild(host, pseudo);
        } else {
            (void)arena_.appendChild(host, pseudo);
        }
    }

    ensureStyleSlots(pseudo.index);
    styles_[pseudo.index] = std::move(pstyle);
    has_style_[pseudo.index] = 1;
    arena_.setStyleIndex(pseudo, pseudo.index);

    if (!decoded_utf8.empty()) {
        const DongNodeHandle tc = arena_.firstChild(pseudo);
        if (arena_.isAlive(tc) && arena_.nodeKind(tc) == DONG_NODE_TEXT) {
            std::string_view cur_txt;
            if (arena_.getText(tc, &cur_txt) != DONG_RESULT_OK || cur_txt != decoded_utf8) {
                (void)arena_.setText(tc, decoded_utf8);
            }
        } else {
            (void)arena_.clearChildren(pseudo);
            const DongNodeHandle nt = arena_.createText(decoded_utf8);
            if (arena_.isAlive(nt)) (void)arena_.appendChild(pseudo, nt);
        }
    } else if (arena_.isAlive(arena_.firstChild(pseudo))) {
        (void)arena_.clearChildren(pseudo);
    }
}

void DongViewV2::recomputeSubtreeStyles(uint32_t slot,
                                        uint32_t parent_style_slot,
                                        dom::AncestorBloomFilter ancestor_bloom,
                                        const std::unordered_map<std::string, std::string>* inherited_vars) {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return;

    if (hdr->kind == DONG_NODE_DOCUMENT || hdr->kind == DONG_NODE_DOCUMENT_FRAGMENT) {
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            recomputeSubtreeStyles(c, parent_style_slot, ancestor_bloom, inherited_vars);
            c = next;
        }
        return;
    }

    // Pseudo-elements are styled directly by their host element via syncPseudoElement().
    if (hdr->kind != DONG_NODE_ELEMENT) {
        return;
    }

    ensureStyleSlots(slot);
    dom::ComputedStyleCore style{};
    float parent_fs = 16.0f;
    float basis_w = static_cast<float>(viewport_w_);
    float basis_h = static_cast<float>(viewport_h_);
    if (parent_style_slot != 0 && parent_style_slot < has_style_.size() &&
        has_style_[parent_style_slot]) {
        const dom::ComputedStyleCore& ps = styles_[parent_style_slot];
        inheritFromParent(ps, style);
        parent_fs = ps.font_size;
        if (ps.width.isPx() && ps.width.value() > 0.0f) basis_w = ps.width.value();
        if (ps.height.isPx() && ps.height.value() > 0.0f) basis_h = ps.height.value();
    }

    const DongNodeHandle handle = arena_.handleBySlot(slot);
    const dom::ElementData* elem = arena_.elementBySlot(slot);
    if (elem) {
        applyUaDefaults(arena_, handle, *elem, arena_.atoms(), style);
    }

    GridStyleExtra& g = grid_extras_[slot];
    g = GridStyleExtra{};

    std::vector<dom::MatchedRule> matched;
    stylesheet_.collectMatchingRules(
        arena_, handle, ancestor_bloom, matched, nullptr,
        static_cast<float>(viewport_w_), static_cast<float>(viewport_h_));

    dom::PropertyBitset imp_mask{};
    const auto& decls = stylesheet_.declarations();
    const auto& cp_entries = stylesheet_.customPropEntries();
    const std::string_view sheet_str = stylesheet_.stringArena();

    // Collect element-scoped custom properties (--*) with zero-copy fast path when none declared.
    std::unordered_map<std::string, std::string> local_vars;
    const std::unordered_map<std::string, std::string>* eff_vars = inherited_vars;
    bool has_rule_vars = false;
    for (const dom::MatchedRule& mr : matched) {
        if (stylesheet_.rules()[mr.rule_index].custom_prop_count > 0) {
            has_rule_vars = true;
            break;
        }
    }
    std::string_view inline_style_raw;
    const bool has_inline_vars =
        (arena_.getAttr(handle, static_cast<DongAtomId>(dom::BuiltinAtom::Style), &inline_style_raw) == DONG_RESULT_OK &&
         inline_style_raw.find("--") != std::string_view::npos);
    if (has_rule_vars || has_inline_vars) {
        if (inherited_vars && !inherited_vars->empty()) {
            local_vars = *inherited_vars;
        }
        for (const dom::MatchedRule& mr : matched) {
            const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
            for (uint16_t k = 0; k < r.custom_prop_count; ++k) {
                const auto& ce = cp_entries[r.custom_prop_offset + k];
                if (ce.name_offset + ce.name_len <= sheet_str.size() &&
                    ce.val_offset + ce.val_len <= sheet_str.size()) {
                    local_vars[std::string(sheet_str.substr(ce.name_offset, ce.name_len))] =
                        std::string(sheet_str.substr(ce.val_offset, ce.val_len));
                }
            }
        }
        if (has_inline_vars) {
            std::vector<dom::RawDeclaration> raws;
            dom::tokenizeDeclarations(inline_style_raw, raws);
            for (const auto& rd : raws) {
                if (rd.name.size() > 2 && rd.name[0] == '-' && rd.name[1] == '-') {
                    local_vars[std::string(rd.name)] = std::string(rd.value);
                }
            }
        }
        eff_vars = &local_vars;
    }

    dom::StyleResolveContext rctx{};
    rctx.parent_font_size = parent_fs;
    rctx.root_font_size = root_font_size_;
    rctx.viewport_w = static_cast<float>(viewport_w_);
    rctx.viewport_h = static_cast<float>(viewport_h_);
    rctx.percent_basis_w = basis_w;
    rctx.percent_basis_h = basis_h;
    rctx.custom_props = (eff_vars && !eff_vars->empty()) ? eff_vars : nullptr;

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

    // CSS 2.2 §9.7 blockification: position: absolute / fixed upgrades inline to block.
    if ((style.position == DONG_POSITION_ABSOLUTE || style.position == DONG_POSITION_FIXED) &&
        style.display == DONG_DISPLAY_INLINE) {
        style.display = DONG_DISPLAY_BLOCK;
    }

    if (elem && elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) &&
        style.font_size > 0.0f) {
        root_font_size_ = style.font_size;
    }

    styles_[slot] = std::move(style);
    has_style_[slot] = 1;
    // Bind style slot directly into DOMArena so PainterV2 can read stylesData() with zero copies!
    arena_.setStyleIndex(handle, slot);

    // Materialize/update ::before and ::after pseudo-elements for this element.
    syncPseudoElement(handle, slot, DONG_PSEUDO_BEFORE, ancestor_bloom, rctx);
    syncPseudoElement(handle, slot, DONG_PSEUDO_AFTER, ancestor_bloom, rctx);

    dom::AncestorBloomFilter child_bloom = ancestor_bloom;
    child_bloom.addElement(arena_, handle);

    // Re-fetch header since pseudo-element materialization may have grown arena_.nodes_.
    const dom::NodeHeader* cur_hdr = arena_.headerBySlot(slot);
    if (!cur_hdr) return;

    // Closed <details>: only the first <summary> child remains visible; all other children are hidden.
    const bool is_closed_details =
        (elem && elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Details) &&
         (elem->state_flags & dom::kElemStateOpen) == 0u);
    uint32_t first_summary_slot = 0u;
    if (is_closed_details) {
        for (uint32_t c = cur_hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const dom::ElementData* ce = arena_.elementBySlot(c);
            if (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Summary)) {
                first_summary_slot = c;
                break;
            }
            c = ch ? ch->next_sibling : 0;
        }
    }

    for (uint32_t c = cur_hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        const uint32_t next = ch ? ch->next_sibling : 0;
        if (is_closed_details && c != first_summary_slot) {
            if (ch && ch->kind == DONG_NODE_ELEMENT) {
                ensureStyleSlots(c);
                styles_[c] = dom::ComputedStyleCore{};
                styles_[c].display = DONG_DISPLAY_NONE;
                has_style_[c] = 1;
                arena_.setStyleIndex(arena_.handleBySlot(c), c);
            }
        } else {
            recomputeSubtreeStyles(c, slot, child_bloom, eff_vars);
        }
        c = next;
    }
}

DongResult DongViewV2::recomputeStyles() {
    refreshRootHandle();
    std::vector<dom::ComputedStyleCore> prev_styles;
    if (had_initial_cascade_) {
        prev_styles = styles_;
    }
    root_font_size_ = 16.0f;
    dom::AncestorBloomFilter empty_bloom;
    const auto* root_vars = stylesheet_.customProps().empty() ? nullptr : &stylesheet_.customProps();
    recomputeSubtreeStyles(document_.index, 0u, empty_bloom, root_vars);

    base_styles_ = styles_;
    dom::StyleResolveContext rctx{};
    rctx.parent_font_size = 16.0f;
    rctx.root_font_size = root_font_size_;
    rctx.viewport_w = static_cast<float>(viewport_w_);
    rctx.viewport_h = static_cast<float>(viewport_h_);
    rctx.percent_basis_w = rctx.viewport_w;
    rctx.percent_basis_h = rctx.viewport_h;
    rctx.custom_props = root_vars;
    anim_ctrl_.syncAfterCascade(arena_, prev_styles, styles_, stylesheet_, arena_.atoms(),
                                rctx, &DongViewV2::animEventTrampoline, this);
    had_initial_cascade_ = true;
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

float DongViewV2::taffyBaselineTrampoline(void* node_context,
                                          float measured_w,
                                          float measured_h) {
    if (!node_context) return -1.0f;
    const auto* ctx = static_cast<const TaffyMeasureCtx*>(node_context);
    if (!ctx->view || !ctx->view->baseline_cb_) return -1.0f;
    return ctx->view->baseline_cb_(
        ctx->view->baseline_user_data_, ctx->view->public_handle_, ctx->node, measured_w, measured_h);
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
    // Reserve clean inline gutter for <summary> disclosure triangle (▸ / ▾).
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
        // Resolve named grid-area against enclosing grid container's grid-template-areas.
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

DongTaffyNode DongViewV2::syncTableSubtree(uint32_t slot,
                                           DongTaffyStyle& ts,
                                           std::vector<DongTaffyNode>* splice_into) {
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
    TableLayoutBinding binding{};
    binding.table_slot = slot;

    auto collectCellsFromRow = [&](uint32_t row_slot, uint32_t group_slot, std::vector<RowCollect>& dst) {
        if (row_slot < has_style_.size() && has_style_[row_slot] &&
            styles_[row_slot].display == DONG_DISPLAY_NONE) {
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
                }
            }
            c = next;
        }
        if (!rc.cells.empty()) {
            dst.push_back(std::move(rc));
        }
    };

    auto collectRowsFromGroup = [&](uint32_t group_slot, std::vector<RowCollect>& dst) {
        if (group_slot < has_style_.size() && has_style_[group_slot] &&
            styles_[group_slot].display == DONG_DISPLAY_NONE) {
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
        if (!grp.child_slots.empty()) {
            binding.groups.push_back(std::move(grp));
        }
    };

    for (uint32_t c = hdr->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        const uint32_t next = ch ? ch->next_sibling : 0;
        if (ch && ch->kind == DONG_NODE_ELEMENT && c < has_style_.size() && has_style_[c]) {
            const uint8_t d = styles_[c].display;
            if (d == DONG_DISPLAY_TABLE_HEADER_GROUP) {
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

    if (all_rows.empty()) {
        const DongTaffyNode empty_tn = dong_taffy_new_leaf(taffy_, &ts);
        taffy_nodes_[slot] = empty_tn;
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
    uint16_t num_cols = 0;
    uint16_t num_rows = static_cast<uint16_t>(all_rows.size());
    occupied.resize(num_rows);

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
                (void)parseIntLocal(attr_v, &cs);
            }
            if (arena_.getAttr(ch, static_cast<DongAtomId>(dom::BuiltinAtom::Rowspan), &attr_v) == DONG_RESULT_OK) {
                (void)parseIntLocal(attr_v, &rs);
            }
            const uint16_t colspan = static_cast<uint16_t>(std::clamp(cs, 1, 64));
            const uint16_t rowspan = static_cast<uint16_t>(std::clamp(rs, 1, 64));

            const uint16_t end_row = static_cast<uint16_t>(r + rowspan);
            const uint16_t end_col = static_cast<uint16_t>(col + colspan);
            if (end_row > occupied.size()) occupied.resize(end_row);
            for (uint16_t rr = r; rr < end_row; ++rr) {
                if (occupied[rr].size() < end_col) occupied[rr].resize(end_col, 0u);
                for (uint16_t cc = col; cc < end_col; ++cc) occupied[rr][cc] = 1u;
            }
            num_cols = std::max(num_cols, end_col);
            num_rows = std::max(num_rows, end_row);
            placed.push_back(PlacedCell{cell_slot, r, col, rowspan, colspan});
            col = end_col;
        }
    }

    if (num_cols == 0u || placed.empty()) {
        const DongTaffyNode empty_tn = dong_taffy_new_leaf(taffy_, &ts);
        taffy_nodes_[slot] = empty_tn;
        if (splice_into && empty_tn != DONG_TAFFY_INVALID_NODE) splice_into->push_back(empty_tn);
        return empty_tn;
    }

    const dom::ComputedStyleCore& tbl_st = styles_[slot];
    const uint8_t bcollapse = tbl_st.hasDefaultRare() ? DONG_BORDER_COLLAPSE_SEPARATE : tbl_st.rare().border_collapse;
    const uint8_t tlayout = tbl_st.hasDefaultRare() ? DONG_TABLE_LAYOUT_AUTO : tbl_st.rare().table_layout;
    const float bsx = tbl_st.hasDefaultRare() ? 2.0f : tbl_st.rare().border_spacing_x;
    const float bsy = tbl_st.hasDefaultRare() ? 2.0f : tbl_st.rare().border_spacing_y;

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

    // Gather explicit single-column widths declared on cells.
    std::vector<dom::CompactLength> col_explicit_w(num_cols, dom::CompactLength::autoLen());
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
    std::vector<DongTaffyGridTemplateComponent> row_comps(
        num_rows, dong_taffy_grid_single(dong_taffy_track_auto()));

    ts.grid_template_columns = col_comps.data();
    ts.grid_template_columns_len = col_comps.size();
    ts.grid_template_rows = row_comps.data();
    ts.grid_template_rows_len = row_comps.size();

    std::vector<DongTaffyNode> cell_nodes;
    cell_nodes.reserve(placed.size());
    for (const auto& pc : placed) {
        const DongTaffyNode ctn = syncTaffySubtree(pc.slot, nullptr, false);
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
        cts.grid_row.start = dong_taffy_placement_line(static_cast<int16_t>(pc.row + 1));
        cts.grid_row.end = dong_taffy_placement_span(pc.rowspan);
        (void)dong_taffy_set_style(taffy_, ctn, &cts);
        cell_nodes.push_back(ctn);
    }

    const DongTaffyNode tn = dong_taffy_new_with_children(taffy_, &ts, cell_nodes.data(), cell_nodes.size());
    taffy_nodes_[slot] = tn;
    table_bindings_.push_back(std::move(binding));
    if (splice_into && tn != DONG_TAFFY_INVALID_NODE) splice_into->push_back(tn);
    return tn;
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
                    // CSS Text §4.1.1: preserve single collapsible inter-inline space between inline siblings
                    // (except inside flex/grid containers where anonymous whitespace is ignored).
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
                        taffy_nodes_[slot] = DONG_TAFFY_INVALID_NODE;
                        return DONG_TAFFY_INVALID_NODE;
                    }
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

    // Native CSS 2D table layout via Taffy Grid (thead/tbody/tfoot, colspan, rowspan, table-layout, border-spacing).
    if (slot < has_style_.size() && has_style_[slot] &&
        (styles_[slot].display == DONG_DISPLAY_TABLE || styles_[slot].display == DONG_DISPLAY_INLINE_TABLE)) {
        return syncTableSubtree(slot, ts, splice_into);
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

    const dom::ElementData* self_elem = arena_.elementBySlot(slot);
    const bool is_leaf_control =
        self_elem && (self_elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea) ||
                      self_elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Select) ||
                      self_elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video));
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
    if (is_leaf_control) {
        // Replaced controls (<textarea>, <select>, <video>) render via dedicated painter paths.
    } else if (is_closed_details) {
        if (closed_details_summary != 0u) {
            (void)syncTaffySubtree(closed_details_summary, &child_nodes, child_parent_is_flex);
        }
    } else if (!is_block_container) {
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            // Inside flex-wrap / inline containers, <br> forces a full-width wrap break.
            const dom::ElementData* ce = arena_.elementBySlot(c);
            if (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Br)) {
                DongTaffyStyle br_st{};
                dong_taffy_style_init(&br_st);
                br_st.display = DONG_TAFFY_DISPLAY_BLOCK;
                br_st.size.width = dong_taffy_percent(1.0f);
                br_st.size.height = dong_taffy_px(0.0f);
                const DongTaffyNode br_tn = dong_taffy_new_leaf(taffy_, &br_st);
                taffy_nodes_[c] = br_tn;
                if (br_tn != DONG_TAFFY_INVALID_NODE) child_nodes.push_back(br_tn);
            } else {
                (void)syncTaffySubtree(c, &child_nodes, child_parent_is_flex);
            }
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
                                                      : DONG_TAFFY_ALIGN_ITEMS_BASELINE;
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
            const dom::ElementData* ce = arena_.elementBySlot(c);
            if (ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Br)) {
                const bool had_run = !inline_run.empty();
                flushInlineRun();
                if (!had_run) {
                    // Consecutive <br><br>: reserve one line-height blank row.
                    const float br_h = (slot < has_style_.size() && has_style_[slot])
                                           ? (styles_[slot].font_size * 1.2f)
                                           : 19.2f;
                    DongTaffyStyle br_st{};
                    dong_taffy_style_init(&br_st);
                    br_st.display = DONG_TAFFY_DISPLAY_BLOCK;
                    br_st.size.height = dong_taffy_px(br_h);
                    const DongTaffyNode br_tn = dong_taffy_new_leaf(taffy_, &br_st);
                    taffy_nodes_[c] = br_tn;
                    if (br_tn != DONG_TAFFY_INVALID_NODE) child_nodes.push_back(br_tn);
                }
                c = next;
                continue;
            }
            bool child_is_inline = false;
            bool child_is_ib = false;
            if (ch) {
                if (ch->kind == DONG_NODE_TEXT) {
                    child_is_inline = true;
                } else if ((ch->kind == DONG_NODE_ELEMENT || ch->kind == DONG_NODE_PSEUDO_ELEMENT) &&
                           c < has_style_.size() && has_style_[c]) {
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

    // Clamp & apply persisted scroll offsets for scroll containers (and root viewport) now that children are positioned.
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
    if (styles_dirty_) recomputeStyles();
    refreshRootHandle();

    dong_taffy_clear(taffy_);
    measure_contexts_.clear();
    anon_row_bindings_.clear();
    table_bindings_.clear();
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

    // CSS Box Sizing L4 + Flexbox §9.4: Taffy 0.17 evaluates flex item hypothetical cross size in
    // ContentSize mode (ignoring style.aspect_ratio on flex-grown items whose main size was auto).
    // Resolve transferred cross-axis size from each flexed item's definite main size and re-layout once if needed.
    bool resolved_flex_ar = false;
    for (uint32_t slot = 1; slot < taffy_nodes_.size(); ++slot) {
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
                    resolved_flex_ar = true;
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
                    resolved_flex_ar = true;
                }
            }
        }
    }
    if (resolved_flex_ar) {
        const DongTaffyResult r2 = dong_taffy_compute_layout(
            taffy_, root_tn, static_cast<float>(viewport_w_), static_cast<float>(viewport_h_));
        if (r2 != DONG_TAFFY_OK) return DONG_RESULT_ERR_INTERNAL;
    }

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

    // Synthesize union bounding AbsBoxes for <tr>, <thead>, <tbody>, <tfoot> from their grid cells.
    auto synthesizeUnionBox = [&](uint32_t target_slot, const std::vector<uint32_t>& members) {
        if (target_slot == 0u || target_slot >= abs_boxes_.size()) return;
        float min_x = 1e30f, min_y = 1e30f, max_x = -1e30f, max_y = -1e30f;
        bool any = false;
        for (uint32_t m : members) {
            if (m < abs_boxes_.size() && abs_boxes_[m].valid) {
                const AbsBox& b = abs_boxes_[m];
                min_x = std::min(min_x, b.x);
                min_y = std::min(min_y, b.y);
                max_x = std::max(max_x, b.x + b.w);
                max_y = std::max(max_y, b.y + b.h);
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
            abs_boxes_[target_slot] = ub;
        }
    };
    for (const auto& tb : table_bindings_) {
        for (const auto& row : tb.rows) synthesizeUnionBox(row.slot, row.child_slots);
        for (const auto& grp : tb.groups) synthesizeUnionBox(grp.slot, grp.child_slots);
    }

    // Center active modal <dialog> inside the viewport unless explicitly positioned via insets.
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

void DongViewV2::setMeasureCallback(DongMeasureTextCallback cb, void* user_data) {
    measure_cb_ = cb;
    measure_user_data_ = user_data;
    layout_dirty_ = true;
}

void DongViewV2::setBaselineCallback(BaselineCallback cb, void* user_data) {
    baseline_cb_ = cb;
    baseline_user_data_ = user_data;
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
    if (arena_.isAlive(open_select_) && isBlockedByModal(open_select_)) {
        closeSelectPopup();
    }
    if (arena_.isAlive(focused_node_) && isBlockedByModal(focused_node_)) {
        (void)setFocus(dialog_node);
    }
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
        const dom::ElementData* e = arena_.getElement(node);
        if (!e) return DONG_RESULT_ERR_TYPE_MISMATCH;
        if ((e->state_flags & dom::kElemStateDisabled) != 0u) return DONG_RESULT_ERR_READ_ONLY;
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
    if (!arena_.isAlive(open_select_) ||
        open_select_.index != node.index || open_select_.generation != node.generation) {
        closeSelectPopup();
    }
    caret_pos_ = 0;
    sel_anchor_ = 0;
    if (arena_.isAlive(node)) {
        arena_.setStateFlag(node, dom::kElemStateFocus, true);
        if (const dom::ElementData* fe = arena_.getElement(node)) {
            if (fe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input) ||
                fe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea)) {
                std::string_view vv;
                if (arena_.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Value), &vv) == DONG_RESULT_OK) {
                    caret_pos_ = vv.size();
                } else if (fe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea)) {
                    caret_pos_ = collectTextContent(node).size();
                }
                sel_anchor_ = caret_pos_;
            }
        }
        DongUiEvent focus{};
        focus.kind = DONG_EVT_FOCUS;
        focus.target = node;
        focus.related_target = prev;
        dispatchEvent(focus, nullptr);
    }
    styles_dirty_ = true;
    return DONG_RESULT_OK;
}

uint32_t DongViewV2::modalBackdropRgba8() const {
    constexpr uint32_t kDefaultBackdrop = DONG_RGBA8(0, 0, 0, 128);
    if (!arena_.isAlive(modal_dialog_)) return kDefaultBackdrop;
    dom::AncestorBloomFilter bloom{};
    for (DongNodeHandle anc = arena_.parent(modal_dialog_); arena_.isAlive(anc); anc = arena_.parent(anc)) {
        if (arena_.nodeKind(anc) == DONG_NODE_ELEMENT) bloom.addElement(arena_, anc);
    }
    std::vector<dom::MatchedRule> matched;
    stylesheet_.collectMatchingPseudoRules(
        arena_, modal_dialog_, DONG_PSEUDO_BACKDROP, bloom, matched,
        static_cast<float>(viewport_w_), static_cast<float>(viewport_h_));
    if (matched.empty()) return kDefaultBackdrop;

    dom::ComputedStyleCore bstyle{};
    bstyle.background_color = dom::StyleColor{kDefaultBackdrop};
    dom::StyleResolveContext rctx{};
    rctx.parent_font_size = 16.0f;
    rctx.root_font_size = root_font_size_;
    rctx.viewport_w = static_cast<float>(viewport_w_);
    rctx.viewport_h = static_cast<float>(viewport_h_);
    const auto& decls = stylesheet_.declarations();
    const std::string_view sheet_str = stylesheet_.stringArena();
    auto& mut_atoms = const_cast<dom::AtomTable&>(arena_.atoms());
    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (!d.isImportant()) dom::applyDeclaration(d, sheet_str, mut_atoms, bstyle, &rctx);
        }
    }
    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (d.isImportant()) dom::applyDeclaration(d, sheet_str, mut_atoms, bstyle, &rctx);
        }
    }
    return bstyle.background_color.rgba8;
}

void DongViewV2::collectSelectOptions(DongNodeHandle select_node,
                                      std::vector<SelectOptionItem>& out) const {
    out.clear();
    if (!arena_.isAlive(select_node)) return;
    const DongAtomId opt_tag = static_cast<DongAtomId>(dom::BuiltinAtom::Option);
    const DongAtomId grp_tag = static_cast<DongAtomId>(dom::BuiltinAtom::Optgroup);
    const DongAtomId val_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Value);
    const DongAtomId dis_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Disabled);

    auto visit = [&](auto& self_fn, DongNodeHandle parent, bool grp_disabled) -> void {
        for (DongNodeHandle c = arena_.firstChild(parent); arena_.isAlive(c); c = arena_.nextSibling(c)) {
            const dom::ElementData* ce = arena_.getElement(c);
            if (!ce) continue;
            if (ce->tag == grp_tag) {
                std::string_view dv;
                const bool gdis = grp_disabled ||
                                  (arena_.getAttr(c, dis_attr, &dv) == DONG_RESULT_OK);
                self_fn(self_fn, c, gdis);
            } else if (ce->tag == opt_tag) {
                SelectOptionItem item{};
                item.node = c;
                item.label = collectTextContent(c);
                std::string_view vv;
                if (arena_.getAttr(c, val_attr, &vv) == DONG_RESULT_OK) {
                    item.value.assign(vv);
                } else {
                    item.value = item.label;
                }
                std::string_view dv;
                item.disabled = grp_disabled || (arena_.getAttr(c, dis_attr, &dv) == DONG_RESULT_OK);
                out.push_back(std::move(item));
            }
        }
    };
    visit(visit, select_node, false);
}

int32_t DongViewV2::selectSelectedIndex(DongNodeHandle select_node) const {
    std::vector<SelectOptionItem> opts;
    collectSelectOptions(select_node, opts);
    if (opts.empty()) return -1;
    const DongAtomId sel_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Selected);
    for (size_t i = 0; i < opts.size(); ++i) {
        std::string_view sv;
        if (arena_.getAttr(opts[i].node, sel_attr, &sv) == DONG_RESULT_OK) {
            return static_cast<int32_t>(i);
        }
    }
    for (size_t i = 0; i < opts.size(); ++i) {
        if (!opts[i].disabled) return static_cast<int32_t>(i);
    }
    return 0;
}

bool DongViewV2::selectPopupRect(DongNodeHandle select_node, SelectPopupRect& out) const noexcept {
    if (!arena_.isAlive(select_node)) return false;
    const AbsBox* sb = absBoxFor(select_node);
    if (!sb) return false;
    std::vector<SelectOptionItem> opts;
    collectSelectOptions(select_node, opts);
    if (opts.empty()) return false;

    const float item_h = 26.0f;
    const size_t vis_count = std::min<size_t>(opts.size(), 10u);
    const float pop_w = std::max(sb->w, 120.0f);
    const float pop_h = static_cast<float>(vis_count) * item_h + 8.0f;
    float root_sx = 0.0f, root_sy = 0.0f;
    if (const AbsBox* rb = absBoxBySlot(root_.index)) {
        root_sx = rb->scroll_x;
        root_sy = rb->scroll_y;
    }
    float px = sb->x - root_sx;
    float py = (sb->y - root_sy) + sb->h + 2.0f;
    if (py + pop_h > static_cast<float>(viewport_h_) && (sb->y - root_sy) >= pop_h + 2.0f) {
        py = (sb->y - root_sy) - pop_h - 2.0f;
    }
    px = std::clamp(px, 2.0f, std::max(2.0f, static_cast<float>(viewport_w_) - pop_w - 2.0f));
    out = SelectPopupRect{px, py, pop_w, pop_h, item_h};
    return true;
}

void DongViewV2::closeSelectPopup() noexcept {
    if (open_select_.generation != 0u) {
        open_select_ = DONG_NODE_HANDLE_INVALID;
        select_highlight_idx_ = -1;
        dirty_ = true;
    }
}

bool DongViewV2::commitSelectOption(DongNodeHandle select_node, int32_t index) {
    if (!arena_.isAlive(select_node)) return false;
    std::vector<SelectOptionItem> opts;
    collectSelectOptions(select_node, opts);
    if (index < 0 || static_cast<size_t>(index) >= opts.size()) return false;
    if (opts[static_cast<size_t>(index)].disabled) return false;

    const int32_t prev_idx = selectSelectedIndex(select_node);
    const DongAtomId sel_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Selected);
    for (size_t i = 0; i < opts.size(); ++i) {
        if (static_cast<int32_t>(i) == index) {
            (void)arena_.setAttr(opts[i].node, sel_attr, "");
        } else {
            (void)arena_.removeAttr(opts[i].node, sel_attr);
        }
    }
    (void)arena_.setAttr(select_node, static_cast<DongAtomId>(dom::BuiltinAtom::Value),
                         opts[static_cast<size_t>(index)].value);
    dirty_ = true;
    if (prev_idx != index) {
        DongUiEvent ie{};
        ie.kind = DONG_EVT_INPUT;
        ie.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        ie.target = select_node;
        (void)dispatchEvent(ie, nullptr);

        DongUiEvent ce{};
        ce.kind = DONG_EVT_CHANGE;
        ce.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        ce.target = select_node;
        (void)dispatchEvent(ce, nullptr);
    }
    return true;
}

bool DongViewV2::focusedTextSelection(DongNodeHandle node,
                                      size_t& out_caret,
                                      size_t& out_anchor) const noexcept {
    if (!arena_.isAlive(focused_node_) ||
        focused_node_.index != node.index || focused_node_.generation != node.generation) {
        return false;
    }
    out_caret = caret_pos_;
    out_anchor = sel_anchor_;
    return true;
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
    dirty_ = true;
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
    dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sceneSetBool(DongSceneNodeHandle node,
                                    DongScenePropId prop_id,
                                    DongBool value) {
    if (!isSceneHandleValid(node)) return DONG_RESULT_ERR_STALE_HANDLE;
    if (prop_id != DONG_SCENE_PROP_VISIBLE) return DONG_RESULT_ERR_INVALID_PROPERTY;
    if (value != 0 && value != 1) return DONG_RESULT_ERR_INVALID_ARG;
    scene_nodes_[node.index].visible = value;
    dirty_ = true;
    return DONG_RESULT_OK;
}

const SceneNodeV2* DongViewV2::sceneGetNode(DongSceneNodeHandle node) const noexcept {
    if (!isSceneHandleValid(node)) return nullptr;
    return &scene_nodes_[node.index];
}

// ============================================================================
// DirectDraw quad & text streaming
// ============================================================================

void DongViewV2::directDrawClear() {
    direct_quads_.clear();
    direct_batches_.clear();
    direct_texts_.clear();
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

void DongViewV2::directDrawText(float x,
                                float y,
                                float font_size,
                                DongColorRgba8 rgba8,
                                std::string_view text) {
    if (text.empty()) return;
    DirectDrawTextV2 item{};
    item.x = x;
    item.y = y;
    item.font_size = font_size > 0.0f ? font_size : 16.0f;
    item.color_rgba8 = rgba8;
    item.text.assign(text.data(), text.size());
    direct_texts_.push_back(std::move(item));
    dirty_ = true;
}

DongResult DongViewV2::setInlineStylePropertyByName(DongNodeHandle node,
                                                    std::string_view prop_name,
                                                    std::string_view value) {
    const DongResult vr = arena_.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    dom::ElementData* e = arena_.getElement(node);
    if (!e) return DONG_RESULT_ERR_TYPE_MISMATCH;

    // Normalize camelCase JS style names (e.g. backgroundColor -> background-color)
    std::string kebab;
    kebab.reserve(prop_name.size() + 4u);
    for (char c : prop_name) {
        if (c >= 'A' && c <= 'Z') {
            kebab.push_back('-');
            kebab.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            kebab.push_back(c);
        }
    }
    if (value.empty()) {
        // Resolve prop_id(s) via compileDeclarations with a dummy value and unset them.
        std::string probe = kebab + ": initial;";
        std::vector<dom::CSSDeclaration> probed;
        std::string probe_arena;
        dom::compileDeclarations(probe, arena_.atoms(), probe_arena, probed);
        for (const auto& d : probed) {
            (void)unsetInlineStyle(node, d.prop_id);
        }
        return DONG_RESULT_OK;
    }

    std::string block;
    block.reserve(kebab.size() + value.size() + 3u);
    block.append(kebab);
    block.push_back(':');
    block.append(value.data(), value.size());
    block.push_back(';');

    std::vector<dom::CSSDeclaration> compiled;
    std::string tmp_arena;
    dom::compileDeclarations(block, arena_.atoms(), tmp_arena, compiled);
    if (compiled.empty()) return DONG_RESULT_ERR_INVALID_ARG;
    for (const auto& d : compiled) {
        std::string_view raw_v;
        if (d.value_kind == dom::DeclValueKind::RawString &&
            d.raw_offset + d.v.raw_len <= tmp_arena.size()) {
            raw_v = std::string_view(tmp_arena.data() + d.raw_offset, d.v.raw_len);
        }
        (void)setInlineStyleDecl(node, d.prop_id, d, raw_v);
    }
    return DONG_RESULT_OK;
}

void DongViewV2::syncElementAttrSideEffects(DongNodeHandle node,
                                            DongAtomId name_atom,
                                            std::string_view value,
                                            bool removed) {
    dom::ElementData* e = arena_.getElement(node);
    if (!e) return;
    const auto builtin = static_cast<dom::BuiltinAtom>(name_atom);
    if (builtin == dom::BuiltinAtom::Class) {
        std::vector<DongAtomId> cls_atoms;
        if (!removed) {
            size_t pos = 0;
            while (pos < value.size()) {
                while (pos < value.size() &&
                       (value[pos] == ' ' || value[pos] == '\t' ||
                        value[pos] == '\n' || value[pos] == '\r')) {
                    ++pos;
                }
                const size_t start = pos;
                while (pos < value.size() &&
                       value[pos] != ' ' && value[pos] != '\t' &&
                       value[pos] != '\n' && value[pos] != '\r') {
                    ++pos;
                }
                if (pos > start) {
                    cls_atoms.push_back(arena_.atoms().intern(value.substr(start, pos - start)));
                }
            }
        }
        (void)arena_.setClasses(node, cls_atoms);
    } else if (builtin == dom::BuiltinAtom::Style) {
        if (removed || value.empty()) {
            e->inline_style_offset = 0u;
        } else {
            e->inline_style_offset = inline_styles_.addDeclarations(value, arena_.atoms());
        }
    } else if (builtin == dom::BuiltinAtom::Disabled) {
        (void)arena_.setStateFlag(node, dom::kElemStateDisabled, !removed);
    } else if (builtin == dom::BuiltinAtom::Checked) {
        (void)arena_.setStateFlag(node, dom::kElemStateChecked, !removed);
    } else if (builtin == dom::BuiltinAtom::Readonly) {
        (void)arena_.setStateFlag(node, dom::kElemStateReadonly, !removed);
    } else if (builtin == dom::BuiltinAtom::Open) {
        (void)arena_.setStateFlag(node, dom::kElemStateOpen, !removed);
    }
    if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video) ||
        e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Source)) {
        video_dom_dirty_ = true;
    }
}

namespace {

bool matchesAnySelector(const dom::DOMArena& arena,
                        DongNodeHandle node,
                        const std::vector<dom::CompiledSelector>& sels,
                        dom::AncestorBloomFilter bloom) noexcept {
    for (const auto& sel : sels) {
        if (dom::matchesSelector(arena, node, sel, bloom)) return true;
    }
    return false;
}

void querySelectorWalk(const dom::DOMArena& arena,
                       DongNodeHandle node,
                       const std::vector<dom::CompiledSelector>& sels,
                       dom::AncestorBloomFilter bloom,
                       bool first_only,
                       std::vector<DongNodeHandle>& out) {
    DongNodeHandle child = arena.firstChild(node);
    while (child.generation != 0u) {
        if (arena.nodeKind(child) == DONG_NODE_ELEMENT) {
            if (matchesAnySelector(arena, child, sels, bloom)) {
                out.push_back(child);
                if (first_only) return;
            }
            dom::AncestorBloomFilter child_bloom = bloom;
            child_bloom.addElement(arena, child);
            querySelectorWalk(arena, child, sels, child_bloom, first_only, out);
            if (first_only && !out.empty()) return;
        }
        child = arena.nextSibling(child);
    }
}

dom::AncestorBloomFilter buildAncestorBloom(const dom::DOMArena& arena, DongNodeHandle node) noexcept {
    dom::AncestorBloomFilter bloom{};
    DongNodeHandle cur = arena.parent(node);
    while (cur.generation != 0u) {
        if (arena.nodeKind(cur) == DONG_NODE_ELEMENT) {
            bloom.addElement(arena, cur);
        }
        cur = arena.parent(cur);
    }
    return bloom;
}

void collectTextRec(const dom::DOMArena& arena, DongNodeHandle node, std::string& out) {
    const DongNodeKind k = arena.nodeKind(node);
    if (k == DONG_NODE_TEXT) {
        std::string_view sv;
        if (arena.getText(node, &sv) == DONG_RESULT_OK) {
            out.append(sv.data(), sv.size());
        }
        return;
    }
    DongNodeHandle c = arena.firstChild(node);
    while (c.generation != 0u) {
        collectTextRec(arena, c, out);
        c = arena.nextSibling(c);
    }
}

} // namespace

DongNodeHandle DongViewV2::querySelector(DongNodeHandle root, std::string_view selector_css) {
    if (selector_css.empty()) return DONG_NODE_HANDLE_INVALID;
    DongNodeHandle scope = arena_.isAlive(root) ? root : document_;
    if (!arena_.isAlive(scope)) return DONG_NODE_HANDLE_INVALID;
    std::vector<dom::CompiledSelector> sels;
    if (!dom::parseSelectorList(selector_css, arena_.atoms(), sels) || sels.empty()) {
        return DONG_NODE_HANDLE_INVALID;
    }
    dom::AncestorBloomFilter bloom = buildAncestorBloom(arena_, scope);
    if (arena_.nodeKind(scope) == DONG_NODE_ELEMENT) {
        bloom.addElement(arena_, scope);
    }
    std::vector<DongNodeHandle> matches;
    querySelectorWalk(arena_, scope, sels, bloom, true, matches);
    return matches.empty() ? DONG_NODE_HANDLE_INVALID : matches[0];
}

void DongViewV2::querySelectorAll(DongNodeHandle root,
                                  std::string_view selector_css,
                                  std::vector<DongNodeHandle>& out) {
    out.clear();
    if (selector_css.empty()) return;
    DongNodeHandle scope = arena_.isAlive(root) ? root : document_;
    if (!arena_.isAlive(scope)) return;
    std::vector<dom::CompiledSelector> sels;
    if (!dom::parseSelectorList(selector_css, arena_.atoms(), sels) || sels.empty()) return;
    dom::AncestorBloomFilter bloom = buildAncestorBloom(arena_, scope);
    if (arena_.nodeKind(scope) == DONG_NODE_ELEMENT) {
        bloom.addElement(arena_, scope);
    }
    querySelectorWalk(arena_, scope, sels, bloom, false, out);
}

bool DongViewV2::matchesSelectorCss(DongNodeHandle node, std::string_view selector_css) {
    if (selector_css.empty() || arena_.nodeKind(node) != DONG_NODE_ELEMENT) return false;
    std::vector<dom::CompiledSelector> sels;
    if (!dom::parseSelectorList(selector_css, arena_.atoms(), sels) || sels.empty()) return false;
    const dom::AncestorBloomFilter bloom = buildAncestorBloom(arena_, node);
    return matchesAnySelector(arena_, node, sels, bloom);
}

DongResult DongViewV2::setInnerHtml(DongNodeHandle node, std::string_view html_utf8) {
    const DongResult vr = arena_.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    (void)arena_.clearChildren(node);
    if (html_utf8.empty()) {
        markStylesDirty();
        return DONG_RESULT_OK;
    }
    std::string_view ctx_tag = "div";
    if (const dom::ElementData* e = arena_.getElement(node)) {
        const std::string_view tn = arena_.atoms().resolve(e->tag);
        if (!tn.empty()) ctx_tag = tn;
    }
    DongNodeHandle frag = DONG_NODE_HANDLE_INVALID;
    (void)dom::parseHtmlFragmentIntoArena(html_utf8, ctx_tag, arena_, &stylesheet_, &inline_styles_, &frag);
    if (arena_.isAlive(frag)) {
        while (true) {
            DongNodeHandle c = arena_.firstChild(frag);
            if (c.generation == 0u) break;
            (void)arena_.remove(c);
            (void)arena_.appendChild(node, c);
        }
        (void)arena_.destroyNode(frag);
    }
    markStylesDirty();
    video_dom_dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::cloneNode(DongNodeHandle node, bool deep, DongNodeHandle* out_clone) {
    if (!out_clone) return DONG_RESULT_ERR_INVALID_ARG;
    *out_clone = DONG_NODE_HANDLE_INVALID;
    const DongResult vr = arena_.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    const DongNodeKind kind = arena_.nodeKind(node);
    DongNodeHandle copy = DONG_NODE_HANDLE_INVALID;
    if (kind == DONG_NODE_TEXT) {
        std::string_view sv;
        (void)arena_.getText(node, &sv);
        copy = arena_.createText(sv);
    } else if (kind == DONG_NODE_COMMENT) {
        std::string_view sv;
        (void)arena_.getText(node, &sv);
        copy = arena_.createComment(sv);
    } else if (kind == DONG_NODE_ELEMENT) {
        const dom::ElementData* src_e = arena_.getElement(node);
        if (!src_e) return DONG_RESULT_ERR_INTERNAL;
        const DongAtomId tag = src_e->tag;
        const uint32_t src_state = src_e->state_flags;
        std::vector<DongAtomId> cls_copy;
        {
            const auto cls = arena_.classes(node);
            cls_copy.assign(cls.begin(), cls.end());
        }
        std::vector<std::pair<DongAtomId, std::string>> attrs_copy;
        {
            const auto as = arena_.attrs(node);
            attrs_copy.reserve(as.size());
            for (const auto& a : as) {
                std::string_view av;
                if (arena_.getAttr(node, a.name, &av) == DONG_RESULT_OK) {
                    attrs_copy.emplace_back(a.name, std::string(av));
                }
            }
        }
        copy = arena_.createElement(tag);
        if (copy.generation == 0u) return DONG_RESULT_ERR_OUT_OF_MEMORY;
        for (const auto& [aname, aval] : attrs_copy) {
            (void)arena_.setAttr(copy, aname, aval);
            syncElementAttrSideEffects(copy, aname, aval, false);
        }
        if (!cls_copy.empty()) {
            (void)arena_.setClasses(copy, cls_copy);
        }
        if (dom::ElementData* dst_e = arena_.getElement(copy)) {
            dst_e->state_flags = src_state;
        }
        if (deep) {
            DongNodeHandle c = arena_.firstChild(node);
            while (c.generation != 0u) {
                DongNodeHandle child_copy = DONG_NODE_HANDLE_INVALID;
                if (cloneNode(c, true, &child_copy) == DONG_RESULT_OK && child_copy.generation != 0u) {
                    (void)arena_.appendChild(copy, child_copy);
                }
                c = arena_.nextSibling(c);
            }
        }
    } else {
        return DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    *out_clone = copy;
    return DONG_RESULT_OK;
}

std::string DongViewV2::collectTextContent(DongNodeHandle node) const {
    std::string out;
    if (!arena_.isAlive(node)) return out;
    collectTextRec(arena_, node, out);
    return out;
}

DongResult DongViewV2::setElementTextContent(DongNodeHandle node, std::string_view utf8) {
    const DongResult vr = arena_.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    if (arena_.nodeKind(node) == DONG_NODE_TEXT) {
        const DongResult r = arena_.setText(node, utf8);
        if (r == DONG_RESULT_OK) markLayoutDirty();
        return r;
    }
    DongNodeHandle fc = arena_.firstChild(node);
    if (fc.generation != 0u &&
        arena_.nodeKind(fc) == DONG_NODE_TEXT &&
        arena_.nextSibling(fc).generation == 0u) {
        const DongResult r = arena_.setText(fc, utf8);
        if (r == DONG_RESULT_OK) markLayoutDirty();
        return r;
    }
    (void)arena_.clearChildren(node);
    if (!utf8.empty()) {
        DongNodeHandle tn = arena_.createText(utf8);
        if (tn.generation == 0u) return DONG_RESULT_ERR_OUT_OF_MEMORY;
        (void)arena_.appendChild(node, tn);
    }
    markLayoutDirty();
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

bool DongViewV2::isRootAxisScrollable(bool vertical) const noexcept {
    if (!arena_.isAlive(root_)) return false;
    auto blocksOverflow = [vertical](const dom::ComputedStyleCore* st) noexcept -> bool {
        if (!st) return false;
        const uint8_t ov = vertical ? st->overflow_y : st->overflow_x;
        return ov == DONG_OVERFLOW_HIDDEN || ov == DONG_OVERFLOW_CLIP;
    };
    if (blocksOverflow(styleFor(root_))) return false;
    for (DongNodeHandle c = arena_.firstChild(root_); arena_.isAlive(c); c = arena_.nextSibling(c)) {
        const dom::ElementData* e = arena_.getElement(c);
        if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body)) {
            if (blocksOverflow(styleFor(c))) return false;
            break;
        }
    }
    return true;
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

DongNodeHandle DongViewV2::hitTestRecursive(uint32_t slot,
                                            float test_x,
                                            float test_y,
                                            float inherited_tx,
                                            float inherited_ty,
                                            const HitRect& cb,
                                            const HitScrollFrame& sf,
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
                hitTestRecursive(c, test_x, test_y, inherited_tx, inherited_ty, cb, sf, ignore_transparent_root);
            if (h.index != 0) return h;
        }
        return DONG_NODE_HANDLE_INVALID;
    }

    if (slot >= abs_boxes_.size() || !abs_boxes_[slot].valid) {
        return DONG_NODE_HANDLE_INVALID;
    }
    const AbsBox& box = abs_boxes_[slot];

    // Match PainterV2::computeStickyOffset so sticky elements hit-test at their visually stuck coordinates.
    float sticky_dx = 0.0f, sticky_dy = 0.0f;
    if (st.position == DONG_POSITION_STICKY && !st.hasDefaultRare()) {
        const auto& rare = st.rare();
        const float el_x = box.x + inherited_tx;
        const float el_y = box.y + inherited_ty;
        const float el_w = box.w;
        const float el_h = box.h;
        const float vp_top = sf.viewport.y + sf.scroll_y;
        const float vp_bottom = vp_top + sf.viewport.h;
        const float vp_left = sf.viewport.x + sf.scroll_x;
        const float vp_right = vp_left + sf.viewport.w;
        auto resolveInset = [](dom::CompactLength len, float ref_sz) noexcept -> float {
            if (len.isPx()) return len.value();
            if (len.isPercent()) return (len.value() * 0.01f) * ref_sz;
            return 0.0f;
        };
        if (rare.inset[0].isPx() || rare.inset[0].isPercent()) {
            const float top_px = resolveInset(rare.inset[0], sf.viewport.h);
            const float max_dy = std::max(0.0f, (cb.y + cb.h) - (el_y + el_h));
            sticky_dy = std::clamp((vp_top + top_px) - el_y, 0.0f, max_dy);
        } else if (rare.inset[2].isPx() || rare.inset[2].isPercent()) {
            const float bot_px = resolveInset(rare.inset[2], sf.viewport.h);
            const float min_dy = std::min(0.0f, cb.y - el_y);
            sticky_dy = std::clamp(((vp_bottom - bot_px) - el_h) - el_y, min_dy, 0.0f);
        }
        if (rare.inset[3].isPx() || rare.inset[3].isPercent()) {
            const float left_px = resolveInset(rare.inset[3], sf.viewport.w);
            const float max_dx = std::max(0.0f, (cb.x + cb.w) - (el_x + el_w));
            sticky_dx = std::clamp((vp_left + left_px) - el_x, 0.0f, max_dx);
        } else if (rare.inset[1].isPx() || rare.inset[1].isPercent()) {
            const float right_px = resolveInset(rare.inset[1], sf.viewport.w);
            const float min_dx = std::min(0.0f, cb.x - el_x);
            sticky_dx = std::clamp(((vp_right - right_px) - el_w) - el_x, min_dx, 0.0f);
        }
    }

    float tx = 0.0f, ty = 0.0f;
    if (!st.hasDefaultRare()) {
        const auto& r = st.rare();
        tx = r.transform_tx_pct ? (r.transform_tx * 0.01f * box.w) : r.transform_tx;
        ty = r.transform_ty_pct ? (r.transform_ty * 0.01f * box.h) : r.transform_ty;
    }
    const float total_tx = inherited_tx + sticky_dx + tx;
    const float total_ty = inherited_ty + sticky_dy + ty;
    const float bx = box.x + total_tx;
    const float by = box.y + total_ty;

    const HitRect child_pad{
        bx + box.border[3],
        by + box.border[0],
        std::max(0.0f, box.w - box.border[3] - box.border[1]),
        std::max(0.0f, box.h - box.border[0] - box.border[2]),
    };

    bool allow_children = true;
    if (clipsOverflowStyle(st)) {
        if (test_x < child_pad.x || test_x >= child_pad.x + child_pad.w ||
            test_y < child_pad.y || test_y >= child_pad.y + child_pad.h) {
            allow_children = false;
        }
    }

    if (allow_children) {
        float child_x = test_x;
        float child_y = test_y;
        HitScrollFrame child_sf = sf;
        if (isScrollContainerStyle(st)) {
            child_x += box.scroll_x;
            child_y += box.scroll_y;
            child_sf.viewport = child_pad;
            child_sf.scroll_x = box.scroll_x;
            child_sf.scroll_y = box.scroll_y;
        }
        std::vector<uint32_t> rev;
        collectChildrenRev(rev);
        for (uint32_t c : rev) {
            const DongNodeHandle h =
                hitTestRecursive(c, child_x, child_y, total_tx, total_ty, child_pad, child_sf, ignore_transparent_root);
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

namespace {

inline bool hitHasNonTranslateTransform(const dom::ComputedStyleCore& st) noexcept {
    if (st.hasDefaultRare()) return false;
    const auto& r = st.rare();
    return std::fabs(r.transform_sx - 1.0f) > 1e-4f ||
           std::fabs(r.transform_sy - 1.0f) > 1e-4f ||
           std::fabs(r.transform_rotate) > 1e-4f ||
           std::fabs(r.transform_skew_x) > 1e-4f ||
           std::fabs(r.transform_skew_y) > 1e-4f;
}

inline bool hitHasAnyTransform(const dom::ComputedStyleCore& st) noexcept {
    if (st.hasDefaultRare()) return false;
    if (hitHasNonTranslateTransform(st)) return true;
    const auto& r = st.rare();
    return std::fabs(r.transform_tx) > 1e-4f || std::fabs(r.transform_ty) > 1e-4f;
}

inline bool hitCreatesRealSC(const dom::ComputedStyleCore& st, bool is_root) noexcept {
    if (is_root) return true;
    if (st.position != DONG_POSITION_STATIC && st.z_index != dom::ComputedStyleCore::kZIndexAuto) return true;
    if (st.opacity < 255) return true;
    if (hitHasAnyTransform(st)) return true;
    if ((st.flags & dom::kStyleFlagIsolation) != 0) return true;
    return false;
}

// Invert element's 2D affine transform around its origin (bx + ox, by + oy).
// Returns false if singular (scale == 0).
inline bool inverseTransformHitPoint(const dom::ComputedStyleCore& st,
                                     float bx, float by, float bw, float bh,
                                     float px, float py,
                                     float& out_x, float& out_y) noexcept {
    if (st.hasDefaultRare()) {
        out_x = px;
        out_y = py;
        return true;
    }
    const auto& r = st.rare();
    const float tx = r.transform_tx_pct ? (r.transform_tx * 0.01f * bw) : r.transform_tx;
    const float ty = r.transform_ty_pct ? (r.transform_ty * 0.01f * bh) : r.transform_ty;
    if (!hitHasNonTranslateTransform(st)) {
        out_x = px - tx;
        out_y = py - ty;
        return true;
    }
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float ox = r.transform_origin_x_pct ? (r.transform_origin_x * 0.01f * bw) : r.transform_origin_x;
    const float oy = r.transform_origin_y_pct ? (r.transform_origin_y * 0.01f * bh) : r.transform_origin_y;
    const float cx = bx + ox;
    const float cy = by + oy;

    const float rad = r.transform_rotate * kDegToRad;
    const float cs = std::cos(rad);
    const float sn = std::sin(rad);
    const float tkx = std::tan(r.transform_skew_x * kDegToRad);
    const float tky = std::tan(r.transform_skew_y * kDegToRad);
    const float sx = r.transform_sx;
    const float sy = r.transform_sy;

    const float k00 = sx, k01 = tkx * sy;
    const float k10 = tky * sx, k11 = sy;
    const float a = cs * k00 - sn * k10;
    const float b = sn * k00 + cs * k10;
    const float c = cs * k01 - sn * k11;
    const float d = sn * k01 + cs * k11;
    const float det = a * d - b * c;
    if (std::fabs(det) < 1e-6f) return false;

    const float dx = px - (cx + tx);
    const float dy = py - (cy + ty);
    const float inv = 1.0f / det;
    out_x = cx + (d * dx - c * dy) * inv;
    out_y = cy + (-b * dx + a * dy) * inv;
    return true;
}

} // namespace

DongNodeHandle DongViewV2::hitTestInFlowChildren(uint32_t parent_slot,
                                                 float test_x,
                                                 float test_y,
                                                 float inherited_tx,
                                                 float inherited_ty,
                                                 const HitRect& cb,
                                                 const HitScrollFrame& sf,
                                                 bool ignore_transparent_root) const noexcept {
    const dom::NodeHeader* ph = arena_.headerBySlot(parent_slot);
    if (!ph) return DONG_NODE_HANDLE_INVALID;
    std::vector<uint32_t> rev;
    for (uint32_t c = ph->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        rev.push_back(c);
        c = ch ? ch->next_sibling : 0;
    }
    std::reverse(rev.begin(), rev.end());

    for (uint32_t slot : rev) {
        const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
        if (!hdr || (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT)) continue;
        if (slot >= has_style_.size() || !has_style_[slot]) continue;
        const dom::ComputedStyleCore& st = styles_[slot];
        if (st.display == DONG_DISPLAY_NONE || st.opacity == 0 ||
            st.visibility != DONG_VISIBILITY_VISIBLE) continue;

        if (st.display == DONG_DISPLAY_CONTENTS) {
            const DongNodeHandle h = hitTestInFlowChildren(
                slot, test_x, test_y, inherited_tx, inherited_ty, cb, sf, ignore_transparent_root);
            if (h.index != 0) return h;
            continue;
        }
        // Stacking contexts and positioned elements are hit-tested in Appendix E reverse order.
        if (hitCreatesRealSC(st, false) || st.position != DONG_POSITION_STATIC) continue;
        if (slot >= abs_boxes_.size() || !abs_boxes_[slot].valid) continue;

        const AbsBox& box = abs_boxes_[slot];
        const float bx = box.x + inherited_tx;
        const float by = box.y + inherited_ty;
        const HitRect child_pad{
            bx + box.border[3],
            by + box.border[0],
            std::max(0.0f, box.w - box.border[3] - box.border[1]),
            std::max(0.0f, box.h - box.border[0] - box.border[2]),
        };

        bool allow_children = true;
        if (clipsOverflowStyle(st)) {
            if (test_x < child_pad.x || test_x >= child_pad.x + child_pad.w ||
                test_y < child_pad.y || test_y >= child_pad.y + child_pad.h) {
                allow_children = false;
            }
        }
        if (allow_children) {
            float cx = test_x, cy = test_y;
            HitScrollFrame child_sf = sf;
            if (isScrollContainerStyle(st)) {
                cx += box.scroll_x;
                cy += box.scroll_y;
                child_sf.viewport = child_pad;
                child_sf.scroll_x = box.scroll_x;
                child_sf.scroll_y = box.scroll_y;
            }
            const DongNodeHandle h = hitTestInFlowChildren(
                slot, cx, cy, inherited_tx, inherited_ty, child_pad, child_sf, ignore_transparent_root);
            if (h.index != 0) return h;
        }

        if (st.pointer_events != DONG_POINTER_EVENTS_NONE &&
            test_x >= bx && test_x < bx + box.w && test_y >= by && test_y < by + box.h) {
            const DongNodeHandle cand = arena_.handleBySlot(slot);
            if (ignore_transparent_root) {
                const dom::ElementData* elem = arena_.elementBySlot(slot);
                if (elem && (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) ||
                             elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body))) {
                    const bool has_bg = !st.background_color.isTransparent();
                    const bool has_grad = !st.hasDefaultRare() && !st.rare().gradient_stops.empty();
                    const bool has_img = !st.hasDefaultRare() && st.rare().background_image != DONG_ATOM_INVALID;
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
                    if (!has_bg && !has_grad && !has_img && !has_border) continue;
                }
            }
            return cand;
        }
    }
    return DONG_NODE_HANDLE_INVALID;
}

DongNodeHandle DongViewV2::hitTestStackingContext(uint32_t slot,
                                                  float test_x,
                                                  float test_y,
                                                  float inherited_tx,
                                                  float inherited_ty,
                                                  const HitRect& cb,
                                                  const HitScrollFrame& sf,
                                                  bool is_root_sc,
                                                  bool is_real_sc,
                                                  bool ignore_transparent_root) const noexcept {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr || (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT)) {
        return DONG_NODE_HANDLE_INVALID;
    }
    if (slot >= has_style_.size() || !has_style_[slot]) return DONG_NODE_HANDLE_INVALID;
    const dom::ComputedStyleCore& st = styles_[slot];
    if (st.display == DONG_DISPLAY_NONE || st.opacity == 0 ||
        st.visibility != DONG_VISIBILITY_VISIBLE) {
        return DONG_NODE_HANDLE_INVALID;
    }
    if (slot >= abs_boxes_.size() || !abs_boxes_[slot].valid) {
        return DONG_NODE_HANDLE_INVALID;
    }
    const AbsBox& box = abs_boxes_[slot];

    // Match PainterV2::computeStickyOffset.
    float sticky_dx = 0.0f, sticky_dy = 0.0f;
    if (st.position == DONG_POSITION_STICKY && !st.hasDefaultRare()) {
        const auto& rare = st.rare();
        const float el_x = box.x + inherited_tx;
        const float el_y = box.y + inherited_ty;
        const float vp_top = sf.viewport.y + sf.scroll_y;
        const float vp_bottom = vp_top + sf.viewport.h;
        const float vp_left = sf.viewport.x + sf.scroll_x;
        const float vp_right = vp_left + sf.viewport.w;
        auto resolveInset = [](dom::CompactLength len, float ref_sz) noexcept -> float {
            if (len.isPx()) return len.value();
            if (len.isPercent()) return (len.value() * 0.01f) * ref_sz;
            return 0.0f;
        };
        if (rare.inset[0].isPx() || rare.inset[0].isPercent()) {
            const float top_px = resolveInset(rare.inset[0], sf.viewport.h);
            const float max_dy = std::max(0.0f, (cb.y + cb.h) - (el_y + box.h));
            sticky_dy = std::clamp((vp_top + top_px) - el_y, 0.0f, max_dy);
        } else if (rare.inset[2].isPx() || rare.inset[2].isPercent()) {
            const float bot_px = resolveInset(rare.inset[2], sf.viewport.h);
            const float min_dy = std::min(0.0f, cb.y - el_y);
            sticky_dy = std::clamp(((vp_bottom - bot_px) - box.h) - el_y, min_dy, 0.0f);
        }
        if (rare.inset[3].isPx() || rare.inset[3].isPercent()) {
            const float left_px = resolveInset(rare.inset[3], sf.viewport.w);
            const float max_dx = std::max(0.0f, (cb.x + cb.w) - (el_x + box.w));
            sticky_dx = std::clamp((vp_left + left_px) - el_x, 0.0f, max_dx);
        } else if (rare.inset[1].isPx() || rare.inset[1].isPercent()) {
            const float right_px = resolveInset(rare.inset[1], sf.viewport.w);
            const float min_dx = std::min(0.0f, cb.x - el_x);
            sticky_dx = std::clamp(((vp_right - right_px) - box.w) - el_x, min_dx, 0.0f);
        }
    }

    const float total_tx = inherited_tx + sticky_dx;
    const float total_ty = inherited_ty + sticky_dy;
    const float bx = box.x + total_tx;
    const float by = box.y + total_ty;

    // Invert this element's 2D affine transform (translate + rotate + skew + scale around origin).
    float local_x = test_x;
    float local_y = test_y;
    if (!inverseTransformHitPoint(st, bx, by, box.w, box.h, test_x, test_y, local_x, local_y)) {
        return DONG_NODE_HANDLE_INVALID;
    }

    const HitRect child_pad{
        bx + box.border[3],
        by + box.border[0],
        std::max(0.0f, box.w - box.border[3] - box.border[1]),
        std::max(0.0f, box.h - box.border[0] - box.border[2]),
    };

    bool allow_children = true;
    if (clipsOverflowStyle(st)) {
        if (local_x < child_pad.x || local_x >= child_pad.x + child_pad.w ||
            local_y < child_pad.y || local_y >= child_pad.y + child_pad.h) {
            allow_children = false;
        }
    }

    if (allow_children) {
        float child_x = local_x;
        float child_y = local_y;
        HitScrollFrame child_sf = sf;
        if (isScrollContainerStyle(st)) {
            child_x += box.scroll_x;
            child_y += box.scroll_y;
            child_sf.viewport = child_pad;
            child_sf.scroll_x = box.scroll_x;
            child_sf.scroll_y = box.scroll_y;
        }

        // Collect child stacking contexts per CSS 2.2 Appendix E.
        struct ScEntry {
            uint32_t slot = 0;
            int32_t z_index = 0;
            uint32_t dom_order = 0;
            bool is_real_sc = true;
        };
        std::vector<ScEntry> neg_z, step8, pos_z;
        uint32_t order_counter = 0;

        auto collect = [&](auto& self, uint32_t cur_slot, bool inside_pseudo) -> void {
            const dom::NodeHeader* chdr = arena_.headerBySlot(cur_slot);
            if (!chdr) return;
            for (uint32_t c = chdr->first_child; c != 0; ) {
                const dom::NodeHeader* ch = arena_.headerBySlot(c);
                const uint32_t next = ch ? ch->next_sibling : 0;
                if (ch && (ch->kind == DONG_NODE_ELEMENT || ch->kind == DONG_NODE_PSEUDO_ELEMENT) &&
                    c < has_style_.size() && has_style_[c]) {
                    const dom::ComputedStyleCore& cs = styles_[c];
                    if (cs.display != DONG_DISPLAY_NONE && cs.opacity > 0 &&
                        cs.visibility == DONG_VISIBILITY_VISIBLE) {
                        if (cs.display == DONG_DISPLAY_CONTENTS) {
                            self(self, c, inside_pseudo);
                        } else {
                            const bool real_sc = hitCreatesRealSC(cs, false);
                            const bool has_z =
                                (cs.position != DONG_POSITION_STATIC &&
                                 cs.z_index != dom::ComputedStyleCore::kZIndexAuto);
                            if (real_sc) {
                                if (has_z) {
                                    if (is_real_sc) {
                                        const ScEntry e{c, cs.z_index, order_counter++, true};
                                        if (cs.z_index < 0) neg_z.push_back(e);
                                        else if (cs.z_index > 0) pos_z.push_back(e);
                                        else step8.push_back(e);
                                    }
                                } else if (!inside_pseudo) {
                                    step8.push_back(ScEntry{c, 0, order_counter++, true});
                                }
                            } else if (cs.position != DONG_POSITION_STATIC) {
                                if (!inside_pseudo) {
                                    step8.push_back(ScEntry{c, 0, order_counter++, false});
                                }
                                if (is_real_sc) self(self, c, true);
                            } else {
                                self(self, c, inside_pseudo);
                            }
                        }
                    }
                }
                c = next;
            }
        };
        collect(collect, slot, false);

        auto cmpZ = [](const ScEntry& a, const ScEntry& b) noexcept {
            if (a.z_index != b.z_index) return a.z_index < b.z_index;
            return a.dom_order < b.dom_order;
        };
        if (neg_z.size() > 1) std::stable_sort(neg_z.begin(), neg_z.end(), cmpZ);
        if (pos_z.size() > 1) std::stable_sort(pos_z.begin(), pos_z.end(), cmpZ);

        auto testEntry = [&](const ScEntry& e) -> DongNodeHandle {
            std::vector<uint32_t> chain;
            for (uint32_t anc = arena_.headerBySlot(e.slot) ? arena_.headerBySlot(e.slot)->parent : 0u;
                 anc != 0u && anc != slot; ) {
                chain.push_back(anc);
                const dom::NodeHeader* ah = arena_.headerBySlot(anc);
                anc = ah ? ah->parent : 0u;
            }
            std::reverse(chain.begin(), chain.end());

            float ex = child_x, ey = child_y;
            float etx = total_tx, ety = total_ty;
            HitRect ecb = child_pad;
            HitScrollFrame esf = child_sf;
            for (uint32_t anc : chain) {
                if (anc >= has_style_.size() || !has_style_[anc]) continue;
                const dom::ComputedStyleCore& as = styles_[anc];
                if (as.display == DONG_DISPLAY_CONTENTS) continue;
                if (anc >= abs_boxes_.size() || !abs_boxes_[anc].valid) continue;
                const AbsBox& ab = abs_boxes_[anc];
                const float abx = ab.x + etx;
                const float aby = ab.y + ety;
                if (!inverseTransformHitPoint(as, abx, aby, ab.w, ab.h, ex, ey, ex, ey)) {
                    return DONG_NODE_HANDLE_INVALID;
                }
                const HitRect apad{
                    abx + ab.border[3], aby + ab.border[0],
                    std::max(0.0f, ab.w - ab.border[3] - ab.border[1]),
                    std::max(0.0f, ab.h - ab.border[0] - ab.border[2]),
                };
                if (clipsOverflowStyle(as)) {
                    if (ex < apad.x || ex >= apad.x + apad.w || ey < apad.y || ey >= apad.y + apad.h) {
                        return DONG_NODE_HANDLE_INVALID;
                    }
                }
                ecb = apad;
                if (isScrollContainerStyle(as)) {
                    ex += ab.scroll_x;
                    ey += ab.scroll_y;
                    esf.viewport = apad;
                    esf.scroll_x = ab.scroll_x;
                    esf.scroll_y = ab.scroll_y;
                }
            }
            return hitTestStackingContext(e.slot, ex, ey, etx, ety, ecb, esf,
                                          false, e.is_real_sc, ignore_transparent_root);
        };

        // Reverse Appendix E order:
        // 1. Positive z-index (highest z-index, latest DOM order first)
        for (size_t i = pos_z.size(); i > 0; --i) {
            const DongNodeHandle h = testEntry(pos_z[i - 1]);
            if (h.index != 0) return h;
        }
        // 2. Step 8 (reverse DOM order)
        for (size_t i = step8.size(); i > 0; --i) {
            const DongNodeHandle h = testEntry(step8[i - 1]);
            if (h.index != 0) return h;
        }
        // 3. In-flow descendants (reverse DOM order)
        {
            const DongNodeHandle h = hitTestInFlowChildren(
                slot, child_x, child_y, total_tx, total_ty, child_pad, child_sf, ignore_transparent_root);
            if (h.index != 0) return h;
        }
        // 4. Negative z-index (highest negative z-index first)
        for (size_t i = neg_z.size(); i > 0; --i) {
            const DongNodeHandle h = testEntry(neg_z[i - 1]);
            if (h.index != 0) return h;
        }
    }

    (void)is_root_sc;
    if (st.pointer_events == DONG_POINTER_EVENTS_NONE) {
        return DONG_NODE_HANDLE_INVALID;
    }
    if (local_x >= bx && local_x < bx + box.w && local_y >= by && local_y < by + box.h) {
        if (ignore_transparent_root) {
            const dom::ElementData* elem = arena_.elementBySlot(slot);
            if (elem && (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) ||
                         elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body))) {
                const bool has_bg = !st.background_color.isTransparent();
                const bool has_grad = !st.hasDefaultRare() && !st.rare().gradient_stops.empty();
                const bool has_img = !st.hasDefaultRare() && st.rare().background_image != DONG_ATOM_INVALID;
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
    const HitRect vp{0.0f, 0.0f, static_cast<float>(viewport_w_), static_cast<float>(viewport_h_)};

    // Modal <dialog> resides in the top layer above everything else and traps hits behind it.
    if (arena_.isAlive(modal_dialog_) && absBoxFor(modal_dialog_)) {
        const HitScrollFrame modal_sf{vp, 0.0f, 0.0f};
        *out_node = hitTestStackingContext(modal_dialog_.index,
                                           static_cast<float>(x),
                                           static_cast<float>(y),
                                           0.0f, 0.0f,
                                           vp, modal_sf,
                                           false, true,
                                           false);
        return DONG_RESULT_OK;
    }

    float root_sx = 0.0f, root_sy = 0.0f;
    if (const AbsBox* rb = absBoxBySlot(root_.index)) {
        const dom::ComputedStyleCore* rst = styleFor(root_);
        if (!rst || !isScrollContainerStyle(*rst)) {
            root_sx = rb->scroll_x;
            root_sy = rb->scroll_y;
        }
    }
    const HitScrollFrame root_sf{vp, root_sx, root_sy};
    *out_node = hitTestStackingContext(root_.index,
                                       static_cast<float>(x) + root_sx,
                                       static_cast<float>(y) + root_sy,
                                       0.0f, 0.0f,
                                       vp, root_sf,
                                       true, true,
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

    if (arena_.isAlive(open_select_)) {
        SelectPopupRect pr{};
        if (selectPopupRect(open_select_, pr) &&
            static_cast<float>(x) >= pr.x && static_cast<float>(x) < pr.x + pr.w &&
            static_cast<float>(y) >= pr.y && static_cast<float>(y) < pr.y + pr.h) {
            std::vector<SelectOptionItem> opts;
            collectSelectOptions(open_select_, opts);
            const int32_t idx = static_cast<int32_t>((static_cast<float>(y) - (pr.y + 4.0f)) / pr.item_h);
            if (idx >= 0 && static_cast<size_t>(idx) < opts.size() &&
                !opts[static_cast<size_t>(idx)].disabled && idx != select_highlight_idx_) {
                select_highlight_idx_ = idx;
                dirty_ = true;
            }
            return DONG_RESULT_OK;
        }
    }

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

    // Intercept clicks while a <select> dropdown popup is open.
    if (arena_.isAlive(open_select_)) {
        SelectPopupRect pr{};
        const bool in_popup =
            selectPopupRect(open_select_, pr) &&
            static_cast<float>(x) >= pr.x && static_cast<float>(x) < pr.x + pr.w &&
            static_cast<float>(y) >= pr.y && static_cast<float>(y) < pr.y + pr.h;
        if (pressed) {
            if (in_popup) {
                const int32_t idx =
                    static_cast<int32_t>((static_cast<float>(y) - (pr.y + 4.0f)) / pr.item_h);
                const DongNodeHandle target_sel = open_select_;
                closeSelectPopup();
                (void)commitSelectOption(target_sel, idx);
                return DONG_RESULT_OK;
            }
            DongNodeHandle outside_hit = DONG_NODE_HANDLE_INVALID;
            (void)hitTest(x, y, false, &outside_hit);
            const bool clicked_same_select =
                (outside_hit.index == open_select_.index &&
                 outside_hit.generation == open_select_.generation);
            closeSelectPopup();
            if (clicked_same_select) {
                return DONG_RESULT_OK;
            }
        } else if (in_popup) {
            return DONG_RESULT_OK;
        }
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

    auto isNodeDisabled = [&](DongNodeHandle n) noexcept -> bool {
        for (DongNodeHandle cur = n; arena_.isAlive(cur); cur = arena_.parent(cur)) {
            if (const dom::ElementData* e = arena_.getElement(cur)) {
                if ((e->state_flags & dom::kElemStateDisabled) != 0u) return true;
            }
        }
        return false;
    };

    if (pressed) {
        if (arena_.isAlive(active_node_)) {
            setChainStateFlag(active_node_, dom::kElemStateActive, false);
        }
        const bool hit_disabled = arena_.isAlive(hit) && isNodeDisabled(hit);
        active_node_ = hit_disabled ? DONG_NODE_HANDLE_INVALID : hit;
        if (arena_.isAlive(hit) && !hit_disabled) {
            setChainStateFlag(hit, dom::kElemStateActive, true);
            markStylesDirty();

            // Update focus to nearest enabled focusable ancestor (or clear if none).
            DongNodeHandle focus_cand = DONG_NODE_HANDLE_INVALID;
            for (DongNodeHandle cur = hit; arena_.isAlive(cur); cur = arena_.parent(cur)) {
                const dom::ElementData* e = arena_.getElement(cur);
                if (!e) continue;
                if ((e->state_flags & dom::kElemStateDisabled) != 0u) break;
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
        } else if (!hit_disabled) {
            (void)setFocus(DONG_NODE_HANDLE_INVALID);
        }
    } else {
        const DongNodeHandle prev_active = active_node_;
        const bool hit_disabled = arena_.isAlive(hit) && isNodeDisabled(hit);
        if (arena_.isAlive(hit) && !hit_disabled) {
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
            if (arena_.isAlive(hit) && !hit_disabled &&
                (isDescendantOrEq(prev_active, hit) || isDescendantOrEq(hit, prev_active))) {
                uint8_t click_actions = DONG_EVT_ACTION_NONE;
                (void)dispatchEvent(makeMouseEvt(DONG_EVT_CLICK, hit), &click_actions);
                // Native default click actions when not prevented by a script listener.
                if (!(click_actions & DONG_EVT_ACTION_PREVENT_DEFAULT)) {
                    const dom::ElementData* he = arena_.getElement(hit);
                    if (he && he->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input)) {
                        std::string_view itype;
                        (void)arena_.getAttr(hit, static_cast<DongAtomId>(dom::BuiltinAtom::Type), &itype);
                        if (eqCI(trim(itype), "checkbox")) {
                            const bool next_checked = (he->state_flags & dom::kElemStateChecked) == 0u;
                            (void)arena_.setStateFlag(hit, dom::kElemStateChecked, next_checked);
                            markStylesDirty();
                            DongUiEvent chg{};
                            chg.kind = DONG_EVT_CHANGE;
                            chg.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
                            chg.target = hit;
                            (void)dispatchEvent(chg, nullptr);
                        } else if (eqCI(trim(itype), "radio")) {
                            (void)arena_.setStateFlag(hit, dom::kElemStateChecked, true);
                            markStylesDirty();
                            DongUiEvent chg{};
                            chg.kind = DONG_EVT_CHANGE;
                            chg.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
                            chg.target = hit;
                            (void)dispatchEvent(chg, nullptr);
                        }
                    } else if (he && he->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Select)) {
                        open_select_ = hit;
                        select_highlight_idx_ = selectSelectedIndex(hit);
                        dirty_ = true;
                    } else if (he && he->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video)) {
                        syncVideoDomIfNeeded();
                        media::VideoPlaybackInfo vinfo{};
                        const bool has_info = video_ctrl_.getPlaybackInfo(hit.index, vinfo);
                        const AbsBox* vb = absBoxFor(hit);
                        bool handled_seek = false;
                        if (has_info && vinfo.has_controls && vb && vb->h >= 40.0f && vb->w >= 80.0f) {
                            const float local_x = static_cast<float>(x) - vb->x;
                            const float local_y = static_cast<float>(y) - vb->y;
                            const float bar_h = 28.0f;
                            if (local_y >= vb->h - bar_h && local_x >= 42.0f && local_x <= vb->w - 14.0f &&
                                vinfo.duration > 0.0) {
                                const float track_w = std::max(1.0f, vb->w - 56.0f);
                                const double frac = std::clamp(
                                    static_cast<double>(local_x - 42.0f) / static_cast<double>(track_w), 0.0, 1.0);
                                (void)video_ctrl_.seek(hit, frac * vinfo.duration, arena_,
                                                       &DongViewV2::mediaEventTrampoline, this);
                                dirty_ = true;
                                handled_seek = true;
                            }
                        }
                        if (!handled_seek) {
                            (void)video_ctrl_.togglePlayPause(hit, arena_,
                                                              &DongViewV2::mediaEventTrampoline, this);
                            dirty_ = true;
                        }
                    } else {
                        // Toggle parent <details> when clicking a <summary> (or descendant inside <summary>).
                        for (DongNodeHandle cur = hit; arena_.isAlive(cur); cur = arena_.parent(cur)) {
                            const dom::ElementData* ce = arena_.getElement(cur);
                            if (!ce) continue;
                            if (ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Summary)) {
                                const DongNodeHandle parent_det = arena_.parent(cur);
                                const dom::ElementData* pe = arena_.getElement(parent_det);
                                if (pe && pe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Details)) {
                                    const bool now_open = (pe->state_flags & dom::kElemStateOpen) == 0u;
                                    (void)arena_.setStateFlag(parent_det, dom::kElemStateOpen, now_open);
                                    if (now_open) {
                                        (void)arena_.setAttr(parent_det, static_cast<DongAtomId>(dom::BuiltinAtom::Open), "");
                                    } else {
                                        (void)arena_.removeAttr(parent_det, static_cast<DongAtomId>(dom::BuiltinAtom::Open));
                                    }
                                    markStylesDirty();
                                    DongUiEvent te{};
                                    te.kind = DONG_EVT_TOGGLE;
                                    te.flags = DONG_EVT_FLAG_TRUSTED;
                                    te.target = parent_det;
                                    (void)dispatchEvent(te, nullptr);
                                }
                                break;
                            }
                        }
                    }
                }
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

    // Walk up from hit node to find the nearest scroll container (or root viewport) with remaining scroll range.
    // Convention: positive delta_y scrolls down (scroll_y increases).
    DongNodeHandle scrolled_node = DONG_NODE_HANDLE_INVALID;
    for (DongNodeHandle cur = hit; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        const dom::ComputedStyleCore* st = styleFor(cur);
        const AbsBox* box = absBoxFor(cur);
        if (!st || !box) continue;
        const bool is_root_node = (cur.index == root_.index);
        if (!isScrollContainerStyle(*st) && !is_root_node) continue;
        const float vp_w = is_root_node
                               ? static_cast<float>(viewport_w_)
                               : std::max(0.0f, box->w - box->border[3] - box->border[1]);
        const float vp_h = is_root_node
                               ? static_cast<float>(viewport_h_)
                               : std::max(0.0f, box->h - box->border[0] - box->border[2]);
        const bool can_x = is_root_node ? isRootAxisScrollable(false) : true;
        const bool can_y = is_root_node ? isRootAxisScrollable(true) : true;
        const float max_sx = can_x ? std::max(0.0f, box->content_w - vp_w) : 0.0f;
        const float max_sy = can_y ? std::max(0.0f, box->content_h - vp_h) : 0.0f;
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
    // Track modifier bitmask from left/right Shift, Ctrl, Alt, Meta HID key events.
    auto updateMod = [&](uint8_t bit) {
        if (pressed) key_mods_ |= bit;
        else key_mods_ &= static_cast<uint8_t>(~bit);
    };
    switch (key_code) {
        case DONG_KEY_LEFT_SHIFT:
        case DONG_KEY_RIGHT_SHIFT: updateMod(DONG_MOD_SHIFT); break;
        case DONG_KEY_LEFT_CTRL:
        case DONG_KEY_RIGHT_CTRL:  updateMod(DONG_MOD_CTRL);  break;
        case DONG_KEY_LEFT_ALT:
        case DONG_KEY_RIGHT_ALT:   updateMod(DONG_MOD_ALT);   break;
        case DONG_KEY_LEFT_META:
        case DONG_KEY_RIGHT_META:  updateMod(DONG_MOD_META);  break;
        default: break;
    }

    DongNodeHandle target = arena_.isAlive(focused_node_) ? focused_node_ : root_;
    if (arena_.isAlive(modal_dialog_) && (!arena_.isAlive(target) || isBlockedByModal(target))) {
        target = modal_dialog_;
    }
    if (!arena_.isAlive(target)) return DONG_RESULT_OK;

    DongUiEvent ke{};
    ke.kind = pressed ? DONG_EVT_KEY_DOWN : DONG_EVT_KEY_UP;
    ke.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
    ke.modifiers = key_mods_;
    ke.target = target;
    ke.key_code = key_code;
    ke.button = -1;
    ke.buttons = mouse_buttons_;
    uint8_t actions = DONG_EVT_ACTION_NONE;
    (void)dispatchEvent(ke, &actions);

    if (!pressed || (actions & DONG_EVT_ACTION_PREVENT_DEFAULT)) {
        return DONG_RESULT_OK;
    }

    // 1. Escape closes open <select> popup or cancels/closes active modal <dialog>.
    if (key_code == DONG_KEY_ESCAPE) {
        if (arena_.isAlive(open_select_)) {
            closeSelectPopup();
            return DONG_RESULT_OK;
        }
        if (arena_.isAlive(modal_dialog_)) {
            const DongNodeHandle dlg = modal_dialog_;
            DongUiEvent cancel_evt{};
            cancel_evt.kind = DONG_EVT_CANCEL;
            cancel_evt.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_CANCELABLE;
            cancel_evt.target = dlg;
            uint8_t cancel_act = DONG_EVT_ACTION_NONE;
            (void)dispatchEvent(cancel_evt, &cancel_act);
            if (!(cancel_act & DONG_EVT_ACTION_PREVENT_DEFAULT)) {
                (void)setModalDialog(DONG_NODE_HANDLE_INVALID);
                DongUiEvent close_evt{};
                close_evt.kind = DONG_EVT_CLOSE;
                close_evt.flags = DONG_EVT_FLAG_TRUSTED;
                close_evt.target = dlg;
                (void)dispatchEvent(close_evt, nullptr);
            }
            return DONG_RESULT_OK;
        }
    }

    if (!arena_.isAlive(focused_node_)) return DONG_RESULT_OK;
    const dom::ElementData* e = arena_.getElement(focused_node_);
    if (!e) return DONG_RESULT_OK;

    // 2. <select> keyboard navigation (ArrowUp/ArrowDown/Home/End/Enter/Space).
    if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Select) &&
        (e->state_flags & dom::kElemStateDisabled) == 0u) {
        std::vector<SelectOptionItem> opts;
        collectSelectOptions(focused_node_, opts);
        if (!opts.empty()) {
            const bool is_open = (open_select_.index == focused_node_.index &&
                                  open_select_.generation == focused_node_.generation);
            int32_t cur = is_open ? select_highlight_idx_ : selectSelectedIndex(focused_node_);
            if (cur < 0 || static_cast<size_t>(cur) >= opts.size()) cur = 0;

            auto findNextEnabled = [&](int32_t start, int32_t step) -> int32_t {
                int32_t i = start + step;
                while (i >= 0 && static_cast<size_t>(i) < opts.size()) {
                    if (!opts[static_cast<size_t>(i)].disabled) return i;
                    i += step;
                }
                return start;
            };

            if (key_code == DONG_KEY_DOWN || key_code == DONG_KEY_UP ||
                key_code == DONG_KEY_HOME || key_code == DONG_KEY_END) {
                int32_t next_idx = cur;
                if (key_code == DONG_KEY_DOWN) next_idx = findNextEnabled(cur, 1);
                else if (key_code == DONG_KEY_UP) next_idx = findNextEnabled(cur, -1);
                else if (key_code == DONG_KEY_HOME) next_idx = findNextEnabled(-1, 1);
                else if (key_code == DONG_KEY_END) next_idx = findNextEnabled(static_cast<int32_t>(opts.size()), -1);

                if (is_open) {
                    select_highlight_idx_ = next_idx;
                    dirty_ = true;
                } else {
                    (void)commitSelectOption(focused_node_, next_idx);
                }
                return DONG_RESULT_OK;
            }
            if (key_code == DONG_KEY_ENTER || key_code == DONG_KEY_SPACE) {
                if (is_open) {
                    closeSelectPopup();
                    (void)commitSelectOption(focused_node_, cur);
                } else {
                    open_select_ = focused_node_;
                    select_highlight_idx_ = cur;
                    dirty_ = true;
                }
                return DONG_RESULT_OK;
            }
        }
    }

    // 3. Editable <input>/<textarea> caret movement, selection, and clipboard (Ctrl+A/C/X/V).
    const bool is_input = (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input));
    const bool is_ta = (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea));
    if (!is_input && !is_ta) return DONG_RESULT_OK;

    const bool writable = (e->state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) == 0u;
    const DongAtomId val_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Value);
    auto readBuf = [&]() -> std::string {
        std::string_view cur_val;
        if (arena_.getAttr(focused_node_, val_atom, &cur_val) == DONG_RESULT_OK) {
            return std::string(cur_val);
        }
        return is_ta ? collectTextContent(focused_node_) : std::string{};
    };
    auto writeBuf = [&](const std::string& buf) {
        (void)arena_.setAttr(focused_node_, val_atom, buf);
        markLayoutDirty();
        DongUiEvent ie{};
        ie.kind = DONG_EVT_INPUT;
        ie.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        ie.target = focused_node_;
        (void)dispatchEvent(ie, nullptr);
    };
    auto prevUtf8 = [](const std::string& s, size_t pos) noexcept -> size_t {
        if (pos == 0) return 0;
        size_t p = pos - 1;
        while (p > 0 && (static_cast<uint8_t>(s[p]) & 0xC0u) == 0x80u) --p;
        return p;
    };
    auto nextUtf8 = [](const std::string& s, size_t pos) noexcept -> size_t {
        if (pos >= s.size()) return s.size();
        size_t p = pos + 1;
        while (p < s.size() && (static_cast<uint8_t>(s[p]) & 0xC0u) == 0x80u) ++p;
        return p;
    };

    std::string buf = readBuf();
    caret_pos_ = std::min(caret_pos_, buf.size());
    sel_anchor_ = std::min(sel_anchor_, buf.size());
    const size_t sel_lo = std::min(caret_pos_, sel_anchor_);
    const size_t sel_hi = std::max(caret_pos_, sel_anchor_);
    const bool has_sel = (sel_lo < sel_hi);
    const bool shift = (key_mods_ & DONG_MOD_SHIFT) != 0u;
    const bool ctrl = (key_mods_ & (DONG_MOD_CTRL | DONG_MOD_META)) != 0u;

    if (ctrl && key_code == DONG_KEY_A) {
        sel_anchor_ = 0;
        caret_pos_ = buf.size();
        dirty_ = true;
        return DONG_RESULT_OK;
    }
    if (ctrl && key_code == DONG_KEY_C) {
        if (has_sel) {
            if (DongClipboard* cb = DONG_CLIPBOARD()) {
                const std::string sub = buf.substr(sel_lo, sel_hi - sel_lo);
                (void)dong_clipboard_set_text(cb, sub.c_str());
            }
            DongUiEvent ce{};
            ce.kind = DONG_EVT_COPY;
            ce.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
            ce.target = focused_node_;
            (void)dispatchEvent(ce, nullptr);
        }
        return DONG_RESULT_OK;
    }
    if (ctrl && key_code == DONG_KEY_X) {
        if (has_sel && writable) {
            if (DongClipboard* cb = DONG_CLIPBOARD()) {
                const std::string sub = buf.substr(sel_lo, sel_hi - sel_lo);
                (void)dong_clipboard_set_text(cb, sub.c_str());
            }
            buf.erase(sel_lo, sel_hi - sel_lo);
            caret_pos_ = sel_anchor_ = sel_lo;
            writeBuf(buf);
            DongUiEvent ce{};
            ce.kind = DONG_EVT_CUT;
            ce.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
            ce.target = focused_node_;
            (void)dispatchEvent(ce, nullptr);
        }
        return DONG_RESULT_OK;
    }
    if (ctrl && key_code == DONG_KEY_V) {
        if (writable) {
            if (DongClipboard* cb = DONG_CLIPBOARD()) {
                if (char* clip = dong_clipboard_get_text(cb)) {
                    std::string paste_str(clip);
                    std::free(clip);
                    if (!is_ta) {
                        paste_str.erase(std::remove(paste_str.begin(), paste_str.end(), '\r'), paste_str.end());
                        paste_str.erase(std::remove(paste_str.begin(), paste_str.end(), '\n'), paste_str.end());
                    }
                    if (has_sel) {
                        buf.erase(sel_lo, sel_hi - sel_lo);
                        caret_pos_ = sel_lo;
                    }
                    buf.insert(caret_pos_, paste_str);
                    caret_pos_ += paste_str.size();
                    sel_anchor_ = caret_pos_;
                    writeBuf(buf);
                    DongUiEvent pe{};
                    pe.kind = DONG_EVT_PASTE;
                    pe.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
                    pe.target = focused_node_;
                    (void)dispatchEvent(pe, nullptr);
                }
            }
        }
        return DONG_RESULT_OK;
    }

    if (key_code == DONG_KEY_LEFT) {
        if (has_sel && !shift) caret_pos_ = sel_lo;
        else caret_pos_ = prevUtf8(buf, caret_pos_);
        if (!shift) sel_anchor_ = caret_pos_;
        dirty_ = true;
    } else if (key_code == DONG_KEY_RIGHT) {
        if (has_sel && !shift) caret_pos_ = sel_hi;
        else caret_pos_ = nextUtf8(buf, caret_pos_);
        if (!shift) sel_anchor_ = caret_pos_;
        dirty_ = true;
    } else if (key_code == DONG_KEY_HOME) {
        caret_pos_ = 0;
        if (!shift) sel_anchor_ = caret_pos_;
        dirty_ = true;
    } else if (key_code == DONG_KEY_END) {
        caret_pos_ = buf.size();
        if (!shift) sel_anchor_ = caret_pos_;
        dirty_ = true;
    } else if (writable && key_code == DONG_KEY_BACKSPACE) {
        if (has_sel) {
            buf.erase(sel_lo, sel_hi - sel_lo);
            caret_pos_ = sel_anchor_ = sel_lo;
            writeBuf(buf);
        } else if (caret_pos_ > 0) {
            const size_t prev = prevUtf8(buf, caret_pos_);
            buf.erase(prev, caret_pos_ - prev);
            caret_pos_ = sel_anchor_ = prev;
            writeBuf(buf);
        }
    } else if (writable && key_code == DONG_KEY_DELETE) {
        if (has_sel) {
            buf.erase(sel_lo, sel_hi - sel_lo);
            caret_pos_ = sel_anchor_ = sel_lo;
            writeBuf(buf);
        } else if (caret_pos_ < buf.size()) {
            const size_t nxt = nextUtf8(buf, caret_pos_);
            buf.erase(caret_pos_, nxt - caret_pos_);
            sel_anchor_ = caret_pos_;
            writeBuf(buf);
        }
    } else if (writable && is_ta && key_code == DONG_KEY_ENTER) {
        if (has_sel) {
            buf.erase(sel_lo, sel_hi - sel_lo);
            caret_pos_ = sel_lo;
        }
        buf.insert(caret_pos_, 1u, '\n');
        ++caret_pos_;
        sel_anchor_ = caret_pos_;
        writeBuf(buf);
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendText(std::string_view text_utf8) {
    if (text_utf8.empty()) return DONG_RESULT_OK;
    if ((key_mods_ & (DONG_MOD_CTRL | DONG_MOD_META)) != 0u) {
        return DONG_RESULT_OK;
    }
    DongNodeHandle target = arena_.isAlive(focused_node_) ? focused_node_ : root_;
    if (!arena_.isAlive(target)) return DONG_RESULT_OK;

    // Insert text at caret (replacing any active selection) in focused editable <input>/<textarea>.
    if (arena_.isAlive(focused_node_)) {
        const dom::ElementData* e = arena_.getElement(focused_node_);
        const bool is_input = e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input);
        const bool is_ta = e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea);
        const bool editable = (is_input || is_ta) &&
                              ((e->state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) == 0u);
        if (editable) {
            const DongAtomId val_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Value);
            std::string_view cur_val;
            std::string updated;
            if (arena_.getAttr(focused_node_, val_atom, &cur_val) == DONG_RESULT_OK) {
                updated.assign(cur_val);
            } else if (is_ta) {
                updated = collectTextContent(focused_node_);
            }
            caret_pos_ = std::min(caret_pos_, updated.size());
            sel_anchor_ = std::min(sel_anchor_, updated.size());
            const size_t sel_lo = std::min(caret_pos_, sel_anchor_);
            const size_t sel_hi = std::max(caret_pos_, sel_anchor_);
            if (sel_lo < sel_hi) {
                updated.erase(sel_lo, sel_hi - sel_lo);
                caret_pos_ = sel_lo;
            }
            int32_t max_len = -1;
            std::string_view ml_v;
            if (const DongAtomId ml_atom = arena_.atoms().find("maxlength");
                ml_atom != DONG_ATOM_INVALID &&
                arena_.getAttr(focused_node_, ml_atom, &ml_v) == DONG_RESULT_OK) {
                const int parsed = std::atoi(std::string(ml_v).c_str());
                if (parsed >= 0) max_len = parsed;
            }
            std::string to_insert;
            if (max_len >= 0) {
                size_t existing_cps = 0;
                for (size_t p = 0; p < updated.size(); ) { (void)decodeUtf8One(updated, p); ++existing_cps; }
                size_t p = 0;
                while (p < text_utf8.size() && static_cast<int32_t>(existing_cps) < max_len) {
                    const size_t start = p;
                    (void)decodeUtf8One(text_utf8, p);
                    to_insert.append(text_utf8.substr(start, p - start));
                    ++existing_cps;
                }
            } else {
                to_insert.assign(text_utf8);
            }
            updated.insert(caret_pos_, to_insert);
            caret_pos_ += to_insert.size();
            sel_anchor_ = caret_pos_;
            arena_.setAttr(focused_node_, val_atom, updated);
            markLayoutDirty();
            DongUiEvent ie{};
            ie.kind = DONG_EVT_INPUT;
            ie.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
            ie.target = focused_node_;
            (void)dispatchEvent(ie, nullptr);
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

void DongViewV2::mediaEventTrampoline(void* user_data,
                                      DongNodeHandle target,
                                      DongUiEventKind kind,
                                      double current_time,
                                      double duration) {
    auto* self = static_cast<DongViewV2*>(user_data);
    if (!self || !self->arena_.isAlive(target)) return;
    DongUiEvent ev{};
    ev.kind = kind;
    ev.flags = DONG_EVT_FLAG_TRUSTED;
    ev.target = target;
    ev.delta_x = static_cast<float>(current_time);
    ev.delta_y = static_cast<float>(duration);
    ev.button = -1;
    (void)self->dispatchEvent(ev, nullptr);
}

void DongViewV2::animEventTrampoline(void* user_data,
                                     DongNodeHandle target,
                                     DongUiEventKind kind) {
    auto* self = static_cast<DongViewV2*>(user_data);
    if (!self || !self->arena_.isAlive(target)) return;
    DongUiEvent ev{};
    ev.kind = kind;
    ev.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
    ev.target = target;
    ev.button = -1;
    (void)self->dispatchEvent(ev, nullptr);
}

void DongViewV2::syncVideoDomIfNeeded() {
    if (!video_dom_dirty_) return;
    video_dom_dirty_ = false;
    if (arena_.isAlive(root_)) {
        video_ctrl_.syncDom(arena_, root_, resource_root_, &DongViewV2::mediaEventTrampoline, this);
    }
}

bool DongViewV2::tick(double dt_seconds) {
    if (styles_dirty_) {
        (void)recomputeStyles();
    }
    syncVideoDomIfNeeded();

    const bool vid_changed = video_ctrl_.tick(
        dt_seconds, arena_, &DongViewV2::mediaEventTrampoline, this);

    dom::StyleResolveContext rctx{};
    rctx.parent_font_size = 16.0f;
    rctx.root_font_size = root_font_size_;
    rctx.viewport_w = static_cast<float>(viewport_w_);
    rctx.viewport_h = static_cast<float>(viewport_h_);
    rctx.percent_basis_w = rctx.viewport_w;
    rctx.percent_basis_h = rctx.viewport_h;
    rctx.custom_props = stylesheet_.customProps().empty() ? nullptr : &stylesheet_.customProps();

    const dom::AnimationTickResultV2 anim_res = anim_ctrl_.tick(
        dt_seconds, arena_, base_styles_, styles_, stylesheet_, arena_.atoms(),
        rctx, &DongViewV2::animEventTrampoline, this);

    if (anim_res.layout_changed) {
        layout_dirty_ = true;
        dirty_ = true;
    } else if (anim_res.any_changed || vid_changed) {
        dirty_ = true;
    }
    return vid_changed || anim_res.any_changed;
}

DongResult DongViewV2::setVideoProvider(const DongVideoProvider* provider) {
    video_ctrl_.setProvider(provider);
    video_dom_dirty_ = true;
    dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::videoPlay(DongNodeHandle video_node) {
    const DongResult vr = arena_.validateHandle(video_node);
    if (vr != DONG_RESULT_OK) return vr;
    syncVideoDomIfNeeded();
    if (!video_ctrl_.play(video_node, arena_, &DongViewV2::mediaEventTrampoline, this)) {
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::videoPause(DongNodeHandle video_node) {
    const DongResult vr = arena_.validateHandle(video_node);
    if (vr != DONG_RESULT_OK) return vr;
    syncVideoDomIfNeeded();
    if (!video_ctrl_.pause(video_node, arena_, &DongViewV2::mediaEventTrampoline, this)) {
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::videoSeek(DongNodeHandle video_node, double seconds) {
    const DongResult vr = arena_.validateHandle(video_node);
    if (vr != DONG_RESULT_OK) return vr;
    syncVideoDomIfNeeded();
    if (!video_ctrl_.seek(video_node, seconds, arena_, &DongViewV2::mediaEventTrampoline, this)) {
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::videoGetState(DongNodeHandle video_node,
                                     double* out_current_time,
                                     double* out_duration,
                                     DongBool* out_paused,
                                     DongBool* out_ended) const {
    const DongResult vr = arena_.validateHandle(video_node);
    if (vr != DONG_RESULT_OK) return vr;
    media::VideoPlaybackInfo info{};
    if (!video_ctrl_.getPlaybackInfo(video_node.index, info)) {
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    if (out_current_time) *out_current_time = info.current_time;
    if (out_duration) *out_duration = info.duration;
    if (out_paused) *out_paused = info.paused ? DONG_TRUE : DONG_FALSE;
    if (out_ended) *out_ended = info.ended ? DONG_TRUE : DONG_FALSE;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::enableLiveReload(std::string_view html_file_path) {
    if (html_file_path.empty()) {
        live_reloader_.reset();
        return DONG_RESULT_OK;
    }
    live_reloader_.watchHtmlFile(html_file_path);
    for (const std::string& css_path : watched_css_paths_) {
        live_reloader_.addWatchedAsset(css_path);
    }
    return DONG_RESULT_OK;
}

bool DongViewV2::pollLiveReload() {
    if (!live_reloader_.isEnabled() || !live_reloader_.pollChanged()) {
        return false;
    }
    const std::string html_path = live_reloader_.htmlPath();
    std::string content;
    if (!readLocalTextFile(html_path, {}, content)) {
        return false;
    }
    if (loadHtml(content) != DONG_RESULT_OK) {
        return false;
    }
    live_reloader_.watchHtmlFile(html_path);
    for (const std::string& css_path : watched_css_paths_) {
        live_reloader_.addWatchedAsset(css_path);
    }
    return true;
}

bool DongViewV2::wantsTransparentCanvas() const noexcept {
    if (!arena_.isAlive(root_)) return false;
    const dom::ComputedStyleCore* html_st = styleFor(root_);
    if (html_st) {
        const bool html_has_bg = !html_st->background_color.isTransparent() ||
                                 (!html_st->hasDefaultRare() &&
                                  (!html_st->rare().gradient_stops.empty() ||
                                   html_st->rare().background_image != DONG_ATOM_INVALID));
        if (html_has_bg) return false;
    }
    for (DongNodeHandle c = arena_.firstChild(root_); arena_.isAlive(c); c = arena_.nextSibling(c)) {
        const dom::ElementData* e = arena_.getElement(c);
        if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body)) {
            const dom::ComputedStyleCore* body_st = styleFor(c);
            if (!body_st) return false;
            return body_st->border_radius_16[0] > 0u ||
                   body_st->border_radius_16[1] > 0u ||
                   body_st->border_radius_16[2] > 0u ||
                   body_st->border_radius_16[3] > 0u;
        }
    }
    return false;
}

bool DongViewV2::hasFocusedTextInput() const noexcept {
    if (!arena_.isAlive(focused_node_)) return false;
    const dom::ElementData* e = arena_.getElement(focused_node_);
    if (!e) return false;
    if (e->tag != static_cast<DongAtomId>(dom::BuiltinAtom::Input) &&
        e->tag != static_cast<DongAtomId>(dom::BuiltinAtom::Textarea)) {
        return false;
    }
    if ((e->state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) != 0u) {
        return false;
    }
    return true;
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

DONG_API DongBool dong_view_v2_wants_transparent_canvas(const DongView* view) {
    if (!view) return DONG_FALSE;
    if (view->impl.isStylesDirty()) {
        const_cast<DongView*>(view)->impl.recomputeStyles();
    }
    return view->impl.wantsTransparentCanvas() ? DONG_TRUE : DONG_FALSE;
}

DONG_API DongBool dong_view_v2_has_focused_text_input(const DongView* view) {
    if (!view) return DONG_FALSE;
    return view->impl.hasFocusedTextInput() ? DONG_TRUE : DONG_FALSE;
}

DONG_API DongBool dong_view_v2_tick(DongView* view, double dt_seconds) {
    if (!view) return DONG_FALSE;
    return view->impl.tick(dt_seconds) ? DONG_TRUE : DONG_FALSE;
}

DONG_API DongResult dong_view_v2_set_video_provider(DongView* view,
                                                    const DongVideoProvider* provider) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.setVideoProvider(provider);
}

DONG_API DongResult dong_view_v2_video_play(DongView* view, DongNodeHandle video_node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.videoPlay(video_node);
}

DONG_API DongResult dong_view_v2_video_pause(DongView* view, DongNodeHandle video_node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.videoPause(video_node);
}

DONG_API DongResult dong_view_v2_video_seek(DongView* view,
                                            DongNodeHandle video_node,
                                            double seconds) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.videoSeek(video_node, seconds);
}

DONG_API DongResult dong_view_v2_video_get_state(const DongView* view,
                                                 DongNodeHandle video_node,
                                                 double* out_current_time,
                                                 double* out_duration,
                                                 DongBool* out_paused,
                                                 DongBool* out_ended) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.videoGetState(video_node, out_current_time, out_duration, out_paused, out_ended);
}

DONG_API DongResult dong_view_v2_enable_live_reload(DongView* view, DongStringView html_file_path) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    if (html_file_path.len > 0 && !html_file_path.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string_view sv = (html_file_path.len == 0)
                                    ? std::string_view{}
                                    : std::string_view(html_file_path.ptr, html_file_path.len);
    return view->impl.enableLiveReload(sv);
}

DONG_API DongBool dong_view_v2_poll_live_reload(DongView* view) {
    if (!view) return DONG_FALSE;
    return view->impl.pollLiveReload() ? DONG_TRUE : DONG_FALSE;
}

} // extern "C"
