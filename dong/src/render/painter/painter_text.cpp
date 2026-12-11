#include "../painter.hpp"
#include "painter_style_utils.hpp"
#include <cstdlib>
#include <unordered_set>
#include "../../layout/layout_engine.hpp"
#include "../../layout/sticky_positioning.hpp"
#include "../../core/log.h"
#include "../../dom/select_element.hpp"


namespace dong::render {

// Forward declaration for select rendering
void renderSelect(
    const dom::DOMNodePtr& node,
    const layout::LayoutNode* layout,
    const dom::ComputedStyle& style,
    float bl, float bt, float br, float bb,
    TextShaper& shaper,
    DisplayListBuilder& builder
);

namespace {

using painter_detail::collapseWhitespace;
using painter_detail::fillTextShadow;
using painter_detail::makeColorFromCss;
using painter_detail::toLowerCopy;

inline void getPaintOrigin(const layout::LayoutNode* layout, float& out_x, float& out_y) {
    out_x = layout ? layout->layout.position[0] : 0.0f;
    out_y = layout ? layout->layout.position[1] : 0.0f;
    if (layout && layout->sticky_metadata && layout->sticky_metadata->is_stuck) {
        out_x = layout->sticky_metadata->visual_x;
        out_y = layout->sticky_metadata->visual_y;
    }
}

// Forward declaration (defined later in this translation unit).
bool renderFullTextWithAffixes(const dom::DOMNodePtr& node,
                              const layout::LayoutNode* layout,
                              const dom::ComputedStyle& style,
                              const std::string& raw_text,
                              const std::string& before_raw,
                              const dom::ComputedStyle* before_style,
                              const std::string& after_raw,
                              const dom::ComputedStyle* after_style,
                              float bl, float bt, float br, float bb,
                              TextShaper& shaper,
                              DisplayListBuilder& builder,
                              Painter::PaintFrameContext* frame_ctx);


// ========== 内容分析 ==========
struct ContentAnalysis {
    bool has_text_child = false;
    bool has_element_child = false;
    bool has_inline_element_child = false;
    size_t raw_text_len = 0;
};

ContentAnalysis analyzeChildren(const dom::DOMNodePtr& node) {
    ContentAnalysis result;
    for (const auto& child : node->getChildren()) {
        if (!child) continue;
        if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            result.raw_text_len += child->getRawTextContent().size();
            result.has_text_child = true;
        } else if (child->getType() == dom::DOMNode::NodeType::ELEMENT) {
            result.has_element_child = true;
            const auto& cs = child->getComputedStyle();
            if (cs.display == dom::CSSDisplay::Inline || cs.display == dom::CSSDisplay::InlineBlock) {
                result.has_inline_element_child = true;
            }
        }
    }
    return result;
}


bool tagPrefersText(const std::string& tag) {
    static const std::unordered_set<std::string> kTextPreferredTags = {
        "h1", "h2", "h3", "h4", "h5", "h6",
        "p", "span", "button", "code", "div", "footer", "label",
        "li", "dt", "dd", "td", "th", "figcaption", "blockquote",
        "a", "em", "strong", "small", "b", "i", "u", "s",
        "cite", "mark", "sub", "sup", "abbr", "time", "data"
    };
    return kTextPreferredTags.count(tag) > 0;
}

enum class TextRenderPath { Mixed, FullText, None };

TextRenderPath determinePath(const ContentAnalysis& analysis,
                             const std::string& tag,
                             const dom::ComputedStyle& style) {
    if (!analysis.has_text_child) return TextRenderPath::None;

    bool is_flex = (style.display == dom::CSSDisplay::Flex || style.display == dom::CSSDisplay::InlineFlex);
    bool prefers = tagPrefersText(tag);

    if (analysis.has_text_child && analysis.has_inline_element_child && prefers && !is_flex) {
        return TextRenderPath::Mixed;
    }
    if (prefers || !analysis.has_inline_element_child) {
        return TextRenderPath::FullText;
    }
    return TextRenderPath::None;
}

// ========== 混合路径渲染 ==========
struct MixedPathState {
    float x = 0, y = 0, inner_width = 0;
    float pad_left = 0, pad_top = 0;
    float baseline_y = 0;
    float cumulative_x = 0;
    float container_font_size = 16.0f;
    float ascent_px = 0.0f;
    float line_height_px = 0.0f;
    Color text_color;
    Painter* painter = nullptr;  // For evaluating generated content (open-quote, close-quote, etc.)
};

static Color resolveTextColorForNode(const dom::DOMNodePtr& node,
                                    const dom::ComputedStyle& style) {
    const std::string tag = node ? node->getTagName() : std::string();
    const bool is_control = (tag == "button" || tag == "input" || tag == "textarea" || tag == "select");
    if (is_control && !style.isExplicitlySet("color") && style.color_scheme == dom::CSSColorScheme::Dark) {
        return makeColorFromCss("#e8eaed");
    }

    // Check for ::selection pseudo-element styles
    auto selection_pseudo = node ? node->getPseudoSelection() : nullptr;
    if (selection_pseudo && !selection_pseudo->getComputedStyle().color.empty()) {
        return makeColorFromCss(selection_pseudo->getComputedStyle().color);
    }

    return makeColorFromCss(style.color);
}

static std::string resolveBackgroundColorForNode(const dom::DOMNodePtr& node,
                                                 const dom::ComputedStyle& style) {
    // Check for ::selection pseudo-element styles
    auto selection_pseudo = node ? node->getPseudoSelection() : nullptr;
    if (selection_pseudo && !selection_pseudo->getComputedStyle().background_color.empty()) {
        return selection_pseudo->getComputedStyle().background_color;
    }

    return style.background_color;
}

MixedPathState initMixedPath(const dom::DOMNodePtr& node,
                             const layout::LayoutNode* layout,
                             const dom::ComputedStyle& style,
                             float bl, float bt, float br, float bb,
                             TextShaper& shaper,
                             Painter::PaintFrameContext* frame_ctx) {
    MixedPathState s;
    float origin_x = 0.0f, origin_y = 0.0f;
    getPaintOrigin(layout, origin_x, origin_y);
    s.x = origin_x + bl;
    s.y = origin_y + bt;
    float width = std::max(0.0f, layout->layout.dimensions[0] - bl - br);
    s.pad_left = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
    float pad_right = style.padding_right.isPixel() ? style.padding_right.value : 0.0f;
    // For list-style-position: inside, shift text start past the marker.
    if (node && frame_ctx && node->getTagName() == "li") {
        auto it = frame_ctx->inside_marker_width.find(node.get());
        if (it != frame_ctx->inside_marker_width.end()) {
            s.pad_left += it->second;
            frame_ctx->inside_marker_width.erase(it);
        }
    }
    s.inner_width = std::max(0.0f, width - s.pad_left - pad_right);
    s.pad_top = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;
    s.container_font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
    s.text_color = resolveTextColorForNode(node, style);


    // Compute baseline
    TextShapeRequest req{"X", style.font_family, toString(style.font_weight), toString(style.font_style), s.container_font_size};
    req.lang = node->getEffectiveLang();  // Set language from DOM node
    ShapedText shaped;
    if (shaper.shape(req, shaped)) {
        float scale = shaped.scale_to_pixels;
        float ascent = shaped.ascent_units > 0.0f ? shaped.ascent_units : s.container_font_size / scale;
        float line_h = shaped.line_height_units;
        if (style.line_height > 0.0f) {
            if (style.line_height_is_unitless) {
                line_h = (style.line_height * s.container_font_size) / std::max(scale, 1e-3f);
            } else {
                line_h = style.line_height / std::max(scale, 1e-3f);
            }
        }
        if (line_h <= 0.0f) line_h = s.container_font_size / scale;
        float descent_abs = shaped.descent_units < 0.0f ? -shaped.descent_units : 0.0f;
        float extra = std::max(line_h - (ascent + descent_abs), 0.0f);
        float baseline_offset = (extra * 0.5f + ascent) * scale;
        s.ascent_px = ascent * scale;
        s.line_height_px = line_h * scale;
        s.baseline_y = s.y + s.pad_top + baseline_offset;
    }
    return s;
}

// Measure the pixel width of a single space character in the container's font.
float measureSpaceWidth(const dom::ComputedStyle& style, float font_size, TextShaper& shaper) {
    TextShapeRequest req{" ", style.font_family, toString(style.font_weight), toString(style.font_style), font_size};
    req.lang = "";  // Use default language for space measurement
    ShapedText shaped;
    if (shaper.shape(req, shaped) && !shaped.glyphs.empty()) {
        return shaped.width_units * shaped.scale_to_pixels;
    }
    return font_size * 0.25f; // rough fallback
}

// Check whether the raw text of a node ends with whitespace (before collapse).
bool rawTextEndsWithSpace(const dom::DOMNodePtr& node) {
    const std::string& raw = node->getRawTextContent();
    if (raw.empty()) return false;
    return std::isspace(static_cast<unsigned char>(raw.back()));
}

// Check whether the raw text of a node starts with whitespace (before collapse).
bool rawTextStartsWithSpace(const dom::DOMNodePtr& node) {
    const std::string& raw = node->getRawTextContent();
    if (raw.empty()) return false;
    return std::isspace(static_cast<unsigned char>(raw.front()));
}

// Emit a single shaped text run at the current Mixed-path cursor position.
void emitInlineTextRun(const std::string& text,
                       const dom::ComputedStyle& cs,
                       const dom::ComputedStyle& container_style,
                       MixedPathState& state,
                       TextShaper& shaper,
                       DisplayListBuilder& builder,
                       const dom::DOMNodePtr& node = nullptr) {
    if (text.empty()) return;

    float font_size = cs.font_size > 0.0f ? cs.font_size : state.container_font_size;
    std::string family = cs.font_family.empty() ? container_style.font_family : cs.font_family;
    std::string weight = toString(cs.font_weight);
    std::string style  = toString(cs.font_style);


    TextShapeRequest req{text, family, weight, style, font_size};
    req.lang = node ? node->getEffectiveLang() : "";  // Set language from DOM node if available
    ShapedText shaped;
    if (!shaper.shape(req, shaped) || shaped.glyphs.empty()) return;

    float scale = shaped.scale_to_pixels;
    float text_width = shaped.width_units * scale;
    float ascent = shaped.ascent_units > 0.0f ? shaped.ascent_units : font_size / scale;

    DrawGlyphRunData run;
    run.rect = {state.x + state.pad_left + state.cumulative_x,
                state.baseline_y - ascent * scale, text_width, state.line_height_px};
    run.color = cs.isExplicitlySet("color") ? makeColorFromCss(cs.color) : state.text_color;
    Color run_color = run.color;  // Save before move

    run.font_size = font_size;
    run.font_family = family;
    run.font_weight = weight;
    run.font_style  = style;
    run.font_paths = shaped.font_paths;
    run.font_path = shaped.font_path;
    run.baseline_x = run.rect.x;
    run.baseline_y = state.baseline_y;
    run.units_per_em = shaped.units_per_em;
    run.scale_to_pixels = shaped.scale_to_pixels;
    fillTextShadow(run, cs, node);

    for (const auto& sg : shaped.glyphs) {
        run.glyphs.push_back({sg.glyph_id, sg.pen_x_units, sg.pen_y_units,
                              sg.font_path_index, sg.units_per_em});
    }
    builder.addGlyphRun(std::move(run));

    // text-decoration rendering (underline, line-through, overline)
    const auto text_dec = cs.text_decoration;
    if (text_dec != dom::CSSTextDecoration::None) {
        float dec_thickness = cs.text_decoration_thickness > 0.0f ? cs.text_decoration_thickness : std::max(1.0f, font_size / 14.0f);
        Color dec_color = !cs.text_decoration_color.empty()
            ? makeColorFromCss(cs.text_decoration_color) : run_color;

        float line_x = state.x + state.pad_left + state.cumulative_x;

        if ((text_dec & dom::CSSTextDecoration::Underline) != dom::CSSTextDecoration::None) {
            float underline_y = state.baseline_y + font_size * 0.15f;
            builder.addRect({line_x, underline_y, text_width, dec_thickness}, dec_color);
        }
        if ((text_dec & dom::CSSTextDecoration::LineThrough) != dom::CSSTextDecoration::None) {
            float strike_y = state.baseline_y - font_size * 0.3f;
            builder.addRect({line_x, strike_y, text_width, dec_thickness}, dec_color);
        }
        if ((text_dec & dom::CSSTextDecoration::Overline) != dom::CSSTextDecoration::None) {
            float overline_y = state.baseline_y - ascent * scale + dec_thickness;
            builder.addRect({line_x, overline_y, text_width, dec_thickness}, dec_color);
        }
    }

    state.cumulative_x += text_width;
}

// Forward declaration for recursive inline rendering.
void renderInlineSubtree(const dom::DOMNodePtr& node,
                         const dom::ComputedStyle& effective_style,
                         const dom::ComputedStyle& container_style,
                         MixedPathState& state,
                         TextShaper& shaper,
                         DisplayListBuilder& builder);

// Render children of an inline element, inheriting the effective computed style.
// Handles mixed content: TEXT nodes are shaped immediately; nested inline
// ELEMENT children (e.g. <em> inside <strong>) are rendered recursively with
// merged styles.
void renderInlineChildren(const dom::DOMNodePtr& node,
                          const dom::ComputedStyle& effective_style,
                          const dom::ComputedStyle& container_style,
                          MixedPathState& state,
                          TextShaper& shaper,
                          DisplayListBuilder& builder) {
    bool prev_was_text = false;
    for (const auto& gc : node->getChildren()) {
        if (!gc) continue;

        if (gc->getType() == dom::DOMNode::NodeType::TEXT) {
            // Keep trailing space so adjacent inline elements get a word gap.
            std::string raw = gc->getRawTextContent();
            std::string text = collapseWhitespace(raw);
            if (text.empty()) {
                // Whitespace-only node: if original had content, emit a space gap.
                if (!raw.empty() && state.cumulative_x > 0.0f) {
                    state.cumulative_x += measureSpaceWidth(
                        container_style, state.container_font_size, shaper);
                }
                prev_was_text = true;
                continue;
            }
            // Restore leading space when raw text started with whitespace
            bool raw_starts_with_space = !raw.empty()
                && std::isspace(static_cast<unsigned char>(raw.front()));
            if (raw_starts_with_space && state.cumulative_x > 0.0f) {
                state.cumulative_x += measureSpaceWidth(
                    container_style, state.container_font_size, shaper);
            }
            emitInlineTextRun(text, effective_style, container_style,
                              state, shaper, builder, gc);
            // Trailing space compensation
            bool raw_ends_with_space = std::isspace(static_cast<unsigned char>(raw.back()));
            if (raw_ends_with_space) {
                state.cumulative_x += measureSpaceWidth(
                    container_style, state.container_font_size, shaper);
            }
            prev_was_text = true;
        } else if (gc->getType() == dom::DOMNode::NodeType::ELEMENT) {
            const auto& child_cs = gc->getComputedStyle();
            if (gc->getTagName() == "br") {
                // Handle explicit line break inside nested inline subtree
                // (e.g. <span>foo<br>bar</span>) in Mixed path.
                state.cumulative_x = 0.0f;
                state.baseline_y += state.line_height_px;
                prev_was_text = false;
                continue;
            }
            if (child_cs.display == dom::CSSDisplay::Inline) {
                renderInlineSubtree(gc, child_cs, container_style,
                                    state, shaper, builder);
                prev_was_text = false;
            }
        }
    }
}

// Render an inline element subtree: optional background, then children.
void renderInlineSubtree(const dom::DOMNodePtr& node,
                         const dom::ComputedStyle& effective_style,
                         const dom::ComputedStyle& container_style,
                         MixedPathState& state,
                         TextShaper& shaper,
                         DisplayListBuilder& builder) {
    float pad_l = effective_style.padding_left.isPixel() ? effective_style.padding_left.value : 0.0f;
    float pad_r = effective_style.padding_right.isPixel() ? effective_style.padding_right.value : 0.0f;
    state.cumulative_x += pad_l;

    float start_x = state.cumulative_x;

    // Merge style: child inherits container for missing fields.
    dom::ComputedStyle merged = effective_style;
    if (merged.font_family.empty()) merged.font_family = container_style.font_family;
    // font_weight and font_style are enums with defaults, no empty check needed
    if (merged.color.empty())       merged.color       = container_style.color;

    // Record insertion point for the background rect BEFORE rendering children.
    // This ensures the background is drawn behind the glyphs (painter's algorithm).
    const size_t bg_insert_index = builder.getItemCount();

    // Render ::before generated content inline (e.g. open-quote for <q>)
    if (state.painter) {
        auto pseudo_before = node->getPseudoBefore();
        if (pseudo_before) {
            const auto& ps = pseudo_before->getComputedStyle();
            if (!ps.rare().content_tokens.empty() || !ps.rare().content.empty()) {
                // Pass the originating element (node) for lang-based quote resolution
                std::string before_text = state.painter->evaluateContentText(ps, node);
                if (!before_text.empty()) {
                    emitInlineTextRun(before_text, merged, container_style, state, shaper, builder, pseudo_before);
                    state.painter->paintFrameContext().pseudo_before_inflow.insert(node.get());
                }
            }
        }
    }

    renderInlineChildren(node, merged, container_style, state, shaper, builder);

    // Render ::after generated content inline (e.g. close-quote for <q>)
    if (state.painter) {
        auto pseudo_after = node->getPseudoAfter();
        if (pseudo_after) {
            const auto& ps = pseudo_after->getComputedStyle();
            if (!ps.rare().content_tokens.empty() || !ps.rare().content.empty()) {
                // Pass the originating element (node) for lang-based quote resolution
                std::string after_text = state.painter->evaluateContentText(ps, node);
                if (!after_text.empty()) {
                    emitInlineTextRun(after_text, merged, container_style, state, shaper, builder, pseudo_after);
                    state.painter->paintFrameContext().pseudo_after_inflow.insert(node.get());
                }
            }
        }
    }

    // Insert the background rect at the saved index so it renders BEHIND the glyphs.
    float content_width = state.cumulative_x - start_x;
    std::string bg_color = resolveBackgroundColorForNode(node, effective_style);
    if (content_width > 0.0f
        && !bg_color.empty()
        && bg_color != "transparent") {
        Rect r{state.x + state.pad_left + start_x - pad_l,
               state.baseline_y - state.ascent_px,
               content_width + pad_l + pad_r, state.line_height_px};
        if (effective_style.border_radius > 0.0f)
            builder.insertRoundedRectAt(bg_insert_index, r, makeColorFromCss(bg_color),
                                        effective_style.border_radius);
        else
            builder.insertRectAt(bg_insert_index, r, makeColorFromCss(bg_color));
    }

    state.cumulative_x += pad_r;
    if (state.painter) {
        state.painter->paintFrameContext().inline_rendered.insert(node.get());
    }
}

void drawInlineChild(const dom::DOMNodePtr& child,
                     MixedPathState& state,
                     const dom::ComputedStyle& container_style,
                     TextShaper& shaper,
                     DisplayListBuilder& builder) {
    const auto& cs = child->getComputedStyle();
    renderInlineSubtree(child, cs, container_style, state, shaper, builder);
}

void drawTextChildAtPosition(const dom::DOMNodePtr& child,
                             float draw_x, float draw_y, float available_width,
                             float baseline_y, float line_height_px,
                             const dom::ComputedStyle& container_style,
                             float container_font_size,
                             const Color& text_color,
                             TextShaper& shaper,
                             DisplayListBuilder& builder) {
    // Use collapseWhitespace (trims both ends) for the visible glyph run.
    // Trailing-space compensation for word separation is handled in the
    // caller (drawTextChild) by adjusting cumulative_x.
    std::string text = collapseWhitespace(child->getRawTextContent());
    if (text.empty()) return;

    TextShapeRequest req{text, container_style.font_family, toString(container_style.font_weight),
                         toString(container_style.font_style), container_font_size};
    req.lang = child->getEffectiveLang();  // Set language from DOM node
    ShapedText shaped;
    if (!shaper.shape(req, shaped) || shaped.glyphs.empty()) return;

    float scale = shaped.scale_to_pixels;
    float text_width = shaped.width_units * scale;
    float ascent = shaped.ascent_units > 0.0f ? shaped.ascent_units : container_font_size / scale;

    // Truncate if needed
    if (text_width > available_width && available_width > 0.0f) {
        float ratio = available_width / text_width;
        size_t len = static_cast<size_t>(text.length() * ratio);
        if (len > 0) {
            size_t wb = text.find_last_of(" \t\n\r", len);
            if (wb != std::string::npos && wb > 0) len = wb;
            req.text = text.substr(0, len);
            if (shaper.shape(req, shaped) && !shaped.glyphs.empty()) {
                text_width = shaped.width_units * scale;
            }
        }
    }

    DrawGlyphRunData run;
    run.rect = {draw_x, baseline_y - ascent * scale, text_width, line_height_px};
    run.color = text_color;
    run.font_size = container_font_size;
    run.font_family = container_style.font_family;
    run.font_weight = toString(container_style.font_weight);
    run.font_style = toString(container_style.font_style);
    run.font_paths = shaped.font_paths;
    run.font_path = shaped.font_path;
    run.baseline_x = run.rect.x;
    run.baseline_y = baseline_y;
    run.units_per_em = shaped.units_per_em;
    run.scale_to_pixels = shaped.scale_to_pixels;
    fillTextShadow(run, container_style, child);

    for (const auto& sg : shaped.glyphs) {
        GlyphInstance inst{sg.glyph_id, sg.pen_x_units, sg.pen_y_units,
                          sg.font_path_index, sg.units_per_em};
        run.glyphs.push_back(inst);
    }
    builder.addGlyphRun(std::move(run));
}

void drawTextChild(const dom::DOMNodePtr& child,
                   MixedPathState& state,
                   const dom::ComputedStyle& container_style,
                   TextShaper& shaper,
                   DisplayListBuilder& builder) {
    // Compensate leading space: if the raw text starts with whitespace
    // (e.g. " and ") and we already have content on the line, add a space gap.
    // collapseWhitespace trims both ends, so the space would be lost otherwise.
    if (rawTextStartsWithSpace(child) && state.cumulative_x > 0.0f) {
        state.cumulative_x += measureSpaceWidth(container_style, state.container_font_size, shaper);
    }

    // Line break if needed
    float available = state.inner_width - state.cumulative_x;
    if (available < 20.0f) {
        state.cumulative_x = 0.0f;
        state.baseline_y += state.line_height_px;
        available = state.inner_width;
    }

    float draw_x = state.x + state.pad_left + state.cumulative_x;
    drawTextChildAtPosition(child, draw_x, state.baseline_y, available,
                            state.baseline_y, state.line_height_px,
                            container_style, state.container_font_size,
                            state.text_color, shaper, builder);

    // Advance cumulative_x by measuring text width
    std::string text = collapseWhitespace(child->getRawTextContent());
    if (!text.empty()) {
        TextShapeRequest req{text, container_style.font_family, toString(container_style.font_weight),
                             toString(container_style.font_style), state.container_font_size};
        req.lang = child->getEffectiveLang();  // Set language from DOM node
        ShapedText shaped;
        if (shaper.shape(req, shaped) && !shaped.glyphs.empty()) {
            state.cumulative_x += shaped.width_units * shaped.scale_to_pixels;
        }
    }
    // Add trailing space width when original text ends with whitespace
    if (rawTextEndsWithSpace(child)) {
        state.cumulative_x += measureSpaceWidth(container_style, state.container_font_size, shaper);
    }
}

float getInlineBlockWidth(const dom::DOMNodePtr& child,
                          const dom::ComputedStyle& cs,
                          layout::Engine* engine) {
    float ml = cs.margin_left.isPixel() ? cs.margin_left.value : 0.0f;
    float mr = cs.margin_right.isPixel() ? cs.margin_right.value : 0.0f;
    const auto* cl = engine ? engine->getLayout(child) : nullptr;
    float w = cl ? cl->layout.dimensions[0] : (cs.width.isPixel() ? cs.width.value : 13.0f);
    return ml + w + mr;
}

void renderMixedPath(const dom::DOMNodePtr& node,
                     const layout::LayoutNode* layout,
                     const dom::ComputedStyle& style,
                     float bl, float bt, float br, float bb,
                     TextShaper& shaper,
                     layout::Engine* engine,
                     DisplayListBuilder& builder,
                     Painter* painter = nullptr) {
    MixedPathState state = initMixedPath(node, layout, style, bl, bt, br, bb, shaper,
                                         painter ? &painter->paintFrameContext() : nullptr);
    state.painter = painter;

    for (const auto& child : node->getChildren()) {
        if (!child) continue;
        if (child->getType() == dom::DOMNode::NodeType::ELEMENT) {
            const auto& cs = child->getComputedStyle();
            const std::string tag = child->getTagName();
            if (tag == "br") {
                state.cumulative_x = 0.0f;
                state.baseline_y += state.line_height_px;
                continue;
            }
            if (cs.display == dom::CSSDisplay::Inline) {
                drawInlineChild(child, state, style, shaper, builder);
            } else if (cs.display == dom::CSSDisplay::InlineBlock) {
                state.cumulative_x += getInlineBlockWidth(child, cs, engine);
            }
        } else if (child->getType() == dom::DOMNode::NodeType::TEXT) {
            // Always use cumulative_x-based positioning in Mixed path so that
            // text nodes and inline elements share the same coordinate system.
            drawTextChild(child, state, style, shaper, builder);
        }
    }

    if (node->isContentEditable() && node->getTagName() == "div") {
        DONG_LOG_WARN("[MIXED-CE] final cumulative_x=%.1f baseline_y=%.1f inner_width=%.1f line_h=%.1f",
                      state.cumulative_x, state.baseline_y, state.inner_width, state.line_height_px);
    }
}

// ========== Placeholder 样式解析 ==========
// 从 ::placeholder 伪元素获取渲染样式，回退到默认半透明颜色。
struct PlaceholderStyle {
    Color color;
    float font_size;
    std::string font_family;
    std::string font_weight;
    std::string font_style;
};

PlaceholderStyle resolvePlaceholderStyle(const dom::DOMNodePtr& node,
                                        const dom::ComputedStyle& input_style) {
    PlaceholderStyle ps;
    ps.color = resolveTextColorForNode(node, input_style);

    ps.font_size = input_style.font_size > 0.0f ? input_style.font_size : 16.0f;
    ps.font_family = input_style.font_family;
    ps.font_weight = toString(input_style.font_weight);
    ps.font_style = toString(input_style.font_style);

    auto pseudo = node->getPseudoPlaceholder();
    if (pseudo) {
        const auto& ps_style = pseudo->getComputedStyle();
        if (!ps_style.color.empty()) ps.color = makeColorFromCss(ps_style.color);
        if (ps_style.font_size > 0.0f) ps.font_size = ps_style.font_size;
        if (!ps_style.font_family.empty()) ps.font_family = ps_style.font_family;
        ps.font_weight = toString(ps_style.font_weight);
        ps.font_style = toString(ps_style.font_style);
    } else {
        // Default: 50% opacity (browser-like default for placeholder)
        ps.color.a *= 0.5f;
    }
    return ps;
}

// Shared glyph-run emission for input/textarea placeholder and value text.
void emitInputGlyphRun(const std::string& text,
                       float x, float y, float w, float h, float pad_l,
                       const Color& color, float font_size,
                       const std::string& font_family,
                       const std::string& font_weight,
                       const std::string& font_style,
                       const dom::ComputedStyle& style,
                       TextShaper& shaper,
                       DisplayListBuilder& builder,
                       const dom::DOMNodePtr& node = nullptr) {
    TextShapeRequest req{text, font_family, font_weight, font_style, font_size};
    req.lang = node ? node->getEffectiveLang() : "";  // Set language from DOM node if available
    ShapedText shaped;
    if (!shaper.shape(req, shaped) || shaped.glyphs.empty()) return;

    float scale = shaped.scale_to_pixels;
    float ascent = shaped.ascent_units > 0.0f ? shaped.ascent_units : font_size / scale;
    float line_h = shaped.line_height_units;
    if (line_h <= 0.0f) line_h = font_size / scale;
    float descent_abs = shaped.descent_units < 0.0f ? -shaped.descent_units : 0.0f;
    float extra = std::max(line_h - (ascent + descent_abs), 0.0f);
    float baseline_off = (extra * 0.5f + ascent) * scale;
    float text_h_px = line_h * scale;

    float text_y = y + (h - text_h_px) * 0.5f;
    float baseline_y = text_y + baseline_off;
    float text_x = x + pad_l;

    DrawGlyphRunData run;
    run.rect = {text_x, text_y, shaped.width_units * scale, text_h_px};
    run.color = color;
    run.font_size = font_size;
    run.font_family = font_family;
    run.font_weight = font_weight;
    run.font_style = font_style;
    run.font_paths = shaped.font_paths;
    run.font_path = shaped.font_path;
    run.baseline_x = text_x;
    run.baseline_y = baseline_y;
    run.units_per_em = shaped.units_per_em;
    run.scale_to_pixels = shaped.scale_to_pixels;
    fillTextShadow(run, style, node);

    for (const auto& sg : shaped.glyphs) {
        GlyphInstance inst{sg.glyph_id, sg.pen_x_units, sg.pen_y_units,
                          sg.font_path_index, sg.units_per_em};
        run.glyphs.push_back(inst);
    }
    builder.addGlyphRun(std::move(run));
}

// ========== Input 元素渲染 ==========
void renderInput(const dom::DOMNodePtr& node,
                 const layout::LayoutNode* layout,
                 const dom::ComputedStyle& style,
                 float bl, float bt, float br, float bb,
                 TextShaper& shaper,
                 DisplayListBuilder& builder) {
    float x = layout->layout.position[0] + bl;
    float y = layout->layout.position[1] + bt;
    float w = std::max(0.0f, layout->layout.dimensions[0] - bl - br);
    float h = std::max(0.0f, layout->layout.dimensions[1] - bt - bb);
    float pad_l = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;

    std::string text = node->getAttribute("value");
    Color color = resolveTextColorForNode(node, style);
    float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;

    std::string font_family = style.font_family;
    std::string font_weight = toString(style.font_weight);
    std::string font_style = toString(style.font_style);

    if (text.empty()) {
        text = node->getAttribute("placeholder");
        auto ps = resolvePlaceholderStyle(node, style);
        color = ps.color;
        font_size = ps.font_size;
        font_family = ps.font_family;
        font_weight = ps.font_weight;
        font_style = ps.font_style;
    }
    if (text.empty() || w <= 0.0f || h <= 0.0f) return;

    emitInputGlyphRun(text, x, y, w, h, pad_l,
                      color, font_size, font_family, font_weight, font_style,
                      style, shaper, builder, node);
}

// ========== Textarea placeholder 渲染 ==========
void renderTextareaPlaceholder(const dom::DOMNodePtr& node,
                               const layout::LayoutNode* layout,
                               const dom::ComputedStyle& style,
                               float bl, float bt, float br, float bb,
                               TextShaper& shaper,
                               DisplayListBuilder& builder) {
    // Only render placeholder when textarea has no text children with content
    bool has_content = false;
    for (const auto& child : node->getChildren()) {
        if (child && child->getType() == dom::DOMNode::NodeType::TEXT) {
            if (!child->getRawTextContent().empty()) { has_content = true; break; }
        }
    }
    if (has_content) return;

    std::string placeholder_text = node->getAttribute("placeholder");
    if (placeholder_text.empty()) return;

    float x = layout->layout.position[0] + bl;
    float y = layout->layout.position[1] + bt;
    float w = std::max(0.0f, layout->layout.dimensions[0] - bl - br);
    float h = std::max(0.0f, layout->layout.dimensions[1] - bt - bb);
    if (w <= 0.0f || h <= 0.0f) return;

    float pad_l = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
    auto ps = resolvePlaceholderStyle(node, style);

    emitInputGlyphRun(placeholder_text, x, y, w, h, pad_l,
                      ps.color, ps.font_size, ps.font_family, ps.font_weight, ps.font_style,
                      style, shaper, builder);
}

// ========== 完整文本路径声明（完整实现在底部） ==========
void renderFullText(const dom::DOMNodePtr& node,
                    const layout::LayoutNode* layout,
                    const dom::ComputedStyle& style,
                    const std::string& raw_text,
                    float bl, float bt, float br, float bb,
                    TextShaper& shaper,
                    layout::Engine* layout_engine,
                    DisplayListBuilder& builder,
                    Painter::PaintFrameContext* frame_ctx);

} // anonymous namespace

