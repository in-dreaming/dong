#include "dong_runtime_v2.hpp"
#include "dong_parse_utils.hpp"
#include "../../include/dong_platform.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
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

void splitWsTokens(std::string_view s, std::vector<std::string_view>& out) {
    out.clear();
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && isSpace(s[i])) ++i;
        if (i >= s.size()) break;
        const size_t start = i;
        while (i < s.size() && !isSpace(s[i])) ++i;
        out.push_back(s.substr(start, i - start));
    }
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
            pr.list_style_position != DONG_LIST_STYLE_OUTSIDE ||
            pr.border_collapse != DONG_BORDER_COLLAPSE_SEPARATE ||
            std::fabs(pr.border_spacing_x - 2.0f) > 1e-4f ||
            std::fabs(pr.border_spacing_y - 2.0f) > 1e-4f ||
            pr.caption_side != DONG_CAPTION_SIDE_TOP ||
            pr.has_caret_color != 0 ||
            pr.has_accent_color != 0 ||
            pr.color_scheme != DONG_COLOR_SCHEME_NORMAL ||
            pr.tab_size != 8.0f ||
            pr.tab_size_is_px != 0 ||
            pr.text_align_last != DONG_TEXT_ALIGN_LAST_AUTO ||
            pr.font_variant != DONG_FONT_VARIANT_NORMAL ||
            pr.hyphens != DONG_HYPHENS_MANUAL;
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
            cr.border_collapse = pr.border_collapse;
            cr.border_spacing_x = pr.border_spacing_x;
            cr.border_spacing_y = pr.border_spacing_y;
            cr.caption_side = pr.caption_side;
            cr.caret_color = pr.caret_color;
            cr.has_caret_color = pr.has_caret_color;
            cr.accent_color = pr.accent_color;
            cr.has_accent_color = pr.has_accent_color;
            cr.color_scheme = pr.color_scheme;
            cr.tab_size = pr.tab_size;
            cr.tab_size_is_px = pr.tab_size_is_px;
            cr.text_align_last = pr.text_align_last;
            cr.font_variant = pr.font_variant;
            cr.hyphens = pr.hyphens;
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
    std::string_view hidden_v;
    if (arena.getAttr(handle, static_cast<DongAtomId>(B::Hidden), &hidden_v) == DONG_RESULT_OK) {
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
            parse::tryParseFloat(trim(attr_v), num) && num > 0.0f) {
            style.width = dom::CompactLength::px(num);
        }
        if (arena.getAttr(handle, static_cast<DongAtomId>(B::Height), &attr_v) == DONG_RESULT_OK &&
            parse::tryParseFloat(trim(attr_v), num) && num > 0.0f) {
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
        const std::string_view it = trim(input_type);
        if (eqCI(it, "hidden")) {
            style.display = DONG_DISPLAY_NONE;
            return;
        }
        const bool is_cb = eqCI(it, "checkbox");
        const bool is_rad = eqCI(it, "radio");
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
            style.cursor = DONG_CURSOR_TEXT;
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
        style.cursor = DONG_CURSOR_TEXT;
    } else if (tag == static_cast<DongAtomId>(B::Hr)) {
        style.display = DONG_DISPLAY_BLOCK;
        style.height = dom::CompactLength::px(1.0f);
        style.background_color = dom::StyleColor::fromRgba(0xCC, 0xCC, 0xCC, 0xFF);
        style.margin[0] = style.margin[2] = dom::CompactLength::px(8.0f);
    } else if (tag == static_cast<DongAtomId>(B::Table)) {
        style.display = DONG_DISPLAY_TABLE;
    } else if (tag == static_cast<DongAtomId>(B::Caption)) {
        style.display = DONG_DISPLAY_TABLE_CAPTION;
        style.text_align = DONG_TEXT_ALIGN_CENTER;
    } else if (tag == static_cast<DongAtomId>(B::Colgroup)) {
        style.display = DONG_DISPLAY_TABLE_COLUMN_GROUP;
    } else if (tag == static_cast<DongAtomId>(B::Col)) {
        style.display = DONG_DISPLAY_TABLE_COLUMN;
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
        style.display = DONG_DISPLAY_INLINE;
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
    if ((href.size() >= 7 && eqCI(href.substr(0, 7), "http://")) ||
        (href.size() >= 8 && eqCI(href.substr(0, 8), "https://"))) {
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
            const int rc = dong_fs_read_all(fs, resolved.c_str(), &fd);
            if (rc == DONG_FS_OK) {
                if (fd.data && fd.size > 0 && fd.size <= 32u * 1024u * 1024u) {
                    out_content.assign(static_cast<const char*>(fd.data), fd.size);
                    dong_fs_free_data(fs, &fd);
                    return true;
                }
                const bool empty_ok = (fd.size == 0);
                if (fd.data) dong_fs_free_data(fs, &fd);
                return empty_ok;
            }
            if (fd.data) dong_fs_free_data(fs, &fd);
            // Strict VFS sandbox: never fall back to raw std::fopen when a DongFileSystem is registered.
            return false;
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
    if (sz < 0 || sz > 32 * 1024 * 1024) {
        std::fclose(f);
        return false;
    }
    if (sz == 0) {
        std::fclose(f);
        return true;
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

bool didInheritedStyleChange(const dom::ComputedStyleCore& a,
                             const dom::ComputedStyleCore& b) noexcept {
    const uint16_t lh_bits = dom::kStyleFlagHasLineHeight | dom::kStyleFlagLineHeightNum;
    if (a.color != b.color ||
        std::fabs(a.font_size - b.font_size) > 1e-4f ||
        a.font_weight != b.font_weight ||
        a.font_style != b.font_style ||
        a.font_family_atom != b.font_family_atom ||
        a.text_align != b.text_align ||
        a.white_space != b.white_space ||
        a.word_break != b.word_break ||
        a.user_select != b.user_select ||
        a.visibility != b.visibility ||
        a.direction != b.direction ||
        a.pointer_events != b.pointer_events ||
        a.cursor != b.cursor ||
        a.line_height != b.line_height ||
        (a.flags & lh_bits) != (b.flags & lh_bits)) {
        return true;
    }
    if (a.hasDefaultRare() && b.hasDefaultRare()) return false;
    const auto& ra = a.rare();
    const auto& rb = b.rare();
    if (&ra == &rb) return false;
    return std::fabs(ra.letter_spacing - rb.letter_spacing) > 1e-4f ||
           std::fabs(ra.word_spacing - rb.word_spacing) > 1e-4f ||
           std::fabs(ra.text_indent - rb.text_indent) > 1e-4f ||
           ra.text_transform != rb.text_transform ||
           ra.overflow_wrap != rb.overflow_wrap ||
           ra.vertical_align != rb.vertical_align ||
           ra.list_style_type != rb.list_style_type ||
           ra.list_style_position != rb.list_style_position ||
           ra.border_collapse != rb.border_collapse ||
           std::fabs(ra.border_spacing_x - rb.border_spacing_x) > 1e-4f ||
           std::fabs(ra.border_spacing_y - rb.border_spacing_y) > 1e-4f ||
           ra.caption_side != rb.caption_side ||
           std::fabs(ra.tab_size - rb.tab_size) > 1e-4f ||
           ra.tab_size_is_px != rb.tab_size_is_px ||
           ra.text_shadows.size() != rb.text_shadows.size();
}

bool didLayoutStyleChange(const dom::ComputedStyleCore& a,
                          const dom::ComputedStyleCore& b,
                          const GridStyleExtra& ga,
                          const GridStyleExtra& gb) noexcept {
    if (ga != gb) return true;
    const uint16_t lh_bits = dom::kStyleFlagHasLineHeight | dom::kStyleFlagLineHeightNum;
    if (a.display != b.display ||
        a.position != b.position ||
        a.box_sizing != b.box_sizing ||
        a.overflow_x != b.overflow_x ||
        a.overflow_y != b.overflow_y ||
        a.flex_direction != b.flex_direction ||
        a.flex_wrap != b.flex_wrap ||
        a.justify_content != b.justify_content ||
        a.align_items != b.align_items ||
        a.align_self != b.align_self ||
        a.align_content != b.align_content ||
        a.text_align != b.text_align ||
        a.white_space != b.white_space ||
        a.word_break != b.word_break ||
        a.direction != b.direction ||
        std::fabs(a.flex_grow - b.flex_grow) > 1e-4f ||
        std::fabs(a.flex_shrink - b.flex_shrink) > 1e-4f ||
        a.flex_basis != b.flex_basis ||
        a.width != b.width ||
        a.height != b.height ||
        a.row_gap != b.row_gap ||
        a.column_gap != b.column_gap ||
        std::fabs(a.font_size - b.font_size) > 1e-4f ||
        a.font_weight != b.font_weight ||
        a.font_style != b.font_style ||
        a.font_family_atom != b.font_family_atom ||
        a.line_height != b.line_height ||
        (a.flags & lh_bits) != (b.flags & lh_bits) ||
        a.border_style_packed != b.border_style_packed) {
        return true;
    }
    for (int i = 0; i < 4; ++i) {
        if (a.margin[i] != b.margin[i] ||
            a.padding[i] != b.padding[i] ||
            a.border_width_16[i] != b.border_width_16[i]) {
            return true;
        }
    }
    if (a.hasDefaultRare() && b.hasDefaultRare()) return false;
    const auto& ra = a.rare();
    const auto& rb = b.rare();
    if (&ra == &rb) return false;
    for (int i = 0; i < 4; ++i) {
        if (ra.inset[i] != rb.inset[i]) return true;
    }
    return ra.min_width != rb.min_width ||
           ra.max_width != rb.max_width ||
           ra.min_height != rb.min_height ||
           ra.max_height != rb.max_height ||
           std::fabs(ra.aspect_ratio - rb.aspect_ratio) > 1e-4f ||
           ra.order != rb.order ||
           ra.justify_items != rb.justify_items ||
           ra.justify_self != rb.justify_self ||
           ra.has_justify_items != rb.has_justify_items ||
           ra.has_justify_self != rb.has_justify_self ||
           std::fabs(ra.letter_spacing - rb.letter_spacing) > 1e-4f ||
           std::fabs(ra.word_spacing - rb.word_spacing) > 1e-4f ||
           std::fabs(ra.text_indent - rb.text_indent) > 1e-4f ||
           ra.text_transform != rb.text_transform ||
           ra.overflow_wrap != rb.overflow_wrap ||
           ra.vertical_align != rb.vertical_align ||
           std::fabs(ra.tab_size - rb.tab_size) > 1e-4f ||
           ra.tab_size_is_px != rb.tab_size_is_px ||
           ra.line_clamp != rb.line_clamp ||
           ra.table_layout != rb.table_layout ||
           ra.border_collapse != rb.border_collapse ||
           std::fabs(ra.border_spacing_x - rb.border_spacing_x) > 1e-4f ||
           std::fabs(ra.border_spacing_y - rb.border_spacing_y) > 1e-4f ||
           ra.caption_side != rb.caption_side ||
           ra.content_atom != rb.content_atom;
}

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
    if (k == DONG_NODE_PSEUDO_ELEMENT || k == DONG_NODE_COMMENT) {
        return;
    }
    DongNodeHandle c = arena.firstChild(node);
    while (c.generation != 0u) {
        collectTextRec(arena, c, out);
        c = arena.nextSibling(c);
    }
}

} // namespace

// ============================================================================
// DongViewV2 lifecycle & memory closure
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
    if (taffy_) {
        dong_taffy_clear(taffy_);
    }
    fixed_viewport_root_tn_ = DONG_TAFFY_INVALID_NODE;
    fixed_viewport_children_cache_.clear();
    fixed_root_slots_.clear();
    fixed_vp_last_w_ = 0;
    fixed_vp_last_h_ = 0;

    video_ctrl_.reset();
    anim_ctrl_.reset();
    arena_ = dom::DOMArena{};
    stylesheet_.clear();
    inline_styles_.clear();
    styles_.assign(1, dom::ComputedStyleCore{});
    base_styles_.assign(1, dom::ComputedStyleCore{});
    grid_extras_.assign(1, GridStyleExtra{});
    has_style_.assign(1, 0);
    slot_generation_.assign(1, 0);
    slot_inline_range_.assign(1, 0);
    slot_is_stylesheet_.assign(1, 0);
    slot_has_pct_calc_.assign(1, 0);
    slot_calc_basis_w_.assign(1, 0.0f);
    slot_calc_basis_h_.assign(1, 0.0f);

    taffy_nodes_.assign(1, DONG_TAFFY_INVALID_NODE);
    slot_measure_ctx_.clear();
    slot_measure_ctx_.resize(1);
    taffy_children_cache_.assign(1, {});
    taffy_has_context_.assign(1, 0);
    taffy_style_dirty_.assign(1, 1);
    taffy_was_flex_item_.assign(1, 0);
    taffy_was_fixed_.assign(1, 0);
    slot_anon_rows_.clear();
    slot_anon_rows_.resize(1);
    slot_ifc_leaves_.clear();
    slot_ifc_leaves_.resize(1);

    cached_layouts_.assign(1, DongTaffyLayout{});
    has_layout_.assign(1, 0);
    abs_boxes_.assign(1, AbsBox{});
    scroll_offsets_.clear();
    anon_row_bindings_.clear();
    table_bindings_.clear();
    inline_runs_.clear();
    inline_run_by_slot_.assign(1, 0);
    inline_secondary_member_.assign(1, 0);
    watched_css_paths_.clear();

    focused_node_ = DONG_NODE_HANDLE_INVALID;
    modal_dialog_ = DONG_NODE_HANDLE_INVALID;
    hovered_node_ = DONG_NODE_HANDLE_INVALID;
    active_node_ = DONG_NODE_HANDLE_INVALID;
    open_select_ = DONG_NODE_HANDLE_INVALID;
    drag_selection_node_ = DONG_NODE_HANDLE_INVALID;
    select_highlight_idx_ = -1;
    select_popup_scroll_y_ = 0.0f;
    caret_pos_ = 0;
    sel_anchor_ = 0;
    input_scroll_x_ = 0.0f;
    dragging_text_selection_ = false;
    ime_comp_text_.clear();
    ime_comp_cursor_chars_ = 0;
    ime_comp_sel_len_chars_ = 0;
    ime_has_composition_ = false;
    mouse_buttons_ = 0;

    root_font_size_ = 16.0f;
    has_link_stylesheets_ = false;
    loaded_link_stylesheets_ = false;
    video_dom_dirty_ = true;
    had_initial_cascade_ = false;
    had_initial_layout_ = false;
    full_styles_dirty_ = true;
    force_full_taffy_sync_ = true;
    last_style_recalc_count_ = 0;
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
        full_styles_dirty_ = true;
        styles_dirty_ = true;
        force_full_taffy_sync_ = true;
        layout_dirty_ = true;
        dirty_ = true;
    } else {
        layout_dirty_ = true;
        dirty_ = true;
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::setColorScheme(bool is_dark) {
    if (prefer_dark_ != is_dark) {
        prefer_dark_ = is_dark;
        full_styles_dirty_ = true;
        styles_dirty_ = true;
        dirty_ = true;
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::setResourceRoot(std::string_view root_utf8) {
    resource_root_.assign(root_utf8);
    video_dom_dirty_ = true;
    if (has_link_stylesheets_ && !loaded_link_stylesheets_ && arena_.isAlive(document_)) {
        collectStylesheetsFromDom();
        markFullStylesDirty();
    }
    return DONG_RESULT_OK;
}

void DongViewV2::collectStylesheetsRecursive(DongNodeHandle node) {
    if (!arena_.isAlive(node)) return;
    const DongNodeKind kind = arena_.nodeKind(node);
    if (kind == DONG_NODE_ELEMENT) {
        ensureStyleSlots(node.index);
        slot_generation_[node.index] = node.generation;
        if (const dom::ElementData* e = arena_.getElement(node)) {
            if (e->inline_style_offset != 0) {
                slot_inline_range_[node.index] = e->inline_style_offset;
            }
            using B = dom::BuiltinAtom;
            if (e->tag == static_cast<DongAtomId>(B::Link)) {
                slot_is_stylesheet_[node.index] = 1;
                std::string_view rel_v;
                std::string_view href_v;
                if (arena_.getAttr(node, static_cast<DongAtomId>(B::Rel), &rel_v) == DONG_RESULT_OK &&
                    arena_.getAttr(node, static_cast<DongAtomId>(B::Href), &href_v) == DONG_RESULT_OK &&
                    !href_v.empty()) {
                    bool is_sheet = false;
                    std::vector<std::string_view> rel_toks;
                    splitWsTokens(rel_v, rel_toks);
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
                slot_is_stylesheet_[node.index] = 1;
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
    watched_css_paths_.clear();
    std::fill(slot_is_stylesheet_.begin(), slot_is_stylesheet_.end(), 0u);
    has_link_stylesheets_ = false;
    loaded_link_stylesheets_ = false;
    collectStylesheetsRecursive(document_);
    ++font_faces_epoch_;
}

void DongViewV2::applyInitialAutofocus() {
    const DongAtomId af_atom = arena_.atoms().find("autofocus");
    if (af_atom == DONG_ATOM_INVALID || !arena_.isAlive(document_)) return;

    std::vector<DongNodeHandle> stack;
    for (DongNodeHandle c = arena_.lastChild(document_); arena_.isAlive(c); c = arena_.prevSibling(c)) {
        stack.push_back(c);
    }
    while (!stack.empty()) {
        const DongNodeHandle n = stack.back();
        stack.pop_back();
        if (arena_.nodeKind(n) == DONG_NODE_ELEMENT) {
            if (isSubtreeInertOrHidden(n)) continue;
            if (const dom::ElementData* e = arena_.getElement(n)) {
                if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Dialog) &&
                    (e->state_flags & dom::kElemStateOpen) == 0u) {
                    continue;
                }
                std::string_view av;
                if (arena_.getAttr(n, af_atom, &av) == DONG_RESULT_OK &&
                    (e->state_flags & dom::kElemStateDisabled) == 0u) {
                    (void)setFocusInternal(n, true);
                    return;
                }
            }
        }
        for (DongNodeHandle c = arena_.lastChild(n); arena_.isAlive(c); c = arena_.prevSibling(c)) {
            stack.push_back(c);
        }
    }
}

DongResult DongViewV2::loadHtml(std::string_view html_utf8) {
    resetDocumentAndStyles();
    DongNodeHandle parsed_doc = DONG_NODE_HANDLE_INVALID;
    const dom::ParseResult res =
        dom::parseHtmlIntoArena(html_utf8, arena_, nullptr, &inline_styles_, &parsed_doc);
    if (!res.ok || !arena_.isAlive(parsed_doc)) {
        return DONG_RESULT_ERR_INTERNAL;
    }
    arena_.destroyNode(document_);
    document_ = parsed_doc;
    refreshRootHandle();
    collectStylesheetsFromDom();
    applyInitialAutofocus();
    full_styles_dirty_ = true;
    styles_dirty_ = true;
    force_full_taffy_sync_ = true;
    layout_dirty_ = true;
    dirty_ = true;
    return DONG_RESULT_OK;
}

void DongViewV2::ensureStyleSlots(uint32_t slot) {
    if (slot >= styles_.size()) {
        const size_t n = static_cast<size_t>(slot) + 1u;
        styles_.resize(n);
        base_styles_.resize(n);
        grid_extras_.resize(n);
        has_style_.resize(n, 0);
        slot_generation_.resize(n, 0);
        slot_inline_range_.resize(n, 0);
        slot_is_stylesheet_.resize(n, 0);
        slot_has_pct_calc_.resize(n, 0);
        slot_calc_basis_w_.resize(n, 0.0f);
        slot_calc_basis_h_.resize(n, 0.0f);
    }
}

void DongViewV2::ensureLayoutSlots(uint32_t slot) {
    if (slot >= taffy_nodes_.size()) {
        const size_t n = static_cast<size_t>(slot) + 1u;
        taffy_nodes_.resize(n, DONG_TAFFY_INVALID_NODE);
        slot_measure_ctx_.resize(n);
        taffy_children_cache_.resize(n);
        taffy_has_context_.resize(n, 0);
        taffy_style_dirty_.resize(n, 1);
        taffy_was_flex_item_.resize(n, 0);
        taffy_was_fixed_.resize(n, 0);
        slot_anon_rows_.resize(n);
        slot_ifc_leaves_.resize(n);
        cached_layouts_.resize(n, DongTaffyLayout{});
        has_layout_.resize(n, 0);
        abs_boxes_.resize(n, AbsBox{});
        inline_run_by_slot_.resize(n, 0);
        inline_secondary_member_.resize(n, 0);
    }
}

void DongViewV2::releaseSlotTaffyNodes(uint32_t slot) noexcept {
    if (slot >= taffy_nodes_.size()) return;
    if (taffy_) {
        if (taffy_nodes_[slot] != DONG_TAFFY_INVALID_NODE) {
            (void)dong_taffy_remove(taffy_, taffy_nodes_[slot]);
            taffy_nodes_[slot] = DONG_TAFFY_INVALID_NODE;
        }
        for (auto& ar : slot_anon_rows_[slot]) {
            if (ar.tn != DONG_TAFFY_INVALID_NODE) {
                (void)dong_taffy_remove(taffy_, ar.tn);
            }
        }
        for (auto& lf : slot_ifc_leaves_[slot]) {
            if (lf.tn != DONG_TAFFY_INVALID_NODE) {
                (void)dong_taffy_remove(taffy_, lf.tn);
            }
        }
    }
    slot_anon_rows_[slot].clear();
    slot_ifc_leaves_[slot].clear();
    taffy_children_cache_[slot].clear();
    taffy_has_context_[slot] = 0;
    taffy_style_dirty_[slot] = 1;
    taffy_was_flex_item_[slot] = 0;
    taffy_was_fixed_[slot] = 0;
    has_layout_[slot] = 0;
    cached_layouts_[slot] = DongTaffyLayout{};
    abs_boxes_[slot] = AbsBox{};
    if (slot < inline_run_by_slot_.size()) {
        inline_run_by_slot_[slot] = 0;
        inline_secondary_member_[slot] = 0;
    }
}

void DongViewV2::purgeSlotCacheSingle(uint32_t slot) noexcept {
    if (slot == 0) return;
    if (slot < slot_inline_range_.size() && slot_inline_range_[slot] != 0) {
        uint32_t range_slot = slot_inline_range_[slot];
        inline_styles_.freeRange(range_slot);
        slot_inline_range_[slot] = 0;
    }
    if (slot < has_style_.size()) {
        has_style_[slot] = 0;
        styles_[slot] = dom::ComputedStyleCore{};
        base_styles_[slot] = dom::ComputedStyleCore{};
        grid_extras_[slot] = GridStyleExtra{};
        slot_generation_[slot] = 0;
        slot_is_stylesheet_[slot] = 0;
        slot_has_pct_calc_[slot] = 0;
        slot_calc_basis_w_[slot] = 0.0f;
        slot_calc_basis_h_[slot] = 0.0f;
    }
    releaseSlotTaffyNodes(slot);
    scroll_offsets_.erase(slot);
}

void DongViewV2::purgeDeadSlotCaches() {
    const size_t max_slot = std::max(styles_.size(), taffy_nodes_.size());
    bool any_dead_stylesheet = false;
    bool any_dead_layout = false;

    for (uint32_t slot = 1; slot < static_cast<uint32_t>(max_slot); ++slot) {
        const uint32_t tracked_gen = (slot < slot_generation_.size()) ? slot_generation_[slot] : 0u;
        const bool had_taffy = (slot < taffy_nodes_.size() &&
                                (taffy_nodes_[slot] != DONG_TAFFY_INVALID_NODE ||
                                 !slot_anon_rows_[slot].empty() ||
                                 !slot_ifc_leaves_[slot].empty()));
        const bool had_st = (slot < has_style_.size() && has_style_[slot] != 0);
        const bool had_inl = (slot < slot_inline_range_.size() && slot_inline_range_[slot] != 0);
        if (tracked_gen == 0u && !had_taffy && !had_st && !had_inl) continue;

        const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
        if (!hdr || (tracked_gen != 0u && hdr->generation != tracked_gen)) {
            if (slot < slot_is_stylesheet_.size() && slot_is_stylesheet_[slot] != 0) {
                any_dead_stylesheet = true;
            }
            if (had_taffy) {
                any_dead_layout = true;
            }
            purgeSlotCacheSingle(slot);
            if (hdr) {
                // Slot was immediately recycled for a brand-new node; record new generation & inline range.
                ensureStyleSlots(slot);
                slot_generation_[slot] = hdr->generation;
                if (const dom::ElementData* e = arena_.elementBySlot(slot); e && e->inline_style_offset != 0) {
                    slot_inline_range_[slot] = e->inline_style_offset;
                }
            }
        }
    }

    // Prune listeners referencing dead/destroyed DOM handles.
    if (!listeners_.empty()) {
        listeners_.erase(
            std::remove_if(listeners_.begin(), listeners_.end(),
                           [this](const EventListenerV2& l) noexcept { return !arena_.isAlive(l.node); }),
            listeners_.end());
    }

    // Clear stale interactive handles.
    if (focused_node_.index != 0 && !arena_.isAlive(focused_node_)) {
        focused_node_ = DONG_NODE_HANDLE_INVALID;
        caret_pos_ = sel_anchor_ = 0;
        input_scroll_x_ = 0.0f;
        ime_comp_text_.clear();
        ime_has_composition_ = false;
    }
    if (modal_dialog_.index != 0 && !arena_.isAlive(modal_dialog_)) {
        modal_dialog_ = DONG_NODE_HANDLE_INVALID;
    }
    if (hovered_node_.index != 0 && !arena_.isAlive(hovered_node_)) {
        hovered_node_ = DONG_NODE_HANDLE_INVALID;
    }
    if (active_node_.index != 0 && !arena_.isAlive(active_node_)) {
        active_node_ = DONG_NODE_HANDLE_INVALID;
    }
    if (open_select_.index != 0 && !arena_.isAlive(open_select_)) {
        closeSelectPopup();
    }
    if (drag_selection_node_.index != 0 && !arena_.isAlive(drag_selection_node_)) {
        drag_selection_node_ = DONG_NODE_HANDLE_INVALID;
        dragging_text_selection_ = false;
    }

    if (any_dead_stylesheet) {
        collectStylesheetsFromDom();
        full_styles_dirty_ = true;
        styles_dirty_ = true;
        layout_dirty_ = true;
    }
    if (any_dead_layout) {
        layout_dirty_ = true;
    }
}

void DongViewV2::purgeSubtreeCaches(DongNodeHandle root_node) {
    if (!arena_.isAlive(root_node)) return;
    bool removed_stylesheet = false;
    std::vector<uint32_t> stack;
    stack.push_back(root_node.index);
    while (!stack.empty()) {
        const uint32_t s = stack.back();
        stack.pop_back();
        const dom::NodeHeader* h = arena_.headerBySlot(s);
        if (!h) continue;
        for (uint32_t c = h->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            stack.push_back(c);
            c = ch ? ch->next_sibling : 0;
        }
        if (const dom::ElementData* e = arena_.elementBySlot(s)) {
            if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Style) ||
                e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Link)) {
                removed_stylesheet = true;
            }
            if (e->inline_style_offset != 0) {
                uint32_t range_slot = e->inline_style_offset;
                inline_styles_.freeRange(range_slot);
                if (dom::ElementData* me = arena_.getElement(arena_.handleBySlot(s))) {
                    me->inline_style_offset = 0;
                }
            }
            if (s < slot_inline_range_.size()) slot_inline_range_[s] = 0;
        }
        purgeSlotCacheSingle(s);
    }
    if (!listeners_.empty()) {
        listeners_.erase(
            std::remove_if(listeners_.begin(), listeners_.end(),
                           [this](const EventListenerV2& l) noexcept { return !arena_.isAlive(l.node); }),
            listeners_.end());
    }
    if (removed_stylesheet) {
        full_styles_dirty_ = true;
    }
    layout_dirty_ = true;
}

bool DongViewV2::subtreeContainsStyleOrLink(DongNodeHandle root_node) const noexcept {
    if (!arena_.isAlive(root_node)) return false;
    std::vector<uint32_t> stack;
    stack.push_back(root_node.index);
    while (!stack.empty()) {
        const uint32_t s = stack.back();
        stack.pop_back();
        const dom::NodeHeader* h = arena_.headerBySlot(s);
        if (!h) continue;
        if (const dom::ElementData* e = arena_.elementBySlot(s)) {
            if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Style) ||
                e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Link)) {
                return true;
            }
        }
        for (uint32_t c = h->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            stack.push_back(c);
            c = ch ? ch->next_sibling : 0;
        }
    }
    return false;
}

