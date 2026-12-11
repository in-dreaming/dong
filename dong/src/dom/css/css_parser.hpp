#pragma once

#include "computed_style.hpp"
#include "selector_matcher.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace dong::dom {

// Compact typed CSS property declaration (replaces embedding a 4.8KB ComputedStyle inside CSSRule).
struct CSSPropertyDecl {
    static constexpr uint8_t kFlagImportant = 1u << 0;
    static constexpr uint8_t kFlagHasVar    = 1u << 1;

    CSSPropertyId id = CSSPropertyId::Invalid;
    uint8_t flags = 0;
    std::string value;       // Trimmed value (without "!important")
    std::string custom_name; // Non-empty only when id == CSSPropertyId::Custom ("--foo")

    bool isImportant() const { return (flags & kFlagImportant) != 0; }
    bool hasVar() const { return (flags & kFlagHasVar) != 0; }
    bool isCustom() const { return id == CSSPropertyId::Custom; }
};

// Compact CSS rule representation with precompiled Selector AST and declaration list (~104 bytes).
struct CSSRule {
    std::string selector;
    std::shared_ptr<const CompiledSelector> compiled_selector;
    std::vector<CSSPropertyDecl> declarations;
    int specificity = 0;
    int source_order = 0;
    std::string layer_name; // Empty string = unlayered (highest layer priority)
};

// @keyframes rule
struct KeyframesRule {
    std::string name;
    std::vector<CSSKeyframe> keyframes;
};

// @media rule
struct MediaRule {
    std::string query;
    std::vector<CSSRule> rules;
};

// @font-face rule
struct FontFaceRule {
    std::string family;
    std::string src;
    std::string style = "normal";
    std::string weight = "normal";
};

// @layer rule
struct LayerRule {
    std::string name;        // Empty string = anonymous layer
    std::vector<CSSRule> rules;
    int declaration_order = 0;
    bool is_predeclared = false;

    LayerRule() = default;
    LayerRule(const std::string& name_, int order_, bool predeclared = false)
        : name(name_), declaration_order(order_), is_predeclared(predeclared) {}
};

// CSS Parser - parses CSS text into compact rules with precompiled Selector ASTs
class CSSParser {
public:
    CSSParser() = default;

    // Parse CSS text and return compact rules
    std::vector<CSSRule> parse(const std::string& css);

    // Parse declaration block string (used by CSSParser::parse, inline styles, and StyleEngine)
    static std::vector<CSSPropertyDecl> parseDeclarationList(const std::string& declarations_css);

    // Parse @keyframes
    std::vector<KeyframesRule> parseKeyframes(const std::string& css);

    // Parse @media rules
    std::vector<MediaRule> parseMediaRules(const std::string& css);

    // Parse @font-face rules
    std::vector<FontFaceRule> parseFontFaceRules(const std::string& css);

    // Parse @layer rules
    std::vector<LayerRule> parseLayerRules(const std::string& css);

    // Parse inline style string directly onto ComputedStyle
    static void parseInlineStyle(const std::string& style_str, ComputedStyle& style);

    // Apply a single property-value pair to style (typed ID fast path + string boundary overload)
    static void applyProperty(CSSPropertyId id, const std::string& value, ComputedStyle& style);
    static void applyProperty(const std::string& property, const std::string& value,
                              ComputedStyle& style);

    // Parse CSS value with unit (supports calc(), min(), max(), clamp(), env())
    static CSSValue parseValue(const std::string& value);

    // Parse calc() expression
    static std::shared_ptr<CSSCalcExpression> parseCalc(const std::string& expr);

    // Parse min()/max()/clamp() expressions
    static std::shared_ptr<CSSCalcExpression> parseMinMaxClamp(const std::string& func, const std::string& args);

    // Parse color value
    static std::string parseColor(const std::string& value);

    // Parse gradient
    static CSSGradient parseGradient(const std::string& value);

    // Parse filter
    static std::vector<CSSFilter> parseFilter(const std::string& value);

    // Parse transition
    static std::vector<CSSTransition> parseTransition(const std::string& value);

    // Parse animation
    static CSSAnimation parseAnimation(const std::string& value);

    // Calculate specificity of a selector (Selectors Level 4)
    static int calculateSpecificity(const std::string& selector);

    // Parse helpers (public for dispatch table access)
    static float parseFloat(const std::string& s);
    static void parseBoxShadow(const std::string& value, ComputedStyle& style);
    static void parseTextShadow(const std::string& value, ComputedStyle& style);
    static void parseTransform(const std::string& value, ComputedStyle& style);
    static std::string parseBackgroundPosition(const std::string& value);

private:
    int rule_order_counter_ = 0;
    std::unordered_map<std::string, KeyframesRule> keyframes_map_;

    // Helper methods
    std::string removeComments(const std::string& css);
    std::string trimWhitespace(const std::string& str);
    std::vector<std::string> splitDeclarations(const std::string& css);

    // Parse individual shorthand types
    static void parseMarginShorthand(const std::string& value, ComputedStyle& style);
    static void parsePaddingShorthand(const std::string& value, ComputedStyle& style);
    static void parseBorderShorthand(const std::string& value, ComputedStyle& style);
    static void parseBorderRadiusShorthand(const std::string& value, ComputedStyle& style);
    static void parseFlexShorthand(const std::string& value, ComputedStyle& style);
    static void parseBackgroundShorthand(const std::string& value, ComputedStyle& style);
    static void parseFontShorthand(const std::string& value, ComputedStyle& style);

    // calc() parsing helpers
    static std::shared_ptr<CSSCalcExpression> parseCalcExpression(const std::string& expr, size_t& pos);
    static std::shared_ptr<CSSCalcExpression> parseCalcTerm(const std::string& expr, size_t& pos);
    static std::shared_ptr<CSSCalcExpression> parseCalcFactor(const std::string& expr, size_t& pos);
};

} // namespace dong::dom