// ========== 主入口 ==========
void Painter::paintTextAndInput(const dom::DOMNodePtr& node,
                               const layout::LayoutNode* layout_node,
                               const std::string& tag,
                               const dom::ComputedStyle& style,
                               bool is_hidden,
                               DisplayListBuilder& builder) {
    if (!node || !layout_node || is_hidden) return;

    auto effectiveBorderWidth = [&](float side_width, dom::CSSBorderStyle side_style) -> float {
        float w = (side_width >= 0.0f) ? side_width : style.border_width;
        if (w < 0.0f) w = 0.0f;
        dom::CSSBorderStyle st = (side_style != dom::CSSBorderStyleUnset) ? side_style : style.border_style;
        return (st == dom::CSSBorderStyle::None || st == dom::CSSBorderStyle::Hidden) ? 0.0f : w;
    };

    float bt = effectiveBorderWidth(style.border_top_width, style.border_top_style);
    float br = effectiveBorderWidth(style.border_right_width, style.border_right_style);
    float bb = effectiveBorderWidth(style.border_bottom_width, style.border_bottom_style);
    float bl = effectiveBorderWidth(style.border_left_width, style.border_left_style);

    // 处理文本内容（如果不是特殊标签）
    // select 的展示文本由专用渲染器负责（painter_select），这里避免把 <option> 子树当作普通文本绘制。
    if (tag != "script" && tag != "style" && tag != "head" && tag != "img" && tag != "video" && tag != "select") {
        ContentAnalysis analysis = analyzeChildren(node);

        auto path = determinePath(analysis, tag, style);

        if (node->isContentEditable()) {
            DONG_LOG_WARN("[PAINT-CE] tag=%s path=%d children=%zu has_text=%d has_inline_elem=%d",
                          tag.c_str(), (int)path, node->getChildren().size(),
                          (int)analysis.has_text_child, (int)analysis.has_inline_element_child);
        }

        if (path == TextRenderPath::Mixed) {
            renderMixedPath(node, layout_node, style, bl, bt, br, bb, text_shaper_, layout_engine_, builder, this);
        } else if (path == TextRenderPath::FullText) {
            std::string raw_text;
            if (analysis.raw_text_len > 0) {
                raw_text.reserve(analysis.raw_text_len);
                for (const auto& child : node->getChildren()) {
                    if (child && child->getType() == dom::DOMNode::NodeType::TEXT) {
                        raw_text.append(child->getRawTextContent());
                    }
                }
            }
            // If the node has inline generated content (::before/::after), merge it into the same
            // line as the main text so it doesn't overlap via the simplified renderPseudoElement().
            auto pseudo_before = node->getPseudoBefore();
            auto pseudo_after = node->getPseudoAfter();

            std::string before_raw;
            std::string after_raw;
            const dom::ComputedStyle* before_style = nullptr;
            const dom::ComputedStyle* after_style = nullptr;

            auto shouldInlineAffix = [](const dom::ComputedStyle& ps) {
                if (ps.display != dom::CSSDisplay::Inline && ps.display != dom::CSSDisplay::InlineBlock) return false;
                // Only block inlining when background/border are EXPLICITLY set on the pseudo element
                // (not inherited from the parent). Pseudo elements inherit parent styles but inline
                // rendering should not be blocked by inherited background colors.
                const bool has_explicit_bg = ps.isExplicitlySet("background-color") || ps.isExplicitlySet("background");
                const bool has_explicit_border = ps.isExplicitlySet("border") || ps.isExplicitlySet("border-width") ||
                                                 ps.isExplicitlySet("border-style");
                return !has_explicit_bg && !has_explicit_border;
            };

            if (pseudo_before) {
                const auto& ps = pseudo_before->getComputedStyle();
                if (shouldInlineAffix(ps)) {
                    before_raw = evaluateContentText(ps);
                    if (!before_raw.empty()) {
                        before_style = &ps;
                    }
                }
            }
            if (pseudo_after) {
                // `::after` must be evaluated after the element's content. If this node has any
                // element children (block descendants in our FullText path), rendering `::after`
                // inline here would be semantically wrong and can also disturb quote depth.
                if (!analysis.has_element_child) {
                    const auto& ps = pseudo_after->getComputedStyle();
                    if (shouldInlineAffix(ps)) {
                        after_raw = evaluateContentText(ps);
                        if (!after_raw.empty()) {
                            after_style = &ps;
                        }
                    }
                }
            }


            if (before_style || after_style) {
                const bool ok = renderFullTextWithAffixes(node, layout_node, style, raw_text,
                                                         before_raw, before_style,
                                                         after_raw, after_style,
                                                         bl, bt, br, bb,
                                                         text_shaper_, builder, &frame_ctx_);
                if (ok) {
                    if (before_style) frame_ctx_.pseudo_before_inflow.insert(node.get());
                    if (after_style) frame_ctx_.pseudo_after_inflow.insert(node.get());
                    return;
                }
            }

            renderFullText(node, layout_node, style, raw_text, bl, bt, br, bb, text_shaper_, layout_engine_, builder, &frame_ctx_);
        } else if (path == TextRenderPath::None) {
            // Block-only children: if a ::before inline affix exists, render it as a standalone
            // header line at the top of this element's content box.
            auto pseudo_before = node->getPseudoBefore();
            if (pseudo_before) {
                const auto& ps = pseudo_before->getComputedStyle();
                const bool is_inline = (ps.display == dom::CSSDisplay::Inline || ps.display == dom::CSSDisplay::InlineBlock);
                if (is_inline) {
                    std::string before_raw = evaluateContentText(ps);
                    if (!before_raw.empty()) {
                        // Render the ::before as a standalone line using the affix path with empty main text.
                        const bool ok = renderFullTextWithAffixes(node, layout_node, style, "",
                                                                  before_raw, &ps,
                                                                  "", nullptr,
                                                                  bl, bt, br, bb,
                                                                  text_shaper_, builder, &frame_ctx_);
                        if (ok) {
                            frame_ctx_.pseudo_before_inflow.insert(node.get());
                        }
                    }
                }
            }
        }
    }

    // Input 元素特殊渲染
    if (tag == "input") {
        renderInput(node, layout_node, style, bl, bt, br, bb, text_shaper_, builder);
    }

    // Textarea placeholder 渲染（textarea value 由通用文本路径处理）
    if (tag == "textarea") {
        renderTextareaPlaceholder(node, layout_node, style, bl, bt, br, bb, text_shaper_, builder);
    }

    // Select 元素特殊渲染
    // appearance:none 只影响“默认外观”（例如箭头），不应影响交互与下拉列表。
    if (tag == "select") {
        renderSelect(node, layout_node, style, bl, bt, br, bb, text_shaper_, builder);
        if (auto* st = dong::dom::getSelectState(node)) {
            if (st->isOpen()) {
                open_select_overlays_.push_back(OpenSelectOverlay{
                    node,
                    layout_node,
                    builder.getTranslateX(),
                    builder.getTranslateY(),
                    bl,
                    bt,
                    br,
                    bb,
                });
            }
        }
    }


}