void DongViewV2::clearNodeCaches(uint32_t slot) noexcept {
    purgeSlotCacheSingle(slot);
    // Also sweep any destroyed descendant slots whose caches are still populated.
    purgeDeadSlotCaches();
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
    slot_generation_[node.index] = node.generation;
    arena_.setStyleIndex(node, node.index);
    return &styles_[node.index];
}

// ============================================================================
// Pseudo-element cascade & Incremental Style Engine
// ============================================================================

bool DongViewV2::resolvePseudoElementStyle(DongNodeHandle host,
                                           uint8_t pseudo_kind,
                                           dom::ComputedStyleCore& out_style) const {
    if (!arena_.isAlive(host) || arena_.nodeKind(host) != DONG_NODE_ELEMENT) return false;
    dom::AncestorBloomFilter bloom = buildAncestorBloom(arena_, host);
    std::vector<dom::MatchedRule> matched;
    stylesheet_.collectMatchingPseudoRules(
        arena_, host, pseudo_kind, bloom, matched,
        static_cast<float>(viewport_w_), static_cast<float>(viewport_h_), prefer_dark_);
    if (matched.empty()) return false;

    dom::ComputedStyleCore pstyle{};
    const dom::ComputedStyleCore* host_st = styleFor(host);
    if (host_st) {
        inheritFromParent(*host_st, pstyle);
    }
    if (pseudo_kind == DONG_PSEUDO_BACKDROP) {
        pstyle.background_color = dom::StyleColor{DONG_RGBA8(0, 0, 0, 128)};
    } else if (pseudo_kind == DONG_PSEUDO_SELECTION) {
        pstyle.background_color = dom::StyleColor::fromRgba(0x1E, 0x88, 0xE5, 0x80);
    } else if (pseudo_kind == DONG_PSEUDO_PLACEHOLDER) {
        pstyle.color = dom::StyleColor::fromRgba(0x88, 0x88, 0x88, 0xFF);
    } else {
        pstyle.display = DONG_DISPLAY_INLINE;
    }
    pstyle.flags |= dom::kStyleFlagIsPseudo;

    dom::StyleResolveContext rctx{};
    rctx.parent_font_size = host_st ? host_st->font_size : 16.0f;
    rctx.root_font_size = root_font_size_;
    rctx.viewport_w = static_cast<float>(viewport_w_);
    rctx.viewport_h = static_cast<float>(viewport_h_);
    rctx.percent_basis_w = rctx.viewport_w;
    rctx.percent_basis_h = rctx.viewport_h;
    rctx.parent_style = host_st;
    rctx.custom_props = stylesheet_.customProps().empty() ? nullptr : &stylesheet_.customProps();

    const auto& decls = stylesheet_.declarations();
    const std::string_view sheet_str = stylesheet_.stringArena();
    auto& mut_atoms = const_cast<dom::AtomTable&>(arena_.atoms());
    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (!d.isImportant()) dom::applyDeclaration(d, sheet_str, mut_atoms, pstyle, &rctx);
        }
    }
    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (d.isImportant()) dom::applyDeclaration(d, sheet_str, mut_atoms, pstyle, &rctx);
        }
    }
    out_style = std::move(pstyle);
    return true;
}

