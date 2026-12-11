#include "style_engine.hpp"
#include "style_engine_internal.hpp"
#include "../dom/dom_node.hpp"
#include "../dialog_element.hpp"

#include "../../core/log.h"
#include "../../core/profiler.h"
#include <algorithm>
#include <sstream>
#include <cctype>
#include <unordered_set>
#include <string_view>
#include <climits>

namespace dong::dom {

// ── Specificity / selector utility functions ──

int StyleEngine::countIdSelectors(const std::string& selector) {
    int count = 0;
    for (size_t i = 0; i < selector.length(); ++i) {
        if (selector[i] == '#') {
            if (i == 0 || !std::isdigit(selector[i - 1])) {
                ++count;
            }
        }
    }
    return count;
}

int StyleEngine::countClassSelectors(const std::string& selector) {
    int count = 0;
    for (size_t i = 0; i < selector.length(); ++i) {
        if (selector[i] == '.') {
            if (i == 0 || !std::isdigit(selector[i - 1])) {
                ++count;
            }
        }
    }
    return count;
}

int StyleEngine::countElementSelectors(const std::string& selector) {
    int count = 0;
    bool in_selector = false;

    for (size_t i = 0; i < selector.length(); ++i) {
        char c = selector[i];

        if (std::isalpha(c) && !in_selector) {
            if (i == 0 || selector[i - 1] == ' ' || selector[i - 1] == '>' ||
                selector[i - 1] == '+' || selector[i - 1] == '~') {
                ++count;
            }
            in_selector = true;
        } else if (!std::isalnum(c) && c != '-') {
            in_selector = false;
        }
    }

    return count;
}

std::string StyleEngine::trimWhitespace(const std::string& str) {
    size_t first = str.find_first_not_of(" \t\n\r");
    if (first == std::string::npos) return "";
    size_t last = str.find_last_not_of(" \t\n\r");
    return str.substr(first, last - first + 1);
}

std::vector<std::string> StyleEngine::splitDeclarations(const std::string& css) {
    std::vector<std::string> result;
    std::istringstream iss(css);
    std::string decl;

    while (std::getline(iss, decl, ';')) {
        decl = trimWhitespace(decl);
        if (!decl.empty()) {
            result.push_back(decl);
        }
    }

    return result;
}

std::pair<std::string, ComputedStyle> StyleEngine::parseRule(const std::string& rule_str) {
    ComputedStyle style;
    std::string selector;

    size_t brace = rule_str.find('{');
    if (brace != std::string::npos) {
        selector = trimWhitespace(rule_str.substr(0, brace));

        size_t end_brace = rule_str.find('}', brace);
        std::string declarations = rule_str.substr(brace + 1,
            end_brace != std::string::npos ? end_brace - brace - 1 : std::string::npos);

        auto decls = splitDeclarations(declarations);
        for (const auto& decl : decls) {
            size_t colon = decl.find(':');
            if (colon != std::string::npos) {
                std::string prop = trimWhitespace(decl.substr(0, colon));
                std::string value = trimWhitespace(decl.substr(colon + 1));
                applyStyleProperty(prop, value, style);
            }
        }
    }

    return {selector, style};
}

void StyleEngine::applyStyleProperty(const std::string& property, const std::string& value,
                                      ComputedStyle& style) {
    CSSParser::applyProperty(property, value, style);
}

std::vector<SelectorPart> StyleEngine::parseSelector(const std::string& selector) {
    std::vector<SelectorPart> parts;

    size_t pos = 0;
    while (pos < selector.length()) {
        char c = selector[pos];

        if (c == ' ') {
            parts.push_back({SelectorPart::Type::COMBINATOR, "", " "});
            ++pos;
        } else if (c == '>') {
            parts.push_back({SelectorPart::Type::COMBINATOR, "", ">"});
            ++pos;
        } else if (c == '+') {
            parts.push_back({SelectorPart::Type::COMBINATOR, "", "+"});
            ++pos;
        } else if (c == '~') {
            parts.push_back({SelectorPart::Type::COMBINATOR, "", "~"});
            ++pos;
        } else {
            std::string component = extractSelectorComponent(selector, pos);
            if (!component.empty()) {
                if (component[0] == '.') {
                    parts.push_back({SelectorPart::Type::CLASS, component.substr(1), ""});
                } else if (component[0] == '#') {
                    parts.push_back({SelectorPart::Type::ID, component.substr(1), ""});
                } else if (component[0] == '[') {
                    parts.push_back({SelectorPart::Type::ATTRIBUTE, component, ""});
                } else if (component[0] == ':') {
                    parts.push_back({SelectorPart::Type::PSEUDO_CLASS, component.substr(1), ""});
                } else {
                    parts.push_back({SelectorPart::Type::ELEMENT, component, ""});
                }
            }
        }
    }

    return parts;
}

std::string StyleEngine::extractSelectorComponent(const std::string& selector, size_t& pos) {
    if (pos >= selector.length()) return "";

    std::string component;

    if (selector[pos] == '.') {
        component += '.';
        ++pos;
        while (pos < selector.length() &&
               (std::isalnum(selector[pos]) || selector[pos] == '-' || selector[pos] == '_')) {
            component += selector[pos++];
        }
    } else if (selector[pos] == '#') {
        component += '#';
        ++pos;
        while (pos < selector.length() &&
               (std::isalnum(selector[pos]) || selector[pos] == '-' || selector[pos] == '_')) {
            component += selector[pos++];
        }
    } else if (selector[pos] == '[') {
        size_t end = selector.find(']', pos);
        if (end != std::string::npos) {
            component = selector.substr(pos, end - pos + 1);
            pos = end + 1;
        }
    } else if (selector[pos] == ':') {
        component += ':';
        ++pos;
        while (pos < selector.length() &&
               (std::isalpha(selector[pos]) || selector[pos] == '-')) {
            component += selector[pos++];
        }
    } else {
        while (pos < selector.length() &&
               (std::isalnum(selector[pos]) || selector[pos] == '-')) {
            component += selector[pos++];
        }
    }

    return component;
}

// ── Rule indexing ──

void StyleEngine::rebuildRuleIndex() {
    DONG_PROFILE_SCOPE_CAT("StyleEngine::rebuildRuleIndex", "style");

    rule_index_.clear();
    all_rules_.clear();

    int normalized_source_order = 0;

    auto indexRule = [&](const CSSRule& rule) {
        CSSRule normalized = rule;
        normalized.source_order = normalized_source_order++;

        size_t idx = all_rules_.size();
        all_rules_.push_back(std::move(normalized));

        std::string tag;
        std::vector<std::string> classes;
        std::string id;
        extractIndexKeys(all_rules_[idx].selector, tag, classes, id);

        // Index under the single most selective key to eliminate duplicate candidate lookups
        // while keeping zero false negatives.
        if (!id.empty()) {
            rule_index_.by_id[id].push_back(idx);
        } else if (!classes.empty()) {
            rule_index_.by_class[classes.front()].push_back(idx);
        } else if (!tag.empty() && tag != "*") {
            rule_index_.by_tag[tag].push_back(idx);
        } else {
            rule_index_.universal.push_back(idx);
        }
    };

    for (const auto& sheet : stylesheets_) {
        for (const auto& rule : sheet.getRules()) {
            indexRule(rule);
        }
        for (const auto& media : sheet.getMediaRules()) {
            if (evaluateMediaQuery(media.query)) {
                for (const auto& rule : media.rules) {
                    indexRule(rule);
                }
            }
        }
    }

    index_dirty_ = false;
}

void StyleEngine::extractIndexKeys(const std::string& selector,
                                    std::string& out_tag,
                                    std::vector<std::string>& out_classes,
                                    std::string& out_id) {
    out_tag.clear();
    out_classes.clear();
    out_id.clear();

    // Find the last top-level combinator while ignoring anything inside (...), [...], or quotes.
    size_t last_combinator = std::string::npos;
    {
        int paren_depth = 0;
        int bracket_depth = 0;
        char quote = '\0';
        for (size_t i = 0; i < selector.size(); ++i) {
            char c = selector[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < selector.size()) { ++i; continue; }
                if (c == quote) quote = '\0';
                continue;
            }
            if (c == '\'' || c == '"') {
                quote = c;
            } else if (c == '(') {
                ++paren_depth;
            } else if (c == ')') {
                if (paren_depth > 0) --paren_depth;
            } else if (c == '[') {
                ++bracket_depth;
            } else if (c == ']') {
                if (bracket_depth > 0) --bracket_depth;
            } else if (paren_depth == 0 && bracket_depth == 0 && c == ',') {
                // Unsplit selector list (e.g. CSSOM insertRule): index as universal to avoid false negatives
                return;
            } else if (paren_depth == 0 && bracket_depth == 0 &&
                       (c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
                        c == '>' || c == '+' || c == '~')) {
                last_combinator = i;
            }
        }
    }

