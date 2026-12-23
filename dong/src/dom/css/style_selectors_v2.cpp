#include "style_v2.hpp"

#include <algorithm>

namespace dong::dom {

namespace {

inline uint64_t splitmix64(uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

bool matchWhitespaceIncludedWord(std::string_view list, std::string_view word) noexcept {
    if (word.empty()) return false;
    for (char c : word) {
        if (css_detail::isAsciiSpace(c)) return false;
    }
    size_t i = 0;
    const size_t n = list.size();
    while (i < n) {
        while (i < n && css_detail::isAsciiSpace(list[i])) ++i;
        if (i >= n) break;
        const size_t s = i;
        while (i < n && !css_detail::isAsciiSpace(list[i])) ++i;
        if (list.substr(s, i - s) == word) return true;
    }
    return false;
}

bool matchAttr(const DOMArena& arena, DongNodeHandle node, const AttrSelector& as) noexcept {
    std::string_view val;
    if (arena.getAttr(node, as.name, &val) != DONG_RESULT_OK) return false;
    if (as.op == AttrMatchOp::Exists) return true;
    const std::string_view target = arena.atoms().resolve(as.value);
    switch (as.op) {
    case AttrMatchOp::Equals:
        return val == target;
    case AttrMatchOp::Prefix:
        return !target.empty() && val.starts_with(target);
    case AttrMatchOp::Suffix:
        return !target.empty() && val.ends_with(target);
    case AttrMatchOp::Substring:
        return !target.empty() && val.find(target) != std::string_view::npos;
    case AttrMatchOp::Includes:
        return matchWhitespaceIncludedWord(val, target);
    case AttrMatchOp::DashMatch:
        return val == target ||
               (val.size() > target.size() && val.starts_with(target) && val[target.size()] == '-');
    case AttrMatchOp::Exists:
        return true;
    }
    return false;
}

int32_t elementChildOrdinal(const DOMArena& arena, DongNodeHandle node, bool of_type) noexcept {
    const ElementData* self_e = arena.getElement(node);
    if (!self_e) return 0;
    int32_t idx = 1;
    DongNodeHandle prev = arena.prevSibling(node);
    while (prev.index != 0) {
        if (arena.nodeKind(prev) == DONG_NODE_ELEMENT) {
            if (!of_type) {
                ++idx;
            } else {
                const ElementData* pe = arena.getElement(prev);
                if (pe && pe->tag == self_e->tag) ++idx;
            }
        }
        prev = arena.prevSibling(prev);
    }
    return idx;
}

bool matchNthRule(int32_t idx, const NthSelector& r) noexcept {
    if (idx < 1) return false;
    if (r.a == 0) return idx == r.b;
    const int32_t diff = idx - r.b;
    if ((diff % r.a) != 0) return false;
    return (diff / r.a) >= 0;
}

bool parseNthExpression(std::string_view expr, NthSelector* out) noexcept {
    if (!out) return false;
    expr = css_detail::trimSpace(expr);
    if (expr.empty()) return false;
    if (css_detail::eqIgnoreCase(expr, "odd")) {
        out->a = 2;
        out->b = 1;
        return true;
    }
    if (css_detail::eqIgnoreCase(expr, "even")) {
        out->a = 2;
        out->b = 0;
        return true;
    }

    // Strip spaces around '+' / '-' after 'n' (e.g. "2n + 1", "-n + 3") into compact buffer.
    std::string compact;
    compact.reserve(expr.size());
    for (char ch : expr) {
        if (!css_detail::isAsciiSpace(ch)) {
            compact.push_back(css_detail::asciiLower(ch));
        }
    }
    if (compact.empty()) return false;

    const size_t n_pos = compact.find('n');
    if (n_pos == std::string::npos) {
        int32_t b = 0;
        if (!css_detail::parseIntExact(compact, &b)) return false;
        out->a = 0;
        out->b = b;
        return true;
    }

    const std::string_view a_part(compact.data(), n_pos);
    const std::string_view b_part(compact.data() + n_pos + 1, compact.size() - n_pos - 1);

    int32_t a = 1;
    if (a_part.empty() || a_part == "+") {
        a = 1;
    } else if (a_part == "-") {
        a = -1;
    } else if (!css_detail::parseIntExact(a_part, &a)) {
        return false;
    }

    int32_t b = 0;
    if (!b_part.empty()) {
        if ((b_part.front() != '+' && b_part.front() != '-') ||
            !css_detail::parseIntExact(b_part, &b)) {
            return false;
        }
    }
    out->a = a;
    out->b = b;
    return true;
}

bool matchPseudoClass(const DOMArena& arena, DongNodeHandle node, uint16_t mask) noexcept {
    if (mask == kPseudoNone) return true;
    const ElementData* e = arena.getElement(node);
    if (!e) return false;
    if ((mask & kPseudoHover) && !(e->state_flags & kElemStateHover)) return false;
    if ((mask & kPseudoFocus) && !(e->state_flags & kElemStateFocus)) return false;
    if ((mask & kPseudoFocusVisible) && !(e->state_flags & kElemStateFocusVisible)) return false;
    if ((mask & kPseudoActive) && !(e->state_flags & kElemStateActive)) return false;
    if ((mask & kPseudoDisabled) && !(e->state_flags & kElemStateDisabled)) return false;
    if ((mask & kPseudoChecked) && !(e->state_flags & kElemStateChecked)) return false;
    if (mask & kPseudoFirstChild) {
        DongNodeHandle prev = arena.prevSibling(node);
        while (prev.index != 0) {
            if (arena.nodeKind(prev) == DONG_NODE_ELEMENT) return false;
            prev = arena.prevSibling(prev);
        }
    }
    if (mask & kPseudoLastChild) {
        DongNodeHandle next = arena.nextSibling(node);
        while (next.index != 0) {
            if (arena.nodeKind(next) == DONG_NODE_ELEMENT) return false;
            next = arena.nextSibling(next);
        }
    }
    if (mask & kPseudoFirstOfType) {
        DongNodeHandle prev = arena.prevSibling(node);
        while (prev.index != 0) {
            if (arena.nodeKind(prev) == DONG_NODE_ELEMENT) {
                const ElementData* pe = arena.getElement(prev);
                if (pe && pe->tag == e->tag) return false;
            }
            prev = arena.prevSibling(prev);
        }
    }
    if (mask & kPseudoLastOfType) {
        DongNodeHandle next = arena.nextSibling(node);
        while (next.index != 0) {
            if (arena.nodeKind(next) == DONG_NODE_ELEMENT) {
                const ElementData* ne = arena.getElement(next);
                if (ne && ne->tag == e->tag) return false;
            }
            next = arena.nextSibling(next);
        }
    }
    if (mask & kPseudoEmpty) {
        // Selectors 4 §14.5: comments, pseudo-elements, and 0-length text nodes do not affect :empty.
        for (DongNodeHandle ch = arena.firstChild(node); ch.index != 0; ch = arena.nextSibling(ch)) {
            const DongNodeKind ck = arena.nodeKind(ch);
            if (ck == DONG_NODE_ELEMENT) return false;
            if (ck == DONG_NODE_TEXT) {
                std::string_view tv;
                if (arena.getText(ch, &tv) == DONG_RESULT_OK && !tv.empty()) return false;
            }
        }
    }
    if (mask & kPseudoRoot) {
        const DongNodeHandle p = arena.parent(node);
        if (p.index != 0 && arena.nodeKind(p) != DONG_NODE_DOCUMENT) return false;
    }
    return true;
}

bool matchStepRecursive(const DOMArena& arena,
                        DongNodeHandle node,
                        const CompiledSelector& sel,
                        size_t step_idx) noexcept;

bool matchesStep(const DOMArena& arena, DongNodeHandle node, const SelectorStep& step) noexcept {
    const ElementData* e = arena.getElement(node);
    if (!e) return false;
    if (step.tag != DONG_ATOM_INVALID && e->tag != step.tag) return false;
    if (step.id != DONG_ATOM_INVALID && e->id_atom != step.id) return false;
    for (DongAtomId cls : step.classes) {
        if (!arena.hasClass(node, cls)) return false;
    }
    for (const AttrSelector& attr : step.attrs) {
        if (!matchAttr(arena, node, attr)) return false;
    }
    if (!matchPseudoClass(arena, node, step.pseudo_mask)) return false;
    if (!step.nth_rules.empty()) {
        int32_t cached_child_idx = -1;
        int32_t cached_type_idx = -1;
        for (const NthSelector& nr : step.nth_rules) {
            int32_t ord = 0;
            if (nr.of_type) {
                if (cached_type_idx < 0) cached_type_idx = elementChildOrdinal(arena, node, true);
                ord = cached_type_idx;
            } else {
                if (cached_child_idx < 0) cached_child_idx = elementChildOrdinal(arena, node, false);
                ord = cached_child_idx;
            }
            if (!matchNthRule(ord, nr)) return false;
        }
    }
    for (const CompiledSelector& neg : step.not_selectors) {
        if (neg.pseudo_element != DONG_PSEUDO_NONE) continue;
        if (!neg.steps.empty() && matchStepRecursive(arena, node, neg, 0)) return false;
    }
    for (const auto& grp : step.is_groups) {
        bool any_match = false;
        for (const CompiledSelector& cand : grp) {
            if (cand.pseudo_element != DONG_PSEUDO_NONE) continue;
            if (!cand.steps.empty() && matchStepRecursive(arena, node, cand, 0)) {
                any_match = true;
                break;
            }
        }
        if (!any_match) return false;
    }
    return true;
}

bool matchStepRecursive(const DOMArena& arena,
                        DongNodeHandle node,
                        const CompiledSelector& sel,
                        size_t step_idx) noexcept {
    if (!matchesStep(arena, node, sel.steps[step_idx])) return false;
    if (step_idx + 1 >= sel.steps.size()) return true;

    const SelectorCombinator comb = sel.steps[step_idx + 1].combinator;
    switch (comb) {
    case SelectorCombinator::Child: {
        const DongNodeHandle p = arena.parent(node);
        return p.index != 0 && arena.nodeKind(p) == DONG_NODE_ELEMENT &&
               matchStepRecursive(arena, p, sel, step_idx + 1);
    }
    case SelectorCombinator::Descendant: {
        DongNodeHandle p = arena.parent(node);
        while (p.index != 0) {
            if (arena.nodeKind(p) == DONG_NODE_ELEMENT &&
                matchStepRecursive(arena, p, sel, step_idx + 1)) {
                return true;
            }
            p = arena.parent(p);
        }
        return false;
    }
    case SelectorCombinator::NextSibling: {
        DongNodeHandle prev = arena.prevSibling(node);
        while (prev.index != 0 && arena.nodeKind(prev) != DONG_NODE_ELEMENT) {
            prev = arena.prevSibling(prev);
        }
        return prev.index != 0 && matchStepRecursive(arena, prev, sel, step_idx + 1);
    }
    case SelectorCombinator::SubsequentSibling: {
        DongNodeHandle prev = arena.prevSibling(node);
        while (prev.index != 0) {
            if (arena.nodeKind(prev) == DONG_NODE_ELEMENT &&
                matchStepRecursive(arena, prev, sel, step_idx + 1)) {
                return true;
            }
            prev = arena.prevSibling(prev);
        }
        return false;
    }
    case SelectorCombinator::None:
        return true;
    }
    return false;
}

void addSpec(uint32_t& spec_id, uint32_t& spec_cls, uint32_t& spec_tag, uint32_t packed) noexcept {
    spec_id = std::min<uint32_t>(255u, spec_id + ((packed >> 16) & 0xFFu));
    spec_cls = std::min<uint32_t>(255u, spec_cls + ((packed >> 8) & 0xFFu));
    spec_tag = std::min<uint32_t>(255u, spec_tag + (packed & 0xFFu));
}

bool parseSingleSelector(std::string_view text, AtomTable& atoms, CompiledSelector* out) {
    text = css_detail::trimSpace(text);
    if (text.empty()) return false;

    std::vector<SelectorStep> ltr;
    uint32_t spec_id = 0, spec_cls = 0, spec_tag = 0;
    uint8_t pseudo_elem = DONG_PSEUDO_NONE;

    size_t i = 0;
    const size_t n = text.size();
    SelectorCombinator pending_comb = SelectorCombinator::None;

    while (i < n) {
        i = css_detail::skipWsAndComments(text, i);
        if (i >= n) break;

        if (!ltr.empty() && pending_comb == SelectorCombinator::None) {
            pending_comb = SelectorCombinator::Descendant;
        }
        if (text[i] == '>' || text[i] == '+' || text[i] == '~') {
            if (text[i] == '>') pending_comb = SelectorCombinator::Child;
            else if (text[i] == '+') pending_comb = SelectorCombinator::NextSibling;
            else pending_comb = SelectorCombinator::SubsequentSibling;
            ++i;
            i = css_detail::skipWsAndComments(text, i);
            if (i >= n) return false;
        }

        SelectorStep step{};
        step.combinator = pending_comb;
        pending_comb = SelectorCombinator::None;

        bool parsed_any = false;
        while (i < n) {
            const char c = text[i];
            if (css_detail::isAsciiSpace(c) || c == '>' || c == '+' || c == '~') break;
            if (c == '/' && i + 1 < n && text[i + 1] == '*') {
                i = css_detail::skipWsAndComments(text, i);
                continue;
            }

            if (c == '*') {
                step.universal = 1;
                ++i;
                parsed_any = true;
            } else if (c == '#') {
                ++i;
                const size_t s = i;
                while (i < n && css_detail::isIdentChar(text[i])) ++i;
                if (i == s) return false;
                step.id = atoms.intern(text.substr(s, i - s));
                if (spec_id < 255) ++spec_id;
                parsed_any = true;
            } else if (c == '.') {
                ++i;
                const size_t s = i;
                while (i < n && css_detail::isIdentChar(text[i])) ++i;
                if (i == s) return false;
                step.classes.push_back(atoms.intern(text.substr(s, i - s)));
                if (spec_cls < 255) ++spec_cls;
                parsed_any = true;
            } else if (c == '[') {
                ++i;
                i = css_detail::skipWsAndComments(text, i);
                const size_t ns = i;
                while (i < n && css_detail::isIdentChar(text[i])) ++i;
                if (i == ns) return false;
                AttrSelector as{};
                as.name = atoms.internAsciiLower(text.substr(ns, i - ns));
                i = css_detail::skipWsAndComments(text, i);
                if (i < n && text[i] != ']') {
                    if (text[i] == '=') {
                        as.op = AttrMatchOp::Equals;
                        ++i;
                    } else if (i + 1 < n && text[i + 1] == '=') {
                        if (text[i] == '^') as.op = AttrMatchOp::Prefix;
                        else if (text[i] == '$') as.op = AttrMatchOp::Suffix;
                        else if (text[i] == '*') as.op = AttrMatchOp::Substring;
                        else if (text[i] == '~') as.op = AttrMatchOp::Includes;
                        else if (text[i] == '|') as.op = AttrMatchOp::DashMatch;
                        else return false;
                        i += 2;
                    } else {
                        return false;
                    }
                    i = css_detail::skipWsAndComments(text, i);
                    std::string_view val;
                    if (i < n && (text[i] == '"' || text[i] == '\'')) {
                        const char q = text[i++];
                        const size_t vs = i;
                        while (i < n && text[i] != q) ++i;
                        val = text.substr(vs, i - vs);
                        if (i < n) ++i;
                    } else {
                        const size_t vs = i;
                        while (i < n && !css_detail::isAsciiSpace(text[i]) && text[i] != ']') ++i;
                        val = text.substr(vs, i - vs);
                    }
                    as.value = atoms.intern(val);
                    i = css_detail::skipWsAndComments(text, i);
                    // Ignore optional case-sensitivity modifier `[attr="v" i]` / `s`.
                    if (i < n && (text[i] == 'i' || text[i] == 'I' || text[i] == 's' || text[i] == 'S')) {
                        const size_t after_mod = css_detail::skipWsAndComments(text, i + 1);
                        if (after_mod < n && text[after_mod] == ']') i = after_mod;
                    }
                }
                if (i >= n || text[i] != ']') return false;
                ++i;
                step.attrs.push_back(as);
                if (spec_cls < 255) ++spec_cls;
                parsed_any = true;
            } else if (c == ':') {
                ++i;
                bool is_double = false;
                if (i < n && text[i] == ':') {
                    is_double = true;
                    ++i;
                }
                const size_t ps = i;
                while (i < n && css_detail::isIdentChar(text[i])) ++i;
                const std::string_view pname = text.substr(ps, i - ps);
                if (pname.empty()) return false;

                if (!is_double && i < n && text[i] == '(') {
                    // Functional pseudo-class: :not(...), :is(...), :where(...), :nth-child(...), :nth-of-type(...)
                    ++i;
                    const size_t arg_start = i;
                    int pdepth = 1;
                    char quote = '\0';
                    while (i < n && pdepth > 0) {
                        const char pc = text[i];
                        if (quote != '\0') {
                            if (pc == '\\' && i + 1 < n) { i += 2; continue; }
                            if (pc == quote) quote = '\0';
                        } else if (pc == '\'' || pc == '"') {
                            quote = pc;
                        } else if (pc == '(') {
                            ++pdepth;
                        } else if (pc == ')') {
                            --pdepth;
                        }
                        ++i;
                    }
                    if (pdepth != 0) return false;
                    const std::string_view arg_sv = text.substr(arg_start, (i - 1) - arg_start);

                    if (css_detail::eqIgnoreCase(pname, "not")) {
                        std::vector<CompiledSelector> inner_sels;
                        if (!parseSelectorList(arg_sv, atoms, inner_sels) || inner_sels.empty()) {
                            return false;
                        }
                        uint32_t max_spec = 0;
                        for (auto& isel : inner_sels) {
                            max_spec = std::max(max_spec, isel.specificity);
                            step.not_selectors.push_back(std::move(isel));
                        }
                        addSpec(spec_id, spec_cls, spec_tag, max_spec);
                    } else if (css_detail::eqIgnoreCase(pname, "is") ||
                               css_detail::eqIgnoreCase(pname, "matches") ||
                               css_detail::eqIgnoreCase(pname, "where")) {
                        const bool is_where = css_detail::eqIgnoreCase(pname, "where");
                        std::vector<CompiledSelector> inner_sels;
                        if (!parseSelectorList(arg_sv, atoms, inner_sels) || inner_sels.empty()) {
                            return false;
                        }
                        uint32_t max_spec = 0;
                        for (const auto& isel : inner_sels) {
                            max_spec = std::max(max_spec, isel.specificity);
                        }
                        step.is_groups.push_back(std::move(inner_sels));
                        if (!is_where) {
                            addSpec(spec_id, spec_cls, spec_tag, max_spec);
                        }
                    } else if (css_detail::eqIgnoreCase(pname, "nth-child") ||
                               css_detail::eqIgnoreCase(pname, "nth-of-type")) {
                        NthSelector nr{};
                        if (!parseNthExpression(arg_sv, &nr)) return false;
                        nr.of_type = css_detail::eqIgnoreCase(pname, "nth-of-type") ? 1u : 0u;
                        step.nth_rules.push_back(nr);
                        if (spec_cls < 255) ++spec_cls;
                    } else {
                        return false;
                    }
                    parsed_any = true;
                } else if (is_double) {
                    if (css_detail::eqIgnoreCase(pname, "before")) pseudo_elem = DONG_PSEUDO_BEFORE;
                    else if (css_detail::eqIgnoreCase(pname, "after")) pseudo_elem = DONG_PSEUDO_AFTER;
                    else if (css_detail::eqIgnoreCase(pname, "marker")) pseudo_elem = DONG_PSEUDO_MARKER;
                    else if (css_detail::eqIgnoreCase(pname, "placeholder")) pseudo_elem = DONG_PSEUDO_PLACEHOLDER;
                    else if (css_detail::eqIgnoreCase(pname, "selection")) pseudo_elem = DONG_PSEUDO_SELECTION;
                    else if (css_detail::eqIgnoreCase(pname, "backdrop")) pseudo_elem = DONG_PSEUDO_BACKDROP;
                    else return false;
                    if (spec_tag < 255) ++spec_tag;
                    parsed_any = true;
                } else {
                    if (css_detail::eqIgnoreCase(pname, "hover")) step.pseudo_mask |= kPseudoHover;
                    else if (css_detail::eqIgnoreCase(pname, "focus")) step.pseudo_mask |= kPseudoFocus;
                    else if (css_detail::eqIgnoreCase(pname, "focus-visible")) step.pseudo_mask |= kPseudoFocusVisible;
                    else if (css_detail::eqIgnoreCase(pname, "focus-within")) step.pseudo_mask |= kPseudoFocus;
                    else if (css_detail::eqIgnoreCase(pname, "active")) step.pseudo_mask |= kPseudoActive;
                    else if (css_detail::eqIgnoreCase(pname, "disabled")) step.pseudo_mask |= kPseudoDisabled;
                    else if (css_detail::eqIgnoreCase(pname, "checked")) step.pseudo_mask |= kPseudoChecked;
                    else if (css_detail::eqIgnoreCase(pname, "first-child")) step.pseudo_mask |= kPseudoFirstChild;
                    else if (css_detail::eqIgnoreCase(pname, "last-child")) step.pseudo_mask |= kPseudoLastChild;
                    else if (css_detail::eqIgnoreCase(pname, "only-child")) {
                        step.pseudo_mask |= (kPseudoFirstChild | kPseudoLastChild);
                    }
                    else if (css_detail::eqIgnoreCase(pname, "first-of-type")) step.pseudo_mask |= kPseudoFirstOfType;
                    else if (css_detail::eqIgnoreCase(pname, "last-of-type")) step.pseudo_mask |= kPseudoLastOfType;
                    else if (css_detail::eqIgnoreCase(pname, "only-of-type")) {
                        step.pseudo_mask |= (kPseudoFirstOfType | kPseudoLastOfType);
                    }
                    else if (css_detail::eqIgnoreCase(pname, "empty")) step.pseudo_mask |= kPseudoEmpty;
                    else if (css_detail::eqIgnoreCase(pname, "root")) step.pseudo_mask |= kPseudoRoot;
                    else if (css_detail::eqIgnoreCase(pname, "before")) {
                        pseudo_elem = DONG_PSEUDO_BEFORE;
                        if (spec_tag < 255) ++spec_tag;
                        parsed_any = true;
                        continue;
                    }
                    else if (css_detail::eqIgnoreCase(pname, "after")) {
                        pseudo_elem = DONG_PSEUDO_AFTER;
                        if (spec_tag < 255) ++spec_tag;
                        parsed_any = true;
                        continue;
                    }
                    else return false;
                    if (spec_cls < 255) ++spec_cls;
                    parsed_any = true;
                }
            } else if (css_detail::isIdentChar(c)) {
                const size_t ts = i;
                while (i < n && css_detail::isIdentChar(text[i])) ++i;
                step.tag = atoms.internAsciiLower(text.substr(ts, i - ts));
                if (spec_tag < 255) ++spec_tag;
                parsed_any = true;
            } else {
                return false;
            }
        }
        if (!parsed_any) return false;
        ltr.push_back(std::move(step));

        const size_t after = css_detail::skipWsAndComments(text, i);
        if (after < n && text[after] != '>' && text[after] != '+' && text[after] != '~') {
            pending_comb = SelectorCombinator::Descendant;
        }
        i = after;
    }

    if (ltr.empty()) return false;

    CompiledSelector res{};
    res.steps.resize(ltr.size());
    for (size_t k = 0; k < ltr.size(); ++k) {
        const size_t src_idx = ltr.size() - 1 - k;
        res.steps[k] = std::move(ltr[src_idx]);
        if (k == 0) {
            res.steps[k].combinator = SelectorCombinator::None;
        } else {
            res.steps[k].combinator = ltr[src_idx + 1].combinator;
        }
    }

    // Build ancestor Bloom filter mask over mandatory outer ancestor atoms (Descendant / Child chains).
    bool in_ancestor_chain = true;
    for (size_t k = 1; k < res.steps.size(); ++k) {
        const SelectorStep& st = res.steps[k];
        if (st.combinator == SelectorCombinator::Descendant ||
            st.combinator == SelectorCombinator::Child) {
            if (in_ancestor_chain) {
                if (st.tag != DONG_ATOM_INVALID) {
                    res.ancestor_bloom_mask |= AncestorBloomFilter::hashAtomMask(st.tag);
                }
                if (st.id != DONG_ATOM_INVALID) {
                    res.ancestor_bloom_mask |= AncestorBloomFilter::hashAtomMask(st.id);
                }
                for (DongAtomId cls : st.classes) {
                    res.ancestor_bloom_mask |= AncestorBloomFilter::hashAtomMask(cls);
                }
            }
        } else {
            in_ancestor_chain = false;
        }
    }

    res.specificity = (spec_id << 16) | (spec_cls << 8) | spec_tag;
    res.pseudo_element = pseudo_elem;
    *out = std::move(res);
    return true;
}

} // namespace

// ============================================================================
// AncestorBloomFilter & public selector entry points
// ============================================================================

uint64_t AncestorBloomFilter::hashAtomMask(DongAtomId atom) noexcept {
    if (atom == DONG_ATOM_INVALID) return 0;
    const uint64_t h = splitmix64(static_cast<uint64_t>(atom));
    return (uint64_t{1} << (h & 63u)) | (uint64_t{1} << ((h >> 6) & 63u));
}

void AncestorBloomFilter::addElement(const DOMArena& arena, DongNodeHandle node) noexcept {
    const ElementData* e = arena.getElement(node);
    if (!e) return;
    if (e->tag != DONG_ATOM_INVALID) addAtom(e->tag);
    if (e->id_atom != DONG_ATOM_INVALID) addAtom(e->id_atom);
    for (DongAtomId cls : arena.classes(node)) {
        addAtom(cls);
    }
}

bool parseSelectorList(std::string_view text, AtomTable& atoms, std::vector<CompiledSelector>& out) {
    size_t i = 0;
    const size_t n = text.size();
    bool any = false;
    while (i < n) {
        const size_t start = i;
        char quote = '\0';
        int bracket = 0;
        int paren = 0;
        while (i < n) {
            const char c = text[i];
            if (quote != '\0') {
                if (c == '\\' && i + 1 < n) { i += 2; continue; }
                if (c == quote) quote = '\0';
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < n && text[i + 1] == '*') {
                i += 2;
                while (i + 1 < n && !(text[i] == '*' && text[i + 1] == '/')) ++i;
                i = (i + 1 < n) ? i + 2 : n;
                continue;
            }
            if (c == '"' || c == '\'') { quote = c; ++i; continue; }
            if (c == '[') { ++bracket; ++i; continue; }
            if (c == ']' && bracket > 0) { --bracket; ++i; continue; }
            if (c == '(') { ++paren; ++i; continue; }
            if (c == ')' && paren > 0) { --paren; ++i; continue; }
            if (c == ',' && bracket == 0 && paren == 0) break;
            ++i;
        }
        CompiledSelector sel;
        if (parseSingleSelector(text.substr(start, i - start), atoms, &sel)) {
            out.push_back(std::move(sel));
            any = true;
        }
        if (i < n && text[i] == ',') ++i;
    }
    return any;
}

bool matchesSelector(const DOMArena& arena,
                     DongNodeHandle node,
                     const CompiledSelector& sel,
                     AncestorBloomFilter ancestor_bloom) noexcept {
    if (sel.steps.empty() || sel.pseudo_element != DONG_PSEUDO_NONE) return false;
    if (sel.ancestor_bloom_mask != 0 && ancestor_bloom.bits != 0 &&
        !ancestor_bloom.mayContain(sel.ancestor_bloom_mask)) {
        return false;
    }
    return matchStepRecursive(arena, node, sel, 0);
}

namespace css_detail {

bool matchSelectorIgnoringPseudoElem(const DOMArena& arena,
                                     DongNodeHandle node,
                                     const CompiledSelector& sel) noexcept {
    if (sel.steps.empty()) return false;
    return matchStepRecursive(arena, node, sel, 0);
}

} // namespace css_detail

} // namespace dong::dom