uint32_t DongViewV2::modalBackdropRgba8() const {
    constexpr uint32_t kDefaultBackdrop = DONG_RGBA8(0, 0, 0, 128);
    if (!arena_.isAlive(modal_dialog_)) return kDefaultBackdrop;
    dom::ComputedStyleCore bstyle{};
    if (!resolvePseudoElementStyle(modal_dialog_, DONG_PSEUDO_BACKDROP, bstyle)) {
        return kDefaultBackdrop;
    }
    return bstyle.background_color.rgba8;
}

bool DongViewV2::syncPseudoElement(DongNodeHandle host,
                                   uint32_t host_slot,
                                   uint8_t pseudo_kind,
                                   dom::AncestorBloomFilter ancestor_bloom,
                                   const dom::StyleResolveContext& rctx) {
    const DongAtomId pseudo_tag =
        arena_.atoms().intern(pseudo_kind == DONG_PSEUDO_BEFORE ? "::before" : "::after");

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

    auto removeExisting = [&]() -> bool {
        if (arena_.isAlive(existing)) {
            purgeSubtreeCaches(existing);
            (void)arena_.destroyNode(existing);
            return true;
        }
        return false;
    };

    if (host_slot >= has_style_.size() || !has_style_[host_slot] ||
        styles_[host_slot].display == DONG_DISPLAY_NONE) {
        return removeExisting();
    }

    std::vector<dom::MatchedRule> matched;
    stylesheet_.collectMatchingPseudoRules(
        arena_, host, pseudo_kind, ancestor_bloom, matched,
        static_cast<float>(viewport_w_), static_cast<float>(viewport_h_), prefer_dark_);
    if (matched.empty()) {
        return removeExisting();
    }

    dom::ComputedStyleCore pstyle{};
    inheritFromParent(styles_[host_slot], pstyle);
    pstyle.display = DONG_DISPLAY_INLINE;
    pstyle.flags |= dom::kStyleFlagIsPseudo;

    dom::StyleResolveContext pctx = rctx;
    pctx.parent_font_size = styles_[host_slot].font_size;
    pctx.parent_style = &styles_[host_slot];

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
        return removeExisting();
    }

    const std::string_view content_raw = arena_.atoms().resolve(pstyle.rare().content_atom);
    bool generates_box = false;
    std::string decoded_utf8;
    if (!dom::decodeCssContentString(content_raw, generates_box, decoded_utf8) || !generates_box) {
        return removeExisting();
    }

    if ((pstyle.position == DONG_POSITION_ABSOLUTE || pstyle.position == DONG_POSITION_FIXED) &&
        pstyle.display == DONG_DISPLAY_INLINE) {
        pstyle.display = DONG_DISPLAY_BLOCK;
    }

    bool layout_changed = false;
    DongNodeHandle pseudo = existing;
    if (!arena_.isAlive(pseudo)) {
        pseudo = arena_.createPseudoElement(pseudo_tag);
        if (!arena_.isAlive(pseudo)) return false;
        if (pseudo_kind == DONG_PSEUDO_BEFORE) {
            const DongNodeHandle fc = arena_.firstChild(host);
            if (arena_.isAlive(fc)) (void)arena_.insertBefore(host, pseudo, fc);
            else (void)arena_.appendChild(host, pseudo);
        } else {
            (void)arena_.appendChild(host, pseudo);
        }
        layout_changed = true;
    }

    ensureStyleSlots(pseudo.index);
    ensureLayoutSlots(pseudo.index);
    slot_generation_[pseudo.index] = pseudo.generation;
    const GridStyleExtra empty_grid{};
    if (!has_style_[pseudo.index] ||
        didLayoutStyleChange(styles_[pseudo.index], pstyle, empty_grid, empty_grid)) {
        layout_changed = true;
        taffy_style_dirty_[pseudo.index] = 1;
    }
    base_styles_[pseudo.index] = pstyle;
    styles_[pseudo.index] = std::move(pstyle);
    has_style_[pseudo.index] = 1;
    arena_.setStyleIndex(pseudo, pseudo.index);

    if (!decoded_utf8.empty()) {
        const DongNodeHandle tc = arena_.firstChild(pseudo);
        if (arena_.isAlive(tc) && arena_.nodeKind(tc) == DONG_NODE_TEXT) {
            std::string_view cur_txt;
            if (arena_.getText(tc, &cur_txt) != DONG_RESULT_OK || cur_txt != decoded_utf8) {
                (void)arena_.setText(tc, decoded_utf8);
                layout_changed = true;
            }
        } else {
            purgeSubtreeCaches(pseudo);
            (void)arena_.clearChildren(pseudo);
            const DongNodeHandle nt = arena_.createText(decoded_utf8);
            if (arena_.isAlive(nt)) {
                ensureStyleSlots(nt.index);
                slot_generation_[nt.index] = nt.generation;
                (void)arena_.appendChild(pseudo, nt);
            }
            layout_changed = true;
        }
    } else if (arena_.isAlive(arena_.firstChild(pseudo))) {
        const DongNodeHandle fc = arena_.firstChild(pseudo);
        if (arena_.isAlive(fc)) purgeSubtreeCaches(fc);
        (void)arena_.clearChildren(pseudo);
        layout_changed = true;
    }
    (void)arena_.clearDirty(pseudo, dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyPaint);
    return layout_changed;
}

