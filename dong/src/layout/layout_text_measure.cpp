#include "layout_engine_internal.hpp"
#include "../core/log.h"
#include "../render/font_resolver.hpp"
#include "../render/text_shaper.hpp"
#include <yoga/YGConfig.h>
#include <yoga/YGNode.h>
#include <yoga/Yoga.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace dong::layout {

using dong::collapseSpacesPreserveNewlines;
using dong::collapseWhitespace;
using dong::render::ShapedText;
using dong::render::TextMeasureCache;
using dong::render::TextMeasureCacheKey;
using dong::render::TextMeasureResult;
using dong::render::TextShapeRequest;
using dong::render::TextShaper;

bool CachedShapedParagraph::matches(const std::string& req_text,
                                    const dom::ComputedStyle& style,
                                    float req_font_size,
                                    const std::string& req_lang) const {
    if (!valid || segments.empty()) {
        return false;
    }
    if (font_generation != dong::render::getFontRegistryGeneration()) {
        return false;
    }
    if (text != req_text) return false;
    if (white_space != style.white_space) return false;
    if (std::fabs(font_size - req_font_size) > 1e-3f) return false;
    if (std::fabs(letter_spacing_em - style.letter_spacing_em) > 1e-4f) return false;
    if (std::fabs(word_spacing_px - style.word_spacing_px) > 1e-3f) return false;
    if (font_family != style.font_family) return false;
    if (lang != req_lang) return false;
    if (font_weight != toString(style.font_weight)) return false;
    if (font_style != toString(style.font_style)) return false;
    return true;
}

const CachedShapedParagraph* Engine::getCachedShapedParagraph(const dom::DOMNode* dom_node,
                                                              const std::string& normalized_text,
                                                              const dom::ComputedStyle& style,
                                                              float font_size,
                                                              const std::string& lang) const {
    if (!dom_node) return nullptr;
    auto it = shaped_paragraphs_.find(dom_node);
    if (it == shaped_paragraphs_.end()) return nullptr;
    if (!it->second.matches(normalized_text, style, font_size, lang)) {
        return nullptr;
    }
    return &it->second;
}

void Engine::measureTextLeafNode(const dom::DOMNode* dom_node,
                                 float width, int width_mode,
                                 float height, int height_mode,
                                 float& out_width, float& out_height) {
    out_width = 0.0f;
    out_height = 0.0f;
    if (!dom_node) return;

    const YGMeasureMode w_mode = static_cast<YGMeasureMode>(width_mode);
    const YGMeasureMode h_mode = static_cast<YGMeasureMode>(height_mode);

    const bool has_w_constraint = (w_mode != YGMeasureModeUndefined) && std::isfinite(width);
    const float wrap_w = has_w_constraint ? std::max(0.0f, width) : 0.0f;

    CachedShapedParagraph& cache_slot = shaped_paragraphs_[dom_node];
    detail::WrappedTextMetrics m = detail::measureWrappedTextPx(dom_node, wrap_w, text_shaper_, &cache_slot);
    float measured_w = 0.0f;
    float measured_h = 0.0f;
    if (m.valid) {
        // Round width up + 1px safety margin so Painter's advance rounding never wraps the last char.
        measured_w = (m.max_line_width_px > 0.0f) ? (std::ceil(m.max_line_width_px) + 1.0f) : 0.0f;
        measured_h = m.total_height_px;
    }

    if (w_mode == YGMeasureModeExactly && std::isfinite(width)) {
        out_width = std::max(0.0f, width);
    } else if (w_mode == YGMeasureModeAtMost && std::isfinite(width)) {
        out_width = std::min(std::max(0.0f, width), measured_w);
    } else {
        out_width = measured_w;
    }

    if (h_mode == YGMeasureModeExactly && std::isfinite(height)) {
        out_height = std::max(0.0f, height);
    } else if (h_mode == YGMeasureModeAtMost && std::isfinite(height)) {
        out_height = std::min(std::max(0.0f, height), measured_h);
    } else {
        out_height = measured_h;
    }

    if (!std::isfinite(out_width) || out_width < 0.0f) out_width = 0.0f;
    if (!std::isfinite(out_height) || out_height < 0.0f) out_height = 0.0f;
}

namespace detail {

namespace {

float resolveEffectiveLineHeightPx(const dom::ComputedStyle& style, float font_size, float shaped_lh_px) {
    float lh = shaped_lh_px;
    if (style.line_height > 0.0f) {
        lh = style.line_height_is_unitless ? (style.line_height * font_size) : style.line_height;
    }
    if (!std::isfinite(lh) || lh <= 0.0f) {
        lh = font_size * 1.2f;
    }
    // Enforce browser-like minimum for `line-height: normal`.
    if (style.line_height <= 0.0f) {
        lh = std::max(lh, font_size * 1.2f);
    }
    return lh;
}

bool isReplacedOrNonTextTag(const std::string& tag) {
    return tag == "input" || tag == "textarea" || tag == "select" ||
           tag == "img" || tag == "video" || tag == "hr" || tag == "br" ||
           tag == "canvas" || tag == "svg" || tag == "script" || tag == "style" ||
           tag == "head" || tag == "iframe" || tag == "option" || tag == "optgroup";
}

bool collectDirectTextForNode(const dom::DOMNode* node,
                              bool& out_ws_preserves_newlines,
                              std::string& out_text) {
    if (!node) return false;
    const auto& style = node->getComputedStyle();
    bool has_text_child = false;
    bool has_element_child = false;
    std::string raw_text;
    for (const auto& child : node->getChildren()) {
        if (!child) continue;
        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            raw_text += child->getTextContent();
            has_text_child = true;
        } else if (child->getType() == dom::DOMNode::NodeType::ELEMENT) {
            has_element_child = true;
        }
    }
    if (!has_text_child) return false;