// ========== 完整文本路径实现 ==========
namespace {

// Split a string by '\n'. Each segment is a logical line (may be empty for consecutive '\n').
std::vector<std::string> splitByNewline(const std::string& s) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find('\n', start);
        if (pos == std::string::npos) {
            lines.push_back(s.substr(start));
            break;
        }
        lines.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return lines;
}

// Common state for multi-line text rendering within renderFullText.
struct FullTextRenderCtx {
    float x, y, pad_l, pad_t, inner_width;
    float baseline_offset, effective_line_height, ascent_px;
    float font_size, scale;
    Color text_color;
    std::string text_align;
    const dom::ComputedStyle& style;
    TextShaper& shaper;
    DisplayListBuilder& builder;
    const dom::DOMNodePtr& node;
};

// U+00AD SOFT HYPHEN in UTF-8: 0xC2 0xAD
inline bool containsSoftHyphen(std::string_view s) {
    for (size_t i = 0; i + 1 < s.size(); ++i) {
        if (static_cast<unsigned char>(s[i]) == 0xC2 && static_cast<unsigned char>(s[i + 1]) == 0xAD) {
            return true;
        }
    }
    return false;
}

inline std::string stripSoftHyphens(std::string_view s) {
    if (!containsSoftHyphen(s)) return std::string(s);
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (i + 1 < s.size() && static_cast<unsigned char>(s[i]) == 0xC2 && static_cast<unsigned char>(s[i + 1]) == 0xAD) {
            i += 2;
            continue;
        }
        out.push_back(s[i++]);
    }
    return out;
}

