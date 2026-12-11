#pragma once

#include "computed_style.hpp"
#include "css_parser.hpp"
#include <memory>
#include <vector>

namespace dong::dom {
class DOMNode;
using DOMNodePtr = std::shared_ptr<DOMNode>;
} // namespace dong::dom

namespace dong::dom::style_engine_internal {

void applyLogicalProperties(ComputedStyle& style);
void resolveTextAlignForDirection(ComputedStyle& style);

// Marks explicitly-set (and optionally !important) bits for a property and its shorthand longhands.
void markPropertyFlags(ComputedStyle& style, CSSPropertyId id, bool mark_important);

// Applies CSS custom property (--*) declarations from a declaration list (normal or !important pass).
void applyCustomPropertyDecls(const std::vector<CSSPropertyDecl>& decls,
                              ComputedStyle& computed,
                              bool important_only);

// Applies standard property declarations from a declaration list (normal or !important pass),
// expanding var() references against computed.getVariablesIfAny().
void applyRuleDeclarations(const std::vector<CSSPropertyDecl>& decls,
                           ComputedStyle& computed,
                           bool important_only);

void applyInlineStyleAttributeIfAny(DOMNodePtr node);
void applyPresentationalAttributesIfAny(DOMNodePtr node);
void applyDirAttributeIfAny(DOMNodePtr node);

} // namespace dong::dom::style_engine_internal