    const std::string& tag = node->getTagName();
    if (isReplacedOrNonTextTag(tag)) return false;

    const bool tag_prefers_text =
        tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" ||
        tag == "h5" || tag == "h6" || tag == "p" || tag == "span" ||
        tag == "a" || tag == "button" || tag == "code" || tag == "div" ||
        tag == "footer" || tag == "li" || tag == "label" || tag == "pre" ||
        tag == "blockquote" || tag == "td" || tag == "th" || tag == "dt" ||
        tag == "dd" || tag == "summary" || tag == "caption" || tag == "figcaption";

    if (has_element_child && !tag_prefers_text) {
        return false;
    }

    out_ws_preserves_newlines =
        (style.white_space == dom::CSSWhiteSpace::PreWrap ||
         style.white_space == dom::CSSWhiteSpace::Pre ||
         style.white_space == dom::CSSWhiteSpace::PreLine ||
         style.white_space == dom::CSSWhiteSpace::BreakSpaces);

    if (style.white_space == dom::CSSWhiteSpace::Pre) {
        out_text = raw_text;
    } else if (out_ws_preserves_newlines) {
        out_text = collapseSpacesPreserveNewlines(raw_text);
    } else {
        out_text = collapseWhitespace(raw_text);
    }

    if (!out_text.empty() && style.text_transform != dom::CSSTextTransform::None) {
        if (style.text_transform == dom::CSSTextTransform::Uppercase) {
            std::transform(out_text.begin(), out_text.end(), out_text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        } else if (style.text_transform == dom::CSSTextTransform::Lowercase) {
            std::transform(out_text.begin(), out_text.end(), out_text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        }
    }

    return !out_text.empty();
}

// Single-pass O(G) prefix-sum line breaking for one shaped text segment (no '\n').
// Optionally records trimmed visible glyph ranges [glyph_start, glyph_end) in `out_slices`
// so Painter can emit wrapped lines directly without re-shaping.
void measureShapedSegmentLines(const std::string& text,
                               const ShapedText& shaped,
                               const dom::ComputedStyle& style,
                               float font_size,
                               float wrap_width_px,
                               bool allow_wrap,
                               float& out_max_line_w_px,
                               int& out_line_count,
                               std::vector<ShapedLineSlice>* out_slices = nullptr) {
    out_max_line_w_px = 0.0f;
    out_line_count = 0;
    if (out_slices) {
        out_slices->clear();
    }
    const auto& glyphs = shaped.glyphs;
    const size_t G = glyphs.size();
    const float scale = shaped.scale_to_pixels;
    if (G == 0 || scale <= 0.0f || !std::isfinite(scale)) {
        return;
    }

    const float letter_spacing_units =
        (style.letter_spacing_em != 0.0f) ? ((style.letter_spacing_em * font_size) / scale) : 0.0f;
    const float word_spacing_units =
        (style.word_spacing_px != 0.0f) ? (style.word_spacing_px / scale) : 0.0f;

    // O(G) prefix sum of space glyphs.
    std::vector<uint8_t> is_space_glyph(G, 0);
    std::vector<uint32_t> prefix_spaces(G + 1, 0);
    for (size_t gi = 0; gi < G; ++gi) {
        const uint32_t cl = glyphs[gi].cluster;
        const uint8_t sp = (cl < text.size() && text[cl] == ' ') ? 1u : 0u;
        is_space_glyph[gi] = sp;
        prefix_spaces[gi + 1] = prefix_spaces[gi] + sp;
    }

    // O(1) width query for half-open glyph range [a, b).
    auto rangeWidthPx = [&](size_t a, size_t b) -> float {
        if (b <= a || a >= G) return 0.0f;
        const size_t last = b - 1;
        const float left = glyphs[a].pen_x_units;
        const float right = glyphs[last].pen_x_units + glyphs[last].advance_x_units;
        float w_units = std::max(0.0f, right - left);
        if (a == 0 && b == G && shaped.width_units > w_units) {
            w_units = shaped.width_units;
        }
        const size_t count = b - a;
        if (count > 1 && letter_spacing_units != 0.0f) {
            w_units += letter_spacing_units * static_cast<float>(count - 1);
        }
        if (word_spacing_units != 0.0f) {
            uint32_t spaces = prefix_spaces[b] - prefix_spaces[a];
            if (spaces > 0 && is_space_glyph[last]) {
                --spaces;
            }
            if (spaces > 0) {
                w_units += word_spacing_units * static_cast<float>(spaces);
            }
        }
        const float px = w_units * scale;
        return (px > 0.0f && std::isfinite(px)) ? px : 0.0f;
    };

    const float full_w_px = rangeWidthPx(0, G);
    if (!allow_wrap || wrap_width_px <= 0.0f || !std::isfinite(wrap_width_px) ||
        full_w_px <= wrap_width_px + 0.1f) {
        out_max_line_w_px = full_w_px;
        out_line_count = 1;
        if (out_slices) {
            out_slices->push_back(ShapedLineSlice{0u, static_cast<uint32_t>(G), full_w_px});
        }
        return;
    }

    // Build sorted break-point glyph indices in a single O(N + G) pass.
    // Break opportunities: after ASCII space or after non-ASCII (CJK) UTF-8 codepoint.
    std::vector<size_t> break_gis;
    break_gis.reserve(std::min<size_t>(G + 1, text.size() + 1));
    size_t glyph_cursor = 0;
    auto pushBreakByte = [&](size_t byte_index) {
        while (glyph_cursor < G && glyphs[glyph_cursor].cluster < byte_index) {
            ++glyph_cursor;
        }
        if (glyph_cursor > 0 && (break_gis.empty() || break_gis.back() != glyph_cursor)) {
            break_gis.push_back(glyph_cursor);
        }
    };

    size_t i_byte = 0;
    while (i_byte < text.size()) {
        unsigned char c = static_cast<unsigned char>(text[i_byte]);
        if ((c & 0x80u) == 0) {
            ++i_byte;
            if (c == ' ') {
                pushBreakByte(i_byte);
            }
            continue;
        }
        size_t char_len = 1;
        if ((c & 0xE0u) == 0xC0u) char_len = 2;
        else if ((c & 0xF0u) == 0xE0u) char_len = 3;
        else if ((c & 0xF8u) == 0xF0u) char_len = 4;
        i_byte = std::min(i_byte + char_len, text.size());
        pushBreakByte(i_byte);
    }
    if (break_gis.empty() || break_gis.back() != G) {
        break_gis.push_back(G);
    }

    // Single-pass O(G) greedy line breaking using O(1) prefix-sum range queries.
    int lines = 0;
    float max_w = 0.0f;
    size_t line_start = 0;
    size_t bi = 0;
    while (line_start < G) {
        while (line_start < G && is_space_glyph[line_start]) {
            ++line_start;
        }
        if (line_start >= G) break;

        while (bi < break_gis.size() && break_gis[bi] <= line_start) {
            ++bi;
        }

        size_t best_gi = line_start;
        float best_w = 0.0f;
        size_t scan_bi = bi;
        while (scan_bi < break_gis.size()) {
            const size_t cand_gi = break_gis[scan_bi];
            // Measure trimmed visible width (excluding trailing space at break boundary)
            size_t vis_end = cand_gi;
            while (vis_end > line_start && is_space_glyph[vis_end - 1]) {
                --vis_end;
            }
            const float w_px = (vis_end > line_start) ? rangeWidthPx(line_start, vis_end) : 0.0f;
            if (w_px <= wrap_width_px + 0.1f) {
                best_gi = cand_gi;
                best_w = w_px;
                ++scan_bi;
            } else {
                break;
            }
        }

        if (best_gi == line_start) {
            // Unbreakable token wider than wrap_width_px: take the next break opportunity.
            if (bi < break_gis.size()) {
                best_gi = break_gis[bi];
                size_t vis_end = best_gi;
                while (vis_end > line_start && is_space_glyph[vis_end - 1]) {
                    --vis_end;
                }
                best_w = (vis_end > line_start) ? rangeWidthPx(line_start, vis_end) : rangeWidthPx(line_start, best_gi);
                ++bi;
            } else {
                best_gi = G;
                best_w = rangeWidthPx(line_start, G);
            }
        } else {
            bi = scan_bi;
        }

        if (best_gi <= line_start) {
            best_gi = line_start + 1;
        }
        if (out_slices) {
            size_t vis_end = best_gi;
            while (vis_end > line_start && is_space_glyph[vis_end - 1]) {
                --vis_end;
            }
            if (vis_end > line_start) {
                out_slices->push_back(ShapedLineSlice{
                    static_cast<uint32_t>(line_start),
                    static_cast<uint32_t>(vis_end),
                    best_w
                });
            }
        }
        max_w = std::max(max_w, best_w);
        ++lines;
        line_start = best_gi;
    }

    out_max_line_w_px = max_w;
    out_line_count = std::max(lines, 1);
}

} // anonymous namespace

// Compute intrinsic single-line text width (including padding + border)
float computeIntrinsicTextWidth(const dom::DOMNodePtr& node, TextShaper& shaper) {
    if (!node) return 0.0f;
    const auto& style = node->getComputedStyle();
    float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;

    bool has_text_child = false;
    std::string raw_text;
    for (const auto& child : node->getChildren()) {
        if (!child) continue;
        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            raw_text += child->getTextContent();
            has_text_child = true;
        }
    }
    if (!has_text_child) return 0.0f;