bool DongViewV2::computeSingleElementStyle(
    uint32_t slot,
    uint32_t parent_style_slot,
    dom::AncestorBloomFilter ancestor_bloom,
    const std::unordered_map<std::string, std::string>* inherited_vars,
    const std::unordered_map<std::string, std::string>*& out_child_vars,
    std::unordered_map<std::string, std::string>& local_vars_storage,
    float override_basis_w,
    float override_basis_h) {
    ensureStyleSlots(slot);
    ensureLayoutSlots(slot);

    const DongNodeHandle handle = arena_.handleBySlot(slot);
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return false;
    slot_generation_[slot] = hdr->generation;

    dom::ComputedStyleCore style{};
    float parent_fs = 16.0f;
    float basis_w = (override_basis_w >= 0.0f) ? override_basis_w : static_cast<float>(viewport_w_);
    float basis_h = (override_basis_h >= 0.0f) ? override_basis_h : static_cast<float>(viewport_h_);
    const dom::ComputedStyleCore* parent_st_ptr = nullptr;
    if (parent_style_slot != 0 && parent_style_slot < has_style_.size() && has_style_[parent_style_slot]) {
        const dom::ComputedStyleCore& ps = styles_[parent_style_slot];
        parent_st_ptr = &ps;
        inheritFromParent(ps, style);
        parent_fs = ps.font_size;
        if (override_basis_w < 0.0f) {
            if (parent_style_slot < abs_boxes_.size() && abs_boxes_[parent_style_slot].valid &&
                had_initial_layout_) {
                const AbsBox& pb = abs_boxes_[parent_style_slot];
                basis_w = std::max(0.0f, pb.w - pb.padding[1] - pb.padding[3] - pb.border[1] - pb.border[3]);
                basis_h = std::max(0.0f, pb.h - pb.padding[0] - pb.padding[2] - pb.border[0] - pb.border[2]);
            } else {
                if (ps.width.isPx() && ps.width.value() > 0.0f) basis_w = ps.width.value();
                if (ps.height.isPx() && ps.height.value() > 0.0f) basis_h = ps.height.value();
            }
        }
    }

    dom::ComputedStyleCore ua_style = style;
    const dom::ElementData* elem = arena_.elementBySlot(slot);
    if (elem) {
        if (elem->inline_style_offset != 0) {
            slot_inline_range_[slot] = elem->inline_style_offset;
        }
        applyUaDefaults(arena_, handle, *elem, arena_.atoms(), ua_style);
        style = ua_style;
    }

    GridStyleExtra prev_grid = std::move(grid_extras_[slot]);
    GridStyleExtra& g = grid_extras_[slot];
    g = GridStyleExtra{};

    std::vector<dom::MatchedRule> matched;
    stylesheet_.collectMatchingRules(
        arena_, handle, ancestor_bloom, matched, nullptr,
        static_cast<float>(viewport_w_), static_cast<float>(viewport_h_), prefer_dark_);

    dom::PropertyBitset imp_mask{};
    const auto& decls = stylesheet_.declarations();
    const auto& cp_entries = stylesheet_.customPropEntries();
    const std::string_view sheet_str = stylesheet_.stringArena();

    out_child_vars = inherited_vars;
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
        local_vars_storage.clear();
        if (inherited_vars && !inherited_vars->empty()) {
            local_vars_storage = *inherited_vars;
        }
        for (const dom::MatchedRule& mr : matched) {
            const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
            for (uint16_t k = 0; k < r.custom_prop_count; ++k) {
                const auto& ce = cp_entries[r.custom_prop_offset + k];
                if (ce.name_offset + ce.name_len <= sheet_str.size() &&
                    ce.val_offset + ce.val_len <= sheet_str.size()) {
                    local_vars_storage[std::string(sheet_str.substr(ce.name_offset, ce.name_len))] =
                        std::string(sheet_str.substr(ce.val_offset, ce.val_len));
                }
            }
        }
        if (has_inline_vars) {
            std::vector<dom::RawDeclaration> raws;
            dom::tokenizeDeclarations(inline_style_raw, raws);
            for (const auto& rd : raws) {
                if (rd.name.size() > 2 && rd.name[0] == '-' && rd.name[1] == '-') {
                    local_vars_storage[std::string(rd.name)] = std::string(rd.value);
                }
            }
        }
        out_child_vars = &local_vars_storage;
    }

    bool used_pct_calc = false;
    dom::StyleResolveContext rctx{};
    rctx.parent_font_size = parent_fs;
    rctx.root_font_size = root_font_size_;
    rctx.viewport_w = static_cast<float>(viewport_w_);
    rctx.viewport_h = static_cast<float>(viewport_h_);
    rctx.percent_basis_w = basis_w;
    rctx.percent_basis_h = basis_h;
    rctx.custom_props = (out_child_vars && !out_child_vars->empty()) ? out_child_vars : nullptr;
    rctx.parent_style = parent_st_ptr;
    rctx.ua_style = &ua_style;
    rctx.out_used_pct_calc = &used_pct_calc;

    auto applyDeclWithExtras = [&](const dom::CSSDeclaration& d, std::string_view arena_str) {
        if (d.value_kind == dom::DeclValueKind::GlobalKeyword && isGridRawProperty(d.prop_id)) {
            if (d.v.enum_val == 1u && parent_style_slot < grid_extras_.size()) {
                g = grid_extras_[parent_style_slot];
            } else {
                g = GridStyleExtra{};
            }
            return;
        }
        const std::string_view raw =
            (d.value_kind == dom::DeclValueKind::RawString &&
             d.raw_offset <= arena_str.size() &&
             d.v.raw_len <= arena_str.size() - d.raw_offset)
                ? arena_str.substr(d.raw_offset, d.v.raw_len)
                : std::string_view{};
        if (isGridRawProperty(d.prop_id) && !raw.empty()) {
            applyGridRawDecl(slot, d.prop_id, raw, rctx, style.font_size);
        } else {
            dom::applyDeclaration(d, arena_str, arena_.atoms(), style, &rctx);
        }
    };

    for (const dom::MatchedRule& mr : matched) {
        const dom::CSSRuleV2& r = stylesheet_.rules()[mr.rule_index];
        for (uint32_t k = 0; k < r.decl_count; ++k) {
            const dom::CSSDeclaration& d = decls[r.decl_offset + k];
            if (!d.isImportant()) applyDeclWithExtras(d, sheet_str);
        }
    }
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
    if (elem && elem->inline_style_offset != 0) {
        const dom::InlineDeclRange ir = inline_styles_.range(elem->inline_style_offset);
        for (uint32_t k = 0; k < ir.count; ++k) {
            const dom::CSSDeclaration& d = inline_styles_.decls[ir.offset + k];
            if (d.prop_id == DONG_PROP_NONE) continue;
            if (!d.isImportant() && !imp_mask.test(d.prop_id)) {
                applyDeclWithExtras(d, inline_styles_.string_arena);
            }
        }
        for (uint32_t k = 0; k < ir.count; ++k) {
            const dom::CSSDeclaration& d = inline_styles_.decls[ir.offset + k];
            if (d.prop_id == DONG_PROP_NONE) continue;
            if (d.isImportant()) applyDeclWithExtras(d, inline_styles_.string_arena);
        }
    }

    if ((style.position == DONG_POSITION_ABSOLUTE || style.position == DONG_POSITION_FIXED) &&
        style.display == DONG_DISPLAY_INLINE) {
        style.display = DONG_DISPLAY_BLOCK;
    }

    if (elem && elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) &&
        style.font_size > 0.0f) {
        root_font_size_ = style.font_size;
    }

    slot_has_pct_calc_[slot] = used_pct_calc ? 1u : 0u;
    slot_calc_basis_w_[slot] = basis_w;
    slot_calc_basis_h_[slot] = basis_h;

    const bool had_prev = (has_style_[slot] != 0);
    bool layout_changed = !had_prev || didLayoutStyleChange(base_styles_[slot], style, prev_grid, g);

    base_styles_[slot] = style;
    styles_[slot] = std::move(style);
    has_style_[slot] = 1;
    arena_.setStyleIndex(handle, slot);
    ++last_style_recalc_count_;

    if (syncPseudoElement(handle, slot, DONG_PSEUDO_BEFORE, ancestor_bloom, rctx)) {
        layout_changed = true;
    }
    if (syncPseudoElement(handle, slot, DONG_PSEUDO_AFTER, ancestor_bloom, rctx)) {
        layout_changed = true;
    }

    if (layout_changed) {
        taffy_style_dirty_[slot] = 1;
        (void)arena_.markDirty(handle, dom::kNodeFlagDirtyLayout);
        layout_dirty_ = true;
    }
    (void)arena_.clearDirty(handle, dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyPaint);
    return layout_changed;
}

