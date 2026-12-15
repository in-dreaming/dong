#include "selector_matcher.hpp"
#include "../dom/dom_node.hpp"
#include "../details_element.hpp"
#include "../input_element.hpp"
#include "../select_element.hpp"
#include "core/dong_parse_utils.hpp"

#include <algorithm>
#include <cctype>
#include <functional>

namespace dong::dom {

namespace {

std::string trimAscii(std::string_view sv) {
    size_t first = 0;
    while (first < sv.size() && std::isspace(static_cast<unsigned char>(sv[first]))) ++first;
    size_t last = sv.size();
    while (last > first && std::isspace(static_cast<unsigned char>(sv[last - 1]))) --last;
    return std::string(sv.substr(first, last - first));
}

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool isIdentChar(unsigned char c) {
    return std::isalnum(c) || c == '-' || c == '_';
}

// Split selector list by top-level commas (respecting (...), [...], and quotes).
std::vector<std::string> splitTopLevelCommas(std::string_view input) {
    std::vector<std::string> result;
    std::string current;
    int paren_depth = 0;
    int bracket_depth = 0;
    char quote = '\0';

    for (size_t i = 0; i < input.size(); ++i) {
        char c = input[i];
        if (quote != '\0') {
            current.push_back(c);
            if (c == '\\' && i + 1 < input.size()) {
                current.push_back(input[++i]);
                continue;
            }
            if (c == quote) quote = '\0';
            continue;
        }
        if (c == '\'' || c == '"') {
            quote = c;
            current.push_back(c);
        } else if (c == '(') {
            ++paren_depth;
            current.push_back(c);
        } else if (c == ')') {
            if (paren_depth > 0) --paren_depth;
            current.push_back(c);
        } else if (c == '[') {
            ++bracket_depth;
            current.push_back(c);
        } else if (c == ']') {
            if (bracket_depth > 0) --bracket_depth;
            current.push_back(c);
        } else if (c == ',' && paren_depth == 0 && bracket_depth == 0) {
            std::string trimmed = trimAscii(current);
            if (!trimmed.empty()) result.push_back(std::move(trimmed));
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    std::string trimmed = trimAscii(current);
    if (!trimmed.empty()) result.push_back(std::move(trimmed));
    return result;
}

CompiledAttributeSelector parseCompiledAttribute(std::string_view attr_sel) {
    CompiledAttributeSelector out;
    size_t eq_pos = attr_sel.find('=');
    if (eq_pos == std::string_view::npos) {
        out.name = trimAscii(attr_sel);
        out.op = CompiledAttributeSelector::Op::Exists;
        return out;
    }

    size_t name_end = eq_pos;
    out.op = CompiledAttributeSelector::Op::Equals;
    if (eq_pos > 0) {
        char prev = attr_sel[eq_pos - 1];
        if (prev == '~') { out.op = CompiledAttributeSelector::Op::WordMatch; name_end = eq_pos - 1; }
        else if (prev == '|') { out.op = CompiledAttributeSelector::Op::DashMatch; name_end = eq_pos - 1; }
        else if (prev == '^') { out.op = CompiledAttributeSelector::Op::Prefix; name_end = eq_pos - 1; }
        else if (prev == '$') { out.op = CompiledAttributeSelector::Op::Suffix; name_end = eq_pos - 1; }
        else if (prev == '*') { out.op = CompiledAttributeSelector::Op::Substring; name_end = eq_pos - 1; }
    }

    out.name = trimAscii(attr_sel.substr(0, name_end));

    // Strip whitespace and outer matching quotes from value
    std::string val = trimAscii(attr_sel.substr(eq_pos + 1));
    if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') ||
                            (val.front() == '\'' && val.back() == '\''))) {
        val = val.substr(1, val.size() - 2);
    }
    out.value = std::move(val);
    return out;
}

CompiledPseudoClass::Kind pseudoKindFromName(std::string_view name) {
    if (name == "root") return CompiledPseudoClass::Kind::Root;
    if (name == "first-child") return CompiledPseudoClass::Kind::FirstChild;
    if (name == "last-child") return CompiledPseudoClass::Kind::LastChild;
    if (name == "only-child") return CompiledPseudoClass::Kind::OnlyChild;
    if (name == "empty") return CompiledPseudoClass::Kind::Empty;
    if (name == "nth-child") return CompiledPseudoClass::Kind::NthChild;
    if (name == "nth-last-child") return CompiledPseudoClass::Kind::NthLastChild;
    if (name == "nth-of-type") return CompiledPseudoClass::Kind::NthOfType;
    if (name == "nth-last-of-type") return CompiledPseudoClass::Kind::NthLastOfType;
    if (name == "first-of-type") return CompiledPseudoClass::Kind::FirstOfType;
    if (name == "last-of-type") return CompiledPseudoClass::Kind::LastOfType;
    if (name == "only-of-type") return CompiledPseudoClass::Kind::OnlyOfType;
    if (name == "not") return CompiledPseudoClass::Kind::Not;
    if (name == "is" || name == "matches") return CompiledPseudoClass::Kind::Is;
    if (name == "where") return CompiledPseudoClass::Kind::Where;
    if (name == "has") return CompiledPseudoClass::Kind::Has;
    if (name == "checked") return CompiledPseudoClass::Kind::Checked;
    if (name == "disabled") return CompiledPseudoClass::Kind::Disabled;
    if (name == "enabled") return CompiledPseudoClass::Kind::Enabled;
    if (name == "required") return CompiledPseudoClass::Kind::Required;
    if (name == "optional") return CompiledPseudoClass::Kind::Optional;
    if (name == "read-only") return CompiledPseudoClass::Kind::ReadOnly;
    if (name == "read-write") return CompiledPseudoClass::Kind::ReadWrite;
    if (name == "placeholder-shown") return CompiledPseudoClass::Kind::PlaceholderShown;
    if (name == "indeterminate") return CompiledPseudoClass::Kind::Indeterminate;
    if (name == "dir") return CompiledPseudoClass::Kind::Dir;
    if (name == "link") return CompiledPseudoClass::Kind::Link;
    if (name == "any-link") return CompiledPseudoClass::Kind::AnyLink;
    if (name == "target") return CompiledPseudoClass::Kind::Target;
    if (name == "hover") return CompiledPseudoClass::Kind::Hover;
    if (name == "active") return CompiledPseudoClass::Kind::Active;
    if (name == "focus") return CompiledPseudoClass::Kind::Focus;
    if (name == "focus-visible") return CompiledPseudoClass::Kind::FocusVisible;
    if (name == "focus-within") return CompiledPseudoClass::Kind::FocusWithin;
    if (name == "valid") return CompiledPseudoClass::Kind::Valid;
    if (name == "invalid") return CompiledPseudoClass::Kind::Invalid;
    if (name == "open") return CompiledPseudoClass::Kind::Open;
    if (name == "closed") return CompiledPseudoClass::Kind::Closed;
    return CompiledPseudoClass::Kind::Unknown;
}

bool isElementValid(const DOMNodePtr& node) {
    if (!node) return true;
    const std::string& tag = node->getTagName();

    if (tag == "input" || tag == "textarea") {
        auto* state = dong::dom::getInputState(node);
        if (state && state->hasCustomError()) return false;
        if (node->hasAttribute("required")) {
            std::string value = state ? state->getValue() : node->getAttribute("value");
            if (value.empty()) return false;
        }
        if (state && state->hasPattern()) {
            if (!state->matchesPattern(state->getValue())) return false;
        }
        if (state && (state->hasMin() || state->hasMax() || state->hasStep())) {
            if (!state->isInRange(state->getValue())) return false;
        }
        return true;
    }

    if (tag == "select") {
        if (node->hasAttribute("required")) {
            auto* state = dong::dom::getSelectState(node);
            if (state) return !state->getSelectedValue().empty();
            return !node->getAttribute("value").empty();
        }
        return true;
    }

    return true;
}

// Compile one compound selector string (e.g. "div.foo#bar[a='1']:not(.x)::before")
// and accumulate its Selectors Level 4 specificity (a, b, c).
CompiledCompoundSelector compileCompound(std::string_view sv,
                                         int& spec_a, int& spec_b, int& spec_c,
                                         std::pair<int, int>(*parseNth)(const std::string&)) {
    CompiledCompoundSelector comp;
    size_t pos = 0;
    const size_t n = sv.size();

    while (pos < n) {
        char c = sv[pos];

        if (c == '*') {
            if (comp.tag.empty()) comp.tag = "*";
            ++pos;
            continue;
        }

        if (c == '.') {
            ++pos;
            size_t start = pos;
            while (pos < n) {
                if (sv[pos] == '\\' && pos + 1 < n) { pos += 2; continue; }
                if (isIdentChar(static_cast<unsigned char>(sv[pos]))) ++pos;
                else break;
            }
            if (pos > start) {
                comp.classes.emplace_back(sv.substr(start, pos - start));
                ++spec_b;
            }
            continue;
        }

        if (c == '#') {
            ++pos;
            size_t start = pos;
            while (pos < n) {
                if (sv[pos] == '\\' && pos + 1 < n) { pos += 2; continue; }
                if (isIdentChar(static_cast<unsigned char>(sv[pos]))) ++pos;
                else break;
            }
            if (pos > start) {
                comp.id = std::string(sv.substr(start, pos - start));
                ++spec_a;
            }
            continue;
        }

        if (c == '[') {
            ++pos;
            size_t start = pos;
            char quote = '\0';
            size_t close_pos = std::string_view::npos;
            while (pos < n) {
                char c2 = sv[pos];
                if (quote != '\0') {
                    if (c2 == '\\' && pos + 1 < n) { pos += 2; continue; }
                    if (c2 == quote) quote = '\0';
                    ++pos;
                } else {
                    if (c2 == '\'' || c2 == '"') {
                        quote = c2;
                        ++pos;
                    } else if (c2 == ']') {
                        close_pos = pos;
                        ++pos;
                        break;
                    } else {
                        ++pos;
                    }
                }
            }
            if (close_pos != std::string_view::npos) {
                comp.attributes.push_back(parseCompiledAttribute(sv.substr(start, close_pos - start)));
                ++spec_b;
            }
            continue;
        }

        if (c == ':') {
            bool is_double_colon = (pos + 1 < n && sv[pos + 1] == ':');
            pos += is_double_colon ? 2 : 1;

            size_t name_start = pos;
            while (pos < n && isIdentChar(static_cast<unsigned char>(sv[pos]))) {
                ++pos;
            }
            std::string name = toLowerAscii(sv.substr(name_start, pos - name_start));

            std::string arg;
            bool has_parens = false;
            if (pos < n && sv[pos] == '(') {
                has_parens = true;
                size_t arg_start = pos + 1;
                int depth = 1;
                char quote = '\0';
                ++pos;
                while (pos < n && depth > 0) {
                    char c2 = sv[pos];
                    if (quote != '\0') {
                        if (c2 == '\\' && pos + 1 < n) { pos += 2; continue; }
                        if (c2 == quote) quote = '\0';
                    } else {
                        if (c2 == '\'' || c2 == '"') quote = c2;
                        else if (c2 == '(') ++depth;
                        else if (c2 == ')') --depth;
                    }
                    ++pos;
                }
                size_t arg_end = (depth == 0 && pos > arg_start) ? (pos - 1) : pos;
                arg = trimAscii(sv.substr(arg_start, arg_end - arg_start));
            }

            // Pseudo-element (::* or legacy single-colon before/after/first-line/first-letter/marker/placeholder)
            if (is_double_colon || name == "before" || name == "after" ||
                name == "first-line" || name == "first-letter" ||
                name == "marker" || name == "placeholder" ||
                name == "selection" || name == "backdrop") {
                comp.pseudo_element = std::move(name);
                ++spec_c;
                continue;
            }

            CompiledPseudoClass pc;
            pc.kind = pseudoKindFromName(name);
            pc.arg = arg;

            if (pc.kind == CompiledPseudoClass::Kind::NthChild ||
                pc.kind == CompiledPseudoClass::Kind::NthLastChild ||
                pc.kind == CompiledPseudoClass::Kind::NthOfType ||
                pc.kind == CompiledPseudoClass::Kind::NthLastOfType) {
                auto [a, b] = parseNth(arg);
                pc.nth_a = a;
                pc.nth_b = b;
                ++spec_b;
            } else if (pc.kind == CompiledPseudoClass::Kind::Where) {
                // :where() has zero specificity
                if (has_parens && !arg.empty()) {
                    for (const auto& sub : splitTopLevelCommas(arg)) {
                        pc.sub_selectors.push_back(SelectorMatcher::compileSelector(sub));
                    }
                }
            } else if (pc.kind == CompiledPseudoClass::Kind::Not ||
                       pc.kind == CompiledPseudoClass::Kind::Is ||
                       pc.kind == CompiledPseudoClass::Kind::Has) {
                // Adopts highest specificity of its selector list without +100 for itself
                int best_score = -1;
                if (has_parens && !arg.empty()) {
                    for (const auto& sub : splitTopLevelCommas(arg)) {
                        CompiledSelector cs = SelectorMatcher::compileSelector(sub);
                        if (cs.specificity > best_score) {
                            best_score = cs.specificity;
                        }
                        pc.sub_selectors.push_back(std::move(cs));
                    }
                }
                if (best_score > 0) {
                    spec_a += best_score / 10000;
                    spec_b += (best_score % 10000) / 100;
                    spec_c += best_score % 100;
                }
            } else if (!name.empty()) {
                ++spec_b;
            }

            comp.pseudo_classes.push_back(std::move(pc));
            continue;
        }

        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            size_t start = pos;
            while (pos < n && isIdentChar(static_cast<unsigned char>(sv[pos]))) {
                ++pos;
            }
            comp.tag = toLowerAscii(sv.substr(start, pos - start));
            ++spec_c;
            continue;
        }

        ++pos;
    }