    std::string text = collapseWhitespace(raw_text);
    if (text.empty()) return 0.0f;

    TextMeasureCacheKey cache_key{
        text,
        style.font_family,
        toString(style.font_weight),
        toString(style.font_style),
        font_size,
        style.letter_spacing_em,
        style.word_spacing_px
    };

    TextMeasureResult cached_result;
    auto& cache = TextMeasureCache::instance();

    float content_width = 0.0f;
    if (cache.lookup(cache_key, cached_result) && cached_result.valid) {
        content_width = cached_result.content_width_px;
    } else {
        TextShapeRequest req{};
        req.text = text;
        req.font_family = style.font_family;
        req.font_weight = toString(style.font_weight);
        req.font_style = toString(style.font_style);
        req.font_size = font_size;

        ShapedText shaped{};
        if (!shaper.shape(req, shaped) || shaped.glyphs.empty()) {
            return 0.0f;
        }

        const float scale = shaped.scale_to_pixels;
        if (scale <= 0.0f || !std::isfinite(scale)) {
            return 0.0f;
        }

        float min_x_units = shaped.glyphs.front().pen_x_units;
        float max_x_units = shaped.glyphs.front().pen_x_units + shaped.glyphs.front().advance_x_units;
        for (const auto& g : shaped.glyphs) {
            min_x_units = std::min(min_x_units, g.pen_x_units);
            max_x_units = std::max(max_x_units, g.pen_x_units + g.advance_x_units);
        }

        content_width = (max_x_units - min_x_units) * scale;
        if (content_width < 0.0f || !std::isfinite(content_width)) {
            content_width = shaped.width_units * scale;
        }
        if (content_width < 0.0f) content_width = 0.0f;

        if (style.letter_spacing_em != 0.0f) {
            const float letter_spacing_px = style.letter_spacing_em * font_size;
            const int glyph_count = static_cast<int>(shaped.glyphs.size());
            if (glyph_count > 1) {
                content_width += letter_spacing_px * static_cast<float>(glyph_count - 1);
            }
        }

        int space_count = 0;
        if (style.word_spacing_px != 0.0f) {
            for (const auto& g : shaped.glyphs) {
                if (g.cluster < text.size() && text[g.cluster] == ' ') {
                    ++space_count;
                }
            }
            int effective_spaces = space_count;
            if (!shaped.glyphs.empty()) {
                const auto& g_last = shaped.glyphs.back();
                if (g_last.cluster < text.size() && text[g_last.cluster] == ' ') {
                    effective_spaces = std::max(0, effective_spaces - 1);
                }
            }
            if (effective_spaces > 0) {
                content_width += style.word_spacing_px * static_cast<float>(effective_spaces);
            }
        }

        TextMeasureResult result;
        result.content_width_px = content_width;
        result.line_height_px = shaped.line_height_units * scale;
        result.scale_to_pixels = scale;
        result.ascent_units = shaped.ascent_units;
        result.descent_units = shaped.descent_units;
        result.line_height_units = shaped.line_height_units;
        result.glyph_count = shaped.glyphs.size();
        result.space_count = space_count;
        result.valid = true;
        cache.insert(cache_key, result);
    }

