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
        case CSSPropertyId::BorderWidth:
            mark(CSSPropertyId::BorderTopWidth);
            mark(CSSPropertyId::BorderRightWidth);
            mark(CSSPropertyId::BorderBottomWidth);
            mark(CSSPropertyId::BorderLeftWidth);
            break;
        case CSSPropertyId::BorderStyle:
            mark(CSSPropertyId::BorderTopStyle);
            mark(CSSPropertyId::BorderRightStyle);
            mark(CSSPropertyId::BorderBottomStyle);
            mark(CSSPropertyId::BorderLeftStyle);
            break;
        case CSSPropertyId::BorderColor:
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
        case CSSPropertyId::BorderInline:
            mark(CSSPropertyId::BorderInlineStart);
            mark(CSSPropertyId::BorderInlineEnd);
            mark(CSSPropertyId::BorderInlineStartWidth);
            mark(CSSPropertyId::BorderInlineEndWidth);
            mark(CSSPropertyId::BorderInlineStartStyle);
            mark(CSSPropertyId::BorderInlineEndStyle);
            mark(CSSPropertyId::BorderInlineStartColor);
            mark(CSSPropertyId::BorderInlineEndColor);
            break;
        case CSSPropertyId::BorderBlock:
            mark(CSSPropertyId::BorderBlockStart);
            mark(CSSPropertyId::BorderBlockEnd);
            mark(CSSPropertyId::BorderBlockStartWidth);
            mark(CSSPropertyId::BorderBlockEndWidth);
            mark(CSSPropertyId::BorderBlockStartStyle);
            mark(CSSPropertyId::BorderBlockEndStyle);
            mark(CSSPropertyId::BorderBlockStartColor);
            mark(CSSPropertyId::BorderBlockEndColor);
            break;
        case CSSPropertyId::BorderInlineStart:
            mark(CSSPropertyId::BorderInlineStartWidth);
            mark(CSSPropertyId::BorderInlineStartStyle);
            mark(CSSPropertyId::BorderInlineStartColor);
            break;
        case CSSPropertyId::BorderInlineEnd:
            mark(CSSPropertyId::BorderInlineEndWidth);
            mark(CSSPropertyId::BorderInlineEndStyle);
            mark(CSSPropertyId::BorderInlineEndColor);
            break;
        case CSSPropertyId::BorderBlockStart:
            mark(CSSPropertyId::BorderBlockStartWidth);
            mark(CSSPropertyId::BorderBlockStartStyle);
            mark(CSSPropertyId::BorderBlockStartColor);
            break;
        case CSSPropertyId::BorderBlockEnd:
            mark(CSSPropertyId::BorderBlockEndWidth);
            mark(CSSPropertyId::BorderBlockEndStyle);
            mark(CSSPropertyId::BorderBlockEndColor);
            break;
        case CSSPropertyId::Background:
            mark(CSSPropertyId::BackgroundColor);
            mark(CSSPropertyId::BackgroundImage);
            mark(CSSPropertyId::BackgroundSize);
            mark(CSSPropertyId::BackgroundRepeat);
            mark(CSSPropertyId::BackgroundPosition);
            mark(CSSPropertyId::BackgroundAttachment);
            mark(CSSPropertyId::BackgroundClip);
            mark(CSSPropertyId::BackgroundOrigin);
            break;
        case CSSPropertyId::Margin:
            mark(CSSPropertyId::MarginTop);
            mark(CSSPropertyId::MarginRight);
            mark(CSSPropertyId::MarginBottom);
            mark(CSSPropertyId::MarginLeft);
            break;
        case CSSPropertyId::MarginInline:
            mark(CSSPropertyId::MarginInlineStart);
            mark(CSSPropertyId::MarginInlineEnd);
            mark(CSSPropertyId::MarginLeft);
            mark(CSSPropertyId::MarginRight);
            break;
        case CSSPropertyId::MarginBlock:
            mark(CSSPropertyId::MarginBlockStart);
            mark(CSSPropertyId::MarginBlockEnd);
            mark(CSSPropertyId::MarginTop);
            mark(CSSPropertyId::MarginBottom);
            break;
        case CSSPropertyId::Padding:
            mark(CSSPropertyId::PaddingTop);
            mark(CSSPropertyId::PaddingRight);
            mark(CSSPropertyId::PaddingBottom);
            mark(CSSPropertyId::PaddingLeft);
            break;
        case CSSPropertyId::PaddingInline:
            mark(CSSPropertyId::PaddingInlineStart);
            mark(CSSPropertyId::PaddingInlineEnd);
            mark(CSSPropertyId::PaddingLeft);
            mark(CSSPropertyId::PaddingRight);
            break;
        case CSSPropertyId::PaddingBlock:
            mark(CSSPropertyId::PaddingBlockStart);
            mark(CSSPropertyId::PaddingBlockEnd);
            mark(CSSPropertyId::PaddingTop);
            mark(CSSPropertyId::PaddingBottom);
            break;
        case CSSPropertyId::Inset:
            mark(CSSPropertyId::Top);
            mark(CSSPropertyId::Right);
            mark(CSSPropertyId::Bottom);
            mark(CSSPropertyId::Left);
            break;
        case CSSPropertyId::InsetInline:
            mark(CSSPropertyId::Left);
            mark(CSSPropertyId::Right);
            break;
        case CSSPropertyId::InsetBlock:
            mark(CSSPropertyId::Top);
            mark(CSSPropertyId::Bottom);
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
            mark(CSSPropertyId::TextDecorationColor);
            mark(CSSPropertyId::TextDecorationStyle);
            mark(CSSPropertyId::TextDecorationThickness);
            break;
        case CSSPropertyId::TextDecorationLine:
            mark(CSSPropertyId::TextDecoration);
            break;
        case CSSPropertyId::Flex:
            mark(CSSPropertyId::FlexGrow);
            mark(CSSPropertyId::FlexShrink);
            mark(CSSPropertyId::FlexBasis);
            break;
        case CSSPropertyId::FlexFlow:
            mark(CSSPropertyId::FlexDirection);
            mark(CSSPropertyId::FlexWrap);
            break;
        case CSSPropertyId::PlaceItems:
            mark(CSSPropertyId::AlignItems);
            mark(CSSPropertyId::JustifyItems);
            break;
        case CSSPropertyId::PlaceContent:
            mark(CSSPropertyId::AlignContent);
            mark(CSSPropertyId::JustifyContent);
            break;
        case CSSPropertyId::PlaceSelf:
            mark(CSSPropertyId::AlignSelf);
            mark(CSSPropertyId::JustifySelf);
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