    return comp;
}

} // anonymous namespace

std::pair<int, int> SelectorMatcher::parseNthExpression(const std::string& expr) {
    std::string e = toLowerAscii(expr);
    e.erase(std::remove_if(e.begin(), e.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    }), e.end());

    if (e == "odd") return {2, 1};
    if (e == "even") return {2, 0};

    int a = 0, b = 0;
    size_t n_pos = e.find('n');
    if (n_pos != std::string::npos) {
        if (n_pos == 0) {
            a = 1;
        } else if (n_pos == 1 && e[0] == '-') {
            a = -1;
        } else if (n_pos == 1 && e[0] == '+') {
            a = 1;
        } else {
            a = dong::parse::parseIntOr(std::string_view(e).substr(0, n_pos), 1);
        }
        if (n_pos + 1 < e.length()) {
            b = dong::parse::parseIntOr(std::string_view(e).substr(n_pos + 1), 0);
        }
    } else {
        b = dong::parse::parseIntOr(e, 0);
    }
    return {a, b};
}

CompiledSelector SelectorMatcher::compileSelector(const std::string& selector) {
    CompiledSelector out;
    std::string trimmed = trimAscii(selector);
    if (trimmed.empty()) return out;

    // Handle top-level comma-separated selector list (e.g. querySelector("div, .card"))
    auto parts = splitTopLevelCommas(trimmed);
    if (parts.size() > 1) {
        out.alternatives.reserve(parts.size());
        int max_spec = 0;
        for (const auto& p : parts) {
            CompiledSelector alt = compileSelector(p);
            if (alt.valid) {
                max_spec = std::max(max_spec, alt.specificity);
                out.alternatives.push_back(std::move(alt));
            }
        }
        out.specificity = max_spec;
        out.valid = !out.alternatives.empty();
        return out;
    }

    // Split complex selector into left-to-right (compound, combinator_after) segments
    // respecting (...), [...], and quotes.
    struct Seg {
        std::string text;
        CompiledCompoundSelector::Combinator comb_from_left = CompiledCompoundSelector::Combinator::None;
    };
    std::vector<Seg> segs;

    int paren_depth = 0;
    int bracket_depth = 0;
    char quote = '\0';
    size_t seg_start = 0;
    CompiledCompoundSelector::Combinator pending_comb = CompiledCompoundSelector::Combinator::None;

    const size_t n = trimmed.size();
    size_t i = 0;
    while (i < n) {
        char c = trimmed[i];
        if (quote != '\0') {
            if (c == '\\' && i + 1 < n) { i += 2; continue; }
            if (c == quote) quote = '\0';
            ++i;
            continue;
        }
        if (c == '\'' || c == '"') {
            quote = c;
            ++i;
            continue;
        }
        if (c == '(') { ++paren_depth; ++i; continue; }
        if (c == ')') { if (paren_depth > 0) --paren_depth; ++i; continue; }
        if (c == '[') { ++bracket_depth; ++i; continue; }
        if (c == ']') { if (bracket_depth > 0) --bracket_depth; ++i; continue; }

        if (paren_depth == 0 && bracket_depth == 0 &&
            (std::isspace(static_cast<unsigned char>(c)) || c == '>' || c == '+' || c == '~')) {
            std::string chunk = trimAscii(std::string_view(trimmed).substr(seg_start, i - seg_start));
            if (!chunk.empty()) {
                segs.push_back({std::move(chunk), pending_comb});
            }

            // Consume whitespace + optional explicit combinator + trailing whitespace
            CompiledCompoundSelector::Combinator next_comb = CompiledCompoundSelector::Combinator::Descendant;
            while (i < n && std::isspace(static_cast<unsigned char>(trimmed[i]))) ++i;
            if (i < n && (trimmed[i] == '>' || trimmed[i] == '+' || trimmed[i] == '~')) {
                if (trimmed[i] == '>') next_comb = CompiledCompoundSelector::Combinator::Child;
                else if (trimmed[i] == '+') next_comb = CompiledCompoundSelector::Combinator::Adjacent;
                else next_comb = CompiledCompoundSelector::Combinator::General;
                ++i;
                while (i < n && std::isspace(static_cast<unsigned char>(trimmed[i]))) ++i;
            }
            pending_comb = next_comb;
            seg_start = i;
            continue;
        }

        ++i;
    }
    if (seg_start < n) {
        std::string chunk = trimAscii(std::string_view(trimmed).substr(seg_start));
        if (!chunk.empty()) {
            segs.push_back({std::move(chunk), pending_comb});
        }
    }

    if (segs.empty()) return out;

    // Compile each segment and store RIGHT-TO-LEFT so compounds[0] is the subject!
    int spec_a = 0, spec_b = 0, spec_c = 0;
    out.compounds.reserve(segs.size());
    for (auto it = segs.rbegin(); it != segs.rend(); ++it) {
        CompiledCompoundSelector comp = compileCompound(it->text, spec_a, spec_b, spec_c, &parseNthExpression);
        comp.combinator_from_left = it->comb_from_left;
        out.compounds.push_back(std::move(comp));
    }
    out.specificity = (spec_a * 10000) + (spec_b * 100) + spec_c;
    out.valid = true;
    return out;
}

