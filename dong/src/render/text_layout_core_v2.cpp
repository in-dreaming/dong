#include "text_layout_core_v2.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace dong::render {

namespace {

inline void fnv1aMixBytes(uint64_t& h, const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ULL;
    }
}

template <typename T>
inline void fnv1aMix(uint64_t& h, const T& v) {
    fnv1aMixBytes(h, &v, sizeof(T));
}

inline uint32_t decodeUtf8(std::string_view s, size_t& pos) {
    if (pos >= s.size()) return 0;
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 < 0x80) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0) == 0xC0 && pos + 1 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        if ((b1 & 0xC0) == 0x80) {
            const uint32_t cp = (static_cast<uint32_t>(b0 & 0x1F) << 6) | (b1 & 0x3F);
            if (cp >= 0x80u) {
                pos += 2;
                return cp;
            }
        }
    } else if ((b0 & 0xF0) == 0xE0 && pos + 2 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
            const uint32_t cp = (static_cast<uint32_t>(b0 & 0x0F) << 12) |
                                (static_cast<uint32_t>(b1 & 0x3F) << 6) | (b2 & 0x3F);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                pos += 3;
                return cp;
            }
        }
    } else if ((b0 & 0xF8) == 0xF0 && pos + 3 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        const uint8_t b3 = static_cast<uint8_t>(s[pos + 3]);
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
            const uint32_t cp = (static_cast<uint32_t>(b0 & 0x07) << 18) |
                                (static_cast<uint32_t>(b1 & 0x3F) << 12) |
                                (static_cast<uint32_t>(b2 & 0x3F) << 6) | (b3 & 0x3F);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                pos += 4;
                return cp;
            }
        }
    }
    ++pos;
    return 0xFFFDu;
}

