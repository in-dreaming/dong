#include "css_parser.hpp"
#include "../../core/profiler.h"
#include "../../core/string_utils.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <sstream>
#include <string_view>

namespace dong::dom {

namespace {

std::string trimAsciiLocal(std::string_view sv) {
    size_t first = 0;
    while (first < sv.size() && std::isspace(static_cast<unsigned char>(sv[first]))) ++first;
    size_t last = sv.size();
    while (last > first && std::isspace(static_cast<unsigned char>(sv[last - 1]))) --last;
    return std::string(sv.substr(first, last - first));
}

std::vector<std::string> splitDeclsTopLevel(std::string_view css) {
    std::vector<std::string> result;
    std::string current;
    int paren_depth = 0;
    char quote = '\0';

    for (size_t i = 0; i < css.size(); ++i) {
        char c = css[i];
        if (quote != '\0') {
            current += c;
            if (c == '\\' && i + 1 < css.size()) {
                current += css[++i];
                continue;
            }
            if (c == quote) quote = '\0';
            continue;
        }
        if (c == '\'' || c == '"') {
            quote = c;
            current += c;
        } else if (c == '(') {
            ++paren_depth;
            current += c;
        } else if (c == ')') {
            if (paren_depth > 0) --paren_depth;
            current += c;
        } else if (c == ';' && paren_depth == 0) {
            std::string trimmed = trimAsciiLocal(current);
            if (!trimmed.empty()) result.push_back(std::move(trimmed));
            current.clear();
        } else {
            current += c;
        }
    }

    std::string trimmed = trimAsciiLocal(current);
    if (!trimmed.empty()) result.push_back(std::move(trimmed));
    return result;
}

std::vector<std::string> splitSelectorListTopLevel(const std::string& selector) {
    std::vector<std::string> result;
    std::string current;
    int paren_depth = 0;
    int bracket_depth = 0;
    char quote = '\0';

    auto pushTrimmed = [&](std::string& s) {
        std::string trimmed = trimAsciiLocal(s);
        if (!trimmed.empty()) result.push_back(std::move(trimmed));
        s.clear();
    };

    for (size_t i = 0; i < selector.size(); ++i) {
        char c = selector[i];
        if (quote != '\0') {
            current += c;
            if (c == '\\' && i + 1 < selector.size()) {
                current += selector[++i];
                continue;
            }
            if (c == quote) quote = '\0';
            continue;
        }
        if (c == '\'' || c == '"') {
            quote = c;
            current += c;
        } else if (c == '(') {
            ++paren_depth;
            current += c;
        } else if (c == ')') {
            if (paren_depth > 0) --paren_depth;
            current += c;
        } else if (c == '[') {
            ++bracket_depth;
            current += c;
        } else if (c == ']') {
            if (bracket_depth > 0) --bracket_depth;
            current += c;
        } else if (c == ',' && paren_depth == 0 && bracket_depth == 0) {
            pushTrimmed(current);
        } else {
            current += c;
        }
    }
    pushTrimmed(current);
    return result;
}

} // anonymous namespace

std::string CSSParser::removeComments(const std::string& css) {
    std::string result;
    result.reserve(css.length());
    size_t i = 0;
    while (i < css.length()) {
        if (i + 1 < css.length() && css[i] == '/' && css[i + 1] == '*') {
            size_t end = css.find("*/", i + 2);
            if (end != std::string::npos) {
                i = end + 2;
            } else {
                break;
            }
        } else {
            result += css[i];
            ++i;
        }
    }
    return result;
}

std::string CSSParser::trimWhitespace(const std::string& str) {
    return trimAsciiLocal(str);
}

std::vector<std::string> CSSParser::splitDeclarations(const std::string& css) {
    return splitDeclsTopLevel(css);
}

int CSSParser::calculateSpecificity(const std::string& selector) {
    return SelectorMatcher::compileSelector(selector).specificity;
}

std::vector<CSSPropertyDecl> CSSParser::parseDeclarationList(const std::string& declarations_css) {
    std::vector<CSSPropertyDecl> out;
    auto decls = splitDeclsTopLevel(declarations_css);
    out.reserve(decls.size());

    for (const auto& decl : decls) {
        size_t colon = decl.find(':');
        if (colon == std::string::npos) continue;

        std::string prop = trimAsciiLocal(std::string_view(decl).substr(0, colon));
        std::string value = trimAsciiLocal(std::string_view(decl).substr(colon + 1));
        if (prop.empty()) continue;

        // Check for !important (case-insensitive)
        uint8_t flags = 0;
        {
            std::string lower_val = value;
            std::transform(lower_val.begin(), lower_val.end(), lower_val.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            size_t important_pos = lower_val.find("!important");
            if (important_pos != std::string::npos) {
                flags |= CSSPropertyDecl::kFlagImportant;
                value = trimAsciiLocal(std::string_view(value).substr(0, important_pos));
            }
        }

        const CSSPropertyId id = cssPropertyIdFromName(prop);
        if (id == CSSPropertyId::Invalid) {
            continue; // Unknown standard property ignored per CSS spec
        }

        if (value.find("var(") != std::string::npos) {
            flags |= CSSPropertyDecl::kFlagHasVar;
        }

        CSSPropertyDecl item;
        item.id = id;
        item.flags = flags;
        item.value = std::move(value);
        if (id == CSSPropertyId::Custom) {
            // Preserve original case for custom property names (--*)
            item.custom_name = std::move(prop);
        }
        out.push_back(std::move(item));
    }

    return out;
}

std::vector<CSSRule> CSSParser::parse(const std::string& css) {
    DONG_PROFILE_SCOPE_CAT("CSSParser::parse", "parse");
    std::vector<CSSRule> result;
    std::string css_clean = removeComments(css);

    size_t pos = 0;
    while (pos < css_clean.length()) {
        // Skip leading whitespace
        while (pos < css_clean.length() && std::isspace(static_cast<unsigned char>(css_clean[pos]))) {
            ++pos;
        }
        if (pos >= css_clean.length()) break;

        // Skip @-rules (handled by parseLayerRules / parseMediaRules / parseKeyframes / parseFontFaceRules)
        if (css_clean[pos] == '@') {
            size_t brace = css_clean.find('{', pos);
            size_t semicolon = css_clean.find(';', pos);
            if (semicolon != std::string::npos && (brace == std::string::npos || semicolon < brace)) {
                pos = semicolon + 1;
            } else if (brace != std::string::npos) {
                int depth = 1;
                size_t end = brace + 1;
                while (end < css_clean.length() && depth > 0) {
                    if (css_clean[end] == '{') ++depth;
                    else if (css_clean[end] == '}') --depth;
                    ++end;
                }
                pos = end;
            } else {
                break;
            }
            continue;
        }

        // Find opening brace
        size_t brace_open = css_clean.find('{', pos);
        if (brace_open == std::string::npos) break;

        // Find closing brace (respecting quotes)
        size_t brace_close = std::string::npos;
        {
            char quote = '\0';
            for (size_t i = brace_open + 1; i < css_clean.length(); ++i) {
                char c = css_clean[i];
                if (quote != '\0') {
                    if (c == '\\' && i + 1 < css_clean.length()) { ++i; continue; }
                    if (c == quote) quote = '\0';
                } else {
                    if (c == '\'' || c == '"') quote = c;
                    else if (c == '}') { brace_close = i; break; }
                }
            }
        }
        if (brace_close == std::string::npos) break;

        std::string selector = trimAsciiLocal(std::string_view(css_clean).substr(pos, brace_open - pos));
        std::string declarations_str = css_clean.substr(brace_open + 1, brace_close - brace_open - 1);

        // Split selector list by top-level commas (respecting (...), [...], quotes)
        std::vector<std::string> selectors = splitSelectorListTopLevel(selector);

        // Parse compact declaration list ONCE (no 4.8KB ComputedStyle per rule!)
        std::vector<CSSPropertyDecl> decls = parseDeclarationList(declarations_str);

        for (const auto& sel : selectors) {
            auto compiled = SelectorMatcher::compileSelectorShared(sel);
            CSSRule rule;
            rule.selector = sel;
            rule.specificity = compiled ? compiled->specificity : 0;
            rule.compiled_selector = std::move(compiled);
            rule.declarations = decls;
            rule.source_order = rule_order_counter_++;
            result.push_back(std::move(rule));
        }

        pos = brace_close + 1;
    }

    return result;
}

void CSSParser::parseInlineStyle(const std::string& style_str, ComputedStyle& style) {
    auto decls = parseDeclarationList(style_str);

    // First pass: custom properties (--*) so var() in the same inline style resolves immediately
    for (const auto& d : decls) {
        if (!d.isCustom()) continue;
        std::string resolved = d.value;
        if (d.hasVar()) {
            const CSSVariables* vars = style.getVariablesIfAny();
            resolved = vars ? vars->resolveVarReferences(resolved)
                            : CSSVariables().resolveVarReferences(resolved);
        }
        style.getVariables().set(d.custom_name, resolved);
        if (d.isImportant()) {
            style.markImportant(d.custom_name);
        }
    }

    // Second pass: standard properties
    for (const auto& d : decls) {
        if (d.isCustom()) continue;
        std::string val = d.value;
        if (d.hasVar()) {
            const CSSVariables* vars = style.getVariablesIfAny();
            val = vars ? vars->resolveVarReferences(val)
                       : CSSVariables().resolveVarReferences(val);
            if (val.empty()) continue;
        }
        applyProperty(d.id, val, style);
        style.markExplicitlySet(d.id);
        if (d.isImportant()) {
            style.markImportant(d.id);
        }
    }
}

} // namespace dong::dom