std::shared_ptr<const CompiledSelector> SelectorMatcher::compileSelectorShared(const std::string& selector) {
    return std::make_shared<const CompiledSelector>(compileSelector(selector));
}

const CompiledSelector& SelectorMatcher::getOrCompile(const std::string& selector) {
    auto it = compiled_cache_.find(selector);
    if (it != compiled_cache_.end()) {
        return it->second;
    }
    if (compiled_cache_.size() >= 1024) {
        compiled_cache_.clear();
    }
    auto [ins, _] = compiled_cache_.emplace(selector, compileSelector(selector));
    return ins->second;
}

bool SelectorMatcher::matches(const CompiledSelector& compiled, const DOMNodePtr& node,
                              bool ignore_pseudo_element) const {
    if (!node || !compiled.valid) return false;

    if (!compiled.alternatives.empty()) {
        for (const auto& alt : compiled.alternatives) {
            if (matches(alt, node, ignore_pseudo_element)) return true;
        }
        return false;
    }

    if (compiled.compounds.empty()) return false;
    return matchesChain(compiled, 0, node, ignore_pseudo_element);
}

bool SelectorMatcher::matches(const std::string& selector, DOMNodePtr node) {
    if (!node || selector.empty()) return false;
    return matches(getOrCompile(selector), node, false);
}