inline void appendUtf8(uint32_t cp, std::string& out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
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

inline uint32_t toUpperSimple(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - ('a' - 'A');
    if (cp >= 0xE0u && cp <= 0xFEu && cp != 0xF7u) return cp - 0x20u;
    return cp;
}

inline uint32_t toLowerSimple(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + ('a' - 'A');
    if (cp >= 0xC0u && cp <= 0xDEu && cp != 0xD7u) return cp + 0x20u;
    return cp;
}

inline bool isAsciiOrLatinSpace(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f';
}

inline bool isWordSepForCapitalize(uint32_t cp) {
    return isAsciiOrLatinSpace(cp) || cp == 0x00A0u || cp == '-' || cp == '/' ||
           cp == '(' || cp == ')' || cp == '[' || cp == ']' || cp == '{' ||
           cp == '}' || cp == '"' || cp == '\'' || cp == 0x2013u || cp == 0x2014u;
}

inline bool isHyphenCodepoint(uint32_t cp) {
    return cp == '-' || cp == 0x2010u || cp == 0x2013u || cp == 0x2014u || cp == 0x00ADu;
}

inline bool isCjkCodepoint(uint32_t cp) {
    return (cp >= 0x2E80u && cp <= 0x2EFFu) || // CJK Radicals Supplement
           (cp >= 0x3000u && cp <= 0x303Fu) || // CJK Symbols and Punctuation
           (cp >= 0x3040u && cp <= 0x30FFu) || // Hiragana + Katakana
           (cp >= 0x3100u && cp <= 0x312Fu) || // Bopomofo
           (cp >= 0x31F0u && cp <= 0x31FFu) || // Katakana Phonetic Ext
           (cp >= 0x3400u && cp <= 0x4DBFu) || // CJK Ext A
           (cp >= 0x4E00u && cp <= 0x9FFFu) || // CJK Unified Ideographs
           (cp >= 0xAC00u && cp <= 0xD7AFu) || // Hangul Syllables
           (cp >= 0xF900u && cp <= 0xFAFFu) || // CJK Compatibility Ideographs
           (cp >= 0xFF01u && cp <= 0xFF60u) || // Fullwidth Forms
           (cp >= 0x20000u && cp <= 0x2CEAFu); // CJK Ext B..E
}

inline bool isNoLineStart(uint32_t cp) {
    switch (cp) {
        case '.': case ',': case '!': case '?': case ';': case ':':
        case ')': case ']': case '}': case '%':
        case 0x3001u: case 0x3002u: // 、 。
        case 0x3009u: case 0x300Bu: case 0x300Du: case 0x300Fu: case 0x3011u: // 〉》」』】
        case 0x3015u: case 0x3017u: case 0x3019u: case 0x301Bu: // 〕〗〙〛
        case 0x30FCu: case 0x30FBu: // ー ・
        case 0xFF01u: case 0xFF09u: case 0xFF0Cu: case 0xFF0Eu: // ！），．
        case 0xFF1Au: case 0xFF1Bu: case 0xFF1Fu: case 0xFF3Du: case 0xFF5Du: // ：；？］｝
            return true;
        default:
            return false;
    }
}

inline bool isNoLineEnd(uint32_t cp) {
    switch (cp) {
        case '(': case '[': case '{':
        case 0x3008u: case 0x300Au: case 0x300Cu: case 0x300Eu: case 0x3010u: // 〈《「『【
        case 0x3014u: case 0x3016u: case 0x3018u: case 0x301Au: // 〔〖〘〚
        case 0xFF08u: case 0xFF3Bu: case 0xFF5Bu: // （［｛
            return true;
        default:
            return false;
    }
}

struct WhiteSpaceFlags {
    bool collapses_ws = true;
    bool preserves_nl = false;
    bool allows_wrap = true;
    bool hangs_trailing = true;
    bool break_every_space = false;
};

inline WhiteSpaceFlags getWhiteSpaceFlags(WhiteSpaceMode mode) {
    switch (mode) {
        case WhiteSpaceMode::Normal:      return {true, false, true, true, false};
        case WhiteSpaceMode::Nowrap:      return {true, false, false, true, false};
        case WhiteSpaceMode::Pre:         return {false, true, false, false, false};
        case WhiteSpaceMode::PreWrap:     return {false, true, true, true, false};
        case WhiteSpaceMode::PreLine:     return {true, true, true, true, false};
        case WhiteSpaceMode::BreakSpaces: return {false, true, true, false, true};
    }
    return {};
}

inline float computeTabStop(float pen_x, const ParagraphStyle& style, float space_adv_px,
                            float line_indent = 0.0f) {
    const float unit = style.tab_size_is_px ? style.tab_size : (style.tab_size * space_adv_px);
    if (unit <= 0.01f) return pen_x;
    const float origin_x = pen_x + line_indent;
    const float next = (std::floor(origin_x / unit) + 1.0f) * unit;
    return ((next - origin_x < 0.01f) ? (next + unit) : next) - line_indent;
}

void computeStrutMetrics(const PreparedParagraph& prepared,
                         float& out_ascent,
                         float& out_descent,
                         float& out_line_box_h) {
    float base_asc = prepared.style.base_font_size_px * 0.8f;
    float base_desc = prepared.style.base_font_size_px * 0.2f;
    float base_gap = 0.0f;
    for (const auto& sp : prepared.spans) {
        if (!sp.is_atomic_box && (sp.ascent_px > 0.0f || sp.descent_px > 0.0f)) {
            base_asc = sp.ascent_px;
            base_desc = sp.descent_px;
            base_gap = sp.line_gap_px;
            break;
        }
    }
    const float natural_h = base_asc + base_desc + base_gap;
    out_line_box_h = prepared.style.line_height_is_px
        ? prepared.style.line_height
        : (prepared.style.line_height * prepared.style.base_font_size_px);
    if (out_line_box_h <= 0.0f) out_line_box_h = std::max(natural_h, 1.0f);
    const float leading = out_line_box_h - (base_asc + base_desc);
    out_ascent = base_asc + leading * 0.5f;
    out_descent = base_desc + leading * 0.5f;
}

void shapeEllipsis(PreparedParagraph& prepared,
                   TextShaperFn shaper,
                   void* user_data,
                   size_t& shaper_calls) {
    FontHandle font = prepared.style.fallback_font_handle;
    float font_size = prepared.style.base_font_size_px;
    for (const auto& sp : prepared.spans) {
        if (!sp.is_atomic_box && sp.font_handle != kInvalidFontHandle) {
            if (font == kInvalidFontHandle) font = sp.font_handle;
            font_size = sp.font_size;
            break;
        }
    }
    prepared.ellipsis_font_size_px = font_size;
    FontRequestParams req;
    req.font_handle = font;
    req.font_size = font_size;
    req.lang = prepared.style.lang;

    std::vector<ShapedGlyphV2> raw;
    if (shaper) {
        ++shaper_calls;
        shaper(user_data, "\xE2\x80\xA6", req, raw);
        if (raw.empty() || (raw.size() == 1 && raw[0].glyph_id == 0)) {
            raw.clear();
            ++shaper_calls;
            shaper(user_data, "...", req, raw);
        }
    }
    prepared.ellipsis_glyphs.clear();
    prepared.ellipsis_width_px = 0.0f;
    for (const auto& g : raw) {
        const float scale = (g.units_per_em > 0) ? (font_size / static_cast<float>(g.units_per_em)) : 1.0f;
        PreparedParagraph::GlyphItem item;
        item.glyph_id = g.glyph_id;
        item.cluster = g.cluster;
        item.x_advance_px = g.x_advance * scale;
        item.x_offset_px = g.x_offset * scale;
        item.y_offset_px = g.y_offset * scale;
        item.font_handle = (g.font_handle != kInvalidFontHandle) ? g.font_handle : font;
        item.ascent_px = (g.ascender > 0.0f) ? g.ascender * scale : font_size * 0.8f;
        item.descent_px = (g.descender < 0.0f) ? (-g.descender * scale) : font_size * 0.2f;
        item.line_gap_px = g.line_gap * scale;
        prepared.ellipsis_width_px += item.x_advance_px;
        prepared.ellipsis_glyphs.push_back(item);
    }
}

void computeIntrinsicFromPrepared(PreparedParagraph& prepared) {
    const WhiteSpaceFlags ws = getWhiteSpaceFlags(prepared.style.white_space);
    const size_t n = prepared.clusters.size();
    if (n == 0) {
        prepared.min_content_width = 0.0f;
        prepared.max_content_width = 0.0f;
        return;
    }

    // max-content: widest segment separated only by mandatory breaks.
    float max_w = 0.0f;
    float line_w = (prepared.style.text_indent_px > 0.0f) ? prepared.style.text_indent_px : 0.0f;
    float trailing_hang = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const auto& c = prepared.clusters[i];
        if (c.is_mandatory_break) {
            max_w = std::max(max_w, line_w - trailing_hang);
            line_w = 0.0f;
            trailing_hang = 0.0f;
            continue;
        }
        const float adv = c.is_tab
            ? (computeTabStop(line_w, prepared.style, prepared.space_advance_px) - line_w)
            : c.advance_px;
        line_w += adv;
        if (c.is_space && !c.is_tab && ws.hangs_trailing) trailing_hang += adv;
        else trailing_hang = 0.0f;
    }
    max_w = std::max(max_w, line_w - trailing_hang);
    prepared.max_content_width = std::max(0.0f, max_w);

    if (!ws.allows_wrap) {
        prepared.min_content_width = prepared.max_content_width;
        return;
    }

    // min-content: widest unbreakable unit (respecting OverflowWrap::Anywhere).
    const bool break_anywhere = (prepared.style.overflow_wrap == OverflowWrapMode::Anywhere);
    float min_w = 0.0f;
    float unit_w = (prepared.style.text_indent_px > 0.0f) ? prepared.style.text_indent_px : 0.0f;
    float unit_hang = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const auto& c = prepared.clusters[i];
        if (c.is_mandatory_break) {
            min_w = std::max(min_w, unit_w - unit_hang);
            unit_w = 0.0f;
            unit_hang = 0.0f;
            continue;
        }
        const float adv = c.is_tab
            ? (computeTabStop(unit_w, prepared.style, prepared.space_advance_px) - unit_w)
            : c.advance_px;
        unit_w += adv;
        if (c.is_space && !c.is_tab && ws.hangs_trailing) unit_hang += adv;
        else unit_hang = 0.0f;
        if (c.can_break_after || break_anywhere) {
            min_w = std::max(min_w, unit_w - unit_hang);
            unit_w = 0.0f;
            unit_hang = 0.0f;
        }
    }
    min_w = std::max(min_w, unit_w - unit_hang);
    prepared.min_content_width = std::max(0.0f, min_w);
}