    float pad_left = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
    float pad_right = style.padding_right.isPixel() ? style.padding_right.value : 0.0f;
    float border_w = style.border_width > 0.0f ? style.border_width : 0.0f;

    float result = content_width + pad_left + pad_right + border_w * 2.0f;

    if (result > 0.0f && isSanePositiveLength(result)) {
        result += 1.0f;
    }

    if (!isSanePositiveLength(result)) {
        return 0.0f;
    }

    return result;
}

float computeIntrinsicTextHeight(const dom::DOMNodePtr& node, TextShaper& shaper) {
    if (!node) return 0.0f;
    const auto& style = node->getComputedStyle();
    float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;

    bool has_text_child = false;
    bool has_element_child = false;
    std::string raw_text;
    for (const auto& child : node->getChildren()) {
        if (!child) continue;
        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            raw_text += child->getTextContent();
            has_text_child = true;
        } else if (child->getType() == dom::DOMNode::NodeType::ELEMENT) {
            has_element_child = true;
        }
    }
    const std::string tag = node->getTagName();
    const bool tag_prefers_text =
        tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" ||
        tag == "h5" || tag == "h6" || tag == "p" || tag == "span" ||
        tag == "button" || tag == "code" || tag == "div" || tag == "footer";
    if (!has_text_child || (!tag_prefers_text && has_element_child)) {
        return 0.0f;
    }

    std::string text = collapseWhitespace(raw_text);
    if (text.empty()) return 0.0f;

    TextMeasureCacheKey cache_key{
        text,
        style.font_family,
        toString(style.font_weight),
        toString(style.font_style),
        font_size,
        style.letter_spacing_em,
        style.word_spacing_px
    };

    TextMeasureResult cached_result;
    auto& cache = TextMeasureCache::instance();

    float effective_line_height = 0.0f;
    if (cache.lookup(cache_key, cached_result) && cached_result.valid && cached_result.line_height_px > 0.0f) {
        effective_line_height = cached_result.line_height_px;
    } else {
        TextShapeRequest req{};
        req.text = text;
        req.font_family = style.font_family;
        req.font_weight = toString(style.font_weight);
        req.font_style = toString(style.font_style);
        req.font_size = font_size;

        ShapedText shaped{};
        if (!shaper.shape(req, shaped) || shaped.glyphs.empty()) {
            DONG_LOG_INFO("[computeIntrinsicTextHeight] shaping failed for text='%s' font_size=%.1f",
                          text.c_str(), font_size);
            return 0.0f;
        }

        const float scale = shaped.scale_to_pixels;
        if (scale <= 0.0f || scale > 1.0f || !std::isfinite(scale)) {
            DONG_LOG_INFO("[computeIntrinsicTextHeight] INVALID scale=%.6f for text='%s'",
                          scale, text.substr(0, 20).c_str());
            return font_size * 1.2f;
        }

        effective_line_height = shaped.line_height_units * scale;
        if (!isSanePositiveLength(shaped.line_height_units)) {
            DONG_LOG_INFO("[computeIntrinsicTextHeight] INVALID line_height_units=%.1f for text='%s'",
                          shaped.line_height_units, text.substr(0, 20).c_str());
            return font_size * 1.2f;
        }

        float content_width_px = 0.0f;
        {
            float min_x_units = shaped.glyphs.front().pen_x_units;
            float max_x_units = shaped.glyphs.front().pen_x_units + shaped.glyphs.front().advance_x_units;
            for (const auto& g : shaped.glyphs) {
                min_x_units = std::min(min_x_units, g.pen_x_units);
                max_x_units = std::max(max_x_units, g.pen_x_units + g.advance_x_units);
            }

            content_width_px = (max_x_units - min_x_units) * scale;
            if (content_width_px < 0.0f || !std::isfinite(content_width_px)) {
                content_width_px = shaped.width_units * scale;
            }
            if (content_width_px < 0.0f) {
                content_width_px = 0.0f;
            }

            if (style.letter_spacing_em != 0.0f) {
                const float letter_spacing_px = style.letter_spacing_em * font_size;
                const int glyph_count = static_cast<int>(shaped.glyphs.size());
                if (glyph_count > 1) {
                    content_width_px += letter_spacing_px * static_cast<float>(glyph_count - 1);
                }
            }
        }

        int space_count = 0;
        if (style.word_spacing_px != 0.0f) {
            for (const auto& g : shaped.glyphs) {
                if (g.cluster < text.size() && text[g.cluster] == ' ') {
                    ++space_count;
                }
            }
            if (space_count > 0) {
                content_width_px += style.word_spacing_px * static_cast<float>(space_count);
            }
        }

        TextMeasureResult result_to_cache;
        result_to_cache.content_width_px = content_width_px;
        result_to_cache.line_height_px = effective_line_height;
        result_to_cache.scale_to_pixels = scale;
        result_to_cache.ascent_units = shaped.ascent_units;
        result_to_cache.descent_units = shaped.descent_units;
        result_to_cache.line_height_units = shaped.line_height_units;
        result_to_cache.glyph_count = shaped.glyphs.size();
        result_to_cache.space_count = space_count;
        result_to_cache.valid = true;
        cache.insert(cache_key, result_to_cache);
    }