void DongViewV2::recomputeSubtreeStyles(
    uint32_t slot,
    uint32_t parent_style_slot,
    dom::AncestorBloomFilter ancestor_bloom,
    const std::unordered_map<std::string, std::string>* inherited_vars,
    bool force_subtree,
    std::vector<uint32_t>& dirty_styled_slots) {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr) return;
    ensureStyleSlots(slot);
    slot_generation_[slot] = hdr->generation;

    if (hdr->kind == DONG_NODE_DOCUMENT || hdr->kind == DONG_NODE_DOCUMENT_FRAGMENT) {
        (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyPaint);
        for (uint32_t c = hdr->first_child; c != 0; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            const uint32_t next = ch ? ch->next_sibling : 0;
            recomputeSubtreeStyles(c, parent_style_slot, ancestor_bloom, inherited_vars,
                                   force_subtree, dirty_styled_slots);
            c = next;
        }
        return;
    }

    if (hdr->kind == DONG_NODE_TEXT) {
        if ((hdr->flags & dom::kNodeFlagDirtyLayout) != 0) {
            layout_dirty_ = true;
        }
        (void)arena_.clearDirty(arena_.handleBySlot(slot), dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyPaint);
        return;
    }

    if (hdr->kind != DONG_NODE_ELEMENT) {
        return;
    }

    const uint8_t node_flags = hdr->flags;
    const bool node_style_dirty = force_subtree ||
                                  !has_style_[slot] ||
                                  (node_flags & dom::kNodeFlagDirtyStyle) != 0 ||
                                  ((node_flags & dom::kNodeFlagDirtyLayout) != 0 &&
                                   stylesheet_.hasStructuralOrSiblingSelectors());
    if ((node_flags & dom::kNodeFlagDirtyLayout) != 0) {
        layout_dirty_ = true;
    }

    const std::unordered_map<std::string, std::string>* child_vars = inherited_vars;
    std::unordered_map<std::string, std::string> local_vars_storage;
    bool child_force = force_subtree;

    if (node_style_dirty) {
        const dom::ComputedStyleCore prev_st = has_style_[slot] ? base_styles_[slot] : dom::ComputedStyleCore{};
        const bool had_prev = (has_style_[slot] != 0);
        const float prev_rfs = root_font_size_;

        (void)computeSingleElementStyle(
            slot, parent_style_slot, ancestor_bloom, inherited_vars, child_vars, local_vars_storage);
        dirty_styled_slots.push_back(slot);

        if (const dom::ElementData* el = arena_.elementBySlot(slot);
            el && el->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) &&
            had_prev && std::fabs(root_font_size_ - prev_rfs) > 1e-4f) {
            child_force = true;
        } else if (!had_prev ||
                   child_vars != inherited_vars ||
                   didInheritedStyleChange(prev_st, base_styles_[slot]) ||
                   stylesheet_.hasAncestorCombinators()) {
            child_force = true;
        }

        // If sibling combinators (+ / ~) exist and this element's state/class/attr changed, dirty following siblings.
        if (!force_subtree && stylesheet_.hasStructuralOrSiblingSelectors()) {
            const dom::NodeHeader* cur_h = arena_.headerBySlot(slot);
            for (uint32_t sib = cur_h ? cur_h->next_sibling : 0u; sib != 0u; ) {
                const dom::NodeHeader* sh = arena_.headerBySlot(sib);
                if (sh && sh->kind == DONG_NODE_ELEMENT) {
                    (void)arena_.markDirty(arena_.handleBySlot(sib), dom::kNodeFlagDirtyStyle);
                }
                sib = sh ? sh->next_sibling : 0u;
            }
        }
    } else if (!inherited_vars && !stylesheet_.customProps().empty()) {
        child_vars = &stylesheet_.customProps();
    }

    // If children were added/removed on this container and structural selectors (:nth-child etc.) exist,
    // mark direct element children style-dirty before recursing.
    if ((node_flags & dom::kNodeFlagDirtyLayout) != 0 && stylesheet_.hasStructuralOrSiblingSelectors()) {
        const dom::NodeHeader* cur_h = arena_.headerBySlot(slot);
        for (uint32_t c = cur_h ? cur_h->first_child : 0u; c != 0u; ) {
            const dom::NodeHeader* ch = arena_.headerBySlot(c);
            if (ch && ch->kind == DONG_NODE_ELEMENT) {
                (void)arena_.markDirty(arena_.handleBySlot(c), dom::kNodeFlagDirtyStyle);
            }
            c = ch ? ch->next_sibling : 0u;
        }
    }

    dom::AncestorBloomFilter child_bloom = ancestor_bloom;
    child_bloom.addElement(arena_, arena_.handleBySlot(slot));

    const dom::NodeHeader* cur_hdr = arena_.headerBySlot(slot);
    if (!cur_hdr) return;

    const dom::ElementData* elem = arena_.elementBySlot(slot);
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
                ensureLayoutSlots(c);
                slot_generation_[c] = ch->generation;
                if (!has_style_[c] || styles_[c].display != DONG_DISPLAY_NONE) {
                    styles_[c] = dom::ComputedStyleCore{};
                    styles_[c].display = DONG_DISPLAY_NONE;
                    base_styles_[c] = styles_[c];
                    has_style_[c] = 1;
                    taffy_style_dirty_[c] = 1;
                    layout_dirty_ = true;
                }
                arena_.setStyleIndex(arena_.handleBySlot(c), c);
                (void)arena_.clearDirty(arena_.handleBySlot(c), dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyPaint);
            }
        } else {
            recomputeSubtreeStyles(c, slot, child_bloom, child_vars, child_force, dirty_styled_slots);
        }
        c = next;
    }
}