    std::string simple_selector = (last_combinator != std::string::npos)
        ? selector.substr(last_combinator + 1)
        : selector;

    size_t start = simple_selector.find_first_not_of(" \t\n\r");
    if (start != std::string::npos) {
        simple_selector = simple_selector.substr(start);
    } else {
        return;
    }

    size_t pos = 0;
    const size_t n = simple_selector.length();
    while (pos < n) {
        char c = simple_selector[pos];

        if (c == '#') {
            ++pos;
            size_t id_start = pos;
            while (pos < n &&
                   (std::isalnum(static_cast<unsigned char>(simple_selector[pos])) ||
                    simple_selector[pos] == '-' || simple_selector[pos] == '_')) {
                ++pos;
            }
            if (pos > id_start) {
                out_id = simple_selector.substr(id_start, pos - id_start);
            }
        } else if (c == '.') {
            ++pos;
            size_t class_start = pos;
            while (pos < n &&
                   (std::isalnum(static_cast<unsigned char>(simple_selector[pos])) ||
                    simple_selector[pos] == '-' || simple_selector[pos] == '_')) {
                ++pos;
            }
            if (pos > class_start) {
                out_classes.push_back(simple_selector.substr(class_start, pos - class_start));
            }
        } else if (c == '[') {
            // Skip attribute selector respecting single/double quotes and escapes
            ++pos;
            char quote = '\0';
            while (pos < n) {
                char c2 = simple_selector[pos];
                if (quote != '\0') {
                    if (c2 == '\\' && pos + 1 < n) { pos += 2; continue; }
                    if (c2 == quote) quote = '\0';
                    ++pos;
                } else {
                    if (c2 == '\'' || c2 == '"') {
                        quote = c2;
                        ++pos;
                    } else if (c2 == ']') {
                        ++pos;
                        break;
                    } else {
                        ++pos;
                    }
                }
            }
        } else if (c == ':') {
            // Skip pseudo-class / pseudo-element (including balanced (...) with nested quotes/brackets)
            ++pos;
            if (pos < n && simple_selector[pos] == ':') ++pos;
            while (pos < n &&
                   (std::isalnum(static_cast<unsigned char>(simple_selector[pos])) ||
                    simple_selector[pos] == '-')) {
                ++pos;
            }
            if (pos < n && simple_selector[pos] == '(') {
                int paren_depth = 1;
                char quote = '\0';
                ++pos;
                while (pos < n && paren_depth > 0) {
                    char c2 = simple_selector[pos];
                    if (quote != '\0') {
                        if (c2 == '\\' && pos + 1 < n) { pos += 2; continue; }
                        if (c2 == quote) quote = '\0';
                    } else {
                        if (c2 == '\'' || c2 == '"') quote = c2;
                        else if (c2 == '(') ++paren_depth;
                        else if (c2 == ')') --paren_depth;
                    }
                    ++pos;
                }
            }
        } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '*') {
            size_t tag_start = pos;
            if (c == '*') {
                ++pos;
            } else {
                while (pos < n &&
                       (std::isalnum(static_cast<unsigned char>(simple_selector[pos])) ||
                        simple_selector[pos] == '-' || simple_selector[pos] == '_')) {
                    ++pos;
                }
            }
            out_tag = simple_selector.substr(tag_start, pos - tag_start);
            std::transform(out_tag.begin(), out_tag.end(), out_tag.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
        } else {
            ++pos;
        }
    }
}