    const float min_line_height = font_size * 1.2f;
    if (effective_line_height < min_line_height) {
        effective_line_height = min_line_height;
    }

    float pad_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
    float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;

    float result = effective_line_height + pad_top + pad_bottom;
    if (!isSanePositiveLength(result)) {
        DONG_LOG_INFO("[computeIntrinsicTextHeight] INVALID result=%.1f for text='%s' (effective_line_height=%.1f)",
                      result, text.substr(0, 20).c_str(), effective_line_height);
        return font_size * 1.2f;
    }

    return result;
}

bool shouldUseTextMeasureFunc(const dom::DOMNodePtr& node) {
    if (!node || node->getType() != dom::DOMNode::NodeType::ELEMENT) return false;
    const auto& style = node->getComputedStyle();
    if (style.display == dom::CSSDisplay::None || style.display == dom::CSSDisplay::Contents) {
        return false;
    }
    if (isTableLikeDisplay(style.display)) {
        return false;
    }
    bool ws_nl = false;
    std::string text;
    return collectDirectTextForNode(node.get(), ws_nl, text);
}

WrappedTextMetrics measureWrappedTextPx(const dom::DOMNode* node,
                                        float wrap_width_px,
                                        TextShaper& shaper,
                                        CachedShapedParagraph* cache_slot) {
    WrappedTextMetrics out{};
    if (!node) return out;

    bool ws_preserves_newlines = false;
    std::string text;
    if (!collectDirectTextForNode(node, ws_preserves_newlines, text)) {
        if (cache_slot) cache_slot->valid = false;
        return out;
    }

    const auto& style = node->getComputedStyle();
    const float font_size = (style.font_size > 0.0f && std::isfinite(style.font_size)) ? style.font_size : 16.0f;
    const bool allow_wrap = (style.white_space != dom::CSSWhiteSpace::Nowrap &&
                             style.white_space != dom::CSSWhiteSpace::Pre);
    const std::string lang = node->getEffectiveLang();
    const bool has_forced_newlines = ws_preserves_newlines && (text.find('\n') != std::string::npos);

    // Fast path: reuse already-shaped segments when Yoga re-invokes YGMeasureFunc
    // for the same node/text/style at a different wrap width!
    if (cache_slot && cache_slot->matches(text, style, font_size, lang) &&
        cache_slot->has_forced_newlines == has_forced_newlines) {
        const float effective_lh = resolveEffectiveLineHeightPx(
            style, font_size, cache_slot->line_height_units * cache_slot->scale_to_pixels);

        int total_lines = 0;
        float max_line_w = 0.0f;
        const bool same_width = (std::fabs(cache_slot->wrap_width_px - wrap_width_px) <= 0.25f);
        for (auto& seg : cache_slot->segments) {
            if (seg.text.empty() || seg.shaped.glyphs.empty()) {
                total_lines += 1;
                continue;
            }
            if (same_width && !seg.lines.empty()) {
                for (const auto& sl : seg.lines) {
                    max_line_w = std::max(max_line_w, sl.width_px);
                }
                total_lines += static_cast<int>(seg.lines.size());
            } else {
                float seg_max_w = 0.0f;
                int seg_lines = 0;
                measureShapedSegmentLines(seg.text, seg.shaped, style, font_size,
                                          wrap_width_px, allow_wrap, seg_max_w, seg_lines, &seg.lines);
                max_line_w = std::max(max_line_w, seg_max_w);
                total_lines += std::max(seg_lines, 1);
            }
        }
        cache_slot->wrap_width_px = wrap_width_px;
        out.line_count = std::max(total_lines, 1);
        out.line_height_px = effective_lh;
        out.max_line_width_px = max_line_w;
        out.total_height_px = effective_lh * static_cast<float>(out.line_count);
        out.valid = true;
        return out;
    }

    TextShapeRequest req{};
    req.font_family = style.font_family;
    req.font_weight = toString(style.font_weight);
    req.font_style = toString(style.font_style);
    req.font_size = font_size;
    req.lang = lang;

    const uint64_t current_font_gen = dong::render::getFontRegistryGeneration();
    CachedShapedParagraph local_para;
    CachedShapedParagraph& para = cache_slot ? *cache_slot : local_para;
    para.valid = false;
    para.segments.clear();
    para.text = text;
    para.font_family = req.font_family;
    para.font_weight = req.font_weight;
    para.font_style = req.font_style;
    para.lang = lang;
    para.font_size = font_size;
    para.letter_spacing_em = style.letter_spacing_em;
    para.word_spacing_px = style.word_spacing_px;
    para.white_space = style.white_space;
    para.has_forced_newlines = has_forced_newlines;
    para.wrap_width_px = wrap_width_px;
    para.font_generation = current_font_gen;

    if (has_forced_newlines) {
        TextShapeRequest sample_req = req;
        sample_req.text = "X";
        ShapedText sample{};
        float shaped_lh = font_size * 1.2f;
        if (shaper.shape(sample_req, sample) && sample.scale_to_pixels > 0.0f && std::isfinite(sample.scale_to_pixels)) {
            shaped_lh = sample.line_height_units * sample.scale_to_pixels;
            para.scale_to_pixels = sample.scale_to_pixels;
            para.ascent_units = sample.ascent_units;
            para.descent_units = sample.descent_units;
            para.line_height_units = sample.line_height_units;
            para.units_per_em = sample.units_per_em;
        }
        const float effective_lh = resolveEffectiveLineHeightPx(style, font_size, shaped_lh);

        int total_lines = 0;
        float max_line_w = 0.0f;
        size_t seg_start = 0;
        while (seg_start <= text.size()) {
            size_t nl_pos = text.find('\n', seg_start);
            size_t seg_end = (nl_pos == std::string::npos) ? text.size() : nl_pos;
            std::string seg_text = text.substr(seg_start, seg_end - seg_start);

            ShapedParagraphSegment seg_entry{};
            seg_entry.text = seg_text;
            if (seg_text.empty()) {
                total_lines += 1;
            } else {
                TextShapeRequest seg_req = req;
                seg_req.text = seg_text;
                if (shaper.shape(seg_req, seg_entry.shaped) && !seg_entry.shaped.glyphs.empty()) {
                    if (para.scale_to_pixels <= 0.0f && seg_entry.shaped.scale_to_pixels > 0.0f) {
                        para.scale_to_pixels = seg_entry.shaped.scale_to_pixels;
                        para.ascent_units = seg_entry.shaped.ascent_units;
                        para.descent_units = seg_entry.shaped.descent_units;
                        para.line_height_units = seg_entry.shaped.line_height_units;
                        para.units_per_em = seg_entry.shaped.units_per_em;
                    }
                    float seg_max_w = 0.0f;
                    int seg_lines = 0;
                    measureShapedSegmentLines(seg_entry.text, seg_entry.shaped, style, font_size,
                                              wrap_width_px, allow_wrap, seg_max_w, seg_lines,
                                              cache_slot ? &seg_entry.lines : nullptr);
                    max_line_w = std::max(max_line_w, seg_max_w);
                    total_lines += std::max(seg_lines, 1);
                } else {
                    total_lines += 1;
                }
            }
            if (cache_slot) {
                para.segments.push_back(std::move(seg_entry));
            }
            if (nl_pos == std::string::npos) break;
            seg_start = nl_pos + 1;
        }
        para.valid = (cache_slot != nullptr && para.scale_to_pixels > 0.0f && !para.segments.empty());
        out.line_count = std::max(total_lines, 1);
        out.line_height_px = effective_lh;
        out.max_line_width_px = max_line_w;
        out.total_height_px = effective_lh * static_cast<float>(out.line_count);
        out.valid = true;
        return out;
    }

    req.text = text;
    ShapedParagraphSegment single_seg{};
    single_seg.text = text;
    if (!shaper.shape(req, single_seg.shaped) || single_seg.shaped.glyphs.empty() ||
        single_seg.shaped.scale_to_pixels <= 0.0f || !std::isfinite(single_seg.shaped.scale_to_pixels)) {
        return out;
    }

    para.scale_to_pixels = single_seg.shaped.scale_to_pixels;
    para.ascent_units = single_seg.shaped.ascent_units;
    para.descent_units = single_seg.shaped.descent_units;
    para.line_height_units = single_seg.shaped.line_height_units;
    para.units_per_em = single_seg.shaped.units_per_em;

    const float effective_lh = resolveEffectiveLineHeightPx(
        style, font_size, single_seg.shaped.line_height_units * single_seg.shaped.scale_to_pixels);

    float max_line_w = 0.0f;
    int line_count = 0;
    measureShapedSegmentLines(single_seg.text, single_seg.shaped, style, font_size,
                              wrap_width_px, allow_wrap, max_line_w, line_count,
                              cache_slot ? &single_seg.lines : nullptr);

    if (cache_slot) {
        para.segments.push_back(std::move(single_seg));
        para.valid = true;
    }

    out.line_count = std::max(line_count, 1);
    out.line_height_px = effective_lh;
    out.max_line_width_px = max_line_w;
    out.total_height_px = effective_lh * static_cast<float>(out.line_count);
    out.valid = true;
    return out;
}