DongResult DongViewV2::recomputeStyles() {
    purgeDeadSlotCaches();
    refreshRootHandle();
    last_style_recalc_count_ = 0;

    const bool do_full = full_styles_dirty_ || !had_initial_cascade_;
    const auto* root_vars = stylesheet_.customProps().empty() ? nullptr : &stylesheet_.customProps();
    dom::AncestorBloomFilter empty_bloom{};

    dom::StyleResolveContext anim_rctx{};
    anim_rctx.parent_font_size = 16.0f;
    anim_rctx.viewport_w = static_cast<float>(viewport_w_);
    anim_rctx.viewport_h = static_cast<float>(viewport_h_);
    anim_rctx.percent_basis_w = anim_rctx.viewport_w;
    anim_rctx.percent_basis_h = anim_rctx.viewport_h;
    anim_rctx.custom_props = root_vars;

    if (do_full) {
        std::vector<dom::ComputedStyleCore> prev_styles;
        if (had_initial_cascade_) {
            prev_styles = styles_;
        }
        root_font_size_ = 16.0f;
        std::vector<uint32_t> dirty_slots;
        if (arena_.isAlive(document_)) {
            recomputeSubtreeStyles(document_.index, 0u, empty_bloom, root_vars, true, dirty_slots);
        }
        anim_rctx.root_font_size = root_font_size_;
        anim_ctrl_.syncAfterCascade(arena_, prev_styles, styles_, stylesheet_, arena_.atoms(),
                                    anim_rctx, &DongViewV2::animEventTrampoline, this);
        layout_dirty_ = true;
    } else {
        // Snapshot previous styles only for slots that currently carry kNodeFlagDirtyStyle
        // (and lazily capture any descendant slots added during cascade).
        std::unordered_map<uint32_t, dom::ComputedStyleCore> prev_map;
        for (uint32_t s = 1; s < static_cast<uint32_t>(styles_.size()); ++s) {
            if (!has_style_[s]) continue;
            const dom::NodeHeader* h = arena_.headerBySlot(s);
            if (h && (h->flags & (dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyLayout)) != 0) {
                prev_map.emplace(s, styles_[s]);
            }
        }

        std::vector<uint32_t> dirty_slots;
        if (arena_.isAlive(document_)) {
            recomputeSubtreeStyles(document_.index, 0u, empty_bloom, root_vars, false, dirty_slots);
        }

        if (!dirty_slots.empty()) {
            std::vector<dom::AnimationControllerV2::DirtySlotPrevStyle> dirty_prev;
            dirty_prev.reserve(dirty_slots.size());
            for (uint32_t s : dirty_slots) {
                dom::AnimationControllerV2::DirtySlotPrevStyle entry{};
                entry.slot = s;
                auto it = prev_map.find(s);
                if (it != prev_map.end()) {
                    entry.had_prev = true;
                    entry.prev_style = std::move(it->second);
                } else {
                    entry.had_prev = false;
                }
                dirty_prev.push_back(std::move(entry));
            }
            anim_rctx.root_font_size = root_font_size_;
            anim_ctrl_.syncDirtySlotsAfterCascade(
                arena_, dirty_prev, base_styles_, styles_,
                stylesheet_, arena_.atoms(), anim_rctx, &DongViewV2::animEventTrampoline, this);
        }
    }

    had_initial_cascade_ = true;
    full_styles_dirty_ = false;
    styles_dirty_ = false;
    return DONG_RESULT_OK;
}