inline bool hyphensManualEnabled(const dom::ComputedStyle& style) {
    return style.hyphens == dom::CSSHyphens::Manual;
}

inline void stripLeadingSoftHyphensInPlace(std::string& s) {
    while (s.size() >= 2 && static_cast<unsigned char>(s[0]) == 0xC2 && static_cast<unsigned char>(s[1]) == 0xAD) {
        s.erase(0, 2);
    }
}

// Emit a pre-shaped glyph range [glyph_start, glyph_end) directly without re-shaping.
// Reused by Painter when LayoutEngine cached the shaped paragraph during YGMeasureFunc.
void emitShapedLineSlice(const ShapedText& shaped,
                         uint32_t glyph_start,
                         uint32_t glyph_end,
                         float line_width,
                         int line_index,
                         const FullTextRenderCtx& ctx) {
    if (glyph_end <= glyph_start || glyph_end > shaped.glyphs.size()) {
        return;
    }

    float line_x = ctx.x + ctx.pad_l;
    if (ctx.text_align == "center") {
        line_x += std::max(0.0f, (ctx.inner_width - line_width) * 0.5f);
    } else if (ctx.text_align == "right") {
        line_x += std::max(0.0f, ctx.inner_width - line_width);
    }

    const float baseline_y = ctx.y + ctx.pad_t + ctx.baseline_offset +
                             static_cast<float>(line_index) * ctx.effective_line_height;

    DrawGlyphRunData run;
    run.rect = {line_x, baseline_y - ctx.ascent_px, line_width, ctx.effective_line_height};
    run.color = ctx.text_color;
    run.font_size = ctx.font_size;
    run.font_family = ctx.style.font_family;
    run.font_weight = toString(ctx.style.font_weight);
    run.font_style = toString(ctx.style.font_style);
    run.font_paths = shaped.font_paths;
    run.font_path = shaped.font_path;
    run.baseline_x = line_x;
    run.baseline_y = baseline_y;
    run.units_per_em = shaped.units_per_em;
    run.scale_to_pixels = shaped.scale_to_pixels;
    fillTextShadow(run, ctx.style, ctx.node);

    const float origin_x_units = (glyph_start > 0) ? shaped.glyphs[glyph_start].pen_x_units : 0.0f;
    run.glyphs.reserve(glyph_end - glyph_start);
    for (uint32_t gi = glyph_start; gi < glyph_end; ++gi) {
        const auto& sg = shaped.glyphs[gi];
        run.glyphs.push_back({sg.glyph_id, sg.pen_x_units - origin_x_units, sg.pen_y_units,
                              sg.font_path_index, sg.units_per_em});
    }
    ctx.builder.addGlyphRun(std::move(run));

    const auto text_dec = ctx.style.text_decoration;
    if (text_dec != dom::CSSTextDecoration::None) {
        float dec_thickness = ctx.style.text_decoration_thickness > 0.0f
            ? ctx.style.text_decoration_thickness : std::max(1.0f, ctx.font_size / 14.0f);
        Color dec_color = !ctx.style.text_decoration_color.empty()
            ? makeColorFromCss(ctx.style.text_decoration_color) : ctx.text_color;

        if ((text_dec & dom::CSSTextDecoration::Underline) != dom::CSSTextDecoration::None) {
            float underline_y = baseline_y + ctx.font_size * 0.15f;
            ctx.builder.addRect({line_x, underline_y, line_width, dec_thickness}, dec_color);
        }
        if ((text_dec & dom::CSSTextDecoration::LineThrough) != dom::CSSTextDecoration::None) {
            float strike_y = baseline_y - ctx.font_size * 0.3f;
            ctx.builder.addRect({line_x, strike_y, line_width, dec_thickness}, dec_color);
        }
        if ((text_dec & dom::CSSTextDecoration::Overline) != dom::CSSTextDecoration::None) {
            float overline_y = baseline_y - ctx.ascent_px + dec_thickness;
            ctx.builder.addRect({line_x, overline_y, line_width, dec_thickness}, dec_color);
        }
    }
}