bool SelectorMatcher::matchesChain(const CompiledSelector& sel, size_t idx,
                                   const DOMNodePtr& node, bool ignore_pseudo_element) {
    const CompiledCompoundSelector& comp = sel.compounds[idx];
    if (!matchesCompound(comp, node, ignore_pseudo_element && idx == 0)) {
        return false;
    }

    if (idx + 1 >= sel.compounds.size()) {
        return true;
    }

    switch (comp.combinator_from_left) {
        case CompiledCompoundSelector::Combinator::Child: {
            auto parent = node->getParent();
            return parent && matchesChain(sel, idx + 1, parent, false);
        }
        case CompiledCompoundSelector::Combinator::Descendant: {
            auto cur = node->getParent();
            while (cur) {
                if (matchesChain(sel, idx + 1, cur, false)) return true;
                cur = cur->getParent();
            }
            return false;
        }
        case CompiledCompoundSelector::Combinator::Adjacent: {
            auto parent = node->getParent();
            if (!parent) return false;
            const auto& siblings = parent->getChildren();
            DOMNodePtr prev_elem;
            for (const auto& sib : siblings) {
                if (sib == node) {
                    return prev_elem && matchesChain(sel, idx + 1, prev_elem, false);
                }
                if (sib->getType() == DOMNode::NodeType::ELEMENT) {
                    prev_elem = sib;
                }
            }
            return false;
        }
        case CompiledCompoundSelector::Combinator::General: {
            auto parent = node->getParent();
            if (!parent) return false;
            const auto& siblings = parent->getChildren();
            for (const auto& sib : siblings) {
                if (sib == node) return false;
                if (sib->getType() == DOMNode::NodeType::ELEMENT &&
                    matchesChain(sel, idx + 1, sib, false)) {
                    return true;
                }
            }
            return false;
        }
        case CompiledCompoundSelector::Combinator::None:
        default:
            return true;
    }
}