YGSize yogaTextMeasureCallback(YGNodeConstRef yoga_node,
                               float width,
                               YGMeasureMode width_mode,
                               float height,
                               YGMeasureMode height_mode) {
    YGSize result{0.0f, 0.0f};
    if (!yoga_node) return result;
    const auto* dom_node = static_cast<const dom::DOMNode*>(YGNodeGetContext(yoga_node));
    YGConfigConstRef cfg = YGNodeGetConfig(const_cast<YGNodeRef>(yoga_node));
    auto* engine = cfg ? static_cast<Engine*>(YGConfigGetContext(cfg)) : nullptr;
    if (!dom_node || !engine) return result;

    engine->measureTextLeafNode(dom_node,
                                width, static_cast<int>(width_mode),
                                height, static_cast<int>(height_mode),
                                result.width, result.height);
    return result;
}

float computeIntrinsicTextHeight(const dom::DOMNodePtr& node, float parent_content_width_px, TextShaper& shaper) {
    if (!node) return 0.0f;

    const auto& style = node->getComputedStyle();
    const float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;

    float wrap_width_px = 0.0f;
    {
        const float pad_h = (style.padding_left.isPixel() ? style.padding_left.value : 0.0f) +
                            (style.padding_right.isPixel() ? style.padding_right.value : 0.0f);
        const float border_h = (style.border_width > 0.0f ? style.border_width : 0.0f) * 2.0f;

        if (style.width.isPixel()) {
            wrap_width_px = style.width.value;
            if (style.box_sizing == dom::CSSBoxSizing::BorderBox) {
                wrap_width_px -= (pad_h + border_h);
            }
        } else if (style.width.isPercent() && parent_content_width_px > 0.0f) {
            wrap_width_px = parent_content_width_px * style.width.value / 100.0f;
        } else if (style.width.isAuto() && parent_content_width_px > 0.0f) {
            wrap_width_px = parent_content_width_px;
        }

        if (wrap_width_px < 0.0f || !std::isfinite(wrap_width_px)) {
            wrap_width_px = 0.0f;
        }
    }

    if (wrap_width_px <= 0.0f) {
        return computeIntrinsicTextHeight(node, shaper);
    }

    WrappedTextMetrics m = measureWrappedTextPx(node.get(), wrap_width_px, shaper);
    if (!m.valid) return 0.0f;

    const float pad_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
    const float pad_bottom = style.padding_bottom.isPixel() ? style.padding_bottom.value : 0.0f;
    const float result = m.total_height_px + pad_top + pad_bottom;
    if (!isSanePositiveLength(result)) {
        return font_size * 1.2f;
    }
    return result;
}