struct PlacedLineItem {
    uint32_t cluster_index = 0;
    float x = 0.0f;
    float advance = 0.0f;
    float rel_baseline = 0.0f; // Relative to line main baseline (Y-down: + is lower)
    float ascent = 0.0f;
    float descent = 0.0f;
    bool is_top_or_bottom = false;
};

} // namespace

uint64_t hashParagraphInput(const ParagraphStyle& style,
                            const InlineSpanInput* spans,
                            size_t span_count) {
    uint64_t h = 14695981039346656037ULL;
    fnv1aMix(h, style.white_space);
    fnv1aMix(h, style.word_break);
    fnv1aMix(h, style.overflow_wrap);
    fnv1aMix(h, style.text_align);
    fnv1aMix(h, style.text_overflow);
    fnv1aMix(h, style.line_clamp);
    fnv1aMix(h, style.line_height);
    fnv1aMix(h, style.line_height_is_px);
    fnv1aMix(h, style.tab_size);
    fnv1aMix(h, style.tab_size_is_px);
    fnv1aMix(h, style.text_indent_px);
    fnv1aMix(h, style.base_font_size_px);
    fnv1aMix(h, style.fallback_font_handle);
    fnv1aMix(h, style.ellipsis_color_rgba8);
    fnv1aMixBytes(h, style.lang.data(), style.lang.size());
    fnv1aMix(h, span_count);
    for (size_t i = 0; i < span_count; ++i) {
        const auto& s = spans[i];
        fnv1aMix(h, s.style_run_id);
        fnv1aMix(h, s.font_handle);
        fnv1aMix(h, s.color_rgba8);
        fnv1aMix(h, s.font_size);
        fnv1aMix(h, s.font_weight);
        fnv1aMix(h, s.italic);
        fnv1aMix(h, s.letter_spacing_px);
        fnv1aMix(h, s.word_spacing_px);
        fnv1aMix(h, s.text_transform);
        fnv1aMix(h, s.vertical_align);
        fnv1aMix(h, s.vertical_offset_px);
        fnv1aMix(h, s.is_atomic_box);
        fnv1aMix(h, s.box_id);
        fnv1aMix(h, s.box_width_px);
        fnv1aMix(h, s.box_height_px);
        fnv1aMix(h, s.box_baseline_px);
        fnv1aMix(h, s.utf8_text.size());
        fnv1aMixBytes(h, s.utf8_text.data(), s.utf8_text.size());
        fnv1aMix(h, s.lang.size());
        fnv1aMixBytes(h, s.lang.data(), s.lang.size());
    }
    return h;
}