// Emit one shaped line at the given line_index.
void emitFullTextLine(const std::string& line_text, int line_index,
                      const FullTextRenderCtx& ctx) {

    const std::string visible = stripSoftHyphens(line_text);
    if (visible.empty()) return;

    TextShapeRequest req{visible, ctx.style.font_family, toString(ctx.style.font_weight),
                         toString(ctx.style.font_style), ctx.font_size};
    req.lang = ctx.node ? ctx.node->getEffectiveLang() : "";  // Set language from DOM node if available

    ShapedText shaped;
    if (!ctx.shaper.shape(req, shaped) || shaped.glyphs.empty()) return;

    float line_width = shaped.width_units * ctx.scale;
    float line_x = ctx.x + ctx.pad_l;

    // Handle text-align: justify
    if (ctx.text_align == "justify") {
        // Count words in the line to distribute extra space
        std::vector<std::string> words;
        std::string word;
        for (char c : visible) {
            if (c == ' ') {
                if (!word.empty()) {
                    words.push_back(word);
                    word.clear();
                }
            } else {
                word += c;
            }
        }
        if (!word.empty()) {
            words.push_back(word);
        }

        // Last line detection: if this is the last line (or only line with single word), use left alignment
        // For now, we'll treat all lines as non-last lines for simplicity
        // In a complete implementation, we'd need to know the total line count
        bool is_last_line = false; // TODO: Implement proper last line detection

        // If there's only one word or this is the last line, use left alignment
        if (words.size() <= 1 || is_last_line) {
            // Last line or single word - left align
            line_x += 0.0f;
        } else {
            // Multiple words - distribute extra space
            float extra_space = ctx.inner_width - line_width;
            if (extra_space > 0) {
                float space_per_gap = extra_space / (words.size() - 1);

                // Create new glyph run with adjusted spacing
                DrawGlyphRunData run;
                run.rect = {line_x, 0, ctx.inner_width, ctx.effective_line_height}; // Will be set properly below
                run.color = ctx.text_color;
                run.font_size = ctx.font_size;
                run.font_family = ctx.style.font_family;
                run.font_weight = toString(ctx.style.font_weight);
                run.font_style = toString(ctx.style.font_style);
                run.font_paths = shaped.font_paths;
                run.font_path = shaped.font_path;
                run.units_per_em = shaped.units_per_em;
                run.scale_to_pixels = shaped.scale_to_pixels;
                fillTextShadow(run, ctx.style, ctx.node);

                // Distribute glyphs with adjusted spacing
                float current_x = 0.0f;
                for (size_t i = 0; i < words.size(); i++) {
                    // Shape the current word
                    TextShapeRequest word_req{words[i], ctx.style.font_family, toString(ctx.style.font_weight),
                                            toString(ctx.style.font_style), ctx.font_size};
                    ShapedText word_shaped;
                    if (ctx.shaper.shape(word_req, word_shaped) && !word_shaped.glyphs.empty()) {
                        float word_width = word_shaped.width_units * ctx.scale;

                        // Add word glyphs at current position
                        for (const auto& sg : word_shaped.glyphs) {
                            GlyphInstance adjusted_glyph{sg.glyph_id,
                                                       sg.pen_x_units + (current_x / ctx.scale),
                                                       sg.pen_y_units,
                                                       sg.font_path_index,
                                                       sg.units_per_em};
                            run.glyphs.push_back(adjusted_glyph);
                        }

                        current_x += word_width;

                        // Add space between words (except after last word)
                        if (i < words.size() - 1) {
                            current_x += space_per_gap;
                        }
                    }
                }

                float baseline_y = ctx.y + ctx.pad_t + ctx.baseline_offset
                               + static_cast<float>(line_index) * ctx.effective_line_height;
                run.rect = {line_x, baseline_y - ctx.ascent_px, ctx.inner_width, ctx.effective_line_height};
                run.baseline_x = line_x;
                run.baseline_y = baseline_y;

                ctx.builder.addGlyphRun(std::move(run));
                return;
            }
        }
    } else if (ctx.text_align == "center") {
        line_x += std::max(0.0f, (ctx.inner_width - line_width) * 0.5f);
    } else if (ctx.text_align == "right") {
        line_x += std::max(0.0f, ctx.inner_width - line_width);
    }

    float baseline_y = ctx.y + ctx.pad_t + ctx.baseline_offset
                       + static_cast<float>(line_index) * ctx.effective_line_height;

    DrawGlyphRunData run;
    run.rect = {line_x, baseline_y - ctx.ascent_px, line_width, ctx.effective_line_height};
    run.color = ctx.text_color;
    run.font_size = ctx.font_size;
    run.font_family = ctx.style.font_family;
    run.font_weight = toString(ctx.style.font_weight);
    run.font_style = toString(ctx.style.font_style);
    run.font_paths = shaped.font_paths;
    run.font_path = shaped.font_path;
    run.baseline_x = line_x;
    run.baseline_y = baseline_y;
    run.units_per_em = shaped.units_per_em;
    run.scale_to_pixels = shaped.scale_to_pixels;
    fillTextShadow(run, ctx.style, ctx.node);

    for (const auto& sg : shaped.glyphs) {
        run.glyphs.push_back({sg.glyph_id, sg.pen_x_units, sg.pen_y_units,
                              sg.font_path_index, sg.units_per_em});
    }
    ctx.builder.addGlyphRun(std::move(run));

    // text-decoration rendering for FullText path
    const auto text_dec = ctx.style.text_decoration;
    if (text_dec != dom::CSSTextDecoration::None) {
        float dec_thickness = ctx.style.text_decoration_thickness > 0.0f
            ? ctx.style.text_decoration_thickness : std::max(1.0f, ctx.font_size / 14.0f);
        Color dec_color = !ctx.style.text_decoration_color.empty()
            ? makeColorFromCss(ctx.style.text_decoration_color) : ctx.text_color;

        if ((text_dec & dom::CSSTextDecoration::Underline) != dom::CSSTextDecoration::None) {
            float underline_y = baseline_y + ctx.font_size * 0.15f;
            ctx.builder.addRect({line_x, underline_y, line_width, dec_thickness}, dec_color);
        }
        if ((text_dec & dom::CSSTextDecoration::LineThrough) != dom::CSSTextDecoration::None) {
            float strike_y = baseline_y - ctx.font_size * 0.3f;
            ctx.builder.addRect({line_x, strike_y, line_width, dec_thickness}, dec_color);
        }
        if ((text_dec & dom::CSSTextDecoration::Overline) != dom::CSSTextDecoration::None) {
            float overline_y = baseline_y - ctx.ascent_px + dec_thickness;
            ctx.builder.addRect({line_x, overline_y, line_width, dec_thickness}, dec_color);
        }
    }
}
float measureTextWidthPx(std::string_view text, const FullTextRenderCtx& ctx) {
    if (text.empty()) return 0.0f;
    const std::string visible = stripSoftHyphens(text);
    if (visible.empty()) return 0.0f;
    TextShapeRequest req{visible, ctx.style.font_family, toString(ctx.style.font_weight),
                         toString(ctx.style.font_style), ctx.font_size};
    req.lang = ctx.node ? ctx.node->getEffectiveLang() : "";  // Set language from DOM node if available

    ShapedText shaped;
    if (!ctx.shaper.shape(req, shaped) || shaped.glyphs.empty()) return 0.0f;
    return shaped.width_units * ctx.scale;
}