float computeAverageCharWidth(const dom::ComputedStyle& style) {
    float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
    return font_size * 0.5f;
}

namespace {

bool populateInlineMetricsFromText(const std::string& collapsed_text,
                                   const dom::ComputedStyle& style,
                                   float font_size_px,
                                   bool include_padding,
                                   TextShaper& shaper,
                                   InlineMetrics& out_metrics) {
    TextShapeRequest req{};
    req.text = collapsed_text;
    req.font_family = style.font_family;
    req.font_weight = toString(style.font_weight);
    req.font_style = toString(style.font_style);
    req.font_size = font_size_px;

    ShapedText shaped{};
    if (!shaper.shape(req, shaped) || shaped.glyphs.empty()) {
        return false;
    }

    const float scale = shaped.scale_to_pixels;
    if (scale <= 0.0f || !std::isfinite(scale)) {
        return false;
    }

    float min_x_units = shaped.glyphs.front().pen_x_units;
    float max_x_units = shaped.glyphs.front().pen_x_units + shaped.glyphs.front().advance_x_units;
    for (const auto& g : shaped.glyphs) {
        min_x_units = std::min(min_x_units, g.pen_x_units);
        max_x_units = std::max(max_x_units, g.pen_x_units + g.advance_x_units);
    }

    float content_width_px = (max_x_units - min_x_units) * scale;
    if (content_width_px < 0.0f || !std::isfinite(content_width_px)) {
        content_width_px = shaped.width_units * scale;
    }
    if (content_width_px < 0.0f) content_width_px = 0.0f;

    if (style.letter_spacing_em != 0.0f && shaped.glyphs.size() > 1) {
        content_width_px += (style.letter_spacing_em * font_size_px) *
                            static_cast<float>(shaped.glyphs.size() - 1);
    }

    if (style.word_spacing_px != 0.0f) {
        int spaces = 0;
        for (const auto& g : shaped.glyphs) {
            if (g.cluster < collapsed_text.size() && collapsed_text[g.cluster] == ' ') {
                ++spaces;
            }
        }
        if (shaped.glyphs.back().cluster < collapsed_text.size() &&
            collapsed_text[shaped.glyphs.back().cluster] == ' ') {
            spaces = std::max(0, spaces - 1);
        }
        if (spaces > 0) {
            content_width_px += style.word_spacing_px * static_cast<float>(spaces);
        }
    }

    out_metrics.content_width_px = content_width_px;
    if (include_padding) {
        out_metrics.padding_left_px = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
        out_metrics.padding_right_px = style.padding_right.isPixel() ? style.padding_right.value : 0.0f;
        out_metrics.total_width_px = out_metrics.content_width_px +
                                     out_metrics.padding_left_px +
                                     out_metrics.padding_right_px;
    } else {
        out_metrics.total_width_px = content_width_px;
    }

    float lh_units = shaped.line_height_units;
    if (style.line_height > 0.0f) {
        lh_units = style.line_height_is_unitless
            ? (style.line_height * font_size_px) / std::max(scale, 1e-3f)
            : style.line_height / std::max(scale, 1e-3f);
    }
    if (lh_units <= 0.0f) lh_units = font_size_px / std::max(scale, 1e-3f);
    if (lh_units * scale < font_size_px * 1.2f) lh_units = (font_size_px * 1.2f) / std::max(scale, 1e-3f);

    const float ascent_units = shaped.ascent_units > 0.0f
        ? shaped.ascent_units
        : (font_size_px / std::max(scale, 1e-3f));
    const float descent_abs = shaped.descent_units < 0.0f ? -shaped.descent_units : 0.0f;
    const float metrics_h = (ascent_units + descent_abs > 0.0f) ? (ascent_units + descent_abs) : lh_units;
    out_metrics.line_height_px = lh_units * scale;
    out_metrics.baseline_from_content_top_px = (std::max(0.0f, lh_units - metrics_h) * 0.5f + ascent_units) * scale;
    return true;
}

} // anonymous namespace