// ============================================================================
// Inline style overrides (wired to InlineStyleStore reclamation APIs)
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
    ensureStyleSlots(node.index);
    slot_generation_[node.index] = node.generation;
    inline_styles_.setOrReplaceInline(e->inline_style_offset, prop_id, decl, raw_value);
    slot_inline_range_[node.index] = e->inline_style_offset;
    (void)arena_.markDirty(node, dom::kNodeFlagDirtyStyle);
    styles_dirty_ = true;
    dirty_ = true;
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
    ensureStyleSlots(node.index);
    slot_generation_[node.index] = node.generation;
    if (e->inline_style_offset != 0) {
        (void)inline_styles_.unsetProperty(e->inline_style_offset, prop_id);
        slot_inline_range_[node.index] = e->inline_style_offset;
    }
    (void)arena_.markDirty(node, dom::kNodeFlagDirtyStyle);
    styles_dirty_ = true;
    dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::setInlineStylePropertyByName(DongNodeHandle node,
                                                    std::string_view prop_name,
                                                    std::string_view value) {
    const DongResult vr = arena_.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    dom::ElementData* e = arena_.getElement(node);
    if (!e) return DONG_RESULT_ERR_TYPE_MISMATCH;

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
    ensureStyleSlots(node.index);
    slot_generation_[node.index] = node.generation;

    const auto builtin = static_cast<dom::BuiltinAtom>(name_atom);
    if (builtin == dom::BuiltinAtom::Class) {
        std::vector<DongAtomId> cls_atoms;
        if (!removed) {
            size_t pos = 0;
            while (pos < value.size()) {
                while (pos < value.size() && isSpace(value[pos])) ++pos;
                const size_t start = pos;
                while (pos < value.size() && !isSpace(value[pos])) ++pos;
                if (pos > start) {
                    cls_atoms.push_back(arena_.atoms().intern(value.substr(start, pos - start)));
                }
            }
        }
        (void)arena_.setClasses(node, cls_atoms);
    } else if (builtin == dom::BuiltinAtom::Style) {
        if (removed || value.empty()) {
            inline_styles_.freeRange(e->inline_style_offset);
        } else {
            inline_styles_.replaceDeclarations(e->inline_style_offset, value, arena_.atoms());
        }
        slot_inline_range_[node.index] = e->inline_style_offset;
    } else if (builtin == dom::BuiltinAtom::Disabled) {
        (void)arena_.setStateFlag(node, dom::kElemStateDisabled, !removed);
    } else if (builtin == dom::BuiltinAtom::Checked) {
        (void)arena_.setStateFlag(node, dom::kElemStateChecked, !removed);
    } else if (builtin == dom::BuiltinAtom::Readonly) {
        (void)arena_.setStateFlag(node, dom::kElemStateReadonly, !removed);
    } else if (builtin == dom::BuiltinAtom::Open) {
        (void)arena_.setStateFlag(node, dom::kElemStateOpen, !removed);
        (void)arena_.markDirty(node, dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyLayout);
        if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Details)) {
            for (DongNodeHandle ch = arena_.firstChild(node);
                 arena_.isAlive(ch); ch = arena_.nextSibling(ch)) {
                (void)arena_.markDirty(ch, dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyLayout);
            }
        }
    }
    if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Link)) {
        collectStylesheetsFromDom();
        full_styles_dirty_ = true;
    }
    if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video) ||
        e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Source)) {
        video_dom_dirty_ = true;
    }
}

