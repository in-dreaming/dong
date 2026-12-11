#include "style_engine.hpp"
#include "style_engine_internal.hpp"
#include "../dom/dom_node.hpp"
#include <algorithm>

namespace dong::dom {

static bool hasGeneratedContent(const ComputedStyle& style) {
    if (!style.isExplicitlySet(CSSPropertyId::Content) || !style.hasRare()) {
        return false;
    }
    const auto& r = style.rare();
    // `content: none/normal` clears content_raw/tokens.
    if (!r.content_raw.empty()) return true;
    if (!r.content_tokens.empty()) return true;
    return !r.content.empty();
}

void StyleEngine::processPseudoElements(DOMNodePtr node) {
    if (!node || node->getType() != DOMNode::NodeType::ELEMENT) return;

    struct PseudoRuleRef {
        const CSSRule* rule = nullptr;
    };

    auto ruleLess = [](const PseudoRuleRef& a, const PseudoRuleRef& b) {
        if (a.rule->specificity != b.rule->specificity) return a.rule->specificity < b.rule->specificity;
        return a.rule->source_order < b.rule->source_order;
    };

    std::vector<PseudoRuleRef> before_rules;
    std::vector<PseudoRuleRef> after_rules;
    std::vector<PseudoRuleRef> marker_rules;
    std::vector<PseudoRuleRef> placeholder_rules;
    std::vector<PseudoRuleRef> selection_rules;
    std::vector<PseudoRuleRef> backdrop_rules;

    if (index_dirty_) {
        rebuildRuleIndex();
    }

    const std::string& tag = node->getTagName();

    for (const auto& rule : all_rules_) {
        const auto& compiled = rule.compiled_selector;
        if (!compiled || !compiled->hasPseudoElement()) continue;

        const std::string& pt = compiled->pseudoElement();
        if (pt == "before") {
            if (matcher_.matches(*compiled, node, /*ignore_pseudo_element=*/true)) {
                before_rules.push_back(PseudoRuleRef{&rule});
            }
        } else if (pt == "after") {
            if (matcher_.matches(*compiled, node, /*ignore_pseudo_element=*/true)) {
                after_rules.push_back(PseudoRuleRef{&rule});
            }
        } else if (pt == "marker") {
            if (tag == "li" && matcher_.matches(*compiled, node, /*ignore_pseudo_element=*/true)) {
                marker_rules.push_back(PseudoRuleRef{&rule});
            }
        } else if (pt == "placeholder") {
            if ((tag == "input" || tag == "textarea") &&
                matcher_.matches(*compiled, node, /*ignore_pseudo_element=*/true)) {
                placeholder_rules.push_back(PseudoRuleRef{&rule});
            }
        } else if (pt == "selection") {
            if (matcher_.matches(*compiled, node, /*ignore_pseudo_element=*/true)) {
                selection_rules.push_back(PseudoRuleRef{&rule});
            }
        } else if (pt == "backdrop") {
            if (tag == "dialog" && matcher_.matches(*compiled, node, /*ignore_pseudo_element=*/true)) {
                backdrop_rules.push_back(PseudoRuleRef{&rule});
            }
        }
    }

    auto applyPseudoRules = [&](const std::vector<PseudoRuleRef>& rules, ComputedStyle& target) {
        std::vector<PseudoRuleRef> sorted = rules;
        std::sort(sorted.begin(), sorted.end(), ruleLess);

        // Cascade custom properties, then normal decls, then !important decls
        for (const auto& rr : sorted) {
            style_engine_internal::applyCustomPropertyDecls(rr.rule->declarations, target, false);
        }
        for (const auto& rr : sorted) {
            style_engine_internal::applyCustomPropertyDecls(rr.rule->declarations, target, true);
        }
        for (const auto& rr : sorted) {
            style_engine_internal::applyRuleDeclarations(rr.rule->declarations, target, false);
        }
        for (const auto& rr : sorted) {
            style_engine_internal::applyRuleDeclarations(rr.rule->declarations, target, true);
        }
    };

    auto buildPseudoStyle = [&](const std::vector<PseudoRuleRef>& rules) -> std::pair<bool, ComputedStyle> {
        if (rules.empty()) return {false, ComputedStyle{}};

        // Pseudo-elements inherit from their originating element (CoW rare_ shared until mutated).
        ComputedStyle s = node->getComputedStyle();
        // Counters are not inherited; keep them off the pseudo so we don't double-apply.
        if (s.hasRare() && (!s.rare().counter_resets.empty() || !s.rare().counter_increments.empty())) {
            auto& r = s.mutRare();
            r.counter_resets.clear();
            r.counter_increments.clear();
        }
        // Clear inherited explicitly_set_bits_ so only the pseudo rule's own declarations count.
        s.clearExplicitlySet();
        s.important_bits_.reset();

        applyPseudoRules(rules, s);
        return {true, std::move(s)};
    };

    bool has_before = false;
    bool has_after = false;
    bool has_marker = !marker_rules.empty();
    bool has_placeholder = !placeholder_rules.empty();
    bool has_selection = !selection_rules.empty();
    ComputedStyle before_style;
    ComputedStyle after_style;
    ComputedStyle selection_style;

    {
        auto r = buildPseudoStyle(before_rules);
        has_before = r.first;
        if (has_before) before_style = std::move(r.second);
    }
    {
        auto r = buildPseudoStyle(after_rules);
        has_after = r.first;
        if (has_after) after_style = std::move(r.second);
    }
    {
        auto r = buildPseudoStyle(selection_rules);
        has_selection = r.first;
        if (has_selection) selection_style = std::move(r.second);
    }

    // UA stylesheet: <q> elements get open-quote/close-quote pseudo-elements by default.
    if (tag == "q") {
        if (!has_before) {
            before_style = node->getComputedStyle();
            before_style.clearExplicitlySet();
            auto& r = before_style.mutRare();
            r.counter_resets.clear();
            r.counter_increments.clear();
            ComputedStyle::ContentToken t;
            t.type = ComputedStyle::ContentToken::Type::OpenQuote;
            r.content_tokens = {t};
            before_style.markExplicitlySet(CSSPropertyId::Content);
            has_before = true;
        }
        if (!has_after) {
            after_style = node->getComputedStyle();
            after_style.clearExplicitlySet();
            auto& r = after_style.mutRare();
            r.counter_resets.clear();
            r.counter_increments.clear();
            ComputedStyle::ContentToken t;
            t.type = ComputedStyle::ContentToken::Type::CloseQuote;
            r.content_tokens = {t};
            after_style.markExplicitlySet(CSSPropertyId::Content);
            has_after = true;
        }
    }

    // Create ::before pseudo-element if needed
    if (has_before && hasGeneratedContent(before_style)) {
        if (!before_style.isExplicitlySet(CSSPropertyId::Display)) {
            before_style.setDisplay(CSSDisplay::Inline);
        }
        style_engine_internal::applyLogicalProperties(before_style);
        auto pseudo = createPseudoElement(node, "before");
        if (pseudo) {
            const auto& br = before_style.rare();
            const std::string fallback_text = !br.content.empty() ? br.content : br.content_raw;
            pseudo->getComputedStyle() = std::move(before_style);
            pseudo->getComputedStyle().is_pseudo_element = true;
            pseudo->getComputedStyle().pseudo_type = CSSPseudoType::Before;
            pseudo->setTextContent(fallback_text);
            node->setPseudoBefore(pseudo);
        }
    } else {
        node->setPseudoBefore(nullptr);
    }

    // Create ::after pseudo-element if needed
    if (has_after && hasGeneratedContent(after_style)) {
        if (!after_style.isExplicitlySet(CSSPropertyId::Display)) {
            after_style.setDisplay(CSSDisplay::Inline);
        }
        style_engine_internal::applyLogicalProperties(after_style);
        auto pseudo = createPseudoElement(node, "after");
        if (pseudo) {
            pseudo->getComputedStyle() = std::move(after_style);
            pseudo->getComputedStyle().is_pseudo_element = true;
            pseudo->getComputedStyle().pseudo_type = CSSPseudoType::After;
            node->setPseudoAfter(pseudo);
        }
    } else {
        node->setPseudoAfter(nullptr);
    }

    // Create ::marker pseudo-element for <li> elements
    if (tag == "li") {
        const auto& node_style = node->getComputedStyle();
        const bool needs_marker = (node_style.list_style_type != CSSListStyleType::None);
        if (needs_marker) {
            auto pseudo = createPseudoElement(node, "marker");
            if (pseudo) {
                pseudo->getComputedStyle() = node_style;
                if (has_marker) {
                    applyPseudoRules(marker_rules, pseudo->getComputedStyle());
                }
                pseudo->getComputedStyle().is_pseudo_element = true;
                pseudo->getComputedStyle().pseudo_type = CSSPseudoType::Marker;
                node->setPseudoMarker(pseudo);
            }
        } else {
            node->setPseudoMarker(nullptr);
        }
    }

    // Create ::placeholder pseudo-element for <input> and <textarea>
    if (tag == "input" || tag == "textarea") {
        const bool has_placeholder_attr = node->hasAttribute("placeholder");
        const bool value_is_empty = !node->hasAttribute("value") || node->getAttribute("value").empty();

        if (has_placeholder_attr && value_is_empty) {
            auto pseudo = createPseudoElement(node, "placeholder");
            if (pseudo) {
                pseudo->getComputedStyle() = node->getComputedStyle();
                if (has_placeholder) {
                    applyPseudoRules(placeholder_rules, pseudo->getComputedStyle());
                }
                pseudo->getComputedStyle().is_pseudo_element = true;
                pseudo->getComputedStyle().pseudo_type = CSSPseudoType::Placeholder;
                const std::string ph_text = node->getAttribute("placeholder");
                pseudo->getComputedStyle().mutRare().content = ph_text;
                pseudo->setTextContent(ph_text);
                node->setPseudoPlaceholder(pseudo);
            }
        } else {
            node->setPseudoPlaceholder(nullptr);
        }
    }

    // Create ::selection pseudo-element
    if (has_selection) {
        auto pseudo = createPseudoElement(node, "selection");
        if (pseudo) {
            pseudo->getComputedStyle() = std::move(selection_style);
            pseudo->getComputedStyle().is_pseudo_element = true;
            pseudo->getComputedStyle().pseudo_type = CSSPseudoType::Selection;
            node->setPseudoSelection(pseudo);
        }
    } else {
        node->setPseudoSelection(nullptr);
    }

    // Create ::backdrop pseudo-element for <dialog>
    if (tag == "dialog" && !backdrop_rules.empty()) {
        auto [has_backdrop_style, backdrop_style] = buildPseudoStyle(backdrop_rules);
        if (has_backdrop_style) {
            auto pseudo = createPseudoElement(node, "backdrop");
            if (pseudo) {
                pseudo->getComputedStyle() = std::move(backdrop_style);
                pseudo->getComputedStyle().is_pseudo_element = true;
                pseudo->getComputedStyle().pseudo_type = CSSPseudoType::Backdrop;
                node->setPseudoBackdrop(pseudo);
            }
        }
    } else if (tag == "dialog") {
        node->setPseudoBackdrop(nullptr);
    }
}

DOMNodePtr StyleEngine::createPseudoElement(DOMNodePtr parent, const std::string& pseudo_type) {
    if (!parent) return nullptr;

    auto pseudo = std::make_shared<DOMNode>(DOMNode::NodeType::ELEMENT, "::" + pseudo_type);
    pseudo->getComputedStyle() = parent->getComputedStyle();
    return pseudo;
}

} // namespace dong::dom