bool SelectorMatcher::matchesClassToken(const std::string& cls, const DOMNodePtr& node) {
    const auto& attrs = node->getAttributes();
    auto it = attrs.find("class");
    if (it == attrs.end() || it->second.empty()) return false;

    const std::string& classes = it->second;
    const size_t n = classes.size();
    const size_t m = cls.size();
    size_t i = 0;
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(classes[i]))) ++i;
        size_t start = i;
        while (i < n && !std::isspace(static_cast<unsigned char>(classes[i]))) ++i;
        if (i - start == m && classes.compare(start, m, cls) == 0) {
            return true;
        }
    }
    return false;
}

bool SelectorMatcher::matchesPseudoElementName(const std::string& pseudo) {
    return pseudo == "before" || pseudo == "after" ||
           pseudo == "first-line" || pseudo == "first-letter" ||
           pseudo == "placeholder" || pseudo == "selection" ||
           pseudo == "marker" || pseudo == "backdrop";
}

bool SelectorMatcher::matchesCompound(const CompiledCompoundSelector& comp,
                                      const DOMNodePtr& node,
                                      bool ignore_pseudo_element) {
    if (!node) return false;

    // 1. Tag (fastest check)
    if (!comp.tag.empty() && comp.tag != "*") {
        if (node->getTagName() != comp.tag) return false;
    }

    // 2. ID
    if (!comp.id.empty()) {
        const auto& attrs = node->getAttributes();
        auto it = attrs.find("id");
        if (it == attrs.end() || it->second != comp.id) return false;
    }

    // 3. Classes
    for (const auto& cls : comp.classes) {
        if (!matchesClassToken(cls, node)) return false;
    }

    // 4. Attributes
    for (const auto& attr : comp.attributes) {
        if (!matchesAttribute(attr, node)) return false;
    }

    // 5. Pseudo-classes
    for (const auto& pc : comp.pseudo_classes) {
        if (!matchesPseudoClass(pc, node)) return false;
    }

    // 6. Pseudo-element
    if (!ignore_pseudo_element && !comp.pseudo_element.empty()) {
        if (!matchesPseudoElementName(comp.pseudo_element)) return false;
    }

    return true;
}