// Find the maximum prefix length of `word` that fits within ctx.inner_width.
size_t maxPrefixThatFits(std::string_view word, const FullTextRenderCtx& ctx) {
    if (word.empty()) return 0;
    if (ctx.inner_width <= 0.0f) return word.size();

    size_t lo = 1;
    size_t hi = word.size();
    size_t best = 1;
    while (lo <= hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (measureTextWidthPx(word.substr(0, mid), ctx) <= ctx.inner_width) {
            best = mid;
            lo = mid + 1;
        } else {
            if (mid == 0) break;
            hi = mid - 1;
        }
    }
    return best;
}

void flushWrappedLine(std::string& current,
                     int start_line_index,
                     int& lines_emitted,
                     const FullTextRenderCtx& ctx) {
    if (current.empty()) return;
    emitFullTextLine(current, start_line_index + lines_emitted, ctx);
    ++lines_emitted;
    current.clear();
}

void emitLongWordWrapped(std::string_view word,
                        int start_line_index,
                        int& lines_emitted,
                        const FullTextRenderCtx& ctx) {
    while (!word.empty() && lines_emitted <= 500) {
        const size_t n = maxPrefixThatFits(word, ctx);
        emitFullTextLine(std::string(word.substr(0, n)), start_line_index + lines_emitted, ctx);
        ++lines_emitted;
        word.remove_prefix(n);
    }
}

bool splitWordAtSoftHyphenToFit(std::string_view raw_word,
                               const FullTextRenderCtx& ctx,
                               std::string& out_line,
                               std::string& out_rest_raw) {
    if (!containsSoftHyphen(raw_word)) return false;

    // Try breakpoints from right to left so we pick the longest prefix that fits.
    for (size_t pos = raw_word.size(); pos-- > 0;) {
        if (pos + 1 >= raw_word.size()) continue;
        if (static_cast<unsigned char>(raw_word[pos]) != 0xC2 || static_cast<unsigned char>(raw_word[pos + 1]) != 0xAD) {
            continue;
        }


        const std::string prefix = stripSoftHyphens(raw_word.substr(0, pos));
        if (prefix.empty()) continue;

        std::string candidate = prefix;
        candidate.push_back('-');
        if (measureTextWidthPx(candidate, ctx) <= ctx.inner_width) {
            out_line = std::move(candidate);
            out_rest_raw.assign(raw_word.substr(pos + 2));
            stripLeadingSoftHyphensInPlace(out_rest_raw);
            return !out_rest_raw.empty();
        }
    }

    return false;
}

// Wrap a single segment (no '\n') into multiple visual lines, emitting each.

// Returns the number of visual lines emitted.
int wrapAndEmitSegment(const std::string& segment, int start_line_index,
                       const FullTextRenderCtx& ctx) {
    if (segment.empty()) return 0;
    if (ctx.inner_width <= 0.0f) {
        emitFullTextLine(segment, start_line_index, ctx);
        return 1;
    }
    if (measureTextWidthPx(segment, ctx) <= ctx.inner_width) {
        emitFullTextLine(segment, start_line_index, ctx);
        return 1;
    }

    const bool allow_manual_hyphens = hyphensManualEnabled(ctx.style);

    int lines_emitted = 0;
    std::string current;

    auto emitWordStartingNewLine = [&](std::string raw_word) {
        stripLeadingSoftHyphensInPlace(raw_word);
        std::string disp = stripSoftHyphens(raw_word);
        if (disp.empty()) return;

        if (measureTextWidthPx(disp, ctx) <= ctx.inner_width) {
            current = std::move(disp);
            return;
        }

        if (allow_manual_hyphens) {
            std::string line;
            std::string rest;
            while (splitWordAtSoftHyphenToFit(raw_word, ctx, line, rest) && lines_emitted <= 500) {
                emitFullTextLine(line, start_line_index + lines_emitted, ctx);
                ++lines_emitted;
                raw_word = rest;
                disp = stripSoftHyphens(raw_word);
                if (disp.empty()) return;
                if (measureTextWidthPx(disp, ctx) <= ctx.inner_width) {
                    current = std::move(disp);
                    return;
                }
            }
        }

        emitLongWordWrapped(disp, start_line_index, lines_emitted, ctx);
    };

    size_t i = 0;
    while (i < segment.size() && lines_emitted <= 500) {
        while (i < segment.size() && (segment[i] == ' ' || segment[i] == '\t')) ++i;
        if (i >= segment.size()) break;
        size_t j = i;
        while (j < segment.size() && segment[j] != ' ' && segment[j] != '\t') ++j;
        std::string_view word_view(segment.data() + i, j - i);
        i = j;

        std::string raw_word(word_view);
        stripLeadingSoftHyphensInPlace(raw_word);
        const std::string word_disp = stripSoftHyphens(raw_word);
        if (word_disp.empty()) continue;

        if (current.empty()) {
            emitWordStartingNewLine(std::move(raw_word));
            continue;
        }

        std::string candidate = current;
        candidate.push_back(' ');
        candidate.append(word_disp);

        if (measureTextWidthPx(candidate, ctx) <= ctx.inner_width) {
            current = std::move(candidate);
            continue;
        }

        flushWrappedLine(current, start_line_index, lines_emitted, ctx);
        emitWordStartingNewLine(std::move(raw_word));
    }

    flushWrappedLine(current, start_line_index, lines_emitted, ctx);
    return lines_emitted;
}




// Determine whether newlines in text should produce forced line breaks.
bool preservesNewlines(dom::CSSWhiteSpace white_space) {
    return white_space == dom::CSSWhiteSpace::PreWrap || white_space == dom::CSSWhiteSpace::Pre
        || white_space == dom::CSSWhiteSpace::PreLine || white_space == dom::CSSWhiteSpace::BreakSpaces;
}

std::string prepareTextForRender(const std::string& raw,
                                const dom::ComputedStyle& style) {
    std::string text = raw;

    auto white_space = style.white_space;
    if (white_space == dom::CSSWhiteSpace::Normal || white_space == dom::CSSWhiteSpace::Nowrap) {
        text = collapseWhitespace(text);
    } else if (white_space == dom::CSSWhiteSpace::PreLine || white_space == dom::CSSWhiteSpace::PreWrap || white_space == dom::CSSWhiteSpace::BreakSpaces) {
        text = painter_detail::collapseSpacesPreserveNewlines(text);
    }

    if (!text.empty() && style.text_transform != dom::CSSTextTransform::None) {
        if (style.text_transform == dom::CSSTextTransform::Uppercase) {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        } else if (style.text_transform == dom::CSSTextTransform::Lowercase) {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        }

    }

    return text;
}

// Similar to prepareTextForRender(), but allows preserving leading/trailing whitespace.
// This is needed for inline generated content like `content: counter(x) ". "` where
// the trailing space is semantically meaningful (word separation).
std::string prepareAffixTextForRender(const std::string& raw,
                                     const dom::ComputedStyle& style,
                                     bool keep_leading_space,
                                     bool keep_trailing_space) {
    auto collapseWithPolicy = [&](const std::string& input) -> std::string {
        if (input.empty()) return {};
        std::string out;
        out.reserve(input.size());
        bool in_space = false;
        for (char c : input) {
            if (std::isspace(static_cast<unsigned char>(c))) {
                if (!in_space) {
                    out.push_back(' ');
                    in_space = true;
                }
            } else {
                out.push_back(c);
                in_space = false;
            }
        }

        if (!keep_leading_space) {
            size_t first = out.find_first_not_of(' ');
            if (first == std::string::npos) return {};
            out = out.substr(first);
        }
        if (!keep_trailing_space) {
            size_t last = out.find_last_not_of(' ');
            if (last == std::string::npos) return {};
            out = out.substr(0, last + 1);
        }
        return out;
    };

    std::string text = raw;
    auto white_space = style.white_space;
    if (white_space == dom::CSSWhiteSpace::Normal || white_space == dom::CSSWhiteSpace::Nowrap) {
        text = collapseWithPolicy(text);
    } else if (white_space == dom::CSSWhiteSpace::PreLine || white_space == dom::CSSWhiteSpace::PreWrap) {
        text = painter_detail::collapseSpacesPreserveNewlines(text);
    }

    if (!text.empty() && style.text_transform != dom::CSSTextTransform::None) {
        if (style.text_transform == dom::CSSTextTransform::Uppercase) {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        } else if (style.text_transform == dom::CSSTextTransform::Lowercase) {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        }
    }

    return text;
}