// ============================================================================
// DOM querying, fragment parsing, and cloning
// ============================================================================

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

    bool had_style_or_link = false;
    for (DongNodeHandle c = arena_.firstChild(node); arena_.isAlive(c); c = arena_.nextSibling(c)) {
        if (subtreeContainsStyleOrLink(c)) had_style_or_link = true;
        purgeSubtreeCaches(c);
    }
    (void)arena_.clearChildren(node);

    bool added_style_or_link = false;
    if (!html_utf8.empty()) {
        std::string_view ctx_tag = "div";
        if (const dom::ElementData* e = arena_.getElement(node)) {
            const std::string_view tn = arena_.atoms().resolve(e->tag);
            if (!tn.empty()) ctx_tag = tn;
            if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Style)) {
                added_style_or_link = true;
            }
        }
        DongNodeHandle frag = DONG_NODE_HANDLE_INVALID;
        // Pass nullptr for out_stylesheet so fragment <style> rules are owned by live DOM <style> nodes!
        (void)dom::parseHtmlFragmentIntoArena(html_utf8, ctx_tag, arena_, nullptr, &inline_styles_, &frag);
        if (arena_.isAlive(frag)) {
            while (true) {
                DongNodeHandle c = arena_.firstChild(frag);
                if (c.generation == 0u) break;
                if (subtreeContainsStyleOrLink(c)) added_style_or_link = true;
                (void)arena_.remove(c);
                (void)arena_.appendChild(node, c);
            }
            (void)arena_.destroyNode(frag);
        }
    }

    if (had_style_or_link || added_style_or_link) {
        collectStylesheetsFromDom();
        markFullStylesDirty();
    } else {
        (void)arena_.markDirty(node, dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyLayout);
        markStylesDirty();
    }
    layout_dirty_ = true;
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
        purgeSlotCacheSingle(copy.index);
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
                if (arena_.nodeKind(c) != DONG_NODE_PSEUDO_ELEMENT) {
                    DongNodeHandle child_copy = DONG_NODE_HANDLE_INVALID;
                    if (cloneNode(c, true, &child_copy) == DONG_RESULT_OK && child_copy.generation != 0u) {
                        (void)arena_.appendChild(copy, child_copy);
                    }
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
        if (r == DONG_RESULT_OK) {
            const DongNodeHandle par = arena_.parent(node);
            if (const dom::ElementData* pe = arena_.getElement(par);
                pe && pe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Style)) {
                collectStylesheetsFromDom();
                markFullStylesDirty();
            }
            markLayoutDirty();
        }
        return r;
    }
    DongNodeHandle fc = arena_.firstChild(node);
    if (fc.generation != 0u &&
        arena_.nodeKind(fc) == DONG_NODE_TEXT &&
        arena_.nextSibling(fc).generation == 0u) {
        const DongResult r = arena_.setText(fc, utf8);
        if (r == DONG_RESULT_OK) {
            if (const dom::ElementData* e = arena_.getElement(node);
                e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Style)) {
                collectStylesheetsFromDom();
                markFullStylesDirty();
            }
            markLayoutDirty();
        }
        return r;
    }
    bool had_style = false;
    bool had_pseudo = false;
    for (DongNodeHandle c = arena_.firstChild(node); arena_.isAlive(c); c = arena_.nextSibling(c)) {
        if (arena_.nodeKind(c) == DONG_NODE_PSEUDO_ELEMENT) had_pseudo = true;
        if (subtreeContainsStyleOrLink(c)) had_style = true;
        purgeSubtreeCaches(c);
    }
    (void)arena_.clearChildren(node);
    if (!utf8.empty()) {
        DongNodeHandle tn = arena_.createText(utf8);
        if (tn.generation == 0u) return DONG_RESULT_ERR_OUT_OF_MEMORY;
        purgeSlotCacheSingle(tn.index);
        (void)arena_.appendChild(node, tn);
    }
    if (const dom::ElementData* e = arena_.getElement(node);
        had_style || (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Style))) {
        collectStylesheetsFromDom();
        markFullStylesDirty();
    } else if (had_pseudo) {
        (void)arena_.markDirty(node, dom::kNodeFlagDirtyStyle);
        markStylesDirty();
    }
    markLayoutDirty();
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
    dirty_ = true;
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
    dirty_ = true;
    return DONG_RESULT_OK;
}

void DongViewV2::sceneClear() {
    scene_free_slots_.clear();
    scene_name_map_.clear();
    for (uint32_t slot = 1; slot < static_cast<uint32_t>(scene_nodes_.size()); ++slot) {
        const uint32_t gen = scene_nodes_[slot].generation;
        scene_nodes_[slot] = SceneNodeV2{};
        scene_nodes_[slot].generation = (gen + 1u == 0u) ? 1u : (gen + 1u);
        scene_free_slots_.push_back(slot);
    }
    scene_nodes_[0] = SceneNodeV2{};
    dirty_ = true;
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
    switch (static_cast<uint32_t>(prop_id)) {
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
    case 15u: /* DONG_SCENE_PROP_ROTATION */ n.rotation = value; break;
    default: return DONG_RESULT_ERR_INVALID_PROPERTY;
    }
    dirty_ = true;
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

// ============================================================================
// Media, Animation tick & Live Reload
// ============================================================================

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
        force_full_taffy_sync_ = true;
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
            for (int i = 0; i < 4; ++i) {
                const float r = body_st->isBorderRadiusPercent(i)
                                    ? body_st->borderRadiusPercent(i)
                                    : body_st->borderRadiusPx(i);
                if (r > 0.0f) return true;
            }
            return false;
        }
    }
    return false;
}

bool DongViewV2::hasFocusedTextInput() const noexcept {
    if (!arena_.isAlive(focused_node_)) return false;
    const dom::ElementData* e = arena_.getElement(focused_node_);
    if (!e) return false;
    if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea)) {
        return (e->state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) == 0u;
    }
    if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input)) {
        if ((e->state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) != 0u) {
            return false;
        }
        std::string_view tv;
        if (arena_.getAttr(focused_node_, static_cast<DongAtomId>(dom::BuiltinAtom::Type), &tv) == DONG_RESULT_OK) {
            const std::string_view t = trim(tv);
            if (eqCI(t, "checkbox") || eqCI(t, "radio") || eqCI(t, "button") ||
                eqCI(t, "submit") || eqCI(t, "reset") || eqCI(t, "range") ||
                eqCI(t, "color") || eqCI(t, "file") || eqCI(t, "hidden")) {
                return false;
            }
        }
        return true;
    }
    return false;
}

} // namespace dong::core

// ============================================================================
// Public C11 exports (dong_view_v2.h)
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

DONG_API DongResult dong_view_v2_set_text_composition(DongView* view,
                                                      DongStringView text_utf8,
                                                      int32_t cursor_chars,
                                                      int32_t sel_len_chars) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    if (text_utf8.len > 0 && !text_utf8.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string_view sv = (text_utf8.len == 0) ? std::string_view{}
                                                     : std::string_view(text_utf8.ptr, text_utf8.len);
    return view->impl.setTextComposition(sv, cursor_chars, sel_len_chars);
}

DONG_API DongResult dong_view_v2_clear_text_composition(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.clearTextComposition();
}

DONG_API DongResult dong_view_v2_get_ime_caret_rect(const DongView* view,
                                                    float* out_x,
                                                    float* out_y,
                                                    float* out_w,
                                                    float* out_h) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.getImeCaretRect(out_x, out_y, out_w, out_h);
}

DONG_API DongResult dong_view_v2_set_color_scheme(DongView* view, uint32_t is_dark) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.setColorScheme(is_dark != 0u);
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