bool prepareParagraph(const ParagraphStyle& style,
                      const InlineSpanInput* spans,
                      size_t span_count,
                      TextShaperFn shaper,
                      void* user_data,
                      PreparedParagraph& out_prepared,
                      size_t* out_shaper_calls) {
    out_prepared = PreparedParagraph{};
    out_prepared.style = style;
    out_prepared.space_advance_px = std::max(style.base_font_size_px * 0.25f, 1.0f);

    size_t local_calls = 0;
    const WhiteSpaceFlags ws = getWhiteSpaceFlags(style.white_space);
    bool prev_was_collapsible_ws = true;
    bool prev_was_word_sep = true;
    bool found_space_adv = false;

    std::string normalized;
    std::vector<ShapedGlyphV2> raw_glyphs;

    auto stripTrailingCollapsibleSpaces = [&]() {
        if (!ws.collapses_ws) return;
        while (!out_prepared.clusters.empty() && out_prepared.clusters.back().is_space &&
               !out_prepared.clusters.back().is_nbsp && !out_prepared.clusters.back().is_mandatory_break) {
            out_prepared.clusters.pop_back();
        }
    };

    auto pushMandatoryBreak = [&](uint32_t span_idx) {
        stripTrailingCollapsibleSpaces();
        PreparedParagraph::Cluster br;
        br.span_index = span_idx;
        br.codepoint = '\n';
        br.is_mandatory_break = true;
        br.can_break_after = true;
        out_prepared.clusters.push_back(br);
        out_prepared.has_hard_break = true;
        prev_was_collapsible_ws = true;
        prev_was_word_sep = true;
    };

    auto pushTab = [&](uint32_t span_idx) {
        PreparedParagraph::Cluster tab;
        tab.span_index = span_idx;
        tab.codepoint = '\t';
        tab.is_tab = true;
        tab.is_space = true;
        tab.can_break_after = ws.allows_wrap;
        out_prepared.clusters.push_back(tab);
        prev_was_word_sep = true;
    };

    auto shapePiece = [&](uint32_t span_idx, const InlineSpanInput& sp, std::string_view piece) {
        if (piece.empty() || !shaper) return;
        FontRequestParams req;
        req.style_run_id = sp.style_run_id;
        req.font_handle = sp.font_handle;
        req.font_size = sp.font_size;
        req.font_weight = sp.font_weight;
        req.italic = sp.italic;
        req.lang = sp.lang.empty() ? style.lang : sp.lang;

        raw_glyphs.clear();
        ++local_calls;
        if (!shaper(user_data, piece, req, raw_glyphs) || raw_glyphs.empty()) {
            return;
        }

        auto& meta = out_prepared.spans[span_idx];
        size_t g_idx = 0;
        while (g_idx < raw_glyphs.size()) {
            const uint32_t cluster_byte = raw_glyphs[g_idx].cluster;
            const uint32_t glyph_start = static_cast<uint32_t>(out_prepared.glyphs.size());
            float cluster_adv = 0.0f;

            while (g_idx < raw_glyphs.size() && raw_glyphs[g_idx].cluster == cluster_byte) {
                const auto& g = raw_glyphs[g_idx];
                const float scale = (g.units_per_em > 0)
                    ? (sp.font_size / static_cast<float>(g.units_per_em))
                    : 1.0f;
                PreparedParagraph::GlyphItem item;
                item.glyph_id = g.glyph_id;
                item.cluster = g.cluster;
                item.x_advance_px = g.x_advance * scale;
                item.x_offset_px = g.x_offset * scale;
                item.y_offset_px = g.y_offset * scale;
                item.font_handle = (g.font_handle != kInvalidFontHandle) ? g.font_handle : sp.font_handle;
                item.ascent_px = (g.ascender > 0.0f) ? (g.ascender * scale) : (sp.font_size * 0.8f);
                item.descent_px = (g.descender < 0.0f) ? (-g.descender * scale) : (sp.font_size * 0.2f);
                item.line_gap_px = g.line_gap * scale;
                if (item.ascent_px > meta.ascent_px) meta.ascent_px = item.ascent_px;
                if (item.descent_px > meta.descent_px) meta.descent_px = item.descent_px;
                if (item.line_gap_px > meta.line_gap_px) meta.line_gap_px = item.line_gap_px;
                cluster_adv += item.x_advance_px;
                out_prepared.glyphs.push_back(item);
                ++g_idx;
            }

            size_t cp_pos = std::min<size_t>(cluster_byte, piece.size());
            const uint32_t cp = (cp_pos < piece.size()) ? decodeUtf8(piece, cp_pos) : 0;

            PreparedParagraph::Cluster cl;
            cl.glyph_offset = glyph_start;
            cl.glyph_count = static_cast<uint32_t>(out_prepared.glyphs.size()) - glyph_start;
            cl.span_index = span_idx;
            cl.codepoint = cp;
            cl.raw_advance_px = cluster_adv;
            cl.is_space = (cp == ' ');
            cl.is_nbsp = (cp == 0x00A0u);
            cl.is_hyphen = isHyphenCodepoint(cp);
            cl.is_cjk = isCjkCodepoint(cp);
            cl.is_no_line_start = isNoLineStart(cp);
            cl.is_no_line_end = isNoLineEnd(cp);

            float extra = sp.letter_spacing_px;
            if (cl.is_space || cl.is_nbsp) {
                extra += sp.word_spacing_px;
                if (!found_space_adv && cluster_adv > 0.0f) {
                    out_prepared.space_advance_px = cluster_adv;
                    found_space_adv = true;
                }
            }
            if (cl.glyph_count > 0 && extra != 0.0f) {
                out_prepared.glyphs.back().x_advance_px += extra;
            }
            cl.advance_px = cluster_adv + extra;
            out_prepared.clusters.push_back(cl);
        }
    };

    out_prepared.spans.reserve(span_count);
    for (size_t s_i = 0; s_i < span_count; ++s_i) {
        const auto& sp = spans[s_i];
        PreparedParagraph::SpanMeta meta;
        meta.style_run_id = sp.style_run_id;
        meta.font_handle = sp.font_handle;
        meta.color_rgba8 = sp.color_rgba8;
        meta.font_size = sp.font_size;
        meta.letter_spacing_px = sp.letter_spacing_px;
        meta.word_spacing_px = sp.word_spacing_px;
        meta.vertical_align = sp.vertical_align;
        meta.vertical_offset_px = sp.vertical_offset_px;
        meta.is_atomic_box = sp.is_atomic_box;
        meta.box_id = sp.box_id;
        meta.box_width_px = sp.box_width_px;
        meta.box_height_px = sp.box_height_px;
        meta.box_baseline_px = (sp.box_baseline_px >= 0.0f) ? sp.box_baseline_px : sp.box_height_px;
        if (!sp.is_atomic_box) {
            meta.ascent_px = sp.font_size * 0.8f;
            meta.descent_px = sp.font_size * 0.2f;
        } else {
            meta.ascent_px = meta.box_baseline_px;
            meta.descent_px = std::max(0.0f, sp.box_height_px - meta.box_baseline_px);
        }
        const uint32_t span_idx = static_cast<uint32_t>(out_prepared.spans.size());
        out_prepared.spans.push_back(meta);

        if (sp.is_atomic_box) {
            PreparedParagraph::Cluster box_cl;
            box_cl.span_index = span_idx;
            box_cl.advance_px = sp.box_width_px;
            box_cl.raw_advance_px = sp.box_width_px;
            box_cl.is_atomic_box = true;
            out_prepared.clusters.push_back(box_cl);
            prev_was_collapsible_ws = false;
            prev_was_word_sep = true;
            continue;
        }

        if (sp.utf8_text.empty()) continue;

        // Normalize whitespace (CRLF -> LF, collapsing when requested) and apply text-transform.
        normalized.clear();
        normalized.reserve(sp.utf8_text.size());
        size_t pos = 0;
        while (pos < sp.utf8_text.size()) {
            uint32_t cp = decodeUtf8(sp.utf8_text, pos);
            if (cp == '\r') {
                if (pos < sp.utf8_text.size() && sp.utf8_text[pos] == '\n') ++pos;
                cp = '\n';
            }

            if (cp == '\n') {
                if (ws.preserves_nl) {
                    shapePiece(span_idx, sp, normalized);
                    normalized.clear();
                    pushMandatoryBreak(span_idx);
                } else if (ws.collapses_ws) {
                    if (!prev_was_collapsible_ws) {
                        normalized.push_back(' ');
                        prev_was_collapsible_ws = true;
                    }
                    prev_was_word_sep = true;
                }
                continue;
            }

            if (cp == '\t') {
                if (!ws.collapses_ws) {
                    shapePiece(span_idx, sp, normalized);
                    normalized.clear();
                    pushTab(span_idx);
                } else if (!prev_was_collapsible_ws) {
                    normalized.push_back(' ');
                    prev_was_collapsible_ws = true;
                    prev_was_word_sep = true;
                }
                continue;
            }

            if (isAsciiOrLatinSpace(cp)) {
                if (ws.collapses_ws) {
                    if (!prev_was_collapsible_ws) {
                        normalized.push_back(' ');
                        prev_was_collapsible_ws = true;
                    }
                } else {
                    normalized.push_back(' ');
                }
                prev_was_word_sep = true;
                continue;
            }

            prev_was_collapsible_ws = false;
            if (sp.text_transform == TextTransformMode::Uppercase) {
                cp = toUpperSimple(cp);
            } else if (sp.text_transform == TextTransformMode::Lowercase) {
                cp = toLowerSimple(cp);
            } else if (sp.text_transform == TextTransformMode::Capitalize) {
                if (prev_was_word_sep && !isWordSepForCapitalize(cp)) {
                    cp = toUpperSimple(cp);
                }
            }
            prev_was_word_sep = isWordSepForCapitalize(cp);
            appendUtf8(cp, normalized);
        }
        shapePiece(span_idx, sp, normalized);
    }

    stripTrailingCollapsibleSpaces();

    // Compute soft break opportunities between adjacent clusters.
    const size_t cn = out_prepared.clusters.size();
    for (size_t i = 0; i < cn; ++i) {
        auto& cur = out_prepared.clusters[i];
        if (cur.is_mandatory_break) {
            cur.can_break_after = true;
            continue;
        }
        if (i + 1 >= cn) {
            cur.can_break_after = ws.allows_wrap;
            continue;
        }
        const auto& nxt = out_prepared.clusters[i + 1];
        if (!ws.allows_wrap || nxt.is_mandatory_break) {
            continue;
        }
        if (cur.is_tab) {
            cur.can_break_after = true;
            continue;
        }
        if (cur.is_space && !cur.is_nbsp) {
            if (ws.break_every_space || !nxt.is_space || nxt.is_nbsp) {
                cur.can_break_after = true;
            }
            continue;
        }
        if (cur.is_atomic_box || nxt.is_atomic_box) {
            if (!cur.is_nbsp && !nxt.is_nbsp && !nxt.is_no_line_start && !cur.is_no_line_end) {
                cur.can_break_after = true;
            }
            continue;
        }
        if (style.word_break == WordBreakMode::BreakAll) {
            if (!cur.is_no_line_end && !nxt.is_no_line_start && !nxt.is_space &&
                !cur.is_nbsp && !nxt.is_nbsp) {
                cur.can_break_after = true;
            }
            continue;
        }
        if (cur.is_hyphen && !nxt.is_no_line_start && !nxt.is_space) {
            cur.can_break_after = true;
            continue;
        }
        if (style.word_break == WordBreakMode::Normal &&
            (cur.is_cjk || nxt.is_cjk) &&
            !cur.is_no_line_end && !nxt.is_no_line_start &&
            !nxt.is_space && !cur.is_nbsp && !nxt.is_nbsp) {
            cur.can_break_after = true;
        }
    }

    if (style.text_overflow == TextOverflowMode::Ellipsis || style.line_clamp > 0) {
        shapeEllipsis(out_prepared, shaper, user_data, local_calls);
    }
    computeIntrinsicFromPrepared(out_prepared);

    if (out_shaper_calls) *out_shaper_calls += local_calls;
    return true;
}

