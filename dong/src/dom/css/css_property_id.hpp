#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace dong::dom {

// Typed CSS property identifier used for O(1) bitset tracking and compact CSSRule declarations.
enum class CSSPropertyId : uint16_t {
    Invalid = 0,
    Custom = 1, // CSS custom property (--*)

    // Display & position
    Display,
    Position,
    Width,
    Height,
    MinWidth,
    MaxWidth,
    MinHeight,
    MaxHeight,
    AspectRatio,
    BoxSizing,

    // Margin & logical margin
    Margin,
    MarginTop,
    MarginRight,
    MarginBottom,
    MarginLeft,
    MarginInline,
    MarginInlineStart,
    MarginInlineEnd,
    MarginBlock,
    MarginBlockStart,
    MarginBlockEnd,

    // Padding & logical padding
    Padding,
    PaddingTop,
    PaddingRight,
    PaddingBottom,
    PaddingLeft,
    PaddingInline,
    PaddingInlineStart,
    PaddingInlineEnd,
    PaddingBlock,
    PaddingBlockStart,
    PaddingBlockEnd,

    // Position offsets & stacking
    Top,
    Right,
    Bottom,
    Left,
    Inset,
    InsetInline,
    InsetBlock,
    ZIndex,

    // Color & background
    Color,
    Background,
    BackgroundColor,
    BackgroundImage,
    BackgroundSize,
    BackgroundRepeat,
    BackgroundPosition,
    BackgroundAttachment,
    BackgroundClip,
    BackgroundOrigin,
    ObjectFit,
    ObjectPosition,
    ImageRendering,
    Opacity,
    ColorScheme,
    Isolation,

    // Borders & logical borders
    Border,
    BorderWidth,
    BorderColor,
    BorderStyle,
    BorderTop,
    BorderRight,
    BorderBottom,
    BorderLeft,
    BorderTopWidth,
    BorderRightWidth,
    BorderBottomWidth,
    BorderLeftWidth,
    BorderTopColor,
    BorderRightColor,
    BorderBottomColor,
    BorderLeftColor,
    BorderTopStyle,
    BorderRightStyle,
    BorderBottomStyle,
    BorderLeftStyle,
    BorderInline,
    BorderBlock,
    BorderInlineStart,
    BorderInlineEnd,
    BorderBlockStart,
    BorderBlockEnd,
    BorderInlineStartWidth,
    BorderInlineEndWidth,
    BorderBlockStartWidth,
    BorderBlockEndWidth,
    BorderInlineStartColor,
    BorderInlineEndColor,
    BorderBlockStartColor,
    BorderBlockEndColor,
    BorderInlineStartStyle,
    BorderInlineEndStyle,
    BorderBlockStartStyle,
    BorderBlockEndStyle,

    // Border radius
    BorderRadius,
    BorderTopLeftRadius,
    BorderTopRightRadius,
    BorderBottomLeftRadius,
    BorderBottomRightRadius,

    // Border image
    BorderImage,
    BorderImageSource,
    BorderImageSlice,
    BorderImageWidth,
    BorderImageRepeat,
    BorderImageFill,

    // Mask
    Mask,
    WebkitMask,
    MaskImage,
    WebkitMaskImage,
    MaskMode,
    MaskRepeat,
    MaskPosition,
    MaskSize,
    MaskClip,

    // Outline
    Outline,
    OutlineWidth,
    OutlineColor,
    OutlineStyle,
    OutlineOffset,

    // Overflow & scroll
    Overflow,
    OverflowX,
    OverflowY,
    OverscrollBehavior,
    OverscrollBehaviorX,
    OverscrollBehaviorY,
    ScrollBehavior,
    Visibility,
    Cursor,

    // Shadows, filters, blend, clip
    BoxShadow,
    Filter,
    BackdropFilter,
    MixBlendMode,
    BackgroundBlendMode,
    ClipPath,

    // Text & font
    Font,
    FontFamily,
    FontSize,
    FontWeight,
    FontStyle,
    FontVariant,
    TextAlign,
    TextAlignLast,
    TextDecoration,
    TextDecorationLine,
    TextDecorationColor,
    TextDecorationStyle,
    TextDecorationThickness,
    LetterSpacing,
    WordSpacing,
    LineHeight,
    TextTransform,
    TextOverflow,
    WhiteSpace,
    WordBreak,
    OverflowWrap,
    WordWrap,
    Hyphens,
    VerticalAlign,
    Direction,
    UnicodeBidi,
    TextIndent,
    WebkitLineClamp,
    TabSize,
    TextShadow,

    // Flexbox
    FlexDirection,
    FlexWrap,
    FlexFlow,
    JustifyContent,
    JustifyItems,
    JustifySelf,
    AlignItems,
    AlignContent,
    AlignSelf,
    PlaceItems,
    PlaceContent,
    PlaceSelf,
    Flex,
    FlexGrow,
    FlexShrink,
    FlexBasis,
    Order,
    Gap,
    RowGap,
    ColumnGap,

    // Grid
    GridTemplateColumns,
    GridTemplateRows,
    GridColumn,
    GridRow,
    GridColumnStart,
    GridColumnEnd,
    GridRowStart,
    GridRowEnd,
    GridGap,
    GridAutoFlow,
    GridAutoColumns,
    GridAutoRows,
    GridTemplateAreas,
    GridArea,

    // Transform
    Transform,
    TransformOrigin,
    TransformStyle,
    Perspective,
    PerspectiveOrigin,
    BackfaceVisibility,

    // Transitions & animations
    Transition,
    TransitionProperty,
    TransitionDuration,
    TransitionTimingFunction,
    TransitionDelay,
    Animation,
    AnimationName,
    AnimationDuration,
    AnimationTimingFunction,
    AnimationDelay,
    AnimationIterationCount,
    AnimationDirection,
    AnimationFillMode,
    AnimationPlayState,

    // Interaction, float, form, table, lists, counters, generated content
    PointerEvents,
    UserSelect,
    TouchAction,
    CaretColor,
    Float,
    Clear,
    AccentColor,
    Appearance,
    Resize,
    WillChange,
    ListStyle,
    ListStyleType,
    ListStylePosition,
    ListStyleImage,
    BorderCollapse,
    BorderSpacing,
    TableLayout,
    CaptionSide,
    CounterReset,
    CounterIncrement,
    Quotes,
    Content,

    // Spatial nav, containment, container queries, scroll snap
    NavUp,
    NavDown,
    NavLeft,
    NavRight,
    Contain,
    ContentVisibility,
    Container,
    ContainerType,
    ContainerName,
    ScrollSnapType,
    ScrollSnapAlign,
    ScrollSnapStop,

    Count
};

constexpr size_t kCSSPropertyBitsetSize = 256;
static_assert(static_cast<size_t>(CSSPropertyId::Count) <= kCSSPropertyBitsetSize,
              "Increase kCSSPropertyBitsetSize to fit CSSPropertyId::Count");

// O(1) lookup from CSS property name (case-insensitive for standard properties; "--*" -> Custom).
CSSPropertyId cssPropertyIdFromName(std::string_view name);

// O(1) canonical lowercase CSS property name for a CSSPropertyId (empty for Invalid/Custom).
std::string_view cssPropertyNameFromId(CSSPropertyId id);

} // namespace dong::dom
