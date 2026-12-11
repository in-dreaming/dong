#include "style_engine.hpp"
#include "style_engine_internal.hpp"
#include "../dom/dom_node.hpp"
#include "../dialog_element.hpp"
#include "../../render/list_marker.hpp"

#include "../../core/log.h"
#include "../../core/profiler.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_set>
#include <string_view>


namespace dong::dom {

namespace style_engine_internal {

void applyInlineStyleAttributeIfAny(DOMNodePtr node) {
    if (!node) return;
    if (!node->hasAttribute("style")) return;
    const std::string style_str = node->getAttribute("style");
    if (style_str.empty()) return;

    CSSParser::parseInlineStyle(style_str, node->getComputedStyle());
}

void applyPresentationalAttributesIfAny(DOMNodePtr node) {
    if (!node) return;
    const std::string& tag = node->getTagName();
    auto& cs = node->getComputedStyle();

    if (tag == "img" || tag == "video" || tag == "canvas") {
        if (!cs.isExplicitlySet(CSSPropertyId::Width) && node->hasAttribute("width")) {
            const std::string& w = node->getAttribute("width");
            if (!w.empty()) {
                try {
                    float px = std::stof(w);
                    cs.width = CSSValue(px, CSSValue::Unit::PIXEL);
                    cs.markExplicitlySet(CSSPropertyId::Width);
                } catch (...) {}
            }
        }
        if (!cs.isExplicitlySet(CSSPropertyId::Height) && node->hasAttribute("height")) {
            const std::string& h = node->getAttribute("height");
            if (!h.empty()) {
                try {
                    float px = std::stof(h);
                    cs.height = CSSValue(px, CSSValue::Unit::PIXEL);
                    cs.markExplicitlySet(CSSPropertyId::Height);
                } catch (...) {}
            }
        }
    }
}

void applyDirAttributeIfAny(DOMNodePtr node) {
    if (!node) return;
    auto& computed = node->getComputedStyle();
    computed.direction = directionFromString(node->getEffectiveDirection());
}

} // namespace style_engine_internal

namespace {

using TagStyleHandler = void(*)(ComputedStyle&);

const std::unordered_map<std::string_view, TagStyleHandler> kTagDefaultHandlers = {
    // Block-level elements
    {"div", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"p", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"body", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"html", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"main", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"section", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"article", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"nav", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"header", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"footer", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"aside", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"address", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"blockquote", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"figure", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"figcaption", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"dl", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"dt", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"dd", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"form", [](ComputedStyle& s) { s.setDisplay("block"); }},
    {"fieldset", [](ComputedStyle& s) { s.setDisplay("block"); }},

    // Inline elements
    {"span", [](ComputedStyle& s) { s.setDisplay("inline"); }},
    {"a", [](ComputedStyle& s) { s.setDisplay("inline"); s.color = "#0000EE"; s.text_decoration = CSSTextDecoration::Underline; s.cursor = CSSCursor::Pointer; s.markExplicitlySet("color"); }},
    {"b", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_weight = CSSFontWeight::Bold; s.markExplicitlySet("font-weight"); }},
    {"i", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_style = CSSFontStyle::Italic; s.markExplicitlySet("font-style"); }},
    {"strong", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_weight = CSSFontWeight::Bold; s.markExplicitlySet("font-weight"); }},
    {"em", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_style = CSSFontStyle::Italic; s.markExplicitlySet("font-style"); }},
    {"code", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_family = "Menlo, Consolas, monospace"; s.markExplicitlySet("font-family"); }},
    {"kbd", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_family = "Menlo, Consolas, monospace"; s.markExplicitlySet("font-family"); }},
    {"samp", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_family = "Menlo, Consolas, monospace"; s.markExplicitlySet("font-family"); }},
    {"var", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_style = CSSFontStyle::Italic; s.markExplicitlySet("font-style"); }},
    {"small", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_size = 12.0f; s.markExplicitlySet("font-size"); }},
    {"s", [](ComputedStyle& s) { s.setDisplay("inline"); s.text_decoration = CSSTextDecoration::LineThrough; }},
    {"cite", [](ComputedStyle& s) { s.setDisplay("inline"); s.font_style = CSSFontStyle::Italic; s.markExplicitlySet("font-style"); }},
    {"q", [](ComputedStyle& s) { s.setDisplay("inline"); }},
    {"mark", [](ComputedStyle& s) { s.setDisplay("inline"); s.background_color = "#ffff00"; }},
    {"sub", [](ComputedStyle& s) { s.setDisplay("inline"); s.vertical_align = CSSVerticalAlign::Sub; s.font_size = 12.0f; s.markExplicitlySet("font-size"); }},
    {"sup", [](ComputedStyle& s) { s.setDisplay("inline"); s.vertical_align = CSSVerticalAlign::Super; s.font_size = 12.0f; s.markExplicitlySet("font-size"); }},
    {"u", [](ComputedStyle& s) { s.setDisplay("inline"); s.text_decoration = CSSTextDecoration::Underline; }},
    {"abbr", [](ComputedStyle& s) { s.setDisplay("inline"); }},
    {"time", [](ComputedStyle& s) { s.setDisplay("inline"); }},
    {"data", [](ComputedStyle& s) { s.setDisplay("inline"); }},
    {"wbr", [](ComputedStyle& s) { s.setDisplay("inline"); }},
    {"label", [](ComputedStyle& s) { s.setDisplay("inline"); }},

    // Headings - sizes match browser defaults (based on 16px base)
    {"h1", [](ComputedStyle& s) { s.setDisplay("block"); s.font_weight = CSSFontWeight::Bold; s.font_size = 32.0f; s.markExplicitlySet("font-weight"); s.markExplicitlySet("font-size"); }},
    {"h2", [](ComputedStyle& s) { s.setDisplay("block"); s.font_weight = CSSFontWeight::Bold; s.font_size = 24.0f; s.markExplicitlySet("font-weight"); s.markExplicitlySet("font-size"); }},
    {"h3", [](ComputedStyle& s) { s.setDisplay("block"); s.font_weight = CSSFontWeight::Bold; s.font_size = 18.72f; s.markExplicitlySet("font-weight"); s.markExplicitlySet("font-size"); }},
    {"h4", [](ComputedStyle& s) { s.setDisplay("block"); s.font_weight = CSSFontWeight::Bold; s.font_size = 16.0f; s.markExplicitlySet("font-weight"); s.markExplicitlySet("font-size"); }},
    {"h5", [](ComputedStyle& s) { s.setDisplay("block"); s.font_weight = CSSFontWeight::Bold; s.font_size = 13.28f; s.markExplicitlySet("font-weight"); s.markExplicitlySet("font-size"); }},
    {"h6", [](ComputedStyle& s) { s.setDisplay("block"); s.font_weight = CSSFontWeight::Bold; s.font_size = 10.72f; s.markExplicitlySet("font-weight"); s.markExplicitlySet("font-size"); }},

    // List elements
    {"ul", [](ComputedStyle& s) { s.setDisplay("block"); s.list_style_type = CSSListStyleType::Disc; }},
    {"ol", [](ComputedStyle& s) { s.setDisplay("block"); s.list_style_type = CSSListStyleType::Decimal; }},
    {"li", [](ComputedStyle& s) { s.setDisplay("list-item"); }},

    // Form elements (inline-block)
    {"button", [](ComputedStyle& s) { s.setDisplay("inline-block"); }},
    {"input", [](ComputedStyle& s) { s.setDisplay("inline-block"); }},
    {"select", [](ComputedStyle& s) { s.setDisplay("inline-block"); }},
    {"textarea", [](ComputedStyle& s) { s.setDisplay("inline-block"); s.white_space = CSSWhiteSpace::PreWrap; s.markExplicitlySet("white-space"); }},

    // Media elements (inline-block)
    {"img", [](ComputedStyle& s) { s.setDisplay("inline-block"); }},
    {"video", [](ComputedStyle& s) { s.setDisplay("inline-block"); }},
    {"canvas", [](ComputedStyle& s) { s.setDisplay("inline-block"); }},
    {"svg", [](ComputedStyle& s) { s.setDisplay("inline-block"); }},
    {"picture", [](ComputedStyle& s) { s.setDisplay("inline-block"); }},

    // Special elements
    {"br", [](ComputedStyle& s) {
        s.setDisplay("inline");
        s.height = CSSValue(0.0f, CSSValue::Unit::PIXEL);
    }},
    {"hr", [](ComputedStyle& s) {
        s.setDisplay("block");
        s.height = CSSValue(1.0f, CSSValue::Unit::PIXEL);
        s.margin_top = CSSValue(8.0f, CSSValue::Unit::PIXEL);
        s.margin_bottom = CSSValue(8.0f, CSSValue::Unit::PIXEL);
        s.border_width = 0.0f;
        s.background_color = "#cccccc";
    }},
    {"pre", [](ComputedStyle& s) {
        s.setDisplay("block");
        s.font_family = "Menlo, Consolas, monospace";
        s.markExplicitlySet("font-family");
    }},

    // Table elements
    {"table", [](ComputedStyle& s) { s.setDisplay("table"); }},
    {"caption", [](ComputedStyle& s) { s.setDisplay("table-caption"); }},
    {"tr", [](ComputedStyle& s) { s.setDisplay("table-row"); }},
    {"td", [](ComputedStyle& s) { s.setDisplay("table-cell"); }},
    {"th", [](ComputedStyle& s) { s.setDisplay("table-cell"); }},
    {"thead", [](ComputedStyle& s) { s.setDisplay("table-row-group"); }},
    {"tbody", [](ComputedStyle& s) { s.setDisplay("table-row-group"); }},
    {"tfoot", [](ComputedStyle& s) { s.setDisplay("table-row-group"); }},
};