void layoutParagraph(const PreparedParagraph& prepared,
                     float avail_width,
                     ParagraphLayout& out_layout) {
    out_layout = ParagraphLayout{};
    out_layout.avail_width = avail_width;
    out_layout.min_content_width = prepared.min_content_width;
    out_layout.max_content_width = prepared.max_content_width;

    const size_t n = prepared.clusters.size();
    if (n == 0) return;

    const ParagraphStyle& style = prepared.style;
    const WhiteSpaceFlags ws = getWhiteSpaceFlags(style.white_space);
    const bool constrained = std::isfinite(avail_width) && avail_width >= 0.0f;
    const bool can_force_break = (style.overflow_wrap == OverflowWrapMode::BreakWord ||
                                  style.overflow_wrap == OverflowWrapMode::Anywhere);

    float strut_asc = 0.0f;
    float strut_desc = 0.0f;
    float strut_h = 0.0f;
    computeStrutMetrics(prepared, strut_asc, strut_desc, strut_h);
    const float base_x_height = style.base_font_size_px * 0.5f;

    float cursor_y = 0.0f;
    size_t idx = 0;
    uint32_t line_idx = 0;
    bool ended_with_hard_break = false;
    std::vector<PlacedLineItem> items;
    std::vector<float> extra_space_add;

    while (idx < n) {
        const float line_indent = (line_idx == 0) ? style.text_indent_px : 0.0f;
        const float max_w = constrained ? std::max(0.0f, avail_width - line_indent)
                                        : std::numeric_limits<float>::infinity();

        size_t line_start = idx;
        size_t line_end = idx;
        size_t last_break_end = idx;
        float pen_x = 0.0f;
        bool hard_break = false;

        items.clear();
        for (size_t i = line_start; i < n; ++i) {
            const auto& c = prepared.clusters[i];
            if (c.is_mandatory_break) {
                line_end = i;
                idx = i + 1;
                hard_break = true;
                break;
            }
            const float adv = c.is_tab
                ? (computeTabStop(pen_x, style, prepared.space_advance_px, line_indent) - pen_x)
                : c.advance_px;

            if (constrained && ws.allows_wrap && (pen_x + adv > max_w + 1e-4f)) {
                if (c.is_space && !c.is_tab && ws.hangs_trailing) {
                    items.push_back(PlacedLineItem{static_cast<uint32_t>(i), pen_x, adv, 0.0f, 0.0f, 0.0f, false});
                    pen_x += adv;
                    line_end = i + 1;
                    if (c.can_break_after) last_break_end = i + 1;
                    idx = i + 1;
                    continue;
                }
                if (last_break_end > line_start) {
                    line_end = last_break_end;
                    idx = last_break_end;
                    break;
                }
                if (can_force_break && i > line_start) {
                    line_end = i;
                    idx = i;
                    break;
                }
            }

            items.push_back(PlacedLineItem{static_cast<uint32_t>(i), pen_x, adv, 0.0f, 0.0f, 0.0f, false});
            pen_x += adv;
            line_end = i + 1;
            idx = i + 1;
            if (c.can_break_after) last_break_end = i + 1;
        }

        const size_t keep_count = line_end - line_start;
        if (keep_count < items.size()) items.resize(keep_count);
        ended_with_hard_break = hard_break && (idx == n);

        // Trim trailing hanging spaces from line width & visible glyphs.
        size_t visible_count = items.size();
        if (ws.hangs_trailing) {
            while (visible_count > 0) {
                const auto& tc = prepared.clusters[items[visible_count - 1].cluster_index];
                if (!tc.is_space || tc.is_nbsp || tc.is_tab) break;
                --visible_count;
            }
        }
        items.resize(visible_count);

        float line_w = items.empty() ? 0.0f : (items.back().x + items.back().advance);
        const bool is_last_line = (idx >= n);
        const bool clamped_here = (style.line_clamp > 0 && (line_idx + 1 == style.line_clamp) && !is_last_line);
        const bool wants_ellipsis =
            clamped_here ||
            (style.text_overflow == TextOverflowMode::Ellipsis && constrained &&
             line_w > max_w + 1e-4f);

        bool add_ellipsis = false;
        if (wants_ellipsis && !prepared.ellipsis_glyphs.empty()) {
            const float budget = constrained ? std::max(0.0f, max_w - prepared.ellipsis_width_px)
                                             : std::numeric_limits<float>::infinity();
            if (clamped_here || line_w > max_w + 1e-4f) {
                while (!items.empty() && (items.back().x + items.back().advance > budget + 1e-4f)) {
                    items.pop_back();
                }
                while (!items.empty()) {
                    const auto& tc = prepared.clusters[items.back().cluster_index];
                    if (!tc.is_space || tc.is_nbsp || tc.is_tab) break;
                    items.pop_back();
                }
                line_w = items.empty() ? 0.0f : (items.back().x + items.back().advance);
                add_ellipsis = true;
                out_layout.truncated = true;
            }
        } else if (clamped_here) {
            out_layout.truncated = true;
        }

        const float total_line_w = line_w + (add_ellipsis ? prepared.ellipsis_width_px : 0.0f);

        // CSS 2.1 §10.8.1 inline vertical alignment passes.
        float top_extent = strut_asc;     // Magnitude above baseline (>= 0)
        float bottom_extent = strut_desc; // Magnitude below baseline (>= 0)

        for (auto& it : items) {
            const auto& c = prepared.clusters[it.cluster_index];
            const auto& sp = prepared.spans[c.span_index];
            it.ascent = sp.ascent_px;
            it.descent = sp.descent_px;
            switch (sp.vertical_align) {
                case VerticalAlignMode::Baseline:
                    it.rel_baseline = -sp.vertical_offset_px;
                    break;
                case VerticalAlignMode::Sub:
                    it.rel_baseline = style.base_font_size_px * 0.2f - sp.vertical_offset_px;
                    break;
                case VerticalAlignMode::Super:
                    it.rel_baseline = -style.base_font_size_px * 0.35f - sp.vertical_offset_px;
                    break;
                case VerticalAlignMode::Middle: {
                    const float half = (it.ascent + it.descent) * 0.5f;
                    // Item center aligns to baseline - x_height / 2.
                    it.rel_baseline = (it.ascent - half) - (base_x_height * 0.5f) - sp.vertical_offset_px;
                    break;
                }
                case VerticalAlignMode::Top:
                case VerticalAlignMode::Bottom:
                    it.is_top_or_bottom = true;
                    break;
            }
            if (!it.is_top_or_bottom) {
                top_extent = std::max(top_extent, it.ascent - it.rel_baseline);
                bottom_extent = std::max(bottom_extent, it.descent + it.rel_baseline);
            }
        }
        float line_h = std::max(top_extent + bottom_extent, strut_h);
        for (const auto& it : items) {
            if (it.is_top_or_bottom) {
                line_h = std::max(line_h, it.ascent + it.descent);
            }
        }
        // Extra height from Top/Bottom distributes below (Top) or above (Bottom).
        for (auto& it : items) {
            const auto& sp = prepared.spans[prepared.clusters[it.cluster_index].span_index];
            if (sp.vertical_align == VerticalAlignMode::Top) {
                it.rel_baseline = (-top_extent) + it.ascent - sp.vertical_offset_px;
            } else if (sp.vertical_align == VerticalAlignMode::Bottom) {
                it.rel_baseline = (line_h - top_extent) - it.descent - sp.vertical_offset_px;
            }
        }

        // Horizontal alignment & justify distribution.
        float align_dx = line_indent;
        extra_space_add.assign(items.size(), 0.0f);
        float final_line_w = total_line_w;

        if (constrained) {
            if (style.text_align == TextAlignMode::Center) {
                align_dx = line_indent + (max_w - total_line_w) * 0.5f;
            } else if (style.text_align == TextAlignMode::Right) {
                align_dx = line_indent + (max_w - total_line_w);
            } else if (style.text_align == TextAlignMode::Justify &&
                       !hard_break && !is_last_line && !add_ellipsis && !clamped_here &&
                       total_line_w < max_w - 1e-4f && items.size() > 1) {
                size_t space_gaps = 0;
                for (size_t k = 0; k + 1 < items.size(); ++k) {
                    const auto& c = prepared.clusters[items[k].cluster_index];
                    if (c.is_space && !c.is_nbsp && !c.is_tab) ++space_gaps;
                }
                const float spare = max_w - total_line_w;
                if (space_gaps > 0) {
                    const float per_gap = spare / static_cast<float>(space_gaps);
                    for (size_t k = 0; k + 1 < items.size(); ++k) {
                        const auto& c = prepared.clusters[items[k].cluster_index];
                        if (c.is_space && !c.is_nbsp && !c.is_tab) extra_space_add[k] = per_gap;
                    }
                    final_line_w = max_w;
                } else {
                    size_t cjk_gaps = 0;
                    for (size_t k = 0; k + 1 < items.size(); ++k) {
                        if (prepared.clusters[items[k].cluster_index].is_cjk ||
                            prepared.clusters[items[k + 1].cluster_index].is_cjk) {
                            ++cjk_gaps;
                        }
                    }
                    if (cjk_gaps > 0) {
                        const float per_gap = spare / static_cast<float>(cjk_gaps);
                        for (size_t k = 0; k + 1 < items.size(); ++k) {
                            if (prepared.clusters[items[k].cluster_index].is_cjk ||
                                prepared.clusters[items[k + 1].cluster_index].is_cjk) {
                                extra_space_add[k] = per_gap;
                            }
                        }
                        final_line_w = max_w;
                    }
                }
            }
        }

        ParagraphLine line;
        line.x = align_dx;
        line.y = cursor_y;
        line.width = final_line_w;
        line.height = line_h;
        line.ascent = top_extent;
        line.descent = line_h - top_extent;
        line.baseline_y = cursor_y + top_extent;
        line.run_offset = static_cast<uint32_t>(out_layout.positioned_runs.size());
        line.box_offset = static_cast<uint32_t>(out_layout.positioned_boxes.size());
        line.hard_break = hard_break;
        line.truncated_with_ellipsis = add_ellipsis;

        // Emit positioned runs, glyphs, and atomic boxes.
        float pen = align_dx;
        bool force_new_run = true;
        for (size_t k = 0; k < items.size(); ++k) {
            const auto& it = items[k];
            const auto& c = prepared.clusters[it.cluster_index];
            const auto& sp = prepared.spans[c.span_index];
            const float item_baseline_y = line.baseline_y + it.rel_baseline;
            const float gap_add = extra_space_add[k];

            if (c.is_atomic_box) {
                PositionedAtomicBox box;
                box.box_id = sp.box_id;
                box.style_run_id = sp.style_run_id;
                box.x = pen;
                box.y = item_baseline_y - sp.box_baseline_px;
                box.width = sp.box_width_px;
                box.height = sp.box_height_px;
                box.baseline_y = item_baseline_y;
                out_layout.positioned_boxes.push_back(box);
                pen += it.advance + gap_add;
                force_new_run = true;
                continue;
            }

            if (c.is_tab || c.glyph_count == 0) {
                pen += it.advance + gap_add;
                if (c.is_tab) force_new_run = true;
                continue;
            }

            for (uint32_t gi = 0; gi < c.glyph_count; ++gi) {
                const auto& g = prepared.glyphs[c.glyph_offset + gi];
                const float g_adv = g.x_advance_px + ((gi + 1 == c.glyph_count) ? gap_add : 0.0f);
                const bool can_merge =
                    !force_new_run &&
                    !out_layout.positioned_runs.empty() &&
                    out_layout.positioned_runs.size() > line.run_offset &&
                    !out_layout.positioned_runs.back().is_ellipsis &&
                    out_layout.positioned_runs.back().font_handle == g.font_handle &&
                    out_layout.positioned_runs.back().color_rgba8 == sp.color_rgba8 &&
                    out_layout.positioned_runs.back().font_size == sp.font_size &&
                    out_layout.positioned_runs.back().style_run_id == sp.style_run_id &&
                    std::fabs(out_layout.positioned_runs.back().baseline_y - item_baseline_y) < 1e-3f;
                if (!can_merge) {
                    PositionedGlyphRun run;
                    run.font_handle = g.font_handle;
                    run.color_rgba8 = sp.color_rgba8;
                    run.font_size = sp.font_size;
                    run.style_run_id = sp.style_run_id;
                    run.baseline_x = pen;
                    run.baseline_y = item_baseline_y;
                    run.glyph_offset = static_cast<uint32_t>(out_layout.positioned_glyphs.size());
                    out_layout.positioned_runs.push_back(run);
                    force_new_run = false;
                }
                PositionedGlyph pg;
                pg.glyph_id = g.glyph_id;
                pg.cluster = g.cluster;
                pg.x = pen + g.x_offset_px;
                pg.y = item_baseline_y - g.y_offset_px;
                pg.x_advance = g_adv;
                out_layout.positioned_glyphs.push_back(pg);
                out_layout.positioned_runs.back().glyph_count += 1;
                out_layout.positioned_runs.back().advance_width += g_adv;
                pen += g_adv;
            }
        }

        if (add_ellipsis) {
            PositionedGlyphRun erun;
            erun.font_handle = prepared.ellipsis_glyphs[0].font_handle;
            erun.color_rgba8 = style.ellipsis_color_rgba8;
            erun.font_size = prepared.ellipsis_font_size_px;
            erun.baseline_x = pen;
            erun.baseline_y = line.baseline_y;
            erun.advance_width = prepared.ellipsis_width_px;
            erun.glyph_offset = static_cast<uint32_t>(out_layout.positioned_glyphs.size());
            erun.glyph_count = static_cast<uint32_t>(prepared.ellipsis_glyphs.size());
            erun.is_ellipsis = true;
            for (const auto& g : prepared.ellipsis_glyphs) {
                PositionedGlyph pg;
                pg.glyph_id = g.glyph_id;
                pg.cluster = g.cluster;
                pg.x = pen + g.x_offset_px;
                pg.y = line.baseline_y - g.y_offset_px;
                pg.x_advance = g.x_advance_px;
                out_layout.positioned_glyphs.push_back(pg);
                pen += g.x_advance_px;
            }
            out_layout.positioned_runs.push_back(erun);
        }

        line.run_count = static_cast<uint32_t>(out_layout.positioned_runs.size()) - line.run_offset;
        line.box_count = static_cast<uint32_t>(out_layout.positioned_boxes.size()) - line.box_offset;
        out_layout.content_width = std::max(out_layout.content_width, line.x + line.width);
        out_layout.lines.push_back(line);

        cursor_y += line_h;
        ++line_idx;
        if (clamped_here) break;
    }

    if (ended_with_hard_break && (style.line_clamp == 0 || line_idx < style.line_clamp)) {
        ParagraphLine blank;
        blank.y = cursor_y;
        blank.height = strut_h;
        blank.ascent = strut_asc;
        blank.descent = strut_desc;
        blank.baseline_y = cursor_y + strut_asc;
        blank.run_offset = static_cast<uint32_t>(out_layout.positioned_runs.size());
        blank.box_offset = static_cast<uint32_t>(out_layout.positioned_boxes.size());
        out_layout.lines.push_back(blank);
        cursor_y += strut_h;
    }

    out_layout.content_height = cursor_y;
}