bool computeInlineMetricsForNode(const dom::DOMNodePtr& node,
                                 InlineMetrics& out_metrics,
                                 float fallback_font_size_px,
                                 TextShaper& shaper) {
    if (!node) return false;

    const auto& style = node->getComputedStyle();
    float font_size_px = style.font_size > 0.0f ? style.font_size : fallback_font_size_px;
    if (font_size_px <= 0.0f) {
        font_size_px = 16.0f;
    }

    bool has_text_child = false;
    bool has_element_child = false;
    std::string raw_text;
    for (const auto& child : node->getChildren()) {
        if (!child) continue;
        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            raw_text += child->getTextContent();
            has_text_child = true;
        } else if (child->getType() == dom::DOMNode::NodeType::ELEMENT) {
            has_element_child = true;
        }
    }

    const std::string tag = node->getTagName();
    const bool tag_prefers_text =
        tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" ||
        tag == "h5" || tag == "h6" || tag == "p" || tag == "span" ||
        tag == "a" || tag == "button" || tag == "code" || tag == "div" || tag == "footer";

    if (tag == "input") {
        std::string input_text = node->getAttribute("value");
        if (input_text.empty()) {
            input_text = node->getAttribute("placeholder");
        }
        if (!input_text.empty()) {
            raw_text = input_text;
            has_text_child = true;
        }
    }

    if (!has_text_child || (!tag_prefers_text && has_element_child)) {
        return false;
    }

    std::string text = collapseWhitespace(raw_text);
    if (text.empty()) return false;
    return populateInlineMetricsFromText(text, style, font_size_px, true, shaper, out_metrics);
}

bool computeInlineMetricsForTextNode(const dom::DOMNodePtr& node,
                                     InlineMetrics& out_metrics,
                                     float fallback_font_size_px,
                                     TextShaper& shaper) {
    if (!node || node->getType() != dom::DOMNode::NodeType::TEXT) {
        return false;
    }

    const auto& style = node->getComputedStyle();
    float font_size_px = style.font_size > 0.0f ? style.font_size : fallback_font_size_px;
    if (font_size_px <= 0.0f) {
        font_size_px = 16.0f;
    }

    std::string text = collapseWhitespace(node->getRawTextContent());
    if (text.empty()) return false;
    return populateInlineMetricsFromText(text, style, font_size_px, false, shaper, out_metrics);
}

float estimateShrinkToFitWidthFromText(const dom::DOMNodePtr& node, TextShaper& shaper) {
    if (!node) return 0.0f;

    const auto& style = node->getComputedStyle();
    const float pad_l = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
    const float pad_r = style.padding_right.isPixel() ? style.padding_right.value : 0.0f;
    float border_w = style.border_width;
    if (border_w < 0.0f) border_w = 0.0f;

    struct StackItem {
        dom::DOMNodePtr n;
        int depth;
    };

    std::vector<StackItem> stack;
    stack.reserve(32);
    for (const auto& ch : node->getChildren()) {
        if (ch && ch->getType() == dom::DOMNode::NodeType::ELEMENT) {
            stack.push_back({ch, 3});
        }
    }

    float max_child_total = 0.0f;
    while (!stack.empty()) {
        StackItem it = stack.back();
        stack.pop_back();
        if (!it.n) continue;

        const float child_w = computeIntrinsicTextWidth(it.n, shaper);
        if (child_w > 0.0f && std::isfinite(child_w)) {
            max_child_total = std::max(max_child_total, child_w);
            continue;
        }

        if (it.depth <= 0) continue;
        for (const auto& g : it.n->getChildren()) {
            if (g && g->getType() == dom::DOMNode::NodeType::ELEMENT) {
                stack.push_back({g, it.depth - 1});
            }
        }
    }

    float direct_children_total = 0.0f;
    float direct_children_max = 0.0f;
    int direct_children_count = 0;
    const bool is_row_flex =
        (style.layout_mode == dom::LayoutMode::Flex) &&
        (style.flex_direction == dom::CSSFlexDirection::Row ||
         style.flex_direction == dom::CSSFlexDirection::RowReverse);

    auto child_border_box_width = [](const dom::ComputedStyle& cs) -> float {
        float w = 0.0f;
        if (cs.width.isPixel()) {
            w = cs.width.value;
            if (cs.box_sizing == dom::CSSBoxSizing::ContentBox) {
                if (cs.padding_left.isPixel()) w += cs.padding_left.value;
                if (cs.padding_right.isPixel()) w += cs.padding_right.value;
                float bw = cs.border_width > 0.0f ? cs.border_width : 0.0f;
                w += bw * 2.0f;
            }
        }
        if (cs.min_width.isPixel() && cs.min_width.value > w) {
            w = cs.min_width.value;
        }
        return (w > 0.0f && std::isfinite(w)) ? w : 0.0f;
    };

    for (const auto& ch : node->getChildren()) {
        if (!ch || ch->getType() != dom::DOMNode::NodeType::ELEMENT) continue;
        const auto& cs = ch->getComputedStyle();
        if (cs.display == dom::CSSDisplay::None ||
            cs.position == dom::CSSPosition::Absolute ||
            cs.position == dom::CSSPosition::Fixed) {
            continue;
        }

        float cw = child_border_box_width(cs);
        if (cw <= 0.0f) {
            cw = computeIntrinsicTextWidth(ch, shaper);
        }
        if (!(cw > 0.0f && std::isfinite(cw))) continue;

        float ml = cs.margin_left.isPixel() ? cs.margin_left.value : 0.0f;
        float mr = cs.margin_right.isPixel() ? cs.margin_right.value : 0.0f;
        float child_total = cw + ml + mr;

        direct_children_total += child_total;
        direct_children_max = std::max(direct_children_max, child_total);
        ++direct_children_count;
    }

    float children_preferred = 0.0f;
    if (direct_children_count > 0) {
        if (is_row_flex) {
            children_preferred = direct_children_total;
            if (style.gap > 0.0f && direct_children_count > 1) {
                children_preferred += style.gap * static_cast<float>(direct_children_count - 1);
            }
        } else {
            children_preferred = direct_children_max;
        }
    }

    const float preferred_content_w = std::max(max_child_total, children_preferred);
    const float w = preferred_content_w + pad_l + pad_r + border_w * 2.0f;
    return (w > 0.0f && std::isfinite(w)) ? w : 0.0f;
}

} // namespace detail

} // namespace dong::layout
