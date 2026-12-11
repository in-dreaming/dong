#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dong::dom {

class DOMNode;
using DOMNodePtr = std::shared_ptr<DOMNode>;

// Legacy selector token (kept for StyleEngine helper compatibility)
struct SelectorPart {
    enum class Type {
        ELEMENT,
        CLASS,
        ID,
        ATTRIBUTE,
        PSEUDO_CLASS,
        PSEUDO_ELEMENT,
        COMBINATOR
    };

    Type type;
    std::string value;
    std::string combinator;
    std::string argument;
};

// Precompiled attribute selector [name op value]
struct CompiledAttributeSelector {
    enum class Op : uint8_t {
        Exists,     // [attr]
        Equals,     // [attr=val]
        WordMatch,  // [attr~=val]
        DashMatch,  // [attr|=val]
        Prefix,     // [attr^=val]
        Suffix,     // [attr$=val]
        Substring   // [attr*=val]
    };

    std::string name;
    std::string value;
    Op op = Op::Exists;
};

struct CompiledSelector;

// Precompiled pseudo-class selector (:hover, :nth-child(2n+1), :not(.a, .b), etc.)
struct CompiledPseudoClass {
    enum class Kind : uint8_t {
        Root,
        FirstChild,
        LastChild,
        OnlyChild,
        Empty,
        NthChild,
        NthLastChild,
        NthOfType,
        NthLastOfType,
        FirstOfType,
        LastOfType,
        OnlyOfType,
        Not,
        Is,
        Where,
        Has,
        Checked,
        Disabled,
        Enabled,
        Required,
        Optional,
        ReadOnly,
        ReadWrite,
        PlaceholderShown,
        Indeterminate,
        Dir,
        Link,
        AnyLink,
        Target,
        Hover,
        Active,
        Focus,
        FocusVisible,
        FocusWithin,
        Valid,
        Invalid,
        Open,
        Closed,
        Unknown
    };

    Kind kind = Kind::Unknown;
    int nth_a = 0;
    int nth_b = 0;
    std::string arg;
    std::vector<CompiledSelector> sub_selectors; // precompiled :not/:is/:where/:has
};

// Precompiled compound selector (e.g. div.card#main[data-x="1"]:hover::before)
struct CompiledCompoundSelector {
    enum class Combinator : uint8_t {
        None,       // leftmost compound
        Descendant, // ' '
        Child,      // '>'
        Adjacent,   // '+'
        General     // '~'
    };

    // Combinator connecting the compound to our left (compounds[i+1]) to this compound (compounds[i]).
    Combinator combinator_from_left = Combinator::None;
    std::string tag;           // empty or "*" matches any tag; otherwise lowercased tag name
    std::string id;            // empty if no #id
    std::vector<std::string> classes;
    std::vector<CompiledAttributeSelector> attributes;
    std::vector<CompiledPseudoClass> pseudo_classes;
    std::string pseudo_element; // "before", "after", "marker", "placeholder", "selection", "backdrop", etc.
};

// Precompiled right-to-left Selector AST stored inside CSSRule at stylesheet parse time.
struct CompiledSelector {
    // Stored right-to-left: compounds[0] is the subject (rightmost), compounds[1..] walk left.
    std::vector<CompiledCompoundSelector> compounds;
    // Non-empty when compiled from a top-level comma-separated selector list (e.g. "a, .b").
    std::vector<CompiledSelector> alternatives;
    int specificity = 0;
    bool valid = false;

    bool isSelectorList() const { return !alternatives.empty(); }

    bool hasPseudoElement() const {
        return !compounds.empty() && !compounds[0].pseudo_element.empty();
    }

    const std::string& pseudoElement() const {
        static const std::string kEmpty;
        return compounds.empty() ? kEmpty : compounds[0].pseudo_element;
    }
};

// Selector matcher - matches precompiled or string CSS selectors against DOM nodes
class SelectorMatcher {
public:
    SelectorMatcher() = default;

    // Compile selector string into right-to-left AST (done once per rule at stylesheet parse time)
    static CompiledSelector compileSelector(const std::string& selector);
    static std::shared_ptr<const CompiledSelector> compileSelectorShared(const std::string& selector);

    // Fast path: match precompiled selector AST (zero tokenization/allocations)
    bool matches(const CompiledSelector& compiled, const DOMNodePtr& node,
                 bool ignore_pseudo_element = false) const;

    // String path: compiles via bounded cache and dispatches to precompiled matcher
    bool matches(const std::string& selector, DOMNodePtr node);

    // DOM query helpers
    std::vector<DOMNodePtr> querySelectorAll(const std::string& selector, DOMNodePtr root);
    DOMNodePtr querySelector(const std::string& selector, DOMNodePtr root);
    bool elementMatches(const std::string& selector, DOMNodePtr element);
    DOMNodePtr closest(const std::string& selector, DOMNodePtr element);

private:
    static bool matchesChain(const CompiledSelector& sel, size_t idx,
                             const DOMNodePtr& node, bool ignore_pseudo_element);
    static bool matchesCompound(const CompiledCompoundSelector& comp,
                                const DOMNodePtr& node, bool ignore_pseudo_element);
    static bool matchesAttribute(const CompiledAttributeSelector& attr, const DOMNodePtr& node);
    static bool matchesPseudoClass(const CompiledPseudoClass& pc, const DOMNodePtr& node);
    static bool matchesClassToken(const std::string& cls, const DOMNodePtr& node);
    static bool matchesPseudoElementName(const std::string& pseudo);
    static bool matchesNth(int a, int b, int index_1based);
    static std::pair<int, int> parseNthExpression(const std::string& expr);

    const CompiledSelector& getOrCompile(const std::string& selector);

    // Bounded cache for string-based matches()/querySelector() calls
    std::unordered_map<std::string, CompiledSelector> compiled_cache_;
};

} // namespace dong::dom