void applyDefaultStyleForElement(const DOMNodePtr& node) {
    auto& style = node->getComputedStyle();
    const std::string& tag = node->getTagName();
    auto it = kTagDefaultHandlers.find(tag);
    if (it != kTagDefaultHandlers.end()) {
        it->second(style);
        return;
    }
    style.setDisplay("block");
}

} // anonymous namespace


void Stylesheet::addRule(const std::string& selector, std::vector<CSSPropertyDecl> declarations,
                         int specificity, int order) {
    CSSRule rule;
    rule.selector = selector;
    rule.compiled_selector = SelectorMatcher::compileSelectorShared(selector);
    rule.declarations = std::move(declarations);
    rule.specificity = specificity;
    rule.source_order = order;
    rules_.push_back(std::move(rule));
}

bool Stylesheet::insertRuleAt(size_t index, const CSSRule& rule) {
    if (index > rules_.size()) return false;
    rules_.insert(rules_.begin() + static_cast<std::ptrdiff_t>(index), rule);
    return true;
}

bool Stylesheet::deleteRuleAt(size_t index) {
    if (index >= rules_.size()) return false;
    rules_.erase(rules_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

void Stylesheet::addKeyframes(const KeyframesRule& keyframes) {
    keyframes_[keyframes.name] = keyframes;
}

const KeyframesRule* Stylesheet::getKeyframes(const std::string& name) const {
    auto it = keyframes_.find(name);
    return it != keyframes_.end() ? &it->second : nullptr;
}

void Stylesheet::addFontFace(const FontFaceRule& font_face) {
    font_faces_.push_back(font_face);
}

void Stylesheet::addMediaRule(const MediaRule& media) {
    media_rules_.push_back(media);
}

StyleEngine::StyleEngine() {
    // Minimal UA stylesheet so that common defaults match browsers closer.
    // NOTE: This is not full UA behavior; it's a pragmatic baseline for common controls.
    // Author CSS will override these due to later source order.
    static const char* kUserAgentCSS = R"CSS(
html, body {
  background-color: #ffffff;
}

body {
  margin: 8px;
}

/* Basic block spacing to better match browser defaults. */
h1 {
  margin: 0.67em 0;
}

h2 {
  margin: 0.83em 0;
}

h3 {
  margin: 1em 0;
}

h4 {
  margin: 1.33em 0;
}

h5 {
  margin: 1.67em 0;
}

h6 {
  margin: 2.33em 0;
}

p {
  margin: 1em 0;
}

ol, ul {
  margin: 1em 0;
  padding-left: 40px;
}

li {
  display: list-item;
}

/* Controls default to inline-block in browsers; our ComputedStyle defaults to block. */
button, input, select, textarea {
  display: inline-block;
  box-sizing: border-box;
  color: #202124;
}

/* Approximate Chromium default form control styling (headless baseline). */
button {
  padding: 1px 6px;
  background-color: #f1f3f4;
  white-space: nowrap;

  border-width: 1px;
  border-style: solid;
  border-color: #dadce0;
  border-radius: 2px;
  cursor: pointer;
}

input, select, textarea {
  padding: 1px 4px;
  background-color: #ffffff;
  border-width: 1px;
  border-style: solid;
  border-color: #dadce0;
  border-radius: 2px;
  min-height: 24px;
}

/* Default focus style for inputs (matches Chromium default outline) */
input:focus, select:focus, textarea:focus {
  outline: 2px solid #1a73e8;
  outline-offset: 1px;
}

/* Default width for text inputs (matches browser defaults) */
input[type="text"], input[type="password"], input[type="email"], input[type="search"], input[type="url"] {
  width: 150px;
}

/* Override author "input { width:100% }" for checkbox/radio-like controls. */
input[type="checkbox"], input[type="radio"] {
  display: inline-block;
  width: 13px;
  height: 13px;
  padding: 0;
  margin-top: 0;
  margin-right: 4px;
  margin-bottom: 0;
  margin-left: 0;
  background-color: #ffffff;
  border-width: 1px;
  border-style: solid;
  border-color: #5f6368;
  box-sizing: border-box;
}

input[type="checkbox"] {
  border-radius: 2px;
}

input[type="radio"] {
  border-radius: 50%;
}

/* Table defaults (match common browser UA behavior). */
caption {
  display: table-caption;
  text-align: center;
}

/* [hidden] attribute support - must use !important to override author styles */
[hidden] {
  display: none !important;
}

/* Disabled elements - visual feedback and pointer-events */
button[disabled], input[disabled], select[disabled], textarea[disabled] {
  opacity: 0.5;
  cursor: not-allowed;
  pointer-events: none;
}
)CSS";

    addStylesheet(std::string(kUserAgentCSS));
}

void StyleEngine::applyDefaultStyleForNode(DOMNodePtr node) {
    if (!node) return;

    node->getComputedStyle() = ComputedStyle{};

    if (node->getType() != DOMNode::NodeType::ELEMENT) {
        return;
    }

    applyDefaultStyleForElement(node);
}

void StyleEngine::applyDefaultStylesRecursive(DOMNodePtr node) {
    if (!node) return;

    applyDefaultStyleForNode(node);

    for (const auto& child : node->getChildren()) {
        applyDefaultStylesRecursive(child);
    }
}

void StyleEngine::addStylesheet(const std::string& css) {
    Stylesheet sheet;

    // Parse unlayered rules (parse() skips @layer / @media blocks)
    auto rules = parseCSS(css);
    for (const auto& rule : rules) {
        // Rules from parse() have empty layer_name = unlayered (highest priority)
        sheet.getRulesMutable().push_back(rule);
    }

    // Parse @layer rules and integrate them with proper layer names
    auto layer_rules = parser_.parseLayerRules(css);
    if (!layer_rules.empty()) {
        // Assign unique names to anonymous layers
        for (auto& layer : layer_rules) {
            if (layer.name.empty() && !layer.is_predeclared) {
                layer.name = "__anon_" + std::to_string(anon_layer_counter_++);
            }
        }

        // Build predeclared order map from this CSS's predeclarations.
        // @layer base, theme; means base=0 (lower priority), theme=1 (higher priority).
        std::unordered_map<std::string, int> predeclared_order;
        for (const auto& layer : layer_rules) {
            if (layer.is_predeclared && !layer.name.empty()) {
                predeclared_order[layer.name] = layer.declaration_order;
            }
        }

        // Merge layer ordering into layer_context_ (append, not replace).
        // If a layer was predeclared, use its predeclared order (not the definition counter order),
        // so @layer base, theme; followed by @layer theme {...} @layer base {...} keeps base < theme.
        for (const auto& layer : layer_rules) {
            if (!layer.name.empty() && !layer.is_predeclared) {
                int order = layer.declaration_order;
                auto pred_it = predeclared_order.find(layer.name);
                if (pred_it != predeclared_order.end()) {
                    order = pred_it->second;
                }
                // Only insert if not already in map (first declaration wins per CSS spec)
                if (layer_context_.layer_order_map.find(layer.name) == layer_context_.layer_order_map.end()) {
                    layer_context_.layer_order_map[layer.name] = order;
                    layer_context_.layers.push_back(layer);
                }
            }
        }

        // Add rules from each layer with layer_name set
        for (const auto& layer : layer_rules) {
            if (!layer.is_predeclared) {
                for (auto rule : layer.rules) {
                    rule.layer_name = layer.name;
                    sheet.getRulesMutable().push_back(rule);
                }
            }
        }
    }

    // Parse and add keyframes
    auto keyframes = parser_.parseKeyframes(css);
    for (const auto& kf : keyframes) {
        sheet.addKeyframes(kf);
    }

    // Parse and add font-faces
    auto font_faces = parser_.parseFontFaceRules(css);
    for (const auto& ff : font_faces) {
        sheet.addFontFace(ff);
    }

    // Parse and add @media rules (evaluated dynamically against viewport in rebuildRuleIndex)
    auto media_rules = parser_.parseMediaRules(css);
    for (const auto& mr : media_rules) {
        sheet.addMediaRule(mr);
    }

    stylesheets_.push_back(std::move(sheet));
    index_dirty_ = true;
}

void StyleEngine::addStylesheet(const Stylesheet& sheet) {
    stylesheets_.push_back(sheet);
    index_dirty_ = true;
}

Stylesheet* StyleEngine::stylesheetAt(size_t index) {
    if (index >= stylesheets_.size()) return nullptr;
    return &stylesheets_[index];
}

const Stylesheet* StyleEngine::stylesheetAt(size_t index) const {
    if (index >= stylesheets_.size()) return nullptr;
    return &stylesheets_[index];
}

std::vector<CSSRule> StyleEngine::parseCSS(const std::string& css) {
    return parser_.parse(css);
}

void StyleEngine::applyInlineStyleProperty(const std::string& property,
                                           const std::string& value,
                                           ComputedStyle& style) {
    CSSParser::applyProperty(property, value, style);
}

void StyleEngine::computeStyles(DOMNodePtr node) {
    DONG_PROFILE_FUNCTION();

    if (!node) return;

    recomputeNodeStyleFull(node);

    // Recursively compute styles for children
    for (const auto& child : node->getChildren()) {
        computeStyles(child);
    }
}

void StyleEngine::recomputeNodeStyle(DOMNodePtr node) {
    if (!node) return;
    recomputeNodeStyleFull(node);
}

void StyleEngine::applyMatchingRules(DOMNodePtr node) {
    applyMatchingRulesIndexed(node);
}

bool StyleEngine::matches(const std::string& selector, DOMNodePtr node) {
    return matcher_.matches(selector, node);
}

const KeyframesRule* StyleEngine::getKeyframes(const std::string& name) const {
    for (const auto& sheet : stylesheets_) {
        if (auto kf = sheet.getKeyframes(name)) {
            return kf;
        }
    }
    return nullptr;
}

void StyleEngine::setViewportSize(float width, float height) {
    if (viewport_width_ != width || viewport_height_ != height) {
        viewport_width_ = width;
        viewport_height_ = height;
        index_dirty_ = true;
    }
}

bool StyleEngine::evaluateMediaQuery(const std::string& query) const {
    auto trimStr = [](const std::string& s) -> std::string {
        size_t first = s.find_first_not_of(" \t\n\r");
        if (first == std::string::npos) return {};
        size_t last = s.find_last_not_of(" \t\n\r");
        return s.substr(first, last - first + 1);
    };

    auto parseLengthPx = [&](const std::string& raw) -> float {
        std::string s = trimStr(raw);
        if (s.empty()) return 0.0f;
        float val = CSSParser::parseFloat(s);
        if (s.find("rem") != std::string::npos || s.find("em") != std::string::npos) {
            return val * 16.0f;
        }
        return val;
    };

    auto parseRatio = [&](const std::string& raw) -> float {
        size_t slash = raw.find('/');
        if (slash != std::string::npos) {
            float num = CSSParser::parseFloat(raw.substr(0, slash));
            float den = CSSParser::parseFloat(raw.substr(slash + 1));
            return (den > 0.0f) ? (num / den) : 0.0f;
        }
        return CSSParser::parseFloat(raw);
    };

    auto evalFeature = [&](const std::string& expr_raw) -> bool {
        std::string expr = trimStr(expr_raw);
        if (expr.empty()) return true;

        // Colon syntax: (min-width: 600px), (orientation: landscape), etc.
        size_t colon = expr.find(':');
        if (colon != std::string::npos) {
            std::string feat = trimStr(expr.substr(0, colon));
            std::string val = trimStr(expr.substr(colon + 1));

            if (feat == "min-width") return viewport_width_ >= parseLengthPx(val);
            if (feat == "max-width") return viewport_width_ <= parseLengthPx(val);
            if (feat == "width") return std::abs(viewport_width_ - parseLengthPx(val)) < 0.5f;
            if (feat == "min-height") return viewport_height_ >= parseLengthPx(val);
            if (feat == "max-height") return viewport_height_ <= parseLengthPx(val);
            if (feat == "height") return std::abs(viewport_height_ - parseLengthPx(val)) < 0.5f;
            if (feat == "orientation") {
                if (val == "portrait") return viewport_height_ >= viewport_width_;
                if (val == "landscape") return viewport_width_ > viewport_height_;
                return false;
            }
            if (feat == "min-aspect-ratio") {
                float cur = (viewport_height_ > 0.0f) ? (viewport_width_ / viewport_height_) : 0.0f;
                return cur >= parseRatio(val);
            }
            if (feat == "max-aspect-ratio") {
                float cur = (viewport_height_ > 0.0f) ? (viewport_width_ / viewport_height_) : 0.0f;
                return cur <= parseRatio(val);
            }
            if (feat == "aspect-ratio") {
                float cur = (viewport_height_ > 0.0f) ? (viewport_width_ / viewport_height_) : 0.0f;
                return std::abs(cur - parseRatio(val)) < 0.01f;
            }
            if (feat == "prefers-color-scheme") {
                return val == "light";
            }
            if (feat == "prefers-reduced-motion") {
                return val == "no-preference";
            }
            return false;
        }

        // Media Queries Level 4 range syntax: e.g. (width >= 600px) or (600px <= width <= 1000px)
        auto evalComparison = [](float lhs, const std::string& op, float rhs) -> bool {
            if (op == "<=") return lhs <= rhs;
            if (op == ">=") return lhs >= rhs;
            if (op == "<")  return lhs < rhs;
            if (op == ">")  return lhs > rhs;
            if (op == "=")  return std::abs(lhs - rhs) < 0.5f;
            return false;
        };

        auto resolveOperand = [&](const std::string& tok, bool& ok) -> float {
            std::string t = trimStr(tok);
            ok = true;
            if (t == "width") return viewport_width_;
            if (t == "height") return viewport_height_;
            if (!t.empty() && (std::isdigit(static_cast<unsigned char>(t[0])) || t[0] == '.' || t[0] == '-')) {
                return parseLengthPx(t);
            }
            ok = false;
            return 0.0f;
        };

        std::vector<std::string> toks;
        std::vector<std::string> ops;
        size_t i = 0;
        size_t seg_start = 0;
        while (i < expr.size()) {
            if (expr[i] == '<' || expr[i] == '>' || expr[i] == '=') {
                toks.push_back(trimStr(expr.substr(seg_start, i - seg_start)));
                if (i + 1 < expr.size() && expr[i + 1] == '=' && (expr[i] == '<' || expr[i] == '>')) {
                    ops.push_back(expr.substr(i, 2));
                    i += 2;
                } else {
                    ops.push_back(expr.substr(i, 1));
                    i += 1;
                }
                seg_start = i;
            } else {
                ++i;
            }
        }
        toks.push_back(trimStr(expr.substr(seg_start)));

        if (!ops.empty() && toks.size() == ops.size() + 1) {
            for (size_t k = 0; k < ops.size(); ++k) {
                bool ok_l = false, ok_r = false;
                float lv = resolveOperand(toks[k], ok_l);
                float rv = resolveOperand(toks[k + 1], ok_r);
                if (!ok_l || !ok_r || !evalComparison(lv, ops[k], rv)) {
                    return false;
                }
            }
            return true;
        }

        // Boolean media feature (e.g. (color), (hover))
        if (expr == "color" || expr == "hover") return true;
        return false;
    };

    auto evalSingleQuery = [&](std::string single) -> bool {
        single = trimStr(single);
        if (single.empty()) return true;

        bool negated = false;
        if (single.rfind("not ", 0) == 0 || single.rfind("not(", 0) == 0) {
            negated = true;
            single = trimStr(single.substr(3));
        } else if (single.rfind("only ", 0) == 0) {
            single = trimStr(single.substr(4));
        }

        // Evaluate media type and all "and" features (never short-circuit on "screen"/"all")
        bool matched = true;
        size_t pos = 0;
        while (pos < single.size() && matched) {
            while (pos < single.size() && std::isspace(static_cast<unsigned char>(single[pos]))) ++pos;
            if (pos >= single.size()) break;

            if (single[pos] == '(') {
                int depth = 1;
                size_t start = pos + 1;
                ++pos;
                while (pos < single.size() && depth > 0) {
                    if (single[pos] == '(') ++depth;
                    else if (single[pos] == ')') --depth;
                    ++pos;
                }
                size_t end = (depth == 0 && pos > start) ? (pos - 1) : pos;
                std::string inner = single.substr(start, end - start);
                if (!evalFeature(inner)) {
                    matched = false;
                }
            } else {
                size_t tok_start = pos;
                while (pos < single.size() &&
                       !std::isspace(static_cast<unsigned char>(single[pos])) &&
                       single[pos] != '(') {
                    ++pos;
                }
                std::string tok = single.substr(tok_start, pos - tok_start);
                if (tok == "and") {
                    continue;
                } else if (tok == "screen" || tok == "all") {
                    continue;
                } else if (tok == "print" || tok == "speech") {
                    matched = false;
                } else {
                    matched = false;
                }
            }
        }

        return negated ? !matched : matched;
    };

    std::string q = query;
    std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    q = trimStr(q);
    if (q.empty()) return true;

    // Comma-separated media query list: OR semantics (true if any query matches).
    size_t pos = 0;
    int paren_depth = 0;
    size_t seg_start = 0;
    for (; pos < q.size(); ++pos) {
        if (q[pos] == '(') ++paren_depth;
        else if (q[pos] == ')' && paren_depth > 0) --paren_depth;
        else if (q[pos] == ',' && paren_depth == 0) {
            if (evalSingleQuery(q.substr(seg_start, pos - seg_start))) {
                return true;
            }
            seg_start = pos + 1;
        }
    }
    return evalSingleQuery(q.substr(seg_start));
}

LayoutMode StyleEngine::deriveLayoutMode(const ComputedStyle& style) {
    return deriveLayoutModeFromDisplay(style.display);
}

bool StyleEngine::matchesSelector(const std::string& selector, DOMNodePtr node) {
    return matcher_.matches(selector, node);
}

int StyleEngine::calculateSpecificity(const std::string& selector) {
    return CSSParser::calculateSpecificity(selector);
}

} // namespace dong::dom
