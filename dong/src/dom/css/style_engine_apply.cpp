#include "style_engine_internal.hpp"
#include "css_parser.hpp"

#include <string>

namespace dong::dom::style_engine_internal {

void markPropertyFlags(ComputedStyle& style, CSSPropertyId id, bool mark_important) {
    auto mark = [&](CSSPropertyId p) {
        style.markExplicitlySet(p);
        if (mark_important) {
            style.markImportant(p);
        }
    };

    mark(id);

    switch (id) {
        case CSSPropertyId::Font:
            mark(CSSPropertyId::FontFamily);
            mark(CSSPropertyId::FontSize);
            mark(CSSPropertyId::FontWeight);
            mark(CSSPropertyId::FontStyle);
            mark(CSSPropertyId::FontVariant);
            mark(CSSPropertyId::LineHeight);
            break;
        case CSSPropertyId::Border:
            mark(CSSPropertyId::BorderWidth);
            mark(CSSPropertyId::BorderStyle);
            mark(CSSPropertyId::BorderColor);
            mark(CSSPropertyId::BorderTopWidth);
            mark(CSSPropertyId::BorderRightWidth);
            mark(CSSPropertyId::BorderBottomWidth);
            mark(CSSPropertyId::BorderLeftWidth);
            mark(CSSPropertyId::BorderTopStyle);
            mark(CSSPropertyId::BorderRightStyle);
            mark(CSSPropertyId::BorderBottomStyle);
            mark(CSSPropertyId::BorderLeftStyle);
            mark(CSSPropertyId::BorderTopColor);
            mark(CSSPropertyId::BorderRightColor);
            mark(CSSPropertyId::BorderBottomColor);
            mark(CSSPropertyId::BorderLeftColor);
            break;
        case CSSPropertyId::BorderTop:
            mark(CSSPropertyId::BorderTopWidth);
            mark(CSSPropertyId::BorderTopStyle);
            mark(CSSPropertyId::BorderTopColor);
            break;
        case CSSPropertyId::BorderRight:
            mark(CSSPropertyId::BorderRightWidth);
            mark(CSSPropertyId::BorderRightStyle);
            mark(CSSPropertyId::BorderRightColor);
            break;
        case CSSPropertyId::BorderBottom:
            mark(CSSPropertyId::BorderBottomWidth);
            mark(CSSPropertyId::BorderBottomStyle);
            mark(CSSPropertyId::BorderBottomColor);
            break;
        case CSSPropertyId::BorderLeft:
            mark(CSSPropertyId::BorderLeftWidth);
            mark(CSSPropertyId::BorderLeftStyle);
            mark(CSSPropertyId::BorderLeftColor);
            break;
        case CSSPropertyId::Background:
            mark(CSSPropertyId::BackgroundColor);
            break;
        case CSSPropertyId::Margin:
            mark(CSSPropertyId::MarginTop);
            mark(CSSPropertyId::MarginRight);
            mark(CSSPropertyId::MarginBottom);
            mark(CSSPropertyId::MarginLeft);
            break;
        case CSSPropertyId::Padding:
            mark(CSSPropertyId::PaddingTop);
            mark(CSSPropertyId::PaddingRight);
            mark(CSSPropertyId::PaddingBottom);
            mark(CSSPropertyId::PaddingLeft);
            break;
        case CSSPropertyId::Inset:
            mark(CSSPropertyId::Top);
            mark(CSSPropertyId::Right);
            mark(CSSPropertyId::Bottom);
            mark(CSSPropertyId::Left);
            break;
        case CSSPropertyId::Overflow:
            mark(CSSPropertyId::OverflowX);
            mark(CSSPropertyId::OverflowY);
            break;
        case CSSPropertyId::OverscrollBehavior:
            mark(CSSPropertyId::OverscrollBehaviorX);
            mark(CSSPropertyId::OverscrollBehaviorY);
            break;
        case CSSPropertyId::ListStyle:
            mark(CSSPropertyId::ListStyleType);
            mark(CSSPropertyId::ListStylePosition);
            mark(CSSPropertyId::ListStyleImage);
            break;
        case CSSPropertyId::WordWrap:
            mark(CSSPropertyId::OverflowWrap);
            break;
        case CSSPropertyId::BorderRadius:
            mark(CSSPropertyId::BorderTopLeftRadius);
            mark(CSSPropertyId::BorderTopRightRadius);
            mark(CSSPropertyId::BorderBottomLeftRadius);
            mark(CSSPropertyId::BorderBottomRightRadius);
            break;
        case CSSPropertyId::TextDecoration:
            mark(CSSPropertyId::TextDecorationLine);
            break;
        case CSSPropertyId::TextDecorationLine:
            mark(CSSPropertyId::TextDecoration);
            break;
        case CSSPropertyId::Flex:
            mark(CSSPropertyId::FlexGrow);
            mark(CSSPropertyId::FlexShrink);
            mark(CSSPropertyId::FlexBasis);
            break;
        case CSSPropertyId::Gap:
        case CSSPropertyId::GridGap:
            mark(CSSPropertyId::RowGap);
            mark(CSSPropertyId::ColumnGap);
            break;
        case CSSPropertyId::Outline:
            mark(CSSPropertyId::OutlineWidth);
            mark(CSSPropertyId::OutlineStyle);
            mark(CSSPropertyId::OutlineColor);
            break;
        case CSSPropertyId::Mask:
        case CSSPropertyId::WebkitMask:
            mark(CSSPropertyId::MaskImage);
            mark(CSSPropertyId::MaskMode);
            mark(CSSPropertyId::MaskRepeat);
            mark(CSSPropertyId::MaskPosition);
            mark(CSSPropertyId::MaskSize);
            mark(CSSPropertyId::MaskClip);
            break;
        case CSSPropertyId::WebkitMaskImage:
            mark(CSSPropertyId::MaskImage);
            break;
        case CSSPropertyId::BorderImage:
            mark(CSSPropertyId::BorderImageSource);
            mark(CSSPropertyId::BorderImageSlice);
            mark(CSSPropertyId::BorderImageWidth);
            mark(CSSPropertyId::BorderImageRepeat);
            mark(CSSPropertyId::BorderImageFill);
            break;
        default:
            break;
    }
}

void applyCustomPropertyDecls(const std::vector<CSSPropertyDecl>& decls,
                              ComputedStyle& computed,
                              bool important_only) {
    for (const auto& d : decls) {
        if (!d.isCustom()) continue;
        if (d.isImportant() != important_only) continue;

        std::string final_val = d.value;
        // If redefining a custom property in terms of an inherited/prior value (e.g. --x: calc(var(--x) + 4px)),
        // expand against the current variable map before overwriting.
        if (d.hasVar()) {
            const CSSVariables* vars = computed.getVariablesIfAny();
            if (vars) {
                final_val = vars->resolveVarReferences(d.value);
            } else {
                final_val = CSSVariables().resolveVarReferences(d.value);
            }
        }
        computed.getVariables().set(d.custom_name, final_val);
        if (important_only) {
            computed.markImportant(d.custom_name);
        }
    }
}

void applyRuleDeclarations(const std::vector<CSSPropertyDecl>& decls,
                           ComputedStyle& computed,
                           bool important_only) {
    for (const auto& d : decls) {
        if (d.isCustom() || d.id == CSSPropertyId::Invalid) continue;
        if (d.isImportant() != important_only) continue;

        if (d.hasVar()) {
            const CSSVariables* vars = computed.getVariablesIfAny();
            std::string resolved = vars
                ? vars->resolveVarReferences(d.value)
                : CSSVariables().resolveVarReferences(d.value);
            if (resolved.empty()) continue;
            CSSParser::applyProperty(d.id, resolved, computed);
        } else {
            CSSParser::applyProperty(d.id, d.value, computed);
        }

        markPropertyFlags(computed, d.id, important_only);
    }
}

} // namespace dong::dom::style_engine_internal