ParagraphLayoutCache::ParagraphLayoutCache(size_t max_layout_entries,
                                           size_t max_prepared_entries)
    : max_layout_entries_(std::max<size_t>(1, max_layout_entries)),
      max_prepared_entries_(std::max<size_t>(1, max_prepared_entries)) {}

int32_t ParagraphLayoutCache::quantizeWidth(float avail_width) {
    if (!std::isfinite(avail_width) || avail_width < 0.0f) {
        return std::numeric_limits<int32_t>::max();
    }
    const double scaled = static_cast<double>(avail_width) * 64.0;
    if (scaled >= static_cast<double>(std::numeric_limits<int32_t>::max() - 1)) {
        return std::numeric_limits<int32_t>::max() - 1;
    }
    return static_cast<int32_t>(std::llround(scaled));
}

const PreparedParagraph* ParagraphLayoutCache::getOrPrepare(uint64_t content_version_hash,
                                                            const ParagraphStyle& style,
                                                            const InlineSpanInput* spans,
                                                            size_t span_count,
                                                            TextShaperFn shaper,
                                                            void* user_data) {
    auto it = prepared_.find(content_version_hash);
    if (it != prepared_.end()) {
        ++stats_.prepare_cache_hits;
        return it->second.get();
    }
    if (prepared_.size() >= max_prepared_entries_) {
        prepared_.erase(prepared_.begin());
    }
    auto prep = std::make_unique<PreparedParagraph>();
    ++stats_.shaping_passes;
    prepareParagraph(style, spans, span_count, shaper, user_data, *prep, &stats_.shaper_callbacks);
    const PreparedParagraph* ptr = prep.get();
    prepared_.emplace(content_version_hash, std::move(prep));
    return ptr;
}

