#include "css_parser.hpp"
#include "../../core/profiler.h"
#include "../../core/string_utils.h"
#include <algorithm>
#include <sstream>
#include <cctype>
#include <cmath>
#include <functional>
#include <string_view>

namespace dong::dom {

// ============================================================================
// CSS Property Dispatch Table - O(1) lookup instead of O(n) if-else chain
// ============================================================================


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
    size_t first = str.find_first_not_of(" \t\n\r");
    if (first == std::string::npos) return "";
    size_t last = str.find_last_not_of(" \t\n\r");
    return str.substr(first, last - first + 1);
}

std::vector<std::string> CSSParser::splitDeclarations(const std::string& css) {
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
            if (c == quote) {
                quote = '\0';
            }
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
            std::string trimmed = trimWhitespace(current);
            if (!trimmed.empty()) {
                result.push_back(trimmed);
            }
            current.clear();
        } else {
            current += c;
        }
    }

    std::string trimmed = trimWhitespace(current);
    if (!trimmed.empty()) {
        result.push_back(trimmed);
    }

    return result;
}

namespace {

std::vector<std::string> splitSelectorListTopLevel(const std::string& selector) {
    std::vector<std::string> result;
    std::string current;
    int paren_depth = 0;
    int bracket_depth = 0;
    char quote = '\0';

    auto pushTrimmed = [&](std::string& s) {
        size_t first = s.find_first_not_of(" \t\n\r");
        if (first != std::string::npos) {
            size_t last = s.find_last_not_of(" \t\n\r");
            result.push_back(s.substr(first, last - first + 1));
        }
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

bool isSelectorIdentChar(unsigned char c) {
    return std::isalnum(c) || c == '-' || c == '_';
}

struct SpecificityTuple {
    int a = 0; // IDs
    int b = 0; // classes, attributes, pseudo-classes
    int c = 0; // elements, pseudo-elements

    int score() const { return (a * 10000) + (b * 100) + c; }
};

SpecificityTuple computeSpecificityTuple(const std::string& selector);

SpecificityTuple maxSpecificityOfList(const std::string& list_str) {
    SpecificityTuple best;
    auto items = splitSelectorListTopLevel(list_str);
    for (const auto& item : items) {
        SpecificityTuple t = computeSpecificityTuple(item);
        if (t.score() > best.score()) {
            best = t;
        }
    }
    return best;
}

SpecificityTuple computeSpecificityTuple(const std::string& selector) {
    SpecificityTuple spec;
    const size_t n = selector.size();
    size_t i = 0;

    while (i < n) {
        unsigned char uc = static_cast<unsigned char>(selector[i]);
        char ch = selector[i];

        // Whitespace, combinators, universal selector
        if (std::isspace(uc) || ch == '>' || ch == '+' || ch == '~' || ch == '*' || ch == '|') {
            ++i;
            continue;
        }

        // ID selector: #ident -> (1, 0, 0)
        if (ch == '#') {
            ++i;
            if (i < n && (isSelectorIdentChar(static_cast<unsigned char>(selector[i])) || selector[i] == '\\')) {
                ++spec.a;
                while (i < n) {
                    if (selector[i] == '\\' && i + 1 < n) {
                        i += 2;
                    } else if (isSelectorIdentChar(static_cast<unsigned char>(selector[i]))) {
                        ++i;
                    } else {
                        break;
                    }
                }
            }
            continue;
        }

        // Class selector: .ident -> (0, 1, 0)
        if (ch == '.') {
            ++i;
            if (i < n && (isSelectorIdentChar(static_cast<unsigned char>(selector[i])) || selector[i] == '\\')) {
                ++spec.b;
                while (i < n) {
                    if (selector[i] == '\\' && i + 1 < n) {
                        i += 2;
                    } else if (isSelectorIdentChar(static_cast<unsigned char>(selector[i]))) {
                        ++i;
                    } else {
                        break;
                    }
                }
            }
            continue;
        }

        // Attribute selector: [...] -> (0, 1, 0); ignore all tokens inside brackets (respecting quotes)
        if (ch == '[') {
            ++spec.b;
            ++i;
            char quote = '\0';
            while (i < n) {
                char c2 = selector[i];
                if (quote != '\0') {
                    if (c2 == '\\' && i + 1 < n) {
                        i += 2;
                        continue;
                    }
                    if (c2 == quote) quote = '\0';
                    ++i;
                } else {
                    if (c2 == '\'' || c2 == '"') {
                        quote = c2;
                        ++i;
                    } else if (c2 == ']') {
                        ++i;
                        break;
                    } else {
                        ++i;
                    }
                }
            }
            continue;
        }

        // Pseudo-element (::name) or pseudo-class (:name / :name(...))
        if (ch == ':') {
            bool is_double_colon = (i + 1 < n && selector[i + 1] == ':');
            i += is_double_colon ? 2 : 1;

            size_t name_start = i;
            while (i < n && isSelectorIdentChar(static_cast<unsigned char>(selector[i]))) {
                ++i;
            }
            std::string name = selector.substr(name_start, i - name_start);
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });

            // Optional functional argument (...)
            bool has_parens = false;
            std::string arg;
            if (i < n && selector[i] == '(') {
                has_parens = true;
                size_t arg_start = i + 1;
                int depth = 1;
                char quote = '\0';
                ++i;
                while (i < n && depth > 0) {
                    char c2 = selector[i];
                    if (quote != '\0') {
                        if (c2 == '\\' && i + 1 < n) {
                            i += 2;
                            continue;
                        }
                        if (c2 == quote) quote = '\0';
                    } else {
                        if (c2 == '\'' || c2 == '"') quote = c2;
                        else if (c2 == '(') ++depth;
                        else if (c2 == ')') --depth;
                    }
                    ++i;
                }
                size_t arg_end = (depth == 0 && i > arg_start) ? (i - 1) : i;
                arg = selector.substr(arg_start, arg_end - arg_start);
            }

            // Pseudo-elements (::* or legacy single-colon before/after/first-line/first-letter) -> (0, 0, 1)
            if (is_double_colon || name == "before" || name == "after" ||
                name == "first-line" || name == "first-letter") {
                ++spec.c;
            } else if (name == "where") {
                // :where(...) always has zero specificity
            } else if (name == "not" || name == "is" || name == "matches" || name == "has") {
                // Functional pseudo-classes adopt the highest specificity of their argument list
                // without adding +100 for the pseudo-class itself.
                if (has_parens) {
                    SpecificityTuple inner = maxSpecificityOfList(arg);
                    spec.a += inner.a;
                    spec.b += inner.b;
                    spec.c += inner.c;
                }
            } else if ((name == "nth-child" || name == "nth-last-child") && has_parens) {
                ++spec.b;
                // Optional "of <selector-list>" clause contributes max specificity
                std::string lower_arg = arg;
                std::transform(lower_arg.begin(), lower_arg.end(), lower_arg.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                size_t of_pos = lower_arg.find(" of ");
                if (of_pos != std::string::npos) {
                    SpecificityTuple inner = maxSpecificityOfList(arg.substr(of_pos + 4));
                    spec.a += inner.a;
                    spec.b += inner.b;
                    spec.c += inner.c;
                }
            } else if (!name.empty()) {
                // Standard pseudo-class -> (0, 1, 0)
                ++spec.b;
            }
            continue;
        }

        // Element type selector -> (0, 0, 1)
        if (std::isalpha(uc) || ch == '_') {
            ++spec.c;
            while (i < n && isSelectorIdentChar(static_cast<unsigned char>(selector[i]))) {
                ++i;
            }
            continue;
        }

        ++i;
    }

    return spec;
}

} // anonymous namespace

int CSSParser::calculateSpecificity(const std::string& selector) {
    return computeSpecificityTuple(selector).score();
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

        // Handle @layer rules separately
        if (css_clean[pos] == '@' && css_clean.substr(pos, 6) == "@layer") {
            size_t brace = css_clean.find('{', pos);
            size_t semicolon = css_clean.find(';', pos);

            // Find the end of the @layer rule
            size_t end = pos;
            if (brace != std::string::npos && (semicolon == std::string::npos || brace < semicolon)) {
                // @layer with rules: @layer name { ... }
                int depth = 1;
                end = brace + 1;
                while (end < css_clean.length() && depth > 0) {
                    if (css_clean[end] == '{') ++depth;
                    else if (css_clean[end] == '}') --depth;
                    ++end;
                }
            } else if (semicolon != std::string::npos) {
                // @layer predeclaration: @layer name; or @layer name1, name2;
                end = semicolon + 1;
            } else {
                // Invalid syntax, skip to next character
                end = pos + 1;
            }
            pos = end;
            continue;
        }

        // Skip other @-rules (handled separately)
        if (css_clean[pos] == '@') {
            size_t brace = css_clean.find('{', pos);
            size_t semicolon = css_clean.find(';', pos);
            if (semicolon != std::string::npos && (brace == std::string::npos || semicolon < brace)) {
                // Statement @-rule like @charset / @import
                pos = semicolon + 1;
            } else if (brace != std::string::npos) {
                // Block @-rule like @media / @keyframes / @font-face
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
        
        std::string selector = css_clean.substr(pos, brace_open - pos);
        std::string declarations = css_clean.substr(brace_open + 1, brace_close - brace_open - 1);
        
        selector = trimWhitespace(selector);
        
        // Handle multiple selectors separated by top-level commas (respecting (...), [...], quotes)
        std::vector<std::string> selectors = splitSelectorListTopLevel(selector);
        
        // Parse declarations
        auto decls = splitDeclarations(declarations);
        ComputedStyle style;
        // Use empty/negative sentinels for "unspecified" so StyleEngine can cascade correctly.
        // Enum fields rely on isExplicitlySet() tracking instead of empty-string sentinels.
        style.background_color = "";
        style.color = "";
        style.border_color = "";
        style.border_width = -1.0f;

        for (const auto& decl : decls) {
            size_t colon = decl.find(':');
            if (colon != std::string::npos) {
                std::string prop = trimWhitespace(decl.substr(0, colon));
                std::string value = trimWhitespace(decl.substr(colon + 1));

                // Check for !important (case-insensitive)
                bool is_important = false;
                {
                    std::string lower_val = value;
                    std::transform(lower_val.begin(), lower_val.end(), lower_val.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    size_t important_pos = lower_val.find("!important");
                    if (important_pos != std::string::npos) {
                        is_important = true;
                        value = trimWhitespace(value.substr(0, important_pos));
                    }
                }

                // Preserve case for CSS custom properties (--*); lowercase standard property names.
                const bool is_custom_prop = (prop.size() >= 2 && prop[0] == '-' && prop[1] == '-');
                std::string prop_key = prop;
                if (!is_custom_prop) {
                    std::transform(prop_key.begin(), prop_key.end(), prop_key.begin(), [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });
                }

                if (!is_custom_prop && value.find("var(") != std::string::npos) {
                    // Defer var() expansion until element cascade when custom properties are inherited.
                    style.var_declarations.push_back({prop_key, value, is_important});
                } else {
                    applyProperty(prop_key, value, style);
                    style.markExplicitlySet(prop_key);
                }

                if (is_important) {
                    style.markImportant(prop_key);
                }
            }
        }
        
        // Create rules for each selector
        for (const auto& sel : selectors) {
            int specificity = calculateSpecificity(sel);
            CSSRule rule{sel, style, specificity, rule_order_counter_++};
            result.push_back(rule);
        }
        
        pos = brace_close + 1;
    }
    
    return result;
}

void CSSParser::parseInlineStyle(const std::string& style_str, ComputedStyle& style) {
    CSSParser tmp;
    auto decls = tmp.splitDeclarations(style_str);

    // First pass: collect custom properties (--*) so var() references in the same inline style resolve immediately.
    struct ParsedDecl {
        std::string prop;
        std::string val;
        bool is_important = false;
        bool is_custom = false;
    };
    std::vector<ParsedDecl> parsed;
    parsed.reserve(decls.size());

    for (const auto& declaration : decls) {
        size_t colon = declaration.find(':');
        if (colon == std::string::npos) continue;

        std::string property = tmp.trimWhitespace(declaration.substr(0, colon));
        std::string value = tmp.trimWhitespace(declaration.substr(colon + 1));
        if (property.empty()) continue;

        // Check for !important (case-insensitive)
        bool is_important = false;
        {
            std::string lower_val = value;
            std::transform(lower_val.begin(), lower_val.end(), lower_val.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            size_t important_pos = lower_val.find("!important");
            if (important_pos != std::string::npos) {
                is_important = true;
                value = tmp.trimWhitespace(value.substr(0, important_pos));
            }
        }

        const bool is_custom = (property.size() >= 2 && property[0] == '-' && property[1] == '-');
        if (!is_custom) {
            std::transform(property.begin(), property.end(), property.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
        }

        if (is_custom) {
            std::string resolved = style.css_variables
                ? style.css_variables->resolveVarReferences(value)
                : CSSVariables().resolveVarReferences(value);
            style.getVariables().set(property, resolved);
            style.markExplicitlySet(property);
            if (is_important) style.markImportant(property);
        }
        parsed.push_back({std::move(property), std::move(value), is_important, is_custom});
    }

    // Second pass: apply regular properties (resolving any var() against style.css_variables).
    for (const auto& d : parsed) {
        if (d.is_custom) continue;
        std::string val = d.val;
        if (val.find("var(") != std::string::npos) {
            val = style.css_variables
                ? style.css_variables->resolveVarReferences(val)
                : CSSVariables().resolveVarReferences(val);
            if (val.empty()) continue;
        }
        applyProperty(d.prop, val, style);
        style.markExplicitlySet(d.prop);
        if (d.is_important) {
            style.markImportant(d.prop);
        }
    }
}

} // namespace dong::dom