// ── Indexed matching and incremental compute ──

void StyleEngine::collectMatchingRulesIndexed(DOMNodePtr node, std::vector<CSSRule>& out_rules) {
    out_rules.clear();
    if (!node) return;

    if (index_dirty_) {
        rebuildRuleIndex();
    }

    std::unordered_set<size_t> candidate_indices;

    for (size_t idx : rule_index_.universal) {
        candidate_indices.insert(idx);
    }

    const std::string& tag = node->getTagName();
    auto tag_it = rule_index_.by_tag.find(tag);
    if (tag_it != rule_index_.by_tag.end()) {
        for (size_t idx : tag_it->second) {
            candidate_indices.insert(idx);
        }
    }

    if (node->hasAttribute("class")) {
        const std::string& class_attr = node->getAttribute("class");
        std::istringstream iss(class_attr);
        std::string cls;
        while (iss >> cls) {
            auto class_it = rule_index_.by_class.find(cls);
            if (class_it != rule_index_.by_class.end()) {
                for (size_t idx : class_it->second) {
                    candidate_indices.insert(idx);
                }
            }
        }
    }

    if (node->hasAttribute("id")) {
        const std::string& id = node->getAttribute("id");
        auto id_it = rule_index_.by_id.find(id);
        if (id_it != rule_index_.by_id.end()) {
            for (size_t idx : id_it->second) {
                candidate_indices.insert(idx);
            }
        }
    }

    out_rules.reserve(candidate_indices.size());

    for (size_t idx : candidate_indices) {
        const CSSRule& rule = all_rules_[idx];
        // Skip pseudo-element rules — applied via processPseudoElements().
        if (rule.selector.find("::before") != std::string::npos ||
            rule.selector.find(":before") != std::string::npos ||
            rule.selector.find("::after") != std::string::npos ||
            rule.selector.find(":after") != std::string::npos ||
            rule.selector.find("::marker") != std::string::npos ||
            rule.selector.find(":marker") != std::string::npos ||
            rule.selector.find("::placeholder") != std::string::npos ||
            rule.selector.find(":placeholder") != std::string::npos ||
            rule.selector.find("::selection") != std::string::npos ||
            rule.selector.find("::backdrop") != std::string::npos) {
            continue;
        }
        if (matcher_.matches(rule.selector, node)) {
            out_rules.push_back(rule);
        }
    }

    sortRulesWithLayerPriority(out_rules);
}