bool SelectorMatcher::matchesAttribute(const CompiledAttributeSelector& attr, const DOMNodePtr& node) {
    const auto& attrs = node->getAttributes();
    auto it = attrs.find(attr.name);
    if (it == attrs.end()) return false;

    if (attr.op == CompiledAttributeSelector::Op::Exists) return true;

    const std::string& actual = it->second;
    const std::string& expected = attr.value;

    switch (attr.op) {
        case CompiledAttributeSelector::Op::Equals:
            return actual == expected;
        case CompiledAttributeSelector::Op::WordMatch: {
            if (expected.empty()) return false;
            const size_t n = actual.size();
            const size_t m = expected.size();
            size_t i = 0;
            while (i < n) {
                while (i < n && std::isspace(static_cast<unsigned char>(actual[i]))) ++i;
                size_t start = i;
                while (i < n && !std::isspace(static_cast<unsigned char>(actual[i]))) ++i;
                if (i - start == m && actual.compare(start, m, expected) == 0) return true;
            }
            return false;
        }
        case CompiledAttributeSelector::Op::DashMatch:
            return actual == expected ||
                   (actual.size() > expected.size() &&
                    actual.compare(0, expected.size(), expected) == 0 &&
                    actual[expected.size()] == '-');
        case CompiledAttributeSelector::Op::Prefix:
            return !expected.empty() && actual.compare(0, expected.size(), expected) == 0;
        case CompiledAttributeSelector::Op::Suffix:
            return !expected.empty() && actual.size() >= expected.size() &&
                   actual.compare(actual.size() - expected.size(), expected.size(), expected) == 0;
        case CompiledAttributeSelector::Op::Substring:
            return !expected.empty() && actual.find(expected) != std::string::npos;
        case CompiledAttributeSelector::Op::Exists:
            return true;
    }
    return false;
}

bool SelectorMatcher::matchesNth(int a, int b, int index_1based) {
    if (a == 0) return index_1based == b;
    const int diff = index_1based - b;
    return (diff % a == 0) && (diff / a >= 0);
}