bool shapeSingleRun(const std::string& text,
                    const dom::ComputedStyle& style,
                    float fallback_font_size,
                    TextShaper& shaper,
                    ShapedText& out,
                    float& out_width_px,
                    float& out_ascent_px,
                    float& out_font_size) {
    if (text.empty()) return false;

    out_font_size = style.font_size > 0.0f ? style.font_size : fallback_font_size;

    TextShapeRequest req{text, style.font_family, toString(style.font_weight), toString(style.font_style), out_font_size};
    if (!shaper.shape(req, out) || out.glyphs.empty()) return false;

    float scale = out.scale_to_pixels;
    out_width_px = out.width_units * scale;
    float ascent_units = out.ascent_units > 0.0f ? out.ascent_units : (out_font_size / std::max(scale, 1e-3f));
    out_ascent_px = ascent_units * scale;
    return true;
}

void emitShapedRun(const ShapedText& shaped,
                   const dom::ComputedStyle& style,
                   float x,
                   float baseline_y,
                   float ascent_px,
                   float width_px,
                   float line_height_px,
                   float font_size,
                   const Color& color,
                   DisplayListBuilder& builder,
                   const dom::DOMNodePtr& node = nullptr) {
    DrawGlyphRunData run;
    run.rect = {x, baseline_y - ascent_px, width_px, line_height_px};
    run.color = color;
    run.font_size = font_size;
    run.font_family = style.font_family;
    run.font_weight = toString(style.font_weight);
    run.font_style = toString(style.font_style);
    run.font_paths = shaped.font_paths;
    run.font_path = shaped.font_path;
    run.baseline_x = x;
    run.baseline_y = baseline_y;
    run.units_per_em = shaped.units_per_em;
    run.scale_to_pixels = shaped.scale_to_pixels;
    fillTextShadow(run, style, node);

    for (const auto& sg : shaped.glyphs) {
        run.glyphs.push_back({sg.glyph_id, sg.pen_x_units, sg.pen_y_units,
                              sg.font_path_index, sg.units_per_em});
    }
    builder.addGlyphRun(std::move(run));
}

bool renderFullTextWithAffixes(const dom::DOMNodePtr& node,
                              const layout::LayoutNode* layout,
                              const dom::ComputedStyle& style,
                              const std::string& raw_text,
                              const std::string& before_raw,
                              const dom::ComputedStyle* before_style,
                              const std::string& after_raw,
                              const dom::ComputedStyle* after_style,
                              float bl, float bt, float br, float bb,
                              TextShaper& shaper,
                              DisplayListBuilder& builder,
                              Painter::PaintFrameContext* frame_ctx) {
    if (!node || !layout) return false;

    const std::string main_text = prepareTextForRender(raw_text, style);
    // Preserve affix boundary spaces so counters/quotes don't glue to the main text.
    const std::string before_text = before_style
        ? prepareAffixTextForRender(before_raw, *before_style, /*keep_leading_space=*/false, /*keep_trailing_space=*/true)
        : std::string();
    const std::string after_text = after_style
        ? prepareAffixTextForRender(after_raw, *after_style, /*keep_leading_space=*/true, /*keep_trailing_space=*/false)
        : std::string();


    auto white_space = style.white_space;
    const bool nowrap = (white_space == dom::CSSWhiteSpace::Nowrap);
    const bool has_forced_newlines = preservesNewlines(white_space) &&
                                    ((main_text.find('\n') != std::string::npos) ||
                                     (before_text.find('\n') != std::string::npos) ||
                                     (after_text.find('\n') != std::string::npos));
    if (has_forced_newlines) return false;

    float origin_x = 0.0f, origin_y = 0.0f;
    getPaintOrigin(layout, origin_x, origin_y);
    float x = origin_x + bl;
    float y = origin_y + bt;
    float width = std::max(0.0f, layout->layout.dimensions[0] - bl - br);

    float pad_l = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
    float pad_r = style.padding_right.isPixel() ? style.padding_right.value : 0.0f;
    float pad_t = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;

    // For list-style-position: inside, the marker was already drawn at pad_l offset.
    // Shift the text start to the right of the marker.
    if (node && frame_ctx && node->getTagName() == "li") {
        auto it = frame_ctx->inside_marker_width.find(node.get());
        if (it != frame_ctx->inside_marker_width.end()) {
            pad_l += it->second;
            frame_ctx->inside_marker_width.erase(it);
        }
    }

    float inner_width = std::max(0.0f, width - pad_l - pad_r);

    Color main_color = resolveTextColorForNode(node, style);
    float main_font_size = style.font_size > 0.0f ? style.font_size : 16.0f;

    // Baseline metrics from the container font.
    TextShapeRequest metrics_req{"X", style.font_family, toString(style.font_weight), toString(style.font_style), main_font_size};
    ShapedText metrics;
    if (!shaper.shape(metrics_req, metrics)) return false;

    float scale = metrics.scale_to_pixels;
    float ascent_units = metrics.ascent_units > 0.0f ? metrics.ascent_units : (main_font_size / std::max(scale, 1e-3f));
    float descent_abs = metrics.descent_units < 0.0f ? -metrics.descent_units : 0.0f;
    float line_height_units = metrics.line_height_units;

    if (style.line_height > 0.0f) {
        if (style.line_height_is_unitless) {
            line_height_units = (style.line_height * main_font_size) / std::max(scale, 1e-3f);
        } else {
            line_height_units = style.line_height / std::max(scale, 1e-3f);
        }
    }
    if (line_height_units <= 0.0f) line_height_units = main_font_size / std::max(scale, 1e-3f);

    float metrics_height = ascent_units + descent_abs;
    float extra = std::max(line_height_units - metrics_height, 0.0f);
    float line_height_px = line_height_units * scale;
    float baseline_offset = (extra * 0.5f + ascent_units) * scale;
    float baseline_y = y + pad_t + baseline_offset;

    // Shape the three runs.
    ShapedText shaped_before, shaped_main, shaped_after;
    float w_before = 0.0f, w_main = 0.0f, w_after = 0.0f;
    float a_before = ascent_units * scale, a_main = ascent_units * scale, a_after = ascent_units * scale;
    float fs_before = main_font_size, fs_main = main_font_size, fs_after = main_font_size;

    bool ok_before = false;
    bool ok_main = false;
    bool ok_after = false;

    if (before_style) {
        ok_before = shapeSingleRun(before_text, *before_style, main_font_size, shaper, shaped_before, w_before, a_before, fs_before);
    }
    ok_main = shapeSingleRun(main_text, style, main_font_size, shaper, shaped_main, w_main, a_main, fs_main);
    if (after_style) {
        ok_after = shapeSingleRun(after_text, *after_style, main_font_size, shaper, shaped_after, w_after, a_after, fs_after);
    }

    // If main is empty and both affixes failed to shape, nothing to do.
    if (!ok_before && !ok_main && !ok_after) return true;

    // If main text was non-empty but failed to shape (e.g. font missing), fall back.
    // When main_text is empty, it's intentional (pure ::before/::after element) — render affixes alone.
    if (!ok_main && !main_text.empty() && (ok_before || ok_after)) return false;

    const float total_width = w_before + w_main + w_after;
    // NOTE: We intentionally do NOT bail out when total_width > inner_width here.
    // The inner_width from Yoga layout can be unreliable for block elements (may reflect
    // content-width rather than container-width). Rendering both runs without wrapping is
    // always better than silently dropping the main text. Multi-line wrapping of mixed-style
    // runs is not supported in this path anyway.

    float line_x = x + pad_l;
    if (style.text_align == dom::CSSTextAlign::Center) {
        line_x += std::max(0.0f, (inner_width - total_width) * 0.5f);
    } else if (style.text_align == dom::CSSTextAlign::Right) {
        line_x += std::max(0.0f, inner_width - total_width);
    }

    float cursor_x = line_x;
    if (ok_before) {
        Color c = makeColorFromCss(before_style->color);
        emitShapedRun(shaped_before, *before_style, cursor_x, baseline_y, a_before, w_before, line_height_px, fs_before, c, builder, node);
        cursor_x += w_before;
    }
    if (ok_main) {
        emitShapedRun(shaped_main, style, cursor_x, baseline_y, a_main, w_main, line_height_px, fs_main, main_color, builder, node);
        cursor_x += w_main;
    }
    if (ok_after) {
        Color c = makeColorFromCss(after_style->color);
        emitShapedRun(shaped_after, *after_style, cursor_x, baseline_y, a_after, w_after, line_height_px, fs_after, c, builder, node);
    }

    return true;
}