void StyleEngine::applyMatchingRulesIndexed(DOMNodePtr node) {
    std::vector<CSSRule> matching_rules;
    collectMatchingRulesIndexed(node, matching_rules);

    auto& computed = node->getComputedStyle();
    for (const auto& rule : matching_rules) {
        style_engine_internal::applyRuleProperties(rule.style, computed);
        style_engine_internal::applyRuleVarDeclarations(rule.style, computed, false);
    }
}

void StyleEngine::computeStylesIncremental(DOMNodePtr node) {
    DONG_PROFILE_FUNCTION();
    computeStylesIncrementalImpl(node, /*ancestor_dirty*/false);
}

void StyleEngine::computeStylesIncrementalImpl(DOMNodePtr node, bool ancestor_dirty) {
    if (!node) return;

    const bool self_dirty = node->isStyleDirty();
    const bool subtree_dirty = node->isStyleSubtreeDirty();
    const bool needs_recompute = self_dirty || ancestor_dirty;

    if (needs_recompute) {
        recomputeNodeStyleFull(node);
    }

    const bool child_ancestor_dirty = ancestor_dirty || self_dirty;

    if (child_ancestor_dirty || subtree_dirty) {
        for (const auto& child : node->getChildren()) {
            computeStylesIncrementalImpl(child, child_ancestor_dirty);
        }
    }
}