bool SelectorMatcher::matchesPseudoClass(const CompiledPseudoClass& pc, const DOMNodePtr& node) {
    using Kind = CompiledPseudoClass::Kind;
    switch (pc.kind) {
        case Kind::Root: {
            auto parent = node->getParent();
            return node->getType() == DOMNode::NodeType::ELEMENT &&
                   (!parent || parent->getType() == DOMNode::NodeType::DOCUMENT);
        }
        case Kind::FirstChild: {
            auto parent = node->getParent();
            if (!parent) return false;
            for (const auto& child : parent->getChildren()) {
                if (child->getType() == DOMNode::NodeType::ELEMENT) return child == node;
            }
            return false;
        }
        case Kind::LastChild: {
            auto parent = node->getParent();
            if (!parent) return false;
            const auto& children = parent->getChildren();
            for (auto it = children.rbegin(); it != children.rend(); ++it) {
                if ((*it)->getType() == DOMNode::NodeType::ELEMENT) return *it == node;
            }
            return false;
        }
        case Kind::OnlyChild: {
            auto parent = node->getParent();
            if (!parent) return false;
            int count = 0;
            for (const auto& child : parent->getChildren()) {
                if (child->getType() == DOMNode::NodeType::ELEMENT) {
                    if (++count > 1) return false;
                }
            }
            return count == 1;
        }
        case Kind::Empty: {
            for (const auto& child : node->getChildren()) {
                if (child->getType() == DOMNode::NodeType::ELEMENT) return false;
                if (child->getType() == DOMNode::NodeType::TEXT && !child->getTextContent().empty()) {
                    return false;
                }
            }
            return true;
        }
        case Kind::NthChild: {
            auto parent = node->getParent();
            if (!parent) return false;
            int index = 1;
            for (const auto& child : parent->getChildren()) {
                if (child->getType() == DOMNode::NodeType::ELEMENT) {
                    if (child == node) return matchesNth(pc.nth_a, pc.nth_b, index);
                    ++index;
                }
            }
            return false;
        }
        case Kind::NthLastChild: {
            auto parent = node->getParent();
            if (!parent) return false;
            int total = 0, node_index = 0;
            for (const auto& child : parent->getChildren()) {
                if (child->getType() == DOMNode::NodeType::ELEMENT) {
                    ++total;
                    if (child == node) node_index = total;
                }
            }
            return node_index > 0 && matchesNth(pc.nth_a, pc.nth_b, total - node_index + 1);
        }
        case Kind::NthOfType: {
            auto parent = node->getParent();
            if (!parent) return false;
            const std::string& tag = node->getTagName();
            int index = 1;
            for (const auto& child : parent->getChildren()) {
                if (child->getTagName() == tag) {
                    if (child == node) return matchesNth(pc.nth_a, pc.nth_b, index);
                    ++index;
                }
            }
            return false;
        }
        case Kind::NthLastOfType: {
            auto parent = node->getParent();
            if (!parent) return false;
            const std::string& tag = node->getTagName();
            const auto& children = parent->getChildren();
            int rev_index = 0;
            for (auto it = children.rbegin(); it != children.rend(); ++it) {
                if ((*it)->getTagName() == tag) {
                    ++rev_index;
                    if (*it == node) return matchesNth(pc.nth_a, pc.nth_b, rev_index);
                }
            }
            return false;
        }
        case Kind::FirstOfType: {
            auto parent = node->getParent();
            if (!parent) return false;
            const std::string& tag = node->getTagName();
            for (const auto& child : parent->getChildren()) {
                if (child->getTagName() == tag) return child == node;
            }
            return false;
        }
        case Kind::LastOfType: {
            auto parent = node->getParent();
            if (!parent) return false;
            const std::string& tag = node->getTagName();
            const auto& children = parent->getChildren();
            for (auto it = children.rbegin(); it != children.rend(); ++it) {
                if ((*it)->getTagName() == tag) return *it == node;
            }
            return false;
        }
        case Kind::OnlyOfType: {
            auto parent = node->getParent();
            if (!parent) return false;
            const std::string& tag = node->getTagName();
            int count = 0;
            for (const auto& child : parent->getChildren()) {
                if (child->getTagName() == tag) {
                    if (++count > 1) return false;
                }
            }
            return count == 1;
        }
        case Kind::Not: {
            for (const auto& sub : pc.sub_selectors) {
                if (sub.valid && !sub.compounds.empty() && matchesChain(sub, 0, node, false)) {
                    return false;
                }
            }
            return true;
        }
        case Kind::Is:
        case Kind::Where: {
            for (const auto& sub : pc.sub_selectors) {
                if (sub.valid && !sub.compounds.empty() && matchesChain(sub, 0, node, false)) {
                    return true;
                }
            }
            return false;
        }
        case Kind::Has: {
            std::function<bool(const DOMNodePtr&)> checkDesc = [&](const DOMNodePtr& n) -> bool {
                for (const auto& child : n->getChildren()) {
                    if (child->getType() == DOMNode::NodeType::ELEMENT) {
                        for (const auto& sub : pc.sub_selectors) {
                            if (sub.valid && !sub.compounds.empty() && matchesChain(sub, 0, child, false)) {
                                return true;
                            }
                        }
                        if (checkDesc(child)) return true;
                    }
                }
                return false;
            };
            return checkDesc(node);
        }
        case Kind::Checked: return node->hasAttribute("checked");
        case Kind::Disabled: return node->hasAttribute("disabled");
        case Kind::Enabled: return !node->hasAttribute("disabled");
        case Kind::Required: return node->hasAttribute("required");
        case Kind::Optional: return !node->hasAttribute("required");
        case Kind::ReadOnly: return node->hasAttribute("readonly");
        case Kind::ReadWrite: return !node->hasAttribute("readonly");
        case Kind::PlaceholderShown:
            return node->hasAttribute("placeholder") && node->getAttribute("value").empty();
        case Kind::Indeterminate: {
            if (node->getTagName() != "input") return false;
            std::string type = node->getAttribute("type");
            if (type == "checkbox") return node->hasAttribute("indeterminate");
            if (type == "radio") {
                std::string name = node->getAttribute("name");
                if (name.empty()) return false;
                auto parent = node->getParent();
                if (!parent) return false;
                std::vector<DOMNodePtr> stack{parent};
                while (!stack.empty()) {
                    auto cur = stack.back();
                    stack.pop_back();
                    for (const auto& child : cur->getChildren()) {
                        if (child->getTagName() == "input" &&
                            child->getAttribute("type") == "radio" &&
                            child->getAttribute("name") == name &&
                            child->hasAttribute("checked")) {
                            return false;
                        }
                        stack.push_back(child);
                    }
                }
                return true;
            }
            return false;
        }
        case Kind::Dir:
            return pc.arg == node->getEffectiveDirection();
        case Kind::Link:
            return node->getTagName() == "a" && node->hasAttribute("href");
        case Kind::AnyLink: {
            const std::string& tag = node->getTagName();
            return (tag == "a" || tag == "area" || tag == "link") && node->hasAttribute("href");
        }
        case Kind::Target: {
            if (!node->hasAttribute("id")) return false;
            const std::string& frag = node->getCurrentFragment();
            return !frag.empty() && node->getAttribute("id") == frag;
        }
        case Kind::Hover: return node->isHovered();
        case Kind::Active: return node->isActive();
        case Kind::Focus: return node->isFocused();
        case Kind::FocusVisible: return node->isFocusVisible();
        case Kind::FocusWithin: {
            if (node->isFocused()) return true;
            std::function<bool(const DOMNodePtr&)> check = [&](const DOMNodePtr& n) -> bool {
                for (const auto& ch : n->getChildren()) {
                    if (ch->isFocused() || check(ch)) return true;
                }
                return false;
            };
            return check(node);
        }
        case Kind::Valid: return isElementValid(node);
        case Kind::Invalid: return !isElementValid(node);
        case Kind::Open: return node->getTagName() == "details" && node->hasAttribute("open");
        case Kind::Closed: return node->getTagName() == "details" && !node->hasAttribute("open");
        case Kind::Unknown:
        default:
            return false;
    }
}