void renderFullText(const dom::DOMNodePtr& node,
                    const layout::LayoutNode* layout,
                    const dom::ComputedStyle& style,
                    const std::string& raw_text,
                    float bl, float bt, float br, float bb,
                    TextShaper& shaper,
                    layout::Engine* layout_engine,
                    DisplayListBuilder& builder,
                    Painter::PaintFrameContext* frame_ctx) {
    // Apply white-space and text-transform
    std::string text = raw_text;
    auto white_space = style.white_space;
    if (white_space == dom::CSSWhiteSpace::Normal || white_space == dom::CSSWhiteSpace::Nowrap) {
        text = collapseWhitespace(text);
    } else if (white_space == dom::CSSWhiteSpace::PreLine) {
        text = painter_detail::collapseSpacesPreserveNewlines(text);
    } else if (white_space == dom::CSSWhiteSpace::PreWrap || white_space == dom::CSSWhiteSpace::BreakSpaces) {
        text = painter_detail::collapseSpacesPreserveNewlines(text);
    }

    if (!text.empty() && style.text_transform != dom::CSSTextTransform::None) {
        if (style.text_transform == dom::CSSTextTransform::Uppercase) {
            std::transform(text.begin(), text.end(), text.begin(),
                          [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        } else if (style.text_transform == dom::CSSTextTransform::Lowercase) {
            std::transform(text.begin(), text.end(), text.begin(),
                          [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        }
    }

    if (text.empty()) return;

    float origin_x = 0.0f, origin_y = 0.0f;
    getPaintOrigin(layout, origin_x, origin_y);
    float x = origin_x + bl;
    float y = origin_y + bt;
    float width = std::max(0.0f, layout->layout.dimensions[0] - bl - br);

    float pad_l = style.padding_left.isPixel() ? style.padding_left.value : 0.0f;
    float pad_r = style.padding_right.isPixel() ? style.padding_right.value : 0.0f;
    float pad_t = style.padding_top.isPixel() ? style.padding_top.value : 0.0f;

    // For list-style-position: inside, the marker was already drawn at pad_l offset.
    // Shift the text start to the right of the marker.
    if (node && frame_ctx && node->getTagName() == "li") {
        auto it = frame_ctx->inside_marker_width.find(node.get());
        if (it != frame_ctx->inside_marker_width.end()) {
            pad_l += it->second;
            frame_ctx->inside_marker_width.erase(it);
        }
    }

    float inner_width = std::max(0.0f, width - pad_l - pad_r);

    Color text_color = resolveTextColorForNode(node, style);
    float font_size = style.font_size > 0.0f ? style.font_size : 16.0f;
    const std::string lang = node ? node->getEffectiveLang() : std::string();

    // Reuse shaped paragraph cached by LayoutEngine during YGMeasureFunc to avoid shaping twice.
    const layout::CachedShapedParagraph* cached =
        layout_engine ? layout_engine->getCachedShapedParagraph(node.get(), text, style, font_size, lang) : nullptr;

    float scale = 0.0f;
    float ascent_units = 0.0f;
    float descent_units = 0.0f;
    float line_height_units = 0.0f;
    if (cached && cached->scale_to_pixels > 0.0f) {
        scale = cached->scale_to_pixels;
        ascent_units = cached->ascent_units;
        descent_units = cached->descent_units;
        line_height_units = cached->line_height_units;
    } else {
        TextShapeRequest metrics_req{"X", style.font_family, toString(style.font_weight), toString(style.font_style), font_size};
        metrics_req.lang = lang;
        ShapedText metrics;
        if (!shaper.shape(metrics_req, metrics)) return;
        scale = metrics.scale_to_pixels;
        ascent_units = metrics.ascent_units;
        descent_units = metrics.descent_units;
        line_height_units = metrics.line_height_units;
    }

    if (style.line_height > 0.0f) {
        if (style.line_height_is_unitless) {
            line_height_units = (style.line_height * font_size) / std::max(scale, 1e-3f);
        } else {
            line_height_units = style.line_height / std::max(scale, 1e-3f);
        }
    }
    if (line_height_units <= 0.0f) line_height_units = font_size / std::max(scale, 1e-3f);
    if (ascent_units <= 0.0f) ascent_units = font_size / std::max(scale, 1e-3f);

    float descent_abs = descent_units < 0.0f ? -descent_units : 0.0f;
    float metrics_height = ascent_units + descent_abs;
    float extra = line_height_units - metrics_height;
    if (extra < 0.0f) extra = 0.0f;

    float effective_line_height = line_height_units * scale;
    float ascent_px = ascent_units * scale;
    float baseline_offset = (extra * 0.5f + ascent_units) * scale;

    bool nowrap = (white_space == dom::CSSWhiteSpace::Nowrap);
    bool has_forced_newlines = preservesNewlines(white_space) && text.find('\n') != std::string::npos;

    FullTextRenderCtx ctx{x, y, pad_l, pad_t, inner_width,
                          baseline_offset, effective_line_height, ascent_px,
                          font_size, scale, text_color,
                          toString(style.text_align), style, shaper, builder, node};

    const bool can_slice_directly = (ctx.text_align != "justify") && !containsSoftHyphen(text);

    // Path 1: text has forced newlines from pre-wrap / pre / pre-line
    if (has_forced_newlines) {
        const bool allow_wrap = (white_space != dom::CSSWhiteSpace::Pre && white_space != dom::CSSWhiteSpace::Nowrap);
        if (cached && cached->has_forced_newlines && can_slice_directly) {
            int line_index = 0;
            const bool cached_wrap_matches = (std::fabs(cached->wrap_width_px - inner_width) <= 1.0f);
            for (const auto& seg : cached->segments) {
                if (seg.text.empty()) {
                    ++line_index;
                    continue;
                }
                if (!seg.shaped.glyphs.empty()) {
                    const float seg_w = seg.shaped.width_units * scale;
                    if (!allow_wrap || inner_width <= 0.0f || seg_w <= inner_width) {
                        emitShapedLineSlice(seg.shaped, 0u, static_cast<uint32_t>(seg.shaped.glyphs.size()),
                                            seg_w, line_index, ctx);
                        ++line_index;
                    } else if (cached_wrap_matches && !seg.lines.empty()) {
                        bool all_fit = true;
                        for (const auto& sl : seg.lines) {
                            if (sl.width_px > inner_width + 0.5f) {
                                all_fit = false;
                                break;
                            }
                        }
                        if (all_fit) {
                            for (const auto& sl : seg.lines) {
                                emitShapedLineSlice(seg.shaped, sl.glyph_start, sl.glyph_end,
                                                    sl.width_px, line_index, ctx);
                                ++line_index;
                                if (line_index > 500) break;
                            }
                        } else {
                            int emitted = wrapAndEmitSegment(seg.text, line_index, ctx);
                            line_index += std::max(emitted, 1);
                        }
                    } else {
                        int emitted = wrapAndEmitSegment(seg.text, line_index, ctx);
                        line_index += std::max(emitted, 1);
                    }
                } else {
                    ++line_index;
                }
                if (line_index > 500) break;
            }
            return;
        }

        auto segments = splitByNewline(text);
        int line_index = 0;
        for (const auto& seg : segments) {
            if (seg.empty()) {
                ++line_index; // empty line (consecutive \n)
                continue;
            }
            if (allow_wrap) {
                int emitted = wrapAndEmitSegment(seg, line_index, ctx);
                line_index += std::max(emitted, 1);
            } else {
                emitFullTextLine(seg, line_index, ctx);
                ++line_index;
            }
            if (line_index > 500) break;
        }
        return;
    }

    // Path 2: normal / nowrap / no-newline text
    const ShapedText* shaped_ptr = nullptr;
    ShapedText local_shaped;
    if (cached && !cached->has_forced_newlines && !cached->segments.empty() &&
        !cached->segments[0].shaped.glyphs.empty()) {
        shaped_ptr = &cached->segments[0].shaped;
    } else {
        TextShapeRequest req{text, style.font_family, toString(style.font_weight), toString(style.font_style), font_size};
        req.lang = lang;
        if (!shaper.shape(req, local_shaped) || local_shaped.glyphs.empty()) return;
        shaped_ptr = &local_shaped;
    }

    float text_width = shaped_ptr->width_units * scale;

    // P1-9: text-overflow: ellipsis — when text overflows in nowrap mode,
    // truncate and append "…" (U+2026) to fit within the container.
    if (nowrap && text_width > inner_width && inner_width > 0.0f &&
        style.text_overflow == dom::CSSTextOverflow::Ellipsis) {
        const std::string ellipsis = "\xE2\x80\xA6"; // U+2026 "…"
        TextShapeRequest ellipsis_req{ellipsis, style.font_family, toString(style.font_weight), toString(style.font_style), font_size};
        ShapedText ellipsis_shaped;
        float ellipsis_width = 0.0f;
        if (shaper.shape(ellipsis_req, ellipsis_shaped)) {
            ellipsis_width = ellipsis_shaped.width_units * scale;
        }

        float target_width = inner_width - ellipsis_width;
        if (target_width > 0.0f) {
            size_t lo = 0, hi = text.size();
            while (lo < hi) {
                size_t mid = (lo + hi + 1) / 2;
                while (mid < text.size() && (text[mid] & 0xC0) == 0x80) mid++;
                std::string sub = text.substr(0, mid);
                TextShapeRequest sub_req{sub, style.font_family, toString(style.font_weight), toString(style.font_style), font_size};
                ShapedText sub_shaped;
                if (shaper.shape(sub_req, sub_shaped) && sub_shaped.width_units * scale <= target_width) {
                    lo = mid;
                } else {
                    hi = mid - 1;
                    while (hi > 0 && (text[hi] & 0xC0) == 0x80) hi--;
                }
            }
            std::string truncated = text.substr(0, lo) + ellipsis;
            emitFullTextLine(truncated, 0, ctx);
        } else {
            emitFullTextLine(ellipsis, 0, ctx);
        }
        return;
    }

    if (!nowrap && text_width > inner_width && inner_width > 0.0f) {
        if (cached && !cached->has_forced_newlines && !cached->segments.empty() &&
            !cached->segments[0].lines.empty() && can_slice_directly &&
            std::fabs(cached->wrap_width_px - inner_width) <= 1.0f) {
            bool all_fit = true;
            for (const auto& sl : cached->segments[0].lines) {
                if (sl.width_px > inner_width + 0.5f) {
                    all_fit = false;
                    break;
                }
            }
            if (all_fit) {
                int line_index = 0;
                for (const auto& sl : cached->segments[0].lines) {
                    emitShapedLineSlice(*shaped_ptr, sl.glyph_start, sl.glyph_end,
                                        sl.width_px, line_index, ctx);
                    ++line_index;
                    if (line_index > 500) break;
                }
                return;
            }
        }
        int emitted = wrapAndEmitSegment(text, 0, ctx);
        (void)emitted;
    } else if (can_slice_directly) {
        emitShapedLineSlice(*shaped_ptr, 0u, static_cast<uint32_t>(shaped_ptr->glyphs.size()),
                            text_width, 0, ctx);
    } else {
        emitFullTextLine(text, 0, ctx);
    }
}

} // anonymous namespace

} // namespace dong::render

// Include select rendering implementation
#include "painter_select.cpp"