namespace {

struct ParsedInlineDecl {
    std::string prop;
    std::string value;
    bool is_important = false;
    bool is_custom = false;
};

std::vector<ParsedInlineDecl> parseInlineDecls(const std::string& style_str) {
    std::vector<ParsedInlineDecl> out;
    if (style_str.empty()) return out;

    auto trimStr = [](const std::string& s) -> std::string {
        size_t first = s.find_first_not_of(" \t\n\r");
        if (first == std::string::npos) return {};
        size_t last = s.find_last_not_of(" \t\n\r");
        return s.substr(first, last - first + 1);
    };

    // Split on top-level ';' respecting parens and quotes
    std::vector<std::string> decls;
    std::string current;
    int paren_depth = 0;
    char quote = '\0';
    for (size_t i = 0; i < style_str.size(); ++i) {
        char c = style_str[i];
        if (quote != '\0') {
            current += c;
            if (c == '\\' && i + 1 < style_str.size()) { current += style_str[++i]; continue; }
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
            std::string t = trimStr(current);
            if (!t.empty()) decls.push_back(std::move(t));
            current.clear();
        } else {
            current += c;
        }
    }
    {
        std::string t = trimStr(current);
        if (!t.empty()) decls.push_back(std::move(t));
    }

    out.reserve(decls.size());
    for (const auto& d : decls) {
        size_t colon = d.find(':');
        if (colon == std::string::npos) continue;
        std::string prop = trimStr(d.substr(0, colon));
        std::string val = trimStr(d.substr(colon + 1));
        if (prop.empty()) continue;

        bool is_important = false;
        std::string lower_val = val;
        std::transform(lower_val.begin(), lower_val.end(), lower_val.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        size_t imp_pos = lower_val.find("!important");
        if (imp_pos != std::string::npos) {
            is_important = true;
            val = trimStr(val.substr(0, imp_pos));
        }

        const bool is_custom = (prop.size() >= 2 && prop[0] == '-' && prop[1] == '-');
        if (!is_custom) {
            std::transform(prop.begin(), prop.end(), prop.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
        }
        out.push_back({std::move(prop), std::move(val), is_important, is_custom});
    }
    return out;
}

void setCustomPropertyWithSelfResolve(ComputedStyle& computed,
                                      const std::string& name,
                                      const std::string& raw_val) {
    std::string final_val = raw_val;
    // If redefining a custom property in terms of its inherited value (e.g. --x: calc(var(--x) + 4px)),
    // resolve against the current inherited map before overwriting.
    if (computed.css_variables && computed.css_variables->has(name) &&
        raw_val.find(name) != std::string::npos &&
        raw_val.find("var(") != std::string::npos) {
        final_val = computed.css_variables->resolveVarReferences(raw_val);
    }
    computed.getVariables().set(name, final_val);
    computed.markExplicitlySet(name);
}

} // anonymous namespace

void StyleEngine::recomputeNodeStyleFull(DOMNodePtr node) {
    if (!node) return;

    const bool had_prior_style = node->hasComputedStyle();
    ComputedStyle prev_style;
    if (restyle_observer_ && had_prior_style) {
        prev_style = node->getComputedStyle();
    }

    applyDefaultStyleForNode(node);

    // 1. Collect matching rules via rule index (already sorted by layer, specificity, source order)
    std::vector<CSSRule> matching_rules;
    collectMatchingRulesIndexed(node, matching_rules);

    auto& computed = node->getComputedStyle();

    // Parse inline style attribute once (reused for custom props, normal pass, and !important pass)
    std::vector<ParsedInlineDecl> inline_decls;
    if (node->hasAttribute("style")) {
        inline_decls = parseInlineDecls(node->getAttribute("style"));
    }

    // 2. Cascade CSS custom properties (--*): inherit from parent -> normal rules -> inline -> !important rules -> !important inline
    if (auto parent = node->getParent()) {
        const auto& pvars = parent->getComputedStyle().css_variables;
        if (pvars && !pvars->empty()) {
            computed.getVariables().mergeFrom(*pvars);
        }
    }
    for (const auto& rule : matching_rules) {
        if (rule.style.css_variables && !rule.style.css_variables->empty()) {
            for (const auto& [k, v] : rule.style.css_variables->all()) {
                if (!computed.isImportant(k) || rule.style.isImportant(k)) {
                    setCustomPropertyWithSelfResolve(computed, k, v);
                    if (rule.style.isImportant(k)) computed.markImportant(k);
                }
            }
        }
    }
    for (const auto& d : inline_decls) {
        if (d.is_custom && !d.is_important && !computed.isImportant(d.prop)) {
            setCustomPropertyWithSelfResolve(computed, d.prop, d.value);
        }
    }
    for (const auto& rule : matching_rules) {
        if (rule.style.css_variables && !rule.style.css_variables->empty()) {
            for (const auto& [k, v] : rule.style.css_variables->all()) {
                if (rule.style.isImportant(k)) {
                    setCustomPropertyWithSelfResolve(computed, k, v);
                    computed.markImportant(k);
                }
            }
        }
    }
    for (const auto& d : inline_decls) {
        if (d.is_custom && d.is_important) {
            setCustomPropertyWithSelfResolve(computed, d.prop, d.value);
            computed.markImportant(d.prop);
        }
    }

    // 3. Apply normal stylesheet rules (concrete properties + resolved var() declarations)
    for (const auto& rule : matching_rules) {
        style_engine_internal::applyRuleProperties(rule.style, computed);
        style_engine_internal::applyRuleVarDeclarations(rule.style, computed, /*important_only=*/false);
    }

    // 4. Inherit inheritable properties & process global keywords (inherit/initial/unset)
    inheritFromParent(node);

    // 5. Presentational HTML attributes (e.g. <img width/height>) - lower priority than inline styles
    style_engine_internal::applyPresentationalAttributesIfAny(node);

    // 6. Normal inline styles (expanding var() against cascaded custom properties)
    for (const auto& d : inline_decls) {
        if (d.is_custom || d.is_important) continue;
        std::string val = d.value;
        if (val.find("var(") != std::string::npos) {
            val = computed.css_variables
                ? computed.css_variables->resolveVarReferences(val)
                : CSSVariables().resolveVarReferences(val);
            if (val.empty()) continue;
        }
        CSSParser::applyProperty(d.prop, val, computed);
        computed.markExplicitlySet(d.prop);
    }

    // 7. Re-apply !important properties from stylesheet rules (override normal inline styles)
    for (const auto& rule : matching_rules) {
        style_engine_internal::applyImportantPropertiesOnly(rule.style, computed);
        style_engine_internal::applyRuleVarDeclarations(rule.style, computed, /*important_only=*/true);
    }

    // 8. Apply !important inline styles (highest cascade priority)
    for (const auto& d : inline_decls) {
        if (d.is_custom || !d.is_important) continue;
        std::string val = d.value;
        if (val.find("var(") != std::string::npos) {
            val = computed.css_variables
                ? computed.css_variables->resolveVarReferences(val)
                : CSSVariables().resolveVarReferences(val);
            if (val.empty()) continue;
        }
        CSSParser::applyProperty(d.prop, val, computed);
        computed.markExplicitlySet(d.prop);
        computed.markImportant(d.prop);
    }

    // 9. Resolve logical properties (margin/padding/border-inline/block) after cascade
    style_engine_internal::applyLogicalProperties(computed);

    static const std::unordered_set<std::string> kAlwaysHiddenTags = {
        "head", "style", "script", "meta", "title", "link"
    };
    if (kAlwaysHiddenTags.count(node->getTagName()) > 0) {
        computed.setDisplay(CSSDisplay::None);
    }

    // [hidden] attribute support
    if (node->hasAttribute("hidden")) {
        computed.setDisplay(CSSDisplay::None);
    }

    // <details> hiding: non-<summary> children of a closed <details> are hidden from layout.
    if (auto parent = node->getParent()) {
        if (parent->getTagName() == "details" &&
            !parent->hasAttribute("open") &&
            node->getTagName() != "summary") {
            computed.setDisplay(CSSDisplay::None);
        }
    }

    // <dialog> element: hidden unless open attribute is present
    if (node->getTagName() == "dialog") {
        if (!node->hasAttribute("open")) {
            computed.setDisplay(CSSDisplay::None);
        } else {
            auto* state = dong::dom::getDialogState(node);
            bool is_modal = state && state->isModal();

            if (is_modal) {
                if (!computed.isExplicitlySet("position")) computed.position = CSSPosition::Fixed;
                if (!computed.isExplicitlySet("top")) computed.top = CSSValue(0.0f, CSSValue::Unit::PIXEL);
                if (!computed.isExplicitlySet("bottom")) computed.bottom = CSSValue(0.0f, CSSValue::Unit::PIXEL);
                // Note: do NOT set left/right to 0 — Yoga doesn't support width:fit-content,
                // so setting all four edges causes the dialog to stretch to full viewport.
                // Instead, rely on margin:auto for horizontal centering.
                if (!computed.isExplicitlySet("margin")) {
                    computed.margin_top = CSSValue(0.0f, CSSValue::Unit::AUTO);
                    computed.margin_right = CSSValue(0.0f, CSSValue::Unit::AUTO);
                    computed.margin_bottom = CSSValue(0.0f, CSSValue::Unit::AUTO);
                    computed.margin_left = CSSValue(0.0f, CSSValue::Unit::AUTO);
                }
                if (!computed.isExplicitlySet("max-width")) computed.max_width = CSSValue(90.0f, CSSValue::Unit::PERCENT);
                if (!computed.isExplicitlySet("max-height")) computed.max_height = CSSValue(90.0f, CSSValue::Unit::PERCENT);
            } else {
                if (!computed.isExplicitlySet("display")) computed.setDisplay(CSSDisplay::Block);
                if (!computed.isExplicitlySet("margin")) {
                    computed.margin_top = CSSValue(1.0f, CSSValue::Unit::EM);
                    computed.margin_bottom = CSSValue(1.0f, CSSValue::Unit::EM);
                    computed.margin_left = CSSValue(0.0f, CSSValue::Unit::AUTO);
                    computed.margin_right = CSSValue(0.0f, CSSValue::Unit::AUTO);
                }
            }
            if (!computed.isExplicitlySet("border-style")) {
                computed.border_style = CSSBorderStyle::Solid;
                computed.border_top_style = CSSBorderStyle::Solid; computed.border_right_style = CSSBorderStyle::Solid;
                computed.border_bottom_style = CSSBorderStyle::Solid; computed.border_left_style = CSSBorderStyle::Solid;
            }
            if (!computed.isExplicitlySet("border-width")) {
                computed.border_width = 1.0f;
                computed.border_top_width = 1.0f; computed.border_right_width = 1.0f;
                computed.border_bottom_width = 1.0f; computed.border_left_width = 1.0f;
            }
            if (!computed.isExplicitlySet("border-color")) {
                computed.border_top_color = "#000000"; computed.border_right_color = "#000000";
                computed.border_bottom_color = "#000000"; computed.border_left_color = "#000000";
            }
            if (!computed.isExplicitlySet("padding")) {
                computed.padding_top = CSSValue(16.0f, CSSValue::Unit::PIXEL); computed.padding_right = CSSValue(16.0f, CSSValue::Unit::PIXEL);
                computed.padding_bottom = CSSValue(16.0f, CSSValue::Unit::PIXEL); computed.padding_left = CSSValue(16.0f, CSSValue::Unit::PIXEL);
            }
            if (!computed.isExplicitlySet("background-color") && computed.background_color == "transparent") {
                computed.background_color = "#FFFFFF";
            }
        }
    }

    // [dir] attribute mapping to CSS direction property (only if not explicitly set by CSS)
    if (node->hasAttribute("dir") && !computed.isExplicitlySet("direction")) {
        computed.direction = directionFromString(node->getEffectiveDirection());
        computed.markExplicitlySet("direction");
    }

    // Resolve logical text-align (start/end) based on final direction.
    style_engine_internal::resolveTextAlignForDirection(computed);

    computed.layout_mode = deriveLayoutModeFromDisplay(computed.display);
    computed.updateBFCFlag();

    // Resolve light-dark() functions based on color-scheme
    resolveLightDarkFunctions(node);

    node->setHasComputedStyle(true);

    // Notify animation/transition observer with base cascaded style before applying animated overrides
    if (restyle_observer_) {
        restyle_observer_(node, had_prior_style ? prev_style : computed, computed, had_prior_style);
    }

    // Apply non-destructive animated style overrides (after base cascade; !important wins per CSS Cascade L4)
    if (node->hasAnimatedStyleOverrides()) {
        for (const auto& [anim_prop, anim_val] : node->getAnimatedStyleOverrides()) {
            if (!computed.isImportant(anim_prop)) {
                CSSParser::applyProperty(anim_prop, anim_val, computed);
            }
        }
        computed.layout_mode = deriveLayoutModeFromDisplay(computed.display);
        computed.updateBFCFlag();
    }

    processPseudoElements(node);
}

// ── Color/env resolution ──

void StyleEngine::resolveLightDarkFunctions(DOMNodePtr node) {
    if (!node) return;

    auto& style = node->getComputedStyle();

    std::string color_scheme = toString(style.color_scheme);
    if (style.color_scheme == CSSColorScheme::Normal) {
        color_scheme = "light";
    }

    if (style.color.find("light-dark(") == 0) {
        style.color = resolveLightDarkColor(style.color, color_scheme);
    }
    if (style.background_color.find("light-dark(") == 0) {
        style.background_color = resolveLightDarkColor(style.background_color, color_scheme);
    }
    if (style.border_color.find("light-dark(") == 0) {
        style.border_color = resolveLightDarkColor(style.border_color, color_scheme);
    }
    if (style.border_top_color.find("light-dark(") == 0) {
        style.border_top_color = resolveLightDarkColor(style.border_top_color, color_scheme);
    }
    if (style.border_right_color.find("light-dark(") == 0) {
        style.border_right_color = resolveLightDarkColor(style.border_right_color, color_scheme);
    }
    if (style.border_bottom_color.find("light-dark(") == 0) {
        style.border_bottom_color = resolveLightDarkColor(style.border_bottom_color, color_scheme);
    }
    if (style.border_left_color.find("light-dark(") == 0) {
        style.border_left_color = resolveLightDarkColor(style.border_left_color, color_scheme);
    }
    if (style.outline_color.find("light-dark(") == 0) {
        style.outline_color = resolveLightDarkColor(style.outline_color, color_scheme);
    }
    if (style.text_decoration_color.find("light-dark(") == 0) {
        style.text_decoration_color = resolveLightDarkColor(style.text_decoration_color, color_scheme);
    }
    if (style.text_shadow_color.find("light-dark(") == 0) {
        style.text_shadow_color = resolveLightDarkColor(style.text_shadow_color, color_scheme);
    }
    if (style.caret_color.find("light-dark(") == 0) {
        style.caret_color = resolveLightDarkColor(style.caret_color, color_scheme);
    }
    if (style.accent_color.find("light-dark(") == 0) {
        style.accent_color = resolveLightDarkColor(style.accent_color, color_scheme);
    }
}

void StyleEngine::resolveEnvFunctions(DOMNodePtr node) {
    if (!node) return;

    auto& style = node->getComputedStyle();

    // Resolve env() functions in all CSS properties that support them
    // This is a simplified implementation - in a real system, we would need to
    // check each property value for env() function calls and resolve them

    // For now, we'll implement a basic version that checks for env() in common properties
    // In a complete implementation, we would need to parse each property value
    // and replace env() function calls with their resolved values

    // TODO: Implement comprehensive env() resolution for all CSS properties
    // This would require parsing each property value string and replacing
    // env() function calls with their computed values from env_variables_
}

std::string StyleEngine::resolveLightDarkColor(const std::string& light_dark_value, const std::string& color_scheme) {
    // Parse light-dark(light-color, dark-color) function
    size_t start = light_dark_value.find('(');
    size_t end = light_dark_value.rfind(')');
    if (start == std::string::npos || end == std::string::npos || end <= start) {
        return light_dark_value; // Invalid format, return as-is
    }

    std::string args = light_dark_value.substr(start + 1, end - start - 1);

    // Split arguments by comma (handling nested parentheses)
    std::vector<std::string> parts;
    std::string current;
    int paren_depth = 0;

    for (char c : args) {
        if (c == '(') paren_depth++;
        else if (c == ')') paren_depth--;

        if (c == ',' && paren_depth == 0) {
            std::string trimmed = current;
            trimmed.erase(0, trimmed.find_first_not_of(" \t\n\r"));
            size_t last_pos = trimmed.find_last_not_of(" \t\n\r");
            if (last_pos != std::string::npos) trimmed = trimmed.substr(0, last_pos + 1);
            if (!trimmed.empty()) parts.push_back(trimmed);
            current.clear();
        } else {
            current += c;
        }
    }

    if (!current.empty()) {
        std::string trimmed = current;
        trimmed.erase(0, trimmed.find_first_not_of(" \t\n\r"));
        size_t last_pos = trimmed.find_last_not_of(" \t\n\r");
        if (last_pos != std::string::npos) trimmed = trimmed.substr(0, last_pos + 1);
        if (!trimmed.empty()) parts.push_back(trimmed);
    }

    if (parts.size() != 2) {
        return light_dark_value; // Invalid number of arguments, return as-is
    }

    // Choose color based on color-scheme, then normalize through parseColor
    const std::string& chosen = (color_scheme.find("dark") != std::string::npos) ? parts[1] : parts[0];
    return CSSParser::parseColor(chosen);
}

CSSValue StyleEngine::resolveEnvValue(const CSSValue& env_value, const CSSEnvironment& env) const {
    if (env_value.unit != CSSValue::Unit::ENV) {
        return env_value; // Not an env() value, return as-is
    }

    CSSValue env_var_value = env.get(env_value.env_name, CSSValue());

    if (env_var_value.isSet() && !env_var_value.isUnset()) {
        return env_var_value;
    }

    if (env_value.env_fallback && env_value.env_fallback->isSet()) {
        return *env_value.env_fallback;
    }

    return CSSValue(0.0f, CSSValue::Unit::PIXEL);
}

// ── Layer cascade ──

void StyleEngine::processLayerRules(const std::vector<LayerRule>& layer_rules) {
    layer_context_.layers.clear();
    layer_context_.layer_order_map.clear();

    for (const auto& layer : layer_rules) {
        layer_context_.layers.push_back(layer);

        if (!layer.name.empty()) {
            layer_context_.layer_order_map[layer.name] = layer.declaration_order;
        }
    }

    std::sort(layer_context_.layers.begin(), layer_context_.layers.end(),
        [](const LayerRule& a, const LayerRule& b) {
            return a.declaration_order < b.declaration_order;
        });
}

int StyleEngine::getLayerPriority(const std::string& layer_name) const {
    if (layer_name.empty()) {
        return INT_MAX;
    }

    auto it = layer_context_.layer_order_map.find(layer_name);
    if (it != layer_context_.layer_order_map.end()) {
        return it->second;
    }

    return -1;
}

void StyleEngine::sortRulesWithLayerPriority(std::vector<CSSRule>& rules) {
    // CSS cascade application order: apply low priority first, then higher priority overrides.
    std::sort(rules.begin(), rules.end(),
        [this](const CSSRule& a, const CSSRule& b) {
            const int layer_priority_a = getLayerPriority(a.layer_name);
            const int layer_priority_b = getLayerPriority(b.layer_name);

            if (layer_priority_a != layer_priority_b) {
                return layer_priority_a < layer_priority_b;
            }

            if (a.specificity != b.specificity) {
                return a.specificity < b.specificity;
            }

            return a.source_order < b.source_order;
        });
}

} // namespace dong::dom
