#include "computed_style.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <unordered_map>

namespace dong::dom {

namespace {

struct PropEntry {
    CSSPropertyId id;
    std::string_view name;
};

constexpr PropEntry kPropertyTable[] = {
    {CSSPropertyId::Display, "display"},
    {CSSPropertyId::Position, "position"},
    {CSSPropertyId::Width, "width"},
    {CSSPropertyId::Height, "height"},
    {CSSPropertyId::MinWidth, "min-width"},
    {CSSPropertyId::MaxWidth, "max-width"},
    {CSSPropertyId::MinHeight, "min-height"},
    {CSSPropertyId::MaxHeight, "max-height"},
    {CSSPropertyId::AspectRatio, "aspect-ratio"},
    {CSSPropertyId::BoxSizing, "box-sizing"},

    {CSSPropertyId::Margin, "margin"},
    {CSSPropertyId::MarginTop, "margin-top"},
    {CSSPropertyId::MarginRight, "margin-right"},
    {CSSPropertyId::MarginBottom, "margin-bottom"},
    {CSSPropertyId::MarginLeft, "margin-left"},
    {CSSPropertyId::MarginInline, "margin-inline"},
    {CSSPropertyId::MarginInlineStart, "margin-inline-start"},
    {CSSPropertyId::MarginInlineEnd, "margin-inline-end"},
    {CSSPropertyId::MarginBlock, "margin-block"},
    {CSSPropertyId::MarginBlockStart, "margin-block-start"},
    {CSSPropertyId::MarginBlockEnd, "margin-block-end"},

    {CSSPropertyId::Padding, "padding"},
    {CSSPropertyId::PaddingTop, "padding-top"},
    {CSSPropertyId::PaddingRight, "padding-right"},
    {CSSPropertyId::PaddingBottom, "padding-bottom"},
    {CSSPropertyId::PaddingLeft, "padding-left"},
    {CSSPropertyId::PaddingInline, "padding-inline"},
    {CSSPropertyId::PaddingInlineStart, "padding-inline-start"},
    {CSSPropertyId::PaddingInlineEnd, "padding-inline-end"},
    {CSSPropertyId::PaddingBlock, "padding-block"},
    {CSSPropertyId::PaddingBlockStart, "padding-block-start"},
    {CSSPropertyId::PaddingBlockEnd, "padding-block-end"},

    {CSSPropertyId::Top, "top"},
    {CSSPropertyId::Right, "right"},
    {CSSPropertyId::Bottom, "bottom"},
    {CSSPropertyId::Left, "left"},
    {CSSPropertyId::Inset, "inset"},
    {CSSPropertyId::InsetInline, "inset-inline"},
    {CSSPropertyId::InsetBlock, "inset-block"},
    {CSSPropertyId::ZIndex, "z-index"},

    {CSSPropertyId::Color, "color"},
    {CSSPropertyId::Background, "background"},
    {CSSPropertyId::BackgroundColor, "background-color"},
    {CSSPropertyId::BackgroundImage, "background-image"},
    {CSSPropertyId::BackgroundSize, "background-size"},
    {CSSPropertyId::BackgroundRepeat, "background-repeat"},
    {CSSPropertyId::BackgroundPosition, "background-position"},
    {CSSPropertyId::BackgroundAttachment, "background-attachment"},
    {CSSPropertyId::BackgroundClip, "background-clip"},
    {CSSPropertyId::BackgroundOrigin, "background-origin"},
    {CSSPropertyId::ObjectFit, "object-fit"},
    {CSSPropertyId::ObjectPosition, "object-position"},
    {CSSPropertyId::ImageRendering, "image-rendering"},
    {CSSPropertyId::Opacity, "opacity"},
    {CSSPropertyId::ColorScheme, "color-scheme"},
    {CSSPropertyId::Isolation, "isolation"},

    {CSSPropertyId::Border, "border"},
    {CSSPropertyId::BorderWidth, "border-width"},
    {CSSPropertyId::BorderColor, "border-color"},
    {CSSPropertyId::BorderStyle, "border-style"},
    {CSSPropertyId::BorderTop, "border-top"},
    {CSSPropertyId::BorderRight, "border-right"},
    {CSSPropertyId::BorderBottom, "border-bottom"},
    {CSSPropertyId::BorderLeft, "border-left"},
    {CSSPropertyId::BorderTopWidth, "border-top-width"},
    {CSSPropertyId::BorderRightWidth, "border-right-width"},
    {CSSPropertyId::BorderBottomWidth, "border-bottom-width"},
    {CSSPropertyId::BorderLeftWidth, "border-left-width"},
    {CSSPropertyId::BorderTopColor, "border-top-color"},
    {CSSPropertyId::BorderRightColor, "border-right-color"},
    {CSSPropertyId::BorderBottomColor, "border-bottom-color"},
    {CSSPropertyId::BorderLeftColor, "border-left-color"},
    {CSSPropertyId::BorderTopStyle, "border-top-style"},
    {CSSPropertyId::BorderRightStyle, "border-right-style"},
    {CSSPropertyId::BorderBottomStyle, "border-bottom-style"},
    {CSSPropertyId::BorderLeftStyle, "border-left-style"},
    {CSSPropertyId::BorderInline, "border-inline"},
    {CSSPropertyId::BorderBlock, "border-block"},
    {CSSPropertyId::BorderInlineStart, "border-inline-start"},
    {CSSPropertyId::BorderInlineEnd, "border-inline-end"},
    {CSSPropertyId::BorderBlockStart, "border-block-start"},
    {CSSPropertyId::BorderBlockEnd, "border-block-end"},
    {CSSPropertyId::BorderInlineStartWidth, "border-inline-start-width"},
    {CSSPropertyId::BorderInlineEndWidth, "border-inline-end-width"},
    {CSSPropertyId::BorderBlockStartWidth, "border-block-start-width"},
    {CSSPropertyId::BorderBlockEndWidth, "border-block-end-width"},
    {CSSPropertyId::BorderInlineStartColor, "border-inline-start-color"},
    {CSSPropertyId::BorderInlineEndColor, "border-inline-end-color"},
    {CSSPropertyId::BorderBlockStartColor, "border-block-start-color"},
    {CSSPropertyId::BorderBlockEndColor, "border-block-end-color"},
    {CSSPropertyId::BorderInlineStartStyle, "border-inline-start-style"},
    {CSSPropertyId::BorderInlineEndStyle, "border-inline-end-style"},
    {CSSPropertyId::BorderBlockStartStyle, "border-block-start-style"},
    {CSSPropertyId::BorderBlockEndStyle, "border-block-end-style"},

    {CSSPropertyId::BorderRadius, "border-radius"},
    {CSSPropertyId::BorderTopLeftRadius, "border-top-left-radius"},
    {CSSPropertyId::BorderTopRightRadius, "border-top-right-radius"},
    {CSSPropertyId::BorderBottomLeftRadius, "border-bottom-left-radius"},
    {CSSPropertyId::BorderBottomRightRadius, "border-bottom-right-radius"},

    {CSSPropertyId::BorderImage, "border-image"},
    {CSSPropertyId::BorderImageSource, "border-image-source"},
    {CSSPropertyId::BorderImageSlice, "border-image-slice"},
    {CSSPropertyId::BorderImageWidth, "border-image-width"},
    {CSSPropertyId::BorderImageRepeat, "border-image-repeat"},
    {CSSPropertyId::BorderImageFill, "border-image-fill"},

    {CSSPropertyId::Mask, "mask"},
    {CSSPropertyId::WebkitMask, "-webkit-mask"},
    {CSSPropertyId::MaskImage, "mask-image"},
    {CSSPropertyId::WebkitMaskImage, "-webkit-mask-image"},
    {CSSPropertyId::MaskMode, "mask-mode"},
    {CSSPropertyId::MaskRepeat, "mask-repeat"},
    {CSSPropertyId::MaskPosition, "mask-position"},
    {CSSPropertyId::MaskSize, "mask-size"},
    {CSSPropertyId::MaskClip, "mask-clip"},

    {CSSPropertyId::Outline, "outline"},
    {CSSPropertyId::OutlineWidth, "outline-width"},
    {CSSPropertyId::OutlineColor, "outline-color"},
    {CSSPropertyId::OutlineStyle, "outline-style"},
    {CSSPropertyId::OutlineOffset, "outline-offset"},

    {CSSPropertyId::Overflow, "overflow"},
    {CSSPropertyId::OverflowX, "overflow-x"},
    {CSSPropertyId::OverflowY, "overflow-y"},
    {CSSPropertyId::OverscrollBehavior, "overscroll-behavior"},
    {CSSPropertyId::OverscrollBehaviorX, "overscroll-behavior-x"},
    {CSSPropertyId::OverscrollBehaviorY, "overscroll-behavior-y"},
    {CSSPropertyId::ScrollBehavior, "scroll-behavior"},
    {CSSPropertyId::Visibility, "visibility"},
    {CSSPropertyId::Cursor, "cursor"},

    {CSSPropertyId::BoxShadow, "box-shadow"},
    {CSSPropertyId::Filter, "filter"},
    {CSSPropertyId::BackdropFilter, "backdrop-filter"},
    {CSSPropertyId::MixBlendMode, "mix-blend-mode"},
    {CSSPropertyId::BackgroundBlendMode, "background-blend-mode"},
    {CSSPropertyId::ClipPath, "clip-path"},

    {CSSPropertyId::Font, "font"},
    {CSSPropertyId::FontFamily, "font-family"},
    {CSSPropertyId::FontSize, "font-size"},
    {CSSPropertyId::FontWeight, "font-weight"},
    {CSSPropertyId::FontStyle, "font-style"},
    {CSSPropertyId::FontVariant, "font-variant"},
    {CSSPropertyId::TextAlign, "text-align"},
    {CSSPropertyId::TextAlignLast, "text-align-last"},
    {CSSPropertyId::TextDecoration, "text-decoration"},
    {CSSPropertyId::TextDecorationLine, "text-decoration-line"},
    {CSSPropertyId::TextDecorationColor, "text-decoration-color"},
    {CSSPropertyId::TextDecorationStyle, "text-decoration-style"},
    {CSSPropertyId::TextDecorationThickness, "text-decoration-thickness"},
    {CSSPropertyId::LetterSpacing, "letter-spacing"},
    {CSSPropertyId::WordSpacing, "word-spacing"},
    {CSSPropertyId::LineHeight, "line-height"},
    {CSSPropertyId::TextTransform, "text-transform"},
    {CSSPropertyId::TextOverflow, "text-overflow"},
    {CSSPropertyId::WhiteSpace, "white-space"},
    {CSSPropertyId::WordBreak, "word-break"},
    {CSSPropertyId::OverflowWrap, "overflow-wrap"},
    {CSSPropertyId::WordWrap, "word-wrap"},
    {CSSPropertyId::Hyphens, "hyphens"},
    {CSSPropertyId::VerticalAlign, "vertical-align"},
    {CSSPropertyId::Direction, "direction"},
    {CSSPropertyId::UnicodeBidi, "unicode-bidi"},
    {CSSPropertyId::TextIndent, "text-indent"},
    {CSSPropertyId::WebkitLineClamp, "-webkit-line-clamp"},
    {CSSPropertyId::TabSize, "tab-size"},
    {CSSPropertyId::TextShadow, "text-shadow"},

    {CSSPropertyId::FlexDirection, "flex-direction"},
    {CSSPropertyId::FlexWrap, "flex-wrap"},
    {CSSPropertyId::FlexFlow, "flex-flow"},
    {CSSPropertyId::JustifyContent, "justify-content"},
    {CSSPropertyId::JustifyItems, "justify-items"},
    {CSSPropertyId::JustifySelf, "justify-self"},
    {CSSPropertyId::AlignItems, "align-items"},
    {CSSPropertyId::AlignContent, "align-content"},
    {CSSPropertyId::AlignSelf, "align-self"},
    {CSSPropertyId::PlaceItems, "place-items"},
    {CSSPropertyId::PlaceContent, "place-content"},
    {CSSPropertyId::PlaceSelf, "place-self"},
    {CSSPropertyId::Flex, "flex"},
    {CSSPropertyId::FlexGrow, "flex-grow"},
    {CSSPropertyId::FlexShrink, "flex-shrink"},
    {CSSPropertyId::FlexBasis, "flex-basis"},
    {CSSPropertyId::Order, "order"},
    {CSSPropertyId::Gap, "gap"},
    {CSSPropertyId::RowGap, "row-gap"},
    {CSSPropertyId::ColumnGap, "column-gap"},

    {CSSPropertyId::GridTemplateColumns, "grid-template-columns"},
    {CSSPropertyId::GridTemplateRows, "grid-template-rows"},
    {CSSPropertyId::GridColumn, "grid-column"},
    {CSSPropertyId::GridRow, "grid-row"},
    {CSSPropertyId::GridColumnStart, "grid-column-start"},
    {CSSPropertyId::GridColumnEnd, "grid-column-end"},
    {CSSPropertyId::GridRowStart, "grid-row-start"},
    {CSSPropertyId::GridRowEnd, "grid-row-end"},
    {CSSPropertyId::GridGap, "grid-gap"},
    {CSSPropertyId::GridAutoFlow, "grid-auto-flow"},
    {CSSPropertyId::GridAutoColumns, "grid-auto-columns"},
    {CSSPropertyId::GridAutoRows, "grid-auto-rows"},
    {CSSPropertyId::GridTemplateAreas, "grid-template-areas"},
    {CSSPropertyId::GridArea, "grid-area"},

    {CSSPropertyId::Transform, "transform"},
    {CSSPropertyId::TransformOrigin, "transform-origin"},
    {CSSPropertyId::TransformStyle, "transform-style"},
    {CSSPropertyId::Perspective, "perspective"},
    {CSSPropertyId::PerspectiveOrigin, "perspective-origin"},
    {CSSPropertyId::BackfaceVisibility, "backface-visibility"},

    {CSSPropertyId::Transition, "transition"},
    {CSSPropertyId::TransitionProperty, "transition-property"},
    {CSSPropertyId::TransitionDuration, "transition-duration"},
    {CSSPropertyId::TransitionTimingFunction, "transition-timing-function"},
    {CSSPropertyId::TransitionDelay, "transition-delay"},
    {CSSPropertyId::Animation, "animation"},
    {CSSPropertyId::AnimationName, "animation-name"},
    {CSSPropertyId::AnimationDuration, "animation-duration"},
    {CSSPropertyId::AnimationTimingFunction, "animation-timing-function"},
    {CSSPropertyId::AnimationDelay, "animation-delay"},
    {CSSPropertyId::AnimationIterationCount, "animation-iteration-count"},
    {CSSPropertyId::AnimationDirection, "animation-direction"},
    {CSSPropertyId::AnimationFillMode, "animation-fill-mode"},
    {CSSPropertyId::AnimationPlayState, "animation-play-state"},

    {CSSPropertyId::PointerEvents, "pointer-events"},
    {CSSPropertyId::UserSelect, "user-select"},
    {CSSPropertyId::TouchAction, "touch-action"},
    {CSSPropertyId::CaretColor, "caret-color"},
    {CSSPropertyId::Float, "float"},
    {CSSPropertyId::Clear, "clear"},
    {CSSPropertyId::AccentColor, "accent-color"},
    {CSSPropertyId::Appearance, "appearance"},
    {CSSPropertyId::Resize, "resize"},
    {CSSPropertyId::WillChange, "will-change"},
    {CSSPropertyId::ListStyle, "list-style"},
    {CSSPropertyId::ListStyleType, "list-style-type"},
    {CSSPropertyId::ListStylePosition, "list-style-position"},
    {CSSPropertyId::ListStyleImage, "list-style-image"},
    {CSSPropertyId::BorderCollapse, "border-collapse"},
    {CSSPropertyId::BorderSpacing, "border-spacing"},
    {CSSPropertyId::TableLayout, "table-layout"},
    {CSSPropertyId::CaptionSide, "caption-side"},
    {CSSPropertyId::CounterReset, "counter-reset"},
    {CSSPropertyId::CounterIncrement, "counter-increment"},
    {CSSPropertyId::Quotes, "quotes"},
    {CSSPropertyId::Content, "content"},

    {CSSPropertyId::NavUp, "nav-up"},
    {CSSPropertyId::NavDown, "nav-down"},
    {CSSPropertyId::NavLeft, "nav-left"},
    {CSSPropertyId::NavRight, "nav-right"},
    {CSSPropertyId::Contain, "contain"},
    {CSSPropertyId::ContentVisibility, "content-visibility"},
    {CSSPropertyId::Container, "container"},
    {CSSPropertyId::ContainerType, "container-type"},
    {CSSPropertyId::ContainerName, "container-name"},
    {CSSPropertyId::ScrollSnapType, "scroll-snap-type"},
    {CSSPropertyId::ScrollSnapAlign, "scroll-snap-align"},
    {CSSPropertyId::ScrollSnapStop, "scroll-snap-stop"},
};

const std::unordered_map<std::string_view, CSSPropertyId>& propertyNameMap() {
    static const auto map = [] {
        std::unordered_map<std::string_view, CSSPropertyId> m;
        m.reserve(std::size(kPropertyTable) * 2);
        for (const auto& e : kPropertyTable) {
            if (!e.name.empty()) {
                m.emplace(e.name, e.id);
            }
        }
        // Vendor-prefixed aliases sharing canonical CSSPropertyId
        m.emplace("-webkit-appearance", CSSPropertyId::Appearance);
        return m;
    }();
    return map;
}

const std::array<std::string_view, static_cast<size_t>(CSSPropertyId::Count)>& propertyIdNames() {
    static const auto arr = [] {
        std::array<std::string_view, static_cast<size_t>(CSSPropertyId::Count)> a{};
        for (const auto& e : kPropertyTable) {
            const size_t idx = static_cast<size_t>(e.id);
            if (idx < a.size()) {
                a[idx] = e.name;
            }
        }
        return a;
    }();
    return arr;
}

} // anonymous namespace

CSSPropertyId cssPropertyIdFromName(std::string_view name) {
    if (name.size() >= 2 && name[0] == '-' && name[1] == '-') {
        return CSSPropertyId::Custom;
    }

    const auto& map = propertyNameMap();
    if (auto it = map.find(name); it != map.end()) {
        return it->second;
    }

    // Fallback: ASCII lowercase (stack buffer, zero heap allocation for standard property lengths)
    if (name.size() <= 64) {
        char buf[64];
        bool had_upper = false;
        for (size_t i = 0; i < name.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(name[i]);
            if (c >= 'A' && c <= 'Z') {
                had_upper = true;
                buf[i] = static_cast<char>(c - 'A' + 'a');
            } else {
                buf[i] = static_cast<char>(c);
            }
        }
        if (had_upper) {
            if (auto it = map.find(std::string_view(buf, name.size())); it != map.end()) {
                return it->second;
            }
        }
    }
    return CSSPropertyId::Invalid;
}

std::string_view cssPropertyNameFromId(CSSPropertyId id) {
    const size_t idx = static_cast<size_t>(id);
    const auto& names = propertyIdNames();
    return idx < names.size() ? names[idx] : std::string_view{};
}

const std::vector<std::string>& StyleRareData::defaultQuotes() {
    static const std::vector<std::string> kDefaultQuotes = {
        "\u201C", "\u201D", "\u2018", "\u2019"
    };
    return kDefaultQuotes;
}

const StyleRareData& ComputedStyle::defaultRare() {
    static const StyleRareData kDefault;
    return kDefault;
}

StyleRareData& ComputedStyle::mutRare() {
    if (!rare_) {
        auto fresh = std::make_shared<StyleRareData>();
        StyleRareData& ref = *fresh;
        rare_ = std::move(fresh);
        return ref;
    }
    if (rare_.use_count() > 1) {
        auto copy = std::make_shared<StyleRareData>(*rare_);
        StyleRareData& ref = *copy;
        rare_ = std::move(copy);
        return ref;
    }
    return *const_cast<StyleRareData*>(rare_.get());
}

void ComputedStyle::updateBFCFlag() {
    creates_block_formatting_context =
        (display == CSSDisplay::FlowRoot) ||
        (overflow != CSSOverflow::Visible) ||
        (position == CSSPosition::Absolute || position == CSSPosition::Fixed) ||
        (float_value != CSSFloat::None);
}

} // namespace dong::dom