std::vector<DOMNodePtr> SelectorMatcher::querySelectorAll(const std::string& selector, DOMNodePtr root) {
    std::vector<DOMNodePtr> result;
    if (!root || selector.empty()) return result;

    const CompiledSelector& compiled = getOrCompile(selector);
    if (!compiled.valid) return result;

    std::function<void(const DOMNodePtr&)> traverse = [&](const DOMNodePtr& node) {
        if (node->getType() == DOMNode::NodeType::ELEMENT && matches(compiled, node, false)) {
            result.push_back(node);
        }
        for (const auto& child : node->getChildren()) {
            traverse(child);
        }
    };

    for (const auto& child : root->getChildren()) {
        traverse(child);
    }
    return result;
}

DOMNodePtr SelectorMatcher::querySelector(const std::string& selector, DOMNodePtr root) {
    if (!root || selector.empty()) return nullptr;

    const CompiledSelector& compiled = getOrCompile(selector);
    if (!compiled.valid) return nullptr;

    std::function<DOMNodePtr(const DOMNodePtr&)> traverse = [&](const DOMNodePtr& node) -> DOMNodePtr {
        if (node->getType() == DOMNode::NodeType::ELEMENT && matches(compiled, node, false)) {
            return node;
        }
        for (const auto& child : node->getChildren()) {
            if (auto found = traverse(child)) return found;
        }
        return nullptr;
    };

    for (const auto& child : root->getChildren()) {
        if (auto found = traverse(child)) return found;
    }
    return nullptr;
}

bool SelectorMatcher::elementMatches(const std::string& selector, DOMNodePtr element) {
    return matches(selector, std::move(element));
}

DOMNodePtr SelectorMatcher::closest(const std::string& selector, DOMNodePtr element) {
    if (!element || selector.empty()) return nullptr;
    const CompiledSelector& compiled = getOrCompile(selector);
    if (!compiled.valid) return nullptr;

    DOMNodePtr current = std::move(element);
    while (current) {
        if (matches(compiled, current, false)) return current;
        current = current->getParent();
    }
    return nullptr;
}

} // namespace dong::dom