IntrinsicWidths ParagraphLayoutCache::measureIntrinsic(uint64_t content_version_hash,
                                                       const ParagraphStyle& style,
                                                       const InlineSpanInput* spans,
                                                       size_t span_count,
                                                       TextShaperFn shaper,
                                                       void* user_data) {
    const PreparedParagraph* prep = getOrPrepare(content_version_hash, style, spans, span_count, shaper, user_data);
    return IntrinsicWidths{prep->min_content_width, prep->max_content_width};
}

const ParagraphLayout* ParagraphLayoutCache::getOrLayout(uint64_t content_version_hash,
                                                         float avail_width,
                                                         const ParagraphStyle& style,
                                                         const InlineSpanInput* spans,
                                                         size_t span_count,
                                                         TextShaperFn shaper,
                                                         void* user_data) {
    const LayoutKey key{content_version_hash, quantizeWidth(avail_width)};
    auto lit = layouts_.find(key);
    if (lit != layouts_.end()) {
        ++stats_.layout_cache_hits;
        return lit->second.get();
    }
    const PreparedParagraph* prep = getOrPrepare(content_version_hash, style, spans, span_count, shaper, user_data);
    if (layouts_.size() >= max_layout_entries_) {
        layouts_.erase(layouts_.begin());
    }
    auto layout = std::make_unique<ParagraphLayout>();
    ++stats_.layout_passes;
    layoutParagraph(*prep, avail_width, *layout);
    const ParagraphLayout* ptr = layout.get();
    layouts_.emplace(key, std::move(layout));
    return ptr;
}

const ParagraphLayout* ParagraphLayoutCache::findLayout(uint64_t content_version_hash,
                                                        float avail_width) const {
    const LayoutKey key{content_version_hash, quantizeWidth(avail_width)};
    auto lit = layouts_.find(key);
    return (lit != layouts_.end()) ? lit->second.get() : nullptr;
}

void ParagraphLayoutCache::invalidate(uint64_t content_version_hash) {
    prepared_.erase(content_version_hash);
    for (auto it = layouts_.begin(); it != layouts_.end();) {
        if (it->first.content_hash == content_version_hash) {
            it = layouts_.erase(it);
        } else {
            ++it;
        }
    }
}

void ParagraphLayoutCache::clear() {
    prepared_.clear();
    layouts_.clear();
}

} // namespace dong::render
