#include "css_parser.hpp"
#include "css_parser_internal.hpp"
#include "../../core/string_utils.h"
#include "core/dong_parse_utils.hpp"
#include <algorithm>
#include <array>
#include <sstream>
#include <cctype>
#include <cmath>
#include <functional>
#include <string_view>

namespace dong::dom {
namespace {

// Forward declarations for helper functions used in handlers
inline float parseFontSizeHelper(const std::string& s);
inline float parseFloatHelper(const std::string& s);
inline void parseMarginShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parsePaddingShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parseBorderShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parseBorderRadiusShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parseBorderImageShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parseFlexShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parseBackgroundShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parseFontShorthandHelper(const std::string& value, ComputedStyle& style);

// CSS counters / generated content helpers
inline std::vector<ComputedStyle::CounterDirective> parseCounterDirectiveList(const std::string& val,
                                                                            bool is_increment);
inline std::vector<std::string> parseQuotesList(const std::string& val);
inline std::vector<ComputedStyle::ContentToken> parseContentTokens(const std::string& val,
                                                                   std::string& out_literal_only);

// Logical property shorthand helpers forward declarations
inline void parseInsetInlineShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parseInsetBlockShorthandHelper(const std::string& value, ComputedStyle& style);

// Place shorthand property helpers forward declarations
inline void parsePlaceItemsShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parsePlaceContentShorthandHelper(const std::string& value, ComputedStyle& style);
inline void parsePlaceSelfShorthandHelper(const std::string& value, ComputedStyle& style);

// Property handler function type
using PropertyHandler = void(*)(const std::string& val, ComputedStyle& style);

struct ParsedBorderSpec {
    float width = 0.0f;
    CSSBorderStyle style = CSSBorderStyle::None;
    std::string color = "#000000";
};

inline ParsedBorderSpec parseBorderSpecHelper(const std::string& value) {
    ParsedBorderSpec out;
    std::vector<std::string> parts;
    std::string current;
    int paren_depth = 0;

    for (size_t i = 0; i < value.size(); ++i) {
        char c = value[i];
        if (c == '(') { ++paren_depth; current += c; }
        else if (c == ')') { --paren_depth; current += c; }
        else if (c == ' ' && paren_depth == 0) {
            if (!current.empty()) { parts.push_back(current); current.clear(); }
        } else { current += c; }
    }
    if (!current.empty()) parts.push_back(current);

    for (const auto& part : parts) {
        if (part.empty()) continue;
        if (std::isdigit(static_cast<unsigned char>(part[0])) || part[0] == '.') {
            out.width = parseFloatHelper(part);
        } else if (part == "solid" || part == "dashed" || part == "dotted" ||
                   part == "double" || part == "none" || part == "hidden") {
            out.style = borderStyleFromString(part);
        } else {
            out.color = CSSParser::parseColor(part);
        }
    }
    return out;
}

// Build the O(1) CSSPropertyId-indexed property dispatch table (called once, returns static array)
const std::array<PropertyHandler, static_cast<size_t>(CSSPropertyId::Count)>& getPropertyHandlers() {
    static const auto handlers = [] {
        std::array<PropertyHandler, static_cast<size_t>(CSSPropertyId::Count)> table{};
        auto bind = [&](CSSPropertyId id, PropertyHandler fn) {
            table[static_cast<size_t>(id)] = fn;
        };

        // Display & Position
        bind(CSSPropertyId::Display, [](const std::string& val, ComputedStyle& style) {
            style.setDisplay(val);
        });
        bind(CSSPropertyId::Position, [](const std::string& val, ComputedStyle& style) { style.position = positionFromString(val); });

        // Box model - dimensions
        bind(CSSPropertyId::Width, [](const std::string& val, ComputedStyle& style) { style.width = CSSParser::parseValue(val); });
        bind(CSSPropertyId::Height, [](const std::string& val, ComputedStyle& style) { style.height = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MinWidth, [](const std::string& val, ComputedStyle& style) { style.min_width = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MaxWidth, [](const std::string& val, ComputedStyle& style) { style.max_width = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MinHeight, [](const std::string& val, ComputedStyle& style) { style.min_height = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MaxHeight, [](const std::string& val, ComputedStyle& style) { style.max_height = CSSParser::parseValue(val); });

        // Margin
        bind(CSSPropertyId::Margin, [](const std::string& val, ComputedStyle& style) { parseMarginShorthandHelper(val, style); });
        bind(CSSPropertyId::MarginTop, [](const std::string& val, ComputedStyle& style) { style.margin_top = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MarginRight, [](const std::string& val, ComputedStyle& style) { style.margin_right = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MarginBottom, [](const std::string& val, ComputedStyle& style) { style.margin_bottom = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MarginLeft, [](const std::string& val, ComputedStyle& style) { style.margin_left = CSSParser::parseValue(val); });

        // Logical margins (stored in CoW StyleRareData)
        bind(CSSPropertyId::MarginInlineStart, [](const std::string& val, ComputedStyle& style) { style.mutRare().margin_inline_start = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MarginInlineEnd, [](const std::string& val, ComputedStyle& style) { style.mutRare().margin_inline_end = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MarginBlockStart, [](const std::string& val, ComputedStyle& style) { style.mutRare().margin_block_start = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MarginBlockEnd, [](const std::string& val, ComputedStyle& style) { style.mutRare().margin_block_end = CSSParser::parseValue(val); });
        bind(CSSPropertyId::MarginInline, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<std::string> parts;
            std::string part;
            while (iss >> part) parts.push_back(part);
            auto& r = style.mutRare();
            if (parts.size() == 1) {
                auto v = CSSParser::parseValue(parts[0]);
                r.margin_inline_start = v;
                r.margin_inline_end = v;
            } else if (parts.size() >= 2) {
                r.margin_inline_start = CSSParser::parseValue(parts[0]);
                r.margin_inline_end = CSSParser::parseValue(parts[1]);
            }
        });
        bind(CSSPropertyId::MarginBlock, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<std::string> parts;
            std::string part;
            while (iss >> part) parts.push_back(part);
            auto& r = style.mutRare();
            if (parts.size() == 1) {
                auto v = CSSParser::parseValue(parts[0]);
                r.margin_block_start = v;
                r.margin_block_end = v;
            } else if (parts.size() >= 2) {
                r.margin_block_start = CSSParser::parseValue(parts[0]);
                r.margin_block_end = CSSParser::parseValue(parts[1]);
            }
        });

        // Padding
        bind(CSSPropertyId::Padding, [](const std::string& val, ComputedStyle& style) { parsePaddingShorthandHelper(val, style); });
        bind(CSSPropertyId::PaddingTop, [](const std::string& val, ComputedStyle& style) { style.padding_top = CSSParser::parseValue(val); });
        bind(CSSPropertyId::PaddingRight, [](const std::string& val, ComputedStyle& style) { style.padding_right = CSSParser::parseValue(val); });
        bind(CSSPropertyId::PaddingBottom, [](const std::string& val, ComputedStyle& style) { style.padding_bottom = CSSParser::parseValue(val); });
        bind(CSSPropertyId::PaddingLeft, [](const std::string& val, ComputedStyle& style) { style.padding_left = CSSParser::parseValue(val); });

        // Logical paddings (stored in CoW StyleRareData)
        bind(CSSPropertyId::PaddingInlineStart, [](const std::string& val, ComputedStyle& style) { style.mutRare().padding_inline_start = CSSParser::parseValue(val); });
        bind(CSSPropertyId::PaddingInlineEnd, [](const std::string& val, ComputedStyle& style) { style.mutRare().padding_inline_end = CSSParser::parseValue(val); });
        bind(CSSPropertyId::PaddingBlockStart, [](const std::string& val, ComputedStyle& style) { style.mutRare().padding_block_start = CSSParser::parseValue(val); });
        bind(CSSPropertyId::PaddingBlockEnd, [](const std::string& val, ComputedStyle& style) { style.mutRare().padding_block_end = CSSParser::parseValue(val); });
        bind(CSSPropertyId::PaddingInline, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<std::string> parts;
            std::string part;
            while (iss >> part) parts.push_back(part);
            auto& r = style.mutRare();
            if (parts.size() == 1) {
                auto v = CSSParser::parseValue(parts[0]);
                r.padding_inline_start = v;
                r.padding_inline_end = v;
            } else if (parts.size() >= 2) {
                r.padding_inline_start = CSSParser::parseValue(parts[0]);
                r.padding_inline_end = CSSParser::parseValue(parts[1]);
            }
        });
        bind(CSSPropertyId::PaddingBlock, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<std::string> parts;
            std::string part;
            while (iss >> part) parts.push_back(part);
            auto& r = style.mutRare();
            if (parts.size() == 1) {
                auto v = CSSParser::parseValue(parts[0]);
                r.padding_block_start = v;
                r.padding_block_end = v;
            } else if (parts.size() >= 2) {
                r.padding_block_start = CSSParser::parseValue(parts[0]);
                r.padding_block_end = CSSParser::parseValue(parts[1]);
            }
        });

        // Position offsets
        bind(CSSPropertyId::Top, [](const std::string& val, ComputedStyle& style) { style.top = CSSParser::parseValue(val); });
        bind(CSSPropertyId::Right, [](const std::string& val, ComputedStyle& style) { style.right = CSSParser::parseValue(val); });
        bind(CSSPropertyId::Bottom, [](const std::string& val, ComputedStyle& style) { style.bottom = CSSParser::parseValue(val); });
        bind(CSSPropertyId::Left, [](const std::string& val, ComputedStyle& style) { style.left = CSSParser::parseValue(val); });
        bind(CSSPropertyId::Inset, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<std::string> parts;
            std::string part;
            while (iss >> part) parts.push_back(part);
            if (parts.size() == 1) {
                auto v = CSSParser::parseValue(parts[0]);
                style.top = style.right = style.bottom = style.left = v;
            } else if (parts.size() == 2) {
                style.top = style.bottom = CSSParser::parseValue(parts[0]);
                style.left = style.right = CSSParser::parseValue(parts[1]);
            } else if (parts.size() == 3) {
                style.top = CSSParser::parseValue(parts[0]);
                style.left = style.right = CSSParser::parseValue(parts[1]);
                style.bottom = CSSParser::parseValue(parts[2]);
            } else if (parts.size() >= 4) {
                style.top = CSSParser::parseValue(parts[0]);
                style.right = CSSParser::parseValue(parts[1]);
                style.bottom = CSSParser::parseValue(parts[2]);
                style.left = CSSParser::parseValue(parts[3]);
            }
        });
        bind(CSSPropertyId::InsetInline, [](const std::string& val, ComputedStyle& style) { parseInsetInlineShorthandHelper(val, style); });
        bind(CSSPropertyId::InsetBlock, [](const std::string& val, ComputedStyle& style) { parseInsetBlockShorthandHelper(val, style); });
        bind(CSSPropertyId::ZIndex, [](const std::string& val, ComputedStyle& style) {
            if (val == "auto") {
                style.z_index = std::nullopt;  // auto = no stacking context
            } else {
                int z = 0;
                if (dong::parse::tryParseInt(val, z)) {
                    style.z_index = z;  // numeric value = create stacking context
                } else {
                    style.z_index = std::nullopt;
                }
            }
        });

        // Visual - colors & backgrounds
        bind(CSSPropertyId::Color, [](const std::string& val, ComputedStyle& style) { style.color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BackgroundColor, [](const std::string& val, ComputedStyle& style) { style.background_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BackgroundImage, [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) {
                    auto& r = style.mutRare();
                    r.background_image.clear();
                    r.background_gradients.clear();
                }
                return;
            }
            if (val.find("gradient") != std::string::npos) {
                auto& r = style.mutRare();
                r.background_gradients.clear();
                r.background_image.clear();
                r.background_gradients.push_back(CSSParser::parseGradient(val));
            } else {
                auto& r = style.mutRare();
                r.background_gradients.clear();
                r.background_image = val;
            }
        });
        bind(CSSPropertyId::Background, [](const std::string& val, ComputedStyle& style) { parseBackgroundShorthandHelper(val, style); });
        bind(CSSPropertyId::BackgroundSize, [](const std::string& val, ComputedStyle& style) { style.mutRare().background_size = val; });
        bind(CSSPropertyId::BackgroundRepeat, [](const std::string& val, ComputedStyle& style) { style.mutRare().background_repeat = backgroundRepeatFromString(val); });
        bind(CSSPropertyId::BackgroundPosition, [](const std::string& val, ComputedStyle& style) { style.mutRare().background_position = CSSParser::parseBackgroundPosition(val); });
        bind(CSSPropertyId::BackgroundAttachment, [](const std::string& val, ComputedStyle& style) { style.mutRare().background_attachment = backgroundAttachmentFromString(val); });
        bind(CSSPropertyId::BackgroundClip, [](const std::string& val, ComputedStyle& style) { style.mutRare().background_clip = backgroundBoxFromString(val); });
        bind(CSSPropertyId::BackgroundOrigin, [](const std::string& val, ComputedStyle& style) { style.mutRare().background_origin = backgroundBoxFromString(val); });
        bind(CSSPropertyId::ObjectFit, [](const std::string& val, ComputedStyle& style) { style.object_fit = objectFitFromString(val); });
        bind(CSSPropertyId::ObjectPosition, [](const std::string& val, ComputedStyle& style) { style.object_position = val; });
        bind(CSSPropertyId::ImageRendering, [](const std::string& val, ComputedStyle& style) { style.image_rendering = imageRenderingFromString(val); });

        bind(CSSPropertyId::Opacity, [](const std::string& val, ComputedStyle& style) {
            float v = parseFloatHelper(val);
            // Support percentage values (e.g., "50%" -> 0.5)
            std::string trimmed = val;
            size_t first = trimmed.find_first_not_of(" \t\n\r");
            if (first != std::string::npos) {
                size_t last = trimmed.find_last_not_of(" \t\n\r");
                trimmed = trimmed.substr(first, last - first + 1);
            } else {
                trimmed.clear();
            }
            if (!trimmed.empty() && trimmed.back() == '%') {
                v = v / 100.0f;
            }
            style.opacity = std::max(0.0f, std::min(1.0f, v));
        });

        // Border (shorthand)
        bind(CSSPropertyId::Border, [](const std::string& val, ComputedStyle& style) { parseBorderShorthandHelper(val, style); });
        bind(CSSPropertyId::BorderWidth, [](const std::string& val, ComputedStyle& style) { style.border_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderColor, [](const std::string& val, ComputedStyle& style) { style.border_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderStyle, [](const std::string& val, ComputedStyle& style) { style.border_style = borderStyleFromString(val); });

        // Border (per-side shorthands)
        bind(CSSPropertyId::BorderTop, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            style.border_top_width = b.width;
            style.border_top_color = b.color;
            style.border_top_style = b.style;
        });
        bind(CSSPropertyId::BorderRight, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            style.border_right_width = b.width;
            style.border_right_color = b.color;
            style.border_right_style = b.style;
        });
        bind(CSSPropertyId::BorderBottom, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            style.border_bottom_width = b.width;
            style.border_bottom_color = b.color;
            style.border_bottom_style = b.style;
        });
        bind(CSSPropertyId::BorderLeft, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            style.border_left_width = b.width;
            style.border_left_color = b.color;
            style.border_left_style = b.style;
        });

        // Logical border shorthands (stored in CoW StyleRareData)
        bind(CSSPropertyId::BorderInline, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            auto& r = style.mutRare();
            r.border_inline_start_width = b.width;
            r.border_inline_end_width = b.width;
            r.border_inline_start_color = b.color;
            r.border_inline_end_color = b.color;
            r.border_inline_start_style = b.style;
            r.border_inline_end_style = b.style;
        });
        bind(CSSPropertyId::BorderBlock, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            auto& r = style.mutRare();
            r.border_block_start_width = b.width;
            r.border_block_end_width = b.width;
            r.border_block_start_color = b.color;
            r.border_block_end_color = b.color;
            r.border_block_start_style = b.style;
            r.border_block_end_style = b.style;
        });
        bind(CSSPropertyId::BorderInlineStart, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            auto& r = style.mutRare();
            r.border_inline_start_width = b.width;
            r.border_inline_start_color = b.color;
            r.border_inline_start_style = b.style;
        });
        bind(CSSPropertyId::BorderInlineEnd, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            auto& r = style.mutRare();
            r.border_inline_end_width = b.width;
            r.border_inline_end_color = b.color;
            r.border_inline_end_style = b.style;
        });
        bind(CSSPropertyId::BorderBlockStart, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            auto& r = style.mutRare();
            r.border_block_start_width = b.width;
            r.border_block_start_color = b.color;
            r.border_block_start_style = b.style;
        });
        bind(CSSPropertyId::BorderBlockEnd, [](const std::string& val, ComputedStyle& style) {
            const auto b = parseBorderSpecHelper(val);
            auto& r = style.mutRare();
            r.border_block_end_width = b.width;
            r.border_block_end_color = b.color;
            r.border_block_end_style = b.style;
        });

        // Logical border components (stored in CoW StyleRareData)
        bind(CSSPropertyId::BorderInlineStartWidth, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_inline_start_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderInlineEndWidth, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_inline_end_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderBlockStartWidth, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_block_start_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderBlockEndWidth, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_block_end_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderInlineStartColor, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_inline_start_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderInlineEndColor, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_inline_end_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderBlockStartColor, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_block_start_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderBlockEndColor, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_block_end_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderInlineStartStyle, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_inline_start_style = borderStyleFromString(val); });
        bind(CSSPropertyId::BorderInlineEndStyle, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_inline_end_style = borderStyleFromString(val); });
        bind(CSSPropertyId::BorderBlockStartStyle, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_block_start_style = borderStyleFromString(val); });
        bind(CSSPropertyId::BorderBlockEndStyle, [](const std::string& val, ComputedStyle& style) { style.mutRare().border_block_end_style = borderStyleFromString(val); });

        // Border per-side components
        bind(CSSPropertyId::BorderTopWidth, [](const std::string& val, ComputedStyle& style) { style.border_top_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderRightWidth, [](const std::string& val, ComputedStyle& style) { style.border_right_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderBottomWidth, [](const std::string& val, ComputedStyle& style) { style.border_bottom_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderLeftWidth, [](const std::string& val, ComputedStyle& style) { style.border_left_width = parseFloatHelper(val); });
        bind(CSSPropertyId::BorderTopColor, [](const std::string& val, ComputedStyle& style) { style.border_top_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderRightColor, [](const std::string& val, ComputedStyle& style) { style.border_right_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderBottomColor, [](const std::string& val, ComputedStyle& style) { style.border_bottom_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderLeftColor, [](const std::string& val, ComputedStyle& style) { style.border_left_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::BorderTopStyle, [](const std::string& val, ComputedStyle& style) { style.border_top_style = borderStyleFromString(val); });
        bind(CSSPropertyId::BorderRightStyle, [](const std::string& val, ComputedStyle& style) { style.border_right_style = borderStyleFromString(val); });
        bind(CSSPropertyId::BorderBottomStyle, [](const std::string& val, ComputedStyle& style) { style.border_bottom_style = borderStyleFromString(val); });
        bind(CSSPropertyId::BorderLeftStyle, [](const std::string& val, ComputedStyle& style) { style.border_left_style = borderStyleFromString(val); });

        // Border radius
        bind(CSSPropertyId::BorderRadius, [](const std::string& val, ComputedStyle& style) { parseBorderRadiusShorthandHelper(val, style); });
        bind(CSSPropertyId::BorderTopLeftRadius, [](const std::string& val, ComputedStyle& style) { style.border_top_left_radius = CSSParser::parseValue(val); });
        bind(CSSPropertyId::BorderTopRightRadius, [](const std::string& val, ComputedStyle& style) { style.border_top_right_radius = CSSParser::parseValue(val); });
        bind(CSSPropertyId::BorderBottomLeftRadius, [](const std::string& val, ComputedStyle& style) { style.border_bottom_left_radius = CSSParser::parseValue(val); });
        bind(CSSPropertyId::BorderBottomRightRadius, [](const std::string& val, ComputedStyle& style) { style.border_bottom_right_radius = CSSParser::parseValue(val); });

        // Border image (nine-slice, stored in CoW StyleRareData)
        bind(CSSPropertyId::BorderImage, [](const std::string& val, ComputedStyle& style) { parseBorderImageShorthandHelper(val, style); });
        bind(CSSPropertyId::BorderImageSource, [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) style.mutRare().border_image_source.clear();
            } else {
                style.mutRare().border_image_source = val;
            }
        });
        bind(CSSPropertyId::BorderImageSlice, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<float> nums;
            std::string part;
            bool found_fill = false;
            bool found_nofill = false;
            while (iss >> part) {
                std::string lower = part;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lower == "fill") { found_fill = true; continue; }
                if (lower == "no-fill") { found_nofill = true; continue; }
                nums.push_back(parseFloatHelper(part));
            }
            auto& r = style.mutRare();
            if (found_nofill) r.border_image_fill = false;
            else if (found_fill) r.border_image_fill = true;

            if (nums.size() == 1) {
                r.border_image_slice_top = r.border_image_slice_right =
                    r.border_image_slice_bottom = r.border_image_slice_left = nums[0];
            } else if (nums.size() == 2) {
                r.border_image_slice_top = r.border_image_slice_bottom = nums[0];
                r.border_image_slice_right = r.border_image_slice_left = nums[1];
            } else if (nums.size() == 3) {
                r.border_image_slice_top = nums[0];
                r.border_image_slice_right = r.border_image_slice_left = nums[1];
                r.border_image_slice_bottom = nums[2];
            } else if (nums.size() >= 4) {
                r.border_image_slice_top = nums[0];
                r.border_image_slice_right = nums[1];
                r.border_image_slice_bottom = nums[2];
                r.border_image_slice_left = nums[3];
            }
        });
        bind(CSSPropertyId::BorderImageWidth, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<float> nums;
            std::string part;
            while (iss >> part) {
                nums.push_back(parseFloatHelper(part));
            }
            auto& r = style.mutRare();
            if (nums.size() == 1) {
                r.border_image_width_top = r.border_image_width_right =
                    r.border_image_width_bottom = r.border_image_width_left = nums[0];
            } else if (nums.size() == 2) {
                r.border_image_width_top = r.border_image_width_bottom = nums[0];
                r.border_image_width_right = r.border_image_width_left = nums[1];
            } else if (nums.size() == 3) {
                r.border_image_width_top = nums[0];
                r.border_image_width_right = r.border_image_width_left = nums[1];
                r.border_image_width_bottom = nums[2];
            } else if (nums.size() >= 4) {
                r.border_image_width_top = nums[0];
                r.border_image_width_right = nums[1];
                r.border_image_width_bottom = nums[2];
                r.border_image_width_left = nums[3];
            }
        });
        bind(CSSPropertyId::BorderImageRepeat, [](const std::string& val, ComputedStyle& style) {
            auto parseRepeat = [](const std::string& s) -> ComputedStyle::BorderImageRepeat {
                std::string lower = s;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lower == "repeat") return ComputedStyle::BorderImageRepeat::Repeat;
                if (lower == "round") return ComputedStyle::BorderImageRepeat::Round;
                return ComputedStyle::BorderImageRepeat::Stretch;
            };
            std::istringstream iss(val);
            std::string h_str, v_str;
            iss >> h_str;
            auto& r = style.mutRare();
            r.border_image_repeat_h = parseRepeat(h_str);
            if (iss >> v_str) {
                r.border_image_repeat_v = parseRepeat(v_str);
            } else {
                r.border_image_repeat_v = r.border_image_repeat_h;
            }
        });
        bind(CSSPropertyId::BorderImageFill, [](const std::string& val, ComputedStyle& style) {
            std::string lower = val;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            style.mutRare().border_image_fill = (lower == "true" || lower == "fill" || lower == "1");
        });

        // CSS mask (stored in CoW StyleRareData)
        auto handleMaskImage = [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) style.mutRare().mask_image.clear();
            } else {
                style.mutRare().mask_image = val;
            }
        };
        bind(CSSPropertyId::MaskImage, handleMaskImage);
        bind(CSSPropertyId::WebkitMaskImage, handleMaskImage);
        bind(CSSPropertyId::MaskMode, [](const std::string& val, ComputedStyle& style) {
            std::string lower = val;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            style.mutRare().mask_mode = (lower == "luminance")
                ? ComputedStyle::MaskMode::Luminance
                : ComputedStyle::MaskMode::Alpha;
        });
        bind(CSSPropertyId::MaskRepeat, [](const std::string& val, ComputedStyle& style) { style.mutRare().mask_repeat = val; });
        bind(CSSPropertyId::MaskPosition, [](const std::string& val, ComputedStyle& style) { style.mutRare().mask_position = val; });
        bind(CSSPropertyId::MaskSize, [](const std::string& val, ComputedStyle& style) { style.mutRare().mask_size = val; });
        bind(CSSPropertyId::MaskClip, [](const std::string& val, ComputedStyle& style) {
            std::string lower = val;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            auto& r = style.mutRare();
            if (lower == "padding-box") {
                r.mask_clip = ComputedStyle::MaskClip::PaddingBox;
            } else if (lower == "content-box") {
                r.mask_clip = ComputedStyle::MaskClip::ContentBox;
            } else {
                r.mask_clip = ComputedStyle::MaskClip::BorderBox;
            }
        });
        bind(CSSPropertyId::Mask, [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) style.mutRare().mask_image.clear();
                return;
            }
            auto& r = style.mutRare();
            std::string remaining;
            size_t paren_pos = val.find('(');
            if (paren_pos != std::string::npos) {
                size_t name_start = paren_pos;
                while (name_start > 0 && (std::isalnum(static_cast<unsigned char>(val[name_start - 1])) || val[name_start - 1] == '-')) {
                    --name_start;
                }
                int depth = 1;
                size_t end = paren_pos + 1;
                while (end < val.size() && depth > 0) {
                    if (val[end] == '(') ++depth;
                    else if (val[end] == ')') --depth;
                    ++end;
                }
                r.mask_image = val.substr(name_start, end - name_start);
                remaining = val.substr(0, name_start) + val.substr(end);
            } else {
                remaining = val;
            }
            std::istringstream iss(remaining);
            std::string part;
            while (iss >> part) {
                std::string lower = part;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lower == "alpha") {
                    r.mask_mode = ComputedStyle::MaskMode::Alpha;
                } else if (lower == "luminance") {
                    r.mask_mode = ComputedStyle::MaskMode::Luminance;
                } else if (lower == "no-repeat" || lower == "repeat" || lower == "space" || lower == "round") {
                    r.mask_repeat = lower;
                } else if (lower == "border-box") {
                    r.mask_clip = ComputedStyle::MaskClip::BorderBox;
                } else if (lower == "padding-box") {
                    r.mask_clip = ComputedStyle::MaskClip::PaddingBox;
                } else if (lower == "content-box") {
                    r.mask_clip = ComputedStyle::MaskClip::ContentBox;
                } else if (lower == "contain" || lower == "cover") {
                    r.mask_size = lower;
                } else if (lower == "center" || lower == "top" || lower == "bottom" ||
                           lower == "left" || lower == "right") {
                    r.mask_position = lower;
                }
            }
        });
        bind(CSSPropertyId::WebkitMask, [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) style.mutRare().mask_image.clear();
                return;
            }
            size_t paren_pos = val.find('(');
            if (paren_pos != std::string::npos) {
                size_t name_start = paren_pos;
                while (name_start > 0 && (std::isalnum(static_cast<unsigned char>(val[name_start - 1])) || val[name_start - 1] == '-')) {
                    --name_start;
                }
                int depth = 1;
                size_t end = paren_pos + 1;
                while (end < val.size() && depth > 0) {
                    if (val[end] == '(') ++depth;
                    else if (val[end] == ')') --depth;
                    ++end;
                }
                style.mutRare().mask_image = val.substr(name_start, end - name_start);
            }
        });

        // Spatial navigation
        bind(CSSPropertyId::NavUp, [](const std::string& val, ComputedStyle& style) { style.nav_up = val; });
        bind(CSSPropertyId::NavDown, [](const std::string& val, ComputedStyle& style) { style.nav_down = val; });
        bind(CSSPropertyId::NavLeft, [](const std::string& val, ComputedStyle& style) { style.nav_left = val; });
        bind(CSSPropertyId::NavRight, [](const std::string& val, ComputedStyle& style) { style.nav_right = val; });

        // CSS Grid (stored in CoW StyleRareData)
        bind(CSSPropertyId::GridTemplateColumns, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_template_columns = val; });
        bind(CSSPropertyId::GridTemplateRows, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_template_rows = val; });
        bind(CSSPropertyId::GridColumn, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_column = val; });
        bind(CSSPropertyId::GridRow, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_row = val; });
        bind(CSSPropertyId::GridColumnStart, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_column_start = val; });
        bind(CSSPropertyId::GridColumnEnd, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_column_end = val; });
        bind(CSSPropertyId::GridRowStart, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_row_start = val; });
        bind(CSSPropertyId::GridRowEnd, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_row_end = val; });
        bind(CSSPropertyId::GridGap, [](const std::string& val, ComputedStyle& style) {
            style.mutRare().grid_gap = val;
            std::istringstream iss(val);
            std::string first, second;
            iss >> first;
            iss >> second;
            style.row_gap = parseFloatHelper(first);
            style.column_gap = second.empty() ? style.row_gap : parseFloatHelper(second);
        });
        bind(CSSPropertyId::GridAutoFlow, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_auto_flow = val; });
        bind(CSSPropertyId::GridAutoColumns, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_auto_columns = val; });
        bind(CSSPropertyId::GridAutoRows, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_auto_rows = val; });
        bind(CSSPropertyId::GridTemplateAreas, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_template_areas = val; });
        bind(CSSPropertyId::GridArea, [](const std::string& val, ComputedStyle& style) { style.mutRare().grid_area = val; });

        // Outline
        bind(CSSPropertyId::Outline, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::string part;
            while (iss >> part) {
                if (std::isdigit(static_cast<unsigned char>(part[0])) || part[0] == '.') {
                    style.outline_width = parseFloatHelper(part);
                } else if (part == "solid" || part == "dashed" || part == "dotted" || part == "none") {
                    style.outline_style = borderStyleFromString(part);
                } else {
                    style.outline_color = CSSParser::parseColor(part);
                }
            }
        });
        bind(CSSPropertyId::OutlineWidth, [](const std::string& val, ComputedStyle& style) { style.outline_width = parseFloatHelper(val); });
        bind(CSSPropertyId::OutlineColor, [](const std::string& val, ComputedStyle& style) { style.outline_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::OutlineStyle, [](const std::string& val, ComputedStyle& style) { style.outline_style = borderStyleFromString(val); });
        bind(CSSPropertyId::OutlineOffset, [](const std::string& val, ComputedStyle& style) { style.outline_offset = parseFloatHelper(val); });

        // Overflow & visibility
        bind(CSSPropertyId::Overflow, [](const std::string& val, ComputedStyle& style) {
            auto v = overflowFromString(val);
            style.overflow = v;
            style.overflow_x = v;
            style.overflow_y = v;
        });
        bind(CSSPropertyId::OverflowX, [](const std::string& val, ComputedStyle& style) { style.overflow_x = overflowFromString(val); });
        bind(CSSPropertyId::OverflowY, [](const std::string& val, ComputedStyle& style) { style.overflow_y = overflowFromString(val); });

        // Scroll behavior
        bind(CSSPropertyId::OverscrollBehavior, [](const std::string& val, ComputedStyle& style) {
            auto v = overscrollBehaviorFromString(val);
            style.overscroll_behavior = v;
            style.overscroll_behavior_x = v;
            style.overscroll_behavior_y = v;
        });
        bind(CSSPropertyId::OverscrollBehaviorX, [](const std::string& val, ComputedStyle& style) { style.overscroll_behavior_x = overscrollBehaviorFromString(val); });
        bind(CSSPropertyId::OverscrollBehaviorY, [](const std::string& val, ComputedStyle& style) { style.overscroll_behavior_y = overscrollBehaviorFromString(val); });
        bind(CSSPropertyId::ScrollBehavior, [](const std::string& val, ComputedStyle& style) { style.scroll_behavior = scrollBehaviorFromString(val); });

        bind(CSSPropertyId::Visibility, [](const std::string& val, ComputedStyle& style) { style.visibility = visibilityFromString(val); });
        bind(CSSPropertyId::Cursor, [](const std::string& val, ComputedStyle& style) { style.cursor = cursorFromString(val); });
        bind(CSSPropertyId::BoxSizing, [](const std::string& val, ComputedStyle& style) { style.box_sizing = boxSizingFromString(val); });
        bind(CSSPropertyId::AspectRatio, [](const std::string& val, ComputedStyle& style) {
            if (val == "auto") {
                style.aspect_ratio = 0.0f;
            } else {
                auto pos = val.find('/');
                if (pos != std::string::npos) {
                    float width = 0.0f;
                    float height = 0.0f;
                    if (dong::parse::tryParseFloat(std::string_view(val).substr(0, pos), width) &&
                        dong::parse::tryParseFloat(std::string_view(val).substr(pos + 1), height) &&
                        height != 0.0f) {
                        style.aspect_ratio = width / height;
                    }
                } else {
                    float ratio = 0.0f;
                    if (dong::parse::tryParseFloat(val, ratio)) {
                        style.aspect_ratio = ratio;
                    }
                }
            }
        });

        // Box shadow & filters (stored in CoW StyleRareData)
        bind(CSSPropertyId::BoxShadow, [](const std::string& val, ComputedStyle& style) { CSSParser::parseBoxShadow(val, style); });
        bind(CSSPropertyId::Filter, [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) style.mutRare().filters.clear();
                return;
            }
            style.mutRare().filters = CSSParser::parseFilter(val);
        });
        bind(CSSPropertyId::BackdropFilter, [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) style.mutRare().backdrop_filters.clear();
                return;
            }
            style.mutRare().backdrop_filters = CSSParser::parseFilter(val);
        });
        bind(CSSPropertyId::MixBlendMode, [](const std::string& val, ComputedStyle& style) {
            auto bm = blendModeFromString(val);
            if (bm != CSSBlendMode::Normal || style.hasRare()) {
                style.mutRare().mix_blend_mode = bm;
            }
        });
        bind(CSSPropertyId::BackgroundBlendMode, [](const std::string& val, ComputedStyle& style) {
            auto bm = blendModeFromString(val);
            if (bm != CSSBlendMode::Normal || style.hasRare()) {
                style.mutRare().background_blend_mode = bm;
            }
        });

        // Text & font
        bind(CSSPropertyId::FontFamily, [](const std::string& val, ComputedStyle& style) { style.font_family = val; });
        bind(CSSPropertyId::FontSize, [](const std::string& val, ComputedStyle& style) { style.font_size = parseFontSizeHelper(val); });
        bind(CSSPropertyId::FontWeight, [](const std::string& val, ComputedStyle& style) { style.font_weight = fontWeightFromString(val); });
        bind(CSSPropertyId::FontStyle, [](const std::string& val, ComputedStyle& style) { style.font_style = fontStyleFromString(val); });
        bind(CSSPropertyId::FontVariant, [](const std::string& val, ComputedStyle& style) { style.font_variant = fontVariantFromString(val); });
        bind(CSSPropertyId::Font, [](const std::string& val, ComputedStyle& style) { parseFontShorthandHelper(val, style); });
        bind(CSSPropertyId::TextAlign, [](const std::string& val, ComputedStyle& style) { style.text_align = textAlignFromString(val); });
        bind(CSSPropertyId::TextAlignLast, [](const std::string& val, ComputedStyle& style) { style.text_align_last = textAlignLastFromString(val); });
        bind(CSSPropertyId::TextDecoration, [](const std::string& val, ComputedStyle& style) { style.text_decoration = textDecorationFromString(val); });
        bind(CSSPropertyId::TextDecorationLine, [](const std::string& val, ComputedStyle& style) { style.text_decoration = textDecorationFromString(val); });
        bind(CSSPropertyId::TextDecorationColor, [](const std::string& val, ComputedStyle& style) { style.text_decoration_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::TextDecorationStyle, [](const std::string& val, ComputedStyle& style) { style.text_decoration_style = textDecorationStyleFromString(val); });
        bind(CSSPropertyId::TextDecorationThickness, [](const std::string& val, ComputedStyle& style) { style.text_decoration_thickness = parseFloatHelper(val); });
        bind(CSSPropertyId::LetterSpacing, [](const std::string& val, ComputedStyle& style) {
            if (val == "normal") {
                style.letter_spacing_em = 0.0f;
            } else {
                float px = parseFloatHelper(val);
                if (val.find("em") != std::string::npos) {
                    style.letter_spacing_em = px;
                } else {
                    float font_px = style.font_size > 0.0f ? style.font_size : 16.0f;
                    style.letter_spacing_em = px / font_px;
                }
            }
        });
        bind(CSSPropertyId::WordSpacing, [](const std::string& val, ComputedStyle& style) {
            if (val == "normal") {
                style.word_spacing_px = 0.0f;
            } else {
                float px = parseFloatHelper(val);
                if (val.find("em") != std::string::npos) {
                    float font_px = style.font_size > 0.0f ? style.font_size : 16.0f;
                    style.word_spacing_px = px * font_px;
                } else {
                    style.word_spacing_px = px;
                }
            }
        });
        bind(CSSPropertyId::LineHeight, [](const std::string& val, ComputedStyle& style) {
            style.has_line_height = true;
            if (val == "normal") {
                style.line_height = -1.0f;
                style.line_height_is_unitless = true;
            } else if (val.find("px") != std::string::npos) {
                style.line_height = parseFloatHelper(val);
                style.line_height_is_unitless = false;
            } else if (val.find('%') != std::string::npos) {
                style.line_height = parseFloatHelper(val) / 100.0f;
                style.line_height_is_unitless = true;
            } else {
                style.line_height = parseFloatHelper(val);
                style.line_height_is_unitless = true;
            }
        });
        bind(CSSPropertyId::TextTransform, [](const std::string& val, ComputedStyle& style) { style.text_transform = textTransformFromString(val); });
        bind(CSSPropertyId::TextOverflow, [](const std::string& val, ComputedStyle& style) { style.text_overflow = textOverflowFromString(val); });
        bind(CSSPropertyId::WhiteSpace, [](const std::string& val, ComputedStyle& style) { style.white_space = whiteSpaceFromString(val); });
        bind(CSSPropertyId::WordBreak, [](const std::string& val, ComputedStyle& style) { style.word_break = wordBreakFromString(val); });
        bind(CSSPropertyId::OverflowWrap, [](const std::string& val, ComputedStyle& style) { style.overflow_wrap = overflowWrapFromString(val); });
        bind(CSSPropertyId::WordWrap, [](const std::string& val, ComputedStyle& style) { style.overflow_wrap = overflowWrapFromString(val); });
        bind(CSSPropertyId::Hyphens, [](const std::string& val, ComputedStyle& style) {
            std::string v = val;
            std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (v == "none" || v == "manual" || v == "auto") {
                style.hyphens = hyphensFromString(v);
            }
        });

        bind(CSSPropertyId::VerticalAlign, [](const std::string& val, ComputedStyle& style) { style.vertical_align = verticalAlignFromString(val); });
        bind(CSSPropertyId::Direction, [](const std::string& val, ComputedStyle& style) { style.direction = directionFromString(val); });
        bind(CSSPropertyId::UnicodeBidi, [](const std::string& val, ComputedStyle& style) { style.unicode_bidi = unicodeBidiFromString(val); });
        bind(CSSPropertyId::TextIndent, [](const std::string& val, ComputedStyle& style) { style.text_indent = parseFloatHelper(val); });
        bind(CSSPropertyId::TabSize, [](const std::string& val, ComputedStyle& style) {
            int tab_val = static_cast<int>(parseFloatHelper(val));
            if (tab_val > 0) style.tab_size = tab_val;
        });
        bind(CSSPropertyId::WebkitLineClamp, [](const std::string& val, ComputedStyle& style) { style.webkit_line_clamp = static_cast<int>(parseFloatHelper(val)); });
        bind(CSSPropertyId::TextShadow, [](const std::string& val, ComputedStyle& style) { CSSParser::parseTextShadow(val, style); });

        // Flexbox
        bind(CSSPropertyId::FlexDirection, [](const std::string& val, ComputedStyle& style) { style.flex_direction = flexDirectionFromString(val); });
        bind(CSSPropertyId::FlexWrap, [](const std::string& val, ComputedStyle& style) { style.flex_wrap = flexWrapFromString(val); });
        bind(CSSPropertyId::FlexFlow, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::string part;
            while (iss >> part) {
                if (part == "row" || part == "column" || part == "row-reverse" || part == "column-reverse") {
                    style.flex_direction = flexDirectionFromString(part);
                } else if (part == "wrap" || part == "nowrap" || part == "wrap-reverse") {
                    style.flex_wrap = flexWrapFromString(part);
                }
            }
        });
        bind(CSSPropertyId::JustifyContent, [](const std::string& val, ComputedStyle& style) { style.justify_content = justifyContentFromString(val); });
        bind(CSSPropertyId::JustifyItems, [](const std::string& val, ComputedStyle& style) { style.justify_items = alignItemsFromString(val); });
        bind(CSSPropertyId::JustifySelf, [](const std::string& val, ComputedStyle& style) { style.justify_self = alignSelfFromString(val); });
        bind(CSSPropertyId::AlignItems, [](const std::string& val, ComputedStyle& style) { style.align_items = alignItemsFromString(val); });
        bind(CSSPropertyId::AlignContent, [](const std::string& val, ComputedStyle& style) { style.align_content = alignContentFromString(val); });
        bind(CSSPropertyId::AlignSelf, [](const std::string& val, ComputedStyle& style) { style.align_self = alignSelfFromString(val); });
        bind(CSSPropertyId::PlaceItems, [](const std::string& val, ComputedStyle& style) { parsePlaceItemsShorthandHelper(val, style); });
        bind(CSSPropertyId::PlaceContent, [](const std::string& val, ComputedStyle& style) { parsePlaceContentShorthandHelper(val, style); });
        bind(CSSPropertyId::PlaceSelf, [](const std::string& val, ComputedStyle& style) { parsePlaceSelfShorthandHelper(val, style); });
        bind(CSSPropertyId::Flex, [](const std::string& val, ComputedStyle& style) { parseFlexShorthandHelper(val, style); });
        bind(CSSPropertyId::FlexGrow, [](const std::string& val, ComputedStyle& style) { style.flex_grow = parseFloatHelper(val); });
        bind(CSSPropertyId::FlexShrink, [](const std::string& val, ComputedStyle& style) { style.flex_shrink = parseFloatHelper(val); });
        bind(CSSPropertyId::FlexBasis, [](const std::string& val, ComputedStyle& style) { style.flex_basis = CSSParser::parseValue(val); });
        bind(CSSPropertyId::Order, [](const std::string& val, ComputedStyle& style) { style.order = static_cast<int>(parseFloatHelper(val)); });
        bind(CSSPropertyId::Gap, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<std::string> parts;
            std::string part;
            while (iss >> part) parts.push_back(part);

            if (parts.size() == 1) {
                float v = parseFloatHelper(parts[0]);
                style.gap = v;
                style.row_gap = v;
                style.column_gap = v;
            } else if (parts.size() >= 2) {
                style.row_gap = parseFloatHelper(parts[0]);
                style.column_gap = parseFloatHelper(parts[1]);
                style.gap = style.row_gap;
            } else {
                style.gap = 0.0f;
                style.row_gap = 0.0f;
                style.column_gap = 0.0f;
            }
        });
        bind(CSSPropertyId::RowGap, [](const std::string& val, ComputedStyle& style) { style.row_gap = parseFloatHelper(val); });
        bind(CSSPropertyId::ColumnGap, [](const std::string& val, ComputedStyle& style) { style.column_gap = parseFloatHelper(val); });

        // List styling
        bind(CSSPropertyId::ListStyleType, [](const std::string& val, ComputedStyle& style) {
            style.list_style_type = listStyleTypeFromString(val);
        });
        bind(CSSPropertyId::ListStylePosition, [](const std::string& val, ComputedStyle& style) {
            style.list_style_position = listStylePositionFromString(val);
        });
        bind(CSSPropertyId::ListStyleImage, [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) style.mutRare().list_style_image = "none";
            } else {
                style.mutRare().list_style_image = val;
            }
        });
        bind(CSSPropertyId::ListStyle, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::string part;

            style.list_style_position = CSSListStylePosition::Outside;
            if (style.hasRare()) style.mutRare().list_style_image = "none";
            std::string found_type;
            bool found_none = false;
            bool found_position = false;

            while (iss >> part) {
                if (part == "inside" || part == "outside") {
                    style.list_style_position = listStylePositionFromString(part);
                    found_position = true;
                } else if (part == "none") {
                    found_none = true;
                } else if (part.find("url(") == 0) {
                    style.mutRare().list_style_image = part;
                } else {
                    found_type = part;
                }
            }

            if (!found_type.empty()) {
                style.list_style_type = listStyleTypeFromString(found_type);
            } else if (found_none) {
                style.list_style_type = CSSListStyleType::None;
            } else if (found_position) {
                style.list_style_type = CSSListStyleType::Disc;
            } else {
                style.list_style_type = CSSListStyleType::None;
            }
        });

        // Form control theming
        bind(CSSPropertyId::AccentColor, [](const std::string& val, ComputedStyle& style) {
            std::string lowered = val;
            std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (lowered == "auto") {
                style.accent_color = "auto";
            } else {
                style.accent_color = CSSParser::parseColor(val);
            }
        });

        // Appearance
        bind(CSSPropertyId::Appearance, [](const std::string& val, ComputedStyle& style) {
            std::string v = val;
            std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            style.appearance = appearanceFromString(v);
        });
        bind(CSSPropertyId::Resize, [](const std::string& val, ComputedStyle& style) {
            std::string v = val;
            std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (v == "none" || v == "both" || v == "horizontal" || v == "vertical") {
                style.resize = resizeFromString(v);
            }
        });
        bind(CSSPropertyId::WillChange, [](const std::string& val, ComputedStyle& style) {
            std::string trimmed = trimWhitespace(val);
            if (trimmed.empty() || trimmed == "auto") {
                if (style.hasRare()) style.mutRare().will_change = "auto";
            } else {
                style.mutRare().will_change = std::move(trimmed);
            }
        });

        // Rendering isolation, container queries, scroll snap (stored in CoW StyleRareData)
        bind(CSSPropertyId::Contain, [](const std::string& val, ComputedStyle& style) { style.mutRare().contain = trimWhitespace(val); });
        bind(CSSPropertyId::ContentVisibility, [](const std::string& val, ComputedStyle& style) { style.mutRare().content_visibility = trimWhitespace(val); });
        bind(CSSPropertyId::ContainerType, [](const std::string& val, ComputedStyle& style) { style.mutRare().container_type = trimWhitespace(val); });
        bind(CSSPropertyId::ContainerName, [](const std::string& val, ComputedStyle& style) { style.mutRare().container_name = trimWhitespace(val); });
        bind(CSSPropertyId::Container, [](const std::string& val, ComputedStyle& style) {
            auto& r = style.mutRare();
            auto slash = val.find('/');
            if (slash != std::string::npos) {
                r.container_name = trimWhitespace(val.substr(0, slash));
                r.container_type = trimWhitespace(val.substr(slash + 1));
            } else {
                r.container_type = trimWhitespace(val);
            }
        });
        bind(CSSPropertyId::ScrollSnapType, [](const std::string& val, ComputedStyle& style) { style.mutRare().scroll_snap_type = trimWhitespace(val); });
        bind(CSSPropertyId::ScrollSnapAlign, [](const std::string& val, ComputedStyle& style) { style.mutRare().scroll_snap_align = trimWhitespace(val); });
        bind(CSSPropertyId::ScrollSnapStop, [](const std::string& val, ComputedStyle& style) { style.mutRare().scroll_snap_stop = trimWhitespace(val); });

        // Table properties
        bind(CSSPropertyId::BorderCollapse, [](const std::string& val, ComputedStyle& style) {
            std::string v = val;
            std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            style.border_collapse = borderCollapseFromString(v);
        });

        // Color scheme (UA/form control theming)
        bind(CSSPropertyId::ColorScheme, [](const std::string& val, ComputedStyle& style) {
            std::string v = val;
            std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            size_t light_pos = v.find("light");
            size_t dark_pos = v.find("dark");
            if (light_pos == std::string::npos && dark_pos == std::string::npos) {
                style.color_scheme = CSSColorScheme::Normal;
            } else if (light_pos == std::string::npos) {
                style.color_scheme = CSSColorScheme::Dark;
            } else if (dark_pos == std::string::npos) {
                style.color_scheme = CSSColorScheme::Light;
            } else {
                style.color_scheme = (light_pos < dark_pos) ? CSSColorScheme::Light : CSSColorScheme::Dark;
            }
        });

        bind(CSSPropertyId::BorderSpacing, [](const std::string& val, ComputedStyle& style) {
            std::string v = trimWhitespace(val);
            size_t space_pos = v.find(' ');
            if (space_pos != std::string::npos) {
                style.border_spacing_x = parseFloatHelper(v.substr(0, space_pos));
                style.border_spacing_y = parseFloatHelper(v.substr(space_pos + 1));
            } else {
                style.border_spacing_x = parseFloatHelper(v);
                style.border_spacing_y = style.border_spacing_x;
            }
        });
        bind(CSSPropertyId::TableLayout, [](const std::string& val, ComputedStyle& style) {
            std::string v = val;
            std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            style.table_layout = tableLayoutFromString(v);
        });
        bind(CSSPropertyId::CaptionSide, [](const std::string& val, ComputedStyle& style) {
            std::string v = val;
            std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (v == "top" || v == "bottom") {
                style.caption_side = captionSideFromString(v);
            }
        });

        // Transform
        bind(CSSPropertyId::Transform, [](const std::string& val, ComputedStyle& style) { CSSParser::parseTransform(val, style); });
        bind(CSSPropertyId::TransformOrigin, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<std::string> parts;
            std::string part;
            while (iss >> part) parts.push_back(part);

            auto parseOrigin = [](const std::string& v) -> float {
                std::string lowered = v;
                std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                if (lowered == "left" || lowered == "top") return 0.0f;
                if (lowered == "center") return 50.0f;
                if (lowered == "right" || lowered == "bottom") return 100.0f;
                if (lowered.find('%') != std::string::npos) return parseFloatHelper(lowered);
                return parseFloatHelper(lowered) * 0.5f;
            };

            if (!parts.empty()) {
                style.transform_origin_x = parseOrigin(parts[0]);
                style.transform_origin_y = parts.size() > 1 ? parseOrigin(parts[1]) : style.transform_origin_x;
            }
        });
        bind(CSSPropertyId::TransformStyle, [](const std::string& val, ComputedStyle& style) { style.mutRare().transform_style = transformStyleFromString(val); });
        bind(CSSPropertyId::Perspective, [](const std::string& val, ComputedStyle& style) { style.mutRare().perspective = parseFloatHelper(val); });
        bind(CSSPropertyId::PerspectiveOrigin, [](const std::string& val, ComputedStyle& style) {
            std::istringstream iss(val);
            std::vector<std::string> parts;
            std::string part;
            while (iss >> part) parts.push_back(part);
            if (!parts.empty()) {
                auto& r = style.mutRare();
                r.perspective_origin_x = parseFloatHelper(parts[0]);
                r.perspective_origin_y = parts.size() > 1 ? parseFloatHelper(parts[1]) : r.perspective_origin_x;
            }
        });
        bind(CSSPropertyId::BackfaceVisibility, [](const std::string& val, ComputedStyle& style) { style.mutRare().backface_visibility = backfaceVisibilityFromString(val); });

        // Transitions (stored in CoW StyleRareData)
        bind(CSSPropertyId::Transition, [](const std::string& val, ComputedStyle& style) {
            auto parsed = CSSParser::parseTransition(val);
            if (parsed.empty()) {
                if (style.hasRare()) style.mutRare().transitions.clear();
            } else {
                style.mutRare().transitions = std::move(parsed);
            }
        });
        bind(CSSPropertyId::TransitionProperty, [](const std::string& val, ComputedStyle& style) {
            auto& t = style.mutRare().transitions;
            if (t.empty()) t.push_back(CSSTransition());
            t[0].property = val;
        });
        bind(CSSPropertyId::TransitionDuration, [](const std::string& val, ComputedStyle& style) {
            auto& t = style.mutRare().transitions;
            if (t.empty()) t.push_back(CSSTransition());
            float time = parseFloatHelper(val);
            if (val.find("ms") != std::string::npos) time /= 1000.0f;
            t[0].duration = time;
        });
        bind(CSSPropertyId::TransitionTimingFunction, [](const std::string& val, ComputedStyle& style) {
            auto& t = style.mutRare().transitions;
            if (t.empty()) t.push_back(CSSTransition());
            t[0].timing_function = val;
        });
        bind(CSSPropertyId::TransitionDelay, [](const std::string& val, ComputedStyle& style) {
            auto& t = style.mutRare().transitions;
            if (t.empty()) t.push_back(CSSTransition());
            float time = parseFloatHelper(val);
            if (val.find("ms") != std::string::npos) time /= 1000.0f;
            t[0].delay = time;
        });

        // Animations (stored in CoW StyleRareData)
        bind(CSSPropertyId::Animation, [](const std::string& val, ComputedStyle& style) {
            std::vector<CSSAnimation> parsed;
            for (const auto& part : css_parser_internal::splitTopLevel(val, ',')) {
                std::string lowered = css_parser_internal::trimASCII(part);
                std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                if (lowered.empty() || lowered == "none") continue;
                parsed.push_back(CSSParser::parseAnimation(part));
            }
            if (parsed.empty()) {
                if (style.hasRare()) style.mutRare().animations.clear();
            } else {
                style.mutRare().animations = std::move(parsed);
            }
        });
        bind(CSSPropertyId::AnimationName, [](const std::string& val, ComputedStyle& style) {
            auto& a = style.mutRare().animations;
            if (a.empty()) a.push_back(CSSAnimation());
            a[0].name = val;
        });
        bind(CSSPropertyId::AnimationDuration, [](const std::string& val, ComputedStyle& style) {
            auto& a = style.mutRare().animations;
            if (a.empty()) a.push_back(CSSAnimation());
            float time = parseFloatHelper(val);
            if (val.find("ms") != std::string::npos) time /= 1000.0f;
            a[0].duration = time;
        });
        bind(CSSPropertyId::AnimationTimingFunction, [](const std::string& val, ComputedStyle& style) {
            auto& a = style.mutRare().animations;
            if (a.empty()) a.push_back(CSSAnimation());
            a[0].timing_function = val;
        });
        bind(CSSPropertyId::AnimationDelay, [](const std::string& val, ComputedStyle& style) {
            auto& a = style.mutRare().animations;
            if (a.empty()) a.push_back(CSSAnimation());
            float time = parseFloatHelper(val);
            if (val.find("ms") != std::string::npos) time /= 1000.0f;
            a[0].delay = time;
        });
        bind(CSSPropertyId::AnimationIterationCount, [](const std::string& val, ComputedStyle& style) {
            auto& a = style.mutRare().animations;
            if (a.empty()) a.push_back(CSSAnimation());
            a[0].iteration_count = (val == "infinite") ? -1 : static_cast<int>(parseFloatHelper(val));
        });
        bind(CSSPropertyId::AnimationDirection, [](const std::string& val, ComputedStyle& style) {
            auto& a = style.mutRare().animations;
            if (a.empty()) a.push_back(CSSAnimation());
            a[0].direction = val;
        });
        bind(CSSPropertyId::AnimationFillMode, [](const std::string& val, ComputedStyle& style) {
            auto& a = style.mutRare().animations;
            if (a.empty()) a.push_back(CSSAnimation());
            a[0].fill_mode = val;
        });
        bind(CSSPropertyId::AnimationPlayState, [](const std::string& val, ComputedStyle& style) {
            auto& a = style.mutRare().animations;
            if (a.empty()) a.push_back(CSSAnimation());
            a[0].play_state = val;
        });

        // Misc
        bind(CSSPropertyId::ClipPath, [](const std::string& val, ComputedStyle& style) {
            if (val == "none") {
                if (style.hasRare()) style.mutRare().clip_path.clear();
            } else {
                style.mutRare().clip_path = val;
            }
        });
        bind(CSSPropertyId::PointerEvents, [](const std::string& val, ComputedStyle& style) { style.pointer_events = pointerEventsFromString(val); });
        bind(CSSPropertyId::UserSelect, [](const std::string& val, ComputedStyle& style) { style.user_select = userSelectFromString(val); });
        bind(CSSPropertyId::TouchAction, [](const std::string& val, ComputedStyle& style) { style.touch_action = touchActionFromString(val); });
        bind(CSSPropertyId::CaretColor, [](const std::string& val, ComputedStyle& style) { style.caret_color = CSSParser::parseColor(val); });
        bind(CSSPropertyId::Float, [](const std::string& val, ComputedStyle& style) { style.float_value = floatFromString(val); });
        bind(CSSPropertyId::Clear, [](const std::string& val, ComputedStyle& style) { style.clear = clearFromString(val); });
        bind(CSSPropertyId::Isolation, [](const std::string& val, ComputedStyle& style) { style.isolation_isolate = (val == "isolate"); });

        // Counters / generated content (stored in CoW StyleRareData)
        bind(CSSPropertyId::CounterReset, [](const std::string& val, ComputedStyle& style) {
            auto parsed = parseCounterDirectiveList(val, false);
            if (parsed.empty()) {
                if (style.hasRare()) style.mutRare().counter_resets.clear();
            } else {
                style.mutRare().counter_resets = std::move(parsed);
            }
        });
        bind(CSSPropertyId::CounterIncrement, [](const std::string& val, ComputedStyle& style) {
            auto parsed = parseCounterDirectiveList(val, true);
            if (parsed.empty()) {
                if (style.hasRare()) style.mutRare().counter_increments.clear();
            } else {
                style.mutRare().counter_increments = std::move(parsed);
            }
        });
        bind(CSSPropertyId::Quotes, [](const std::string& val, ComputedStyle& style) {
            auto& r = style.mutRare();
            r.has_quotes = true;
            std::string lower_val = val;
            std::transform(lower_val.begin(), lower_val.end(), lower_val.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower_val == "auto") {
                r.quotes_auto = true;
                r.quotes.clear();
            } else {
                r.quotes_auto = false;
                r.quotes = parseQuotesList(val);
            }
        });
        bind(CSSPropertyId::Content, [](const std::string& val, ComputedStyle& style) {
            if (val == "none" || val == "normal") {
                if (style.hasRare()) {
                    auto& r = style.mutRare();
                    r.content_raw.clear();
                    r.content_tokens.clear();
                    r.content.clear();
                }
                return;
            }
            auto& r = style.mutRare();
            r.content_raw = val;
            r.content_tokens.clear();
            r.content.clear();
            std::string literal_only;
            r.content_tokens = parseContentTokens(val, literal_only);
            r.content = std::move(literal_only);
        });

        return table;
    }();
    return handlers;
}

// Helper: parseFloat wrapper for use in lambdas
inline float parseFontSizeHelper(const std::string& s) {
    // Trim and convert to lowercase for keyword comparison
    std::string v = s;
    v.erase(0, v.find_first_not_of(" \t\n\r"));
    size_t last = v.find_last_not_of(" \t\n\r");
    if (last != std::string::npos && last + 1 < v.size()) {
        v.erase(last + 1);
    }

    std::string lower = v;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    // Handle font-size absolute keywords (CSS spec)
    if (lower == "xx-small") return 10.0f;
    if (lower == "x-small") return 12.0f;
    if (lower == "small") return 14.0f;
    if (lower == "medium") return 16.0f;  // Default font size
    if (lower == "large") return 18.0f;
    if (lower == "x-large") return 24.0f;
    if (lower == "xx-large") return 32.0f;

    // For relative keywords (smaller/larger), we need parent context
    // For now, return a reasonable default - this should be handled in style engine
    // TODO: Implement smaller/larger in style_engine.cpp using parent font-size
    if (lower == "smaller") return 14.0f;  // Approximate smaller
    if (lower == "larger") return 18.0f;   // Approximate larger

    return CSSParser::parseFloat(s);
}

inline float parseFloatHelper(const std::string& s) {
    // Trim and convert to lowercase for keyword comparison
    std::string v = s;
    v.erase(0, v.find_first_not_of(" \t\n\r"));
    size_t last = v.find_last_not_of(" \t\n\r");
    if (last != std::string::npos && last + 1 < v.size()) {
        v.erase(last + 1);
    }

    std::string lower = v;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    // Handle border-width keywords (CSS spec: thin=1px, medium=3px, thick=5px)
    if (lower == "thin") return 1.0f;
    if (lower == "medium") return 3.0f;
    if (lower == "thick") return 5.0f;

    return CSSParser::parseFloat(s);
}

// ============================================================================
// Counters / generated content helpers
// ============================================================================

static void skipWs(std::string_view sv, size_t& i) {
    while (i < sv.size() && std::isspace(static_cast<unsigned char>(sv[i]))) {
        ++i;
    }
}

static bool consumeChar(std::string_view sv, size_t& i, char c) {
    skipWs(sv, i);
    if (i < sv.size() && sv[i] == c) {
        ++i;
        return true;
    }
    return false;
}

static std::string parseIdentToken(std::string_view sv, size_t& i) {
    skipWs(sv, i);
    size_t start = i;
    while (i < sv.size()) {
        char c = sv[i];
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ) {
            ++i;
            continue;
        }
        break;
    }
    if (i <= start) {
        return {};
    }
    return std::string(sv.substr(start, i - start));
}

static bool parseSignedIntToken(std::string_view sv, size_t& i, int& out) {
    skipWs(sv, i);
    if (i >= sv.size()) return false;

    size_t start = i;
    if (sv[i] == '+' || sv[i] == '-') {
        ++i;
    }
    size_t digits_start = i;
    while (i < sv.size() && std::isdigit(static_cast<unsigned char>(sv[i]))) {
        ++i;
    }
    if (i == digits_start) {
        i = start;
        return false;
    }

    if (dong::parse::tryParseInt(sv.substr(start, i - start), out)) {
        return true;
    }
    i = start;
    return false;
}

static std::string parseQuotedStringToken(std::string_view sv, size_t& i, bool& ok) {
    skipWs(sv, i);
    ok = false;
    if (i >= sv.size()) return {};

    char quote = sv[i];
    if (quote != '\'' && quote != '"') {
        return {};
    }
    ++i;

    auto isHex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return 0;
    };
    auto appendUtf8 = [](std::string& dst, uint32_t cp) {
        if (cp <= 0x7Fu) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            dst.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            dst.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            dst.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    };

    std::string out;
    while (i < sv.size()) {
        char c = sv[i++];
        if (c == quote) {
            ok = true;
            return out;
        }
        if (c != '\\' || i >= sv.size()) {
            out.push_back(c);
            continue;
        }

        // CSS-style escapes inside strings.
        char n = sv[i++];

        // Line continuation: "\\\n" or "\\\r\n".
        if (n == '\n') {
            continue;
        }
        if (n == '\r') {
            if (i < sv.size() && sv[i] == '\n') ++i;
            continue;
        }



        // Standard CSS hex escape: \HHHHHH (1-6 hex digits) with optional trailing whitespace.
        if (isHex(n)) {
            uint32_t cp = static_cast<uint32_t>(hexVal(n));
            int digits = 1;
            while (i < sv.size() && digits < 6 && isHex(sv[i])) {
                cp = (cp << 4) | static_cast<uint32_t>(hexVal(sv[i++]));
                ++digits;
            }
            // Optional whitespace after hex escape.
            if (i < sv.size() && std::isspace(static_cast<unsigned char>(sv[i]))) {
                ++i;
            }
            appendUtf8(out, cp);
            continue;
        }

        // Simple escapes.
        switch (n) {
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'r': out.push_back('\r'); break;
            case '\\': out.push_back('\\'); break;
            case '\'': out.push_back('\''); break;
            case '"': out.push_back('"'); break;
            default: out.push_back(n); break;
        }
    }
    return {};
}


static std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

inline std::vector<ComputedStyle::CounterDirective> parseCounterDirectiveList(const std::string& val,
                                                                            bool is_increment) {
    std::vector<ComputedStyle::CounterDirective> out;
    std::string_view sv(val);
    size_t i = 0;
    skipWs(sv, i);

    if (toLowerAscii(std::string(sv.substr(i))) == "none") {
        return out;
    }

    while (i < sv.size()) {
        std::string name = parseIdentToken(sv, i);
        if (name.empty()) {
            break;
        }

        ComputedStyle::CounterDirective d;
        d.name = name;
        d.value = is_increment ? 1 : 0;
        d.has_value = false;

        int num = 0;
        size_t before_num = i;
        if (parseSignedIntToken(sv, i, num)) {
            d.value = num;
            d.has_value = true;
        } else {
            i = before_num;
        }

        out.push_back(std::move(d));
        skipWs(sv, i);
    }

    return out;
}

// Helper function to get language-specific quotes
// Returns quotes for given language code (e.g., "en", "fr", "de")
// If language not found, returns default English quotes
inline std::vector<std::string> getQuotesForLanguage(const std::string& lang) {
    std::string lower_lang = trimWhitespace(lang);
    std::transform(lower_lang.begin(), lower_lang.end(), lower_lang.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // Language-specific quote pairs
    static const std::unordered_map<std::string, std::vector<std::string>> kLanguageQuotes = {
        // Default/English
        {"", {"\u201C", "\u201D", "\u2018", "\u2019"}},
        {"en", {"\u201C", "\u201D", "\u2018", "\u2019"}},

        // French
        {"fr", {"\u00AB", "\u00BB", "\u2039", "\u203A"}},

        // German
        {"de", {"\u201E", "\u201C", "\u201A", "\u2018"}},

        // Spanish/Catalan
        {"es", {"\u00AB", "\u00BB", "\u2039", "\u203A"}},
        {"ca", {"\u00AB", "\u00BB", "\u2039", "\u203A"}},

        // Italian
        {"it", {"\u00AB", "\u00BB", "\u2039", "\u203A"}},

        // Russian/Ukrainian
        {"ru", {"\u00AB", "\u00BB", "\u201E", "\u201C"}},
        {"uk", {"\u00AB", "\u00BB", "\u201E", "\u201C"}},

        // Chinese (simplified and traditional both use corner brackets)
        {"zh", {"\u300C", "\u300D", "\u300E", "\u300F"}},

        // Japanese (same as Chinese)
        {"ja", {"\u300C", "\u300D", "\u300E", "\u300F"}},

        // Korean (also uses corner brackets)
        {"ko", {"\u300C", "\u300D", "\u300E", "\u300F"}},

        // Greek
        {"el", {"\u00AB", "\u00BB", "\u2018", "\u2019"}},

        // Hungarian
        {"hu", {"\u201E", "\u201D", "\u00BB", "\u00AB"}},

        // Polish
        {"pl", {"\u201E", "\u201D", "\u00AB", "\u00BB"}},

        // Czech
        {"cs", {"\u201E", "\u201C", "\u201A", "\u2018"}},

        // Slovak
        {"sk", {"\u201E", "\u201C", "\u201A", "\u2018"}},

        // Swedish
        {"sv", {"\u201D", "\u201D", "\u2019", "\u2019"}},

        // Finnish
        {"fi", {"\u201D", "\u201D", "\u2019", "\u2019"}},

        // Danish (same as Swedish/Finnish)
        {"da", {"\u201D", "\u201D", "\u2019", "\u2019"}},

        // Norwegian
        {"no", {"\u00AB", "\u00BB", "\u2039", "\u203A"}},
        {"nb", {"\u00AB", "\u00BB", "\u2039", "\u203A"}},  // Norwegian Bokm濮樻悋
        {"nn", {"\u00AB", "\u00BB", "\u2039", "\u203A"}},  // Norwegian Nynorsk
    };

    // Look for exact language match
    auto it = kLanguageQuotes.find(lower_lang);
    if (it != kLanguageQuotes.end()) {
        return it->second;
    }

    // Check for primary language code (before any hyphen, e.g., "en-US" -> "en")
    size_t hyphen_pos = lower_lang.find('-');
    if (hyphen_pos != std::string::npos) {
        std::string primary = lower_lang.substr(0, hyphen_pos);
        it = kLanguageQuotes.find(primary);
        if (it != kLanguageQuotes.end()) {
            return it->second;
        }
    }

    // Default to English quotes
    return kLanguageQuotes.at("");
}

inline std::vector<std::string> parseQuotesList(const std::string& val) {
    std::string_view sv(val);
    size_t i = 0;
    skipWs(sv, i);

    // Check for "auto" or "none"
    std::string lower = toLowerAscii(std::string(sv.substr(i)));

    if (lower == "none") {
        return {};  // Empty vector means no quotes
    }

    if (lower == "auto") {
        // Return empty vector with special marker to resolve at rendering time
        // We use a single empty string as a marker
        std::vector<std::string> marker;
        marker.push_back("");  // Empty string indicates "auto"
        return marker;
    }

    // Parse custom quote pairs
    std::vector<std::string> out;
    while (i < sv.size()) {
        bool ok = false;
        std::string s = parseQuotedStringToken(sv, i, ok);
        if (!ok) {
            break;
        }
        out.push_back(std::move(s));
        skipWs(sv, i);
    }

    // Must be pairs.
    if (out.size() % 2 == 1) {
        out.pop_back();
    }
    return out;
}

static void consumeUntilMatchingParen(std::string_view sv, size_t& i) {
    int depth = 0;
    while (i < sv.size()) {
        char c = sv[i++];
        if (c == '(') ++depth;
        else if (c == ')') {
            if (depth == 0) return;
            --depth;
        } else if (c == '\'' || c == '"') {
            // Skip strings inside args.
            --i;
            bool ok = false;
            (void)parseQuotedStringToken(sv, i, ok);
        }
    }
}

inline std::vector<ComputedStyle::ContentToken> parseContentTokens(const std::string& val,
                                                                   std::string& out_literal_only) {
    std::vector<ComputedStyle::ContentToken> tokens;

    std::string_view sv(val);
    size_t i = 0;
    bool literal_only = true;
    std::string literal_acc;

    while (i < sv.size()) {
        skipWs(sv, i);
        if (i >= sv.size()) break;

        // String literal
        if (sv[i] == '\'' || sv[i] == '"') {
            bool ok = false;
            std::string s = parseQuotedStringToken(sv, i, ok);
            if (!ok) break;

            ComputedStyle::ContentToken t;
            t.type = ComputedStyle::ContentToken::Type::String;
            t.text = s;
            tokens.push_back(std::move(t));
            literal_acc += s;
            continue;
        }

        // Identifier / function
        std::string name = parseIdentToken(sv, i);
        if (name.empty()) {
            break;
        }
        std::string lower = toLowerAscii(name);

        // Keywords
        if (lower == "open-quote" || lower == "close-quote" ||
            lower == "no-open-quote" || lower == "no-close-quote") {
            ComputedStyle::ContentToken t;
            if (lower == "open-quote") t.type = ComputedStyle::ContentToken::Type::OpenQuote;
            else if (lower == "close-quote") t.type = ComputedStyle::ContentToken::Type::CloseQuote;
            else if (lower == "no-open-quote") t.type = ComputedStyle::ContentToken::Type::NoOpenQuote;
            else t.type = ComputedStyle::ContentToken::Type::NoCloseQuote;
            tokens.push_back(std::move(t));
            literal_only = false;
            continue;
        }

        // counter(...) / counters(...)
        if (consumeChar(sv, i, '(')) {
            if (lower == "counter" || lower == "counters") {
                ComputedStyle::ContentToken t;
                t.type = (lower == "counter")
                    ? ComputedStyle::ContentToken::Type::Counter
                    : ComputedStyle::ContentToken::Type::Counters;

                // name
                std::string counter_name = parseIdentToken(sv, i);
                if (counter_name.empty()) {
                    // Try quoted name.
                    bool ok = false;
                    counter_name = parseQuotedStringToken(sv, i, ok);
                }
                t.text = counter_name;

                bool separator_set = false;
                if (t.type == ComputedStyle::ContentToken::Type::Counters) {
                    // separator (required 2nd arg for counters())
                    if (consumeChar(sv, i, ',')) {
                        bool ok = false;
                        std::string sep = parseQuotedStringToken(sv, i, ok);
                        if (ok) {
                            t.separator = sep;
                            separator_set = true;
                        }
                    }
                    if (!separator_set) {
                        t.separator = "."; // default separator
                    }
                    // Optional style param (3rd arg for counters())
                    if (consumeChar(sv, i, ',')) {
                        std::string style_ident = parseIdentToken(sv, i);
                        if (!style_ident.empty()) {
                            t.style = style_ident;
                        }
                    }
                } else {
                    // counter(): optional style param (2nd arg)
                    if (consumeChar(sv, i, ',')) {
                        std::string style_ident = parseIdentToken(sv, i);
                        if (!style_ident.empty()) {
                            t.style = style_ident;
                        }
                    }
                }

                // Skip any remaining args
                consumeUntilMatchingParen(sv, i);

                tokens.push_back(std::move(t));
                literal_only = false;
                continue;
            }

            // Unknown function: skip args.
            consumeUntilMatchingParen(sv, i);
            literal_only = false;
            continue;
        }

        // Unknown identifier token: treat as non-literal, ignore.
        literal_only = false;
    }

    out_literal_only = literal_only ? literal_acc : std::string();
    return tokens;
}

// Helper wrappers that call CSSParser static methods (for use in dispatch table)
inline void parseMarginShorthandHelper(const std::string& value, ComputedStyle& style) {
    // Use paren-depth-aware tokenization so env(name, fallback) is kept as one token
    std::vector<std::string> parts;
    std::string part;
    int paren_depth = 0;
    for (size_t i = 0; i < value.size(); ++i) {
        char c = value[i];
        if (c == '(') { ++paren_depth; part += c; }
        else if (c == ')') { --paren_depth; part += c; }
        else if ((c == ' ' || c == '\t' || c == '\n' || c == '\r') && paren_depth == 0) {
            if (!part.empty()) { parts.push_back(part); part.clear(); }
        } else { part += c; }
    }
    if (!part.empty()) parts.push_back(part);
    
    if (parts.size() == 1) {
        auto v = CSSParser::parseValue(parts[0]);
        style.margin_top = style.margin_right = style.margin_bottom = style.margin_left = v;
    } else if (parts.size() == 2) {
        style.margin_top = style.margin_bottom = CSSParser::parseValue(parts[0]);
        style.margin_left = style.margin_right = CSSParser::parseValue(parts[1]);
    } else if (parts.size() == 3) {
        style.margin_top = CSSParser::parseValue(parts[0]);
        style.margin_left = style.margin_right = CSSParser::parseValue(parts[1]);
        style.margin_bottom = CSSParser::parseValue(parts[2]);
    } else if (parts.size() >= 4) {
        style.margin_top = CSSParser::parseValue(parts[0]);
        style.margin_right = CSSParser::parseValue(parts[1]);
        style.margin_bottom = CSSParser::parseValue(parts[2]);
        style.margin_left = CSSParser::parseValue(parts[3]);
    }
}

inline void parsePaddingShorthandHelper(const std::string& value, ComputedStyle& style) {
    // Use paren-depth-aware tokenization so env(name, fallback) is kept as one token
    std::vector<std::string> parts;
    std::string part;
    int paren_depth = 0;
    for (size_t i = 0; i < value.size(); ++i) {
        char c = value[i];
        if (c == '(') { ++paren_depth; part += c; }
        else if (c == ')') { --paren_depth; part += c; }
        else if ((c == ' ' || c == '\t' || c == '\n' || c == '\r') && paren_depth == 0) {
            if (!part.empty()) { parts.push_back(part); part.clear(); }
        } else { part += c; }
    }
    if (!part.empty()) parts.push_back(part);
    
    if (parts.size() == 1) {
        auto v = CSSParser::parseValue(parts[0]);
        style.padding_top = style.padding_right = style.padding_bottom = style.padding_left = v;
    } else if (parts.size() == 2) {
        style.padding_top = style.padding_bottom = CSSParser::parseValue(parts[0]);
        style.padding_left = style.padding_right = CSSParser::parseValue(parts[1]);
    } else if (parts.size() == 3) {
        style.padding_top = CSSParser::parseValue(parts[0]);
        style.padding_left = style.padding_right = CSSParser::parseValue(parts[1]);
        style.padding_bottom = CSSParser::parseValue(parts[2]);
    } else if (parts.size() >= 4) {
        style.padding_top = CSSParser::parseValue(parts[0]);
        style.padding_right = CSSParser::parseValue(parts[1]);
        style.padding_bottom = CSSParser::parseValue(parts[2]);
        style.padding_left = CSSParser::parseValue(parts[3]);
    }
}

inline void parseBorderShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::vector<std::string> parts;
    std::string current;
    int paren_depth = 0;
    
    for (size_t i = 0; i < value.size(); ++i) {
        char c = value[i];
        if (c == '(') { ++paren_depth; current += c; }
        else if (c == ')') { --paren_depth; current += c; }
        else if (c == ' ' && paren_depth == 0) {
            if (!current.empty()) { parts.push_back(current); current.clear(); }
        } else { current += c; }
    }
    if (!current.empty()) parts.push_back(current);
    
    for (const auto& part : parts) {
        if (part.empty()) continue;
        if (std::isdigit(static_cast<unsigned char>(part[0])) || part[0] == '.') {
            style.border_width = parseFloatHelper(part);
        } else if (part == "solid" || part == "dashed" || part == "dotted" || 
                   part == "double" || part == "none" || part == "hidden") {
            style.border_style = borderStyleFromString(part);
        } else {
            style.border_color = CSSParser::parseColor(part);
        }
    }

    // Shorthand `border` sets all sides.
    style.border_top_width = style.border_width;
    style.border_right_width = style.border_width;
    style.border_bottom_width = style.border_width;
    style.border_left_width = style.border_width;
    style.border_top_color = style.border_color;
    style.border_right_color = style.border_color;
    style.border_bottom_color = style.border_color;
    style.border_left_color = style.border_color;
    style.border_top_style = style.border_style;
    style.border_right_style = style.border_style;
    style.border_bottom_style = style.border_style;
    style.border_left_style = style.border_style;
}


inline void parseBorderRadiusShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::istringstream iss(value);
    std::vector<std::string> parts;
    std::string part;
    while (iss >> part) parts.push_back(part);

    if (parts.size() == 1) {
        CSSValue v = CSSParser::parseValue(parts[0]);
        style.border_radius = v.value;
        style.border_top_left_radius = v;
        style.border_top_right_radius = v;
        style.border_bottom_left_radius = v;
        style.border_bottom_right_radius = v;
    } else if (parts.size() == 2) {
        style.border_top_left_radius = style.border_bottom_right_radius = CSSParser::parseValue(parts[0]);
        style.border_top_right_radius = style.border_bottom_left_radius = CSSParser::parseValue(parts[1]);
    } else if (parts.size() == 3) {
        style.border_top_left_radius = CSSParser::parseValue(parts[0]);
        style.border_top_right_radius = style.border_bottom_left_radius = CSSParser::parseValue(parts[1]);
        style.border_bottom_right_radius = CSSParser::parseValue(parts[2]);
    } else if (parts.size() >= 4) {
        style.border_top_left_radius = CSSParser::parseValue(parts[0]);
        style.border_top_right_radius = CSSParser::parseValue(parts[1]);
        style.border_bottom_right_radius = CSSParser::parseValue(parts[2]);
        style.border_bottom_left_radius = CSSParser::parseValue(parts[3]);
    }

    if (parts.size() >= 2 &&
        style.border_top_left_radius.isPixel() &&
        style.border_top_right_radius.isPixel() &&
        style.border_bottom_left_radius.isPixel() &&
        style.border_bottom_right_radius.isPixel()) {
        style.border_radius = std::max(
            std::max(style.border_top_left_radius.value, style.border_top_right_radius.value),
            std::max(style.border_bottom_left_radius.value, style.border_bottom_right_radius.value));
    }
}

inline void parseBorderImageShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::string remaining = value;
    auto& r = style.mutRare();

    // 1. Extract url(...) source
    size_t url_start = remaining.find("url(");
    if (url_start != std::string::npos) {
        size_t url_end = url_start + 4;
        int depth = 1;
        while (url_end < remaining.size() && depth > 0) {
            if (remaining[url_end] == '(') ++depth;
            else if (remaining[url_end] == ')') --depth;
            ++url_end;
        }
        r.border_image_source = remaining.substr(url_start, url_end - url_start);
        remaining = remaining.substr(0, url_start) + remaining.substr(url_end);
    } else if (remaining.find("none") != std::string::npos) {
        r.border_image_source.clear();
        size_t pos = remaining.find("none");
        remaining = remaining.substr(0, pos) + remaining.substr(pos + 4);
    }

    size_t first = remaining.find_first_not_of(" \t\n\r");
    if (first == std::string::npos) return;
    size_t last = remaining.find_last_not_of(" \t\n\r");
    remaining = remaining.substr(first, last - first + 1);
    if (remaining.empty()) return;

    // 2. Split on '/' to separate slice from width
    std::string slice_part;
    std::string width_part;
    size_t slash_pos = remaining.find('/');
    if (slash_pos != std::string::npos) {
        slice_part = remaining.substr(0, slash_pos);
        width_part = remaining.substr(slash_pos + 1);
    } else {
        slice_part = remaining;
    }

    // 3. Parse slice part (numbers + fill/no-fill + repeat keywords)
    std::string repeat_str;
    {
        std::istringstream iss(slice_part);
        std::vector<float> nums;
        std::string part;
        bool found_fill = false;
        bool found_nofill = false;
        while (iss >> part) {
            std::string lower = part;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower == "fill") { found_fill = true; continue; }
            if (lower == "no-fill") { found_nofill = true; continue; }
            if (lower == "stretch" || lower == "repeat" || lower == "round") {
                repeat_str += (repeat_str.empty() ? "" : " ") + lower;
                continue;
            }
            nums.push_back(parseFloatHelper(part));
        }
        if (found_nofill) r.border_image_fill = false;
        else if (found_fill) r.border_image_fill = true;

        if (nums.size() == 1) {
            r.border_image_slice_top = r.border_image_slice_right =
                r.border_image_slice_bottom = r.border_image_slice_left = nums[0];
        } else if (nums.size() == 2) {
            r.border_image_slice_top = r.border_image_slice_bottom = nums[0];
            r.border_image_slice_right = r.border_image_slice_left = nums[1];
        } else if (nums.size() == 3) {
            r.border_image_slice_top = nums[0];
            r.border_image_slice_right = r.border_image_slice_left = nums[1];
            r.border_image_slice_bottom = nums[2];
        } else if (nums.size() >= 4) {
            r.border_image_slice_top = nums[0];
            r.border_image_slice_right = nums[1];
            r.border_image_slice_bottom = nums[2];
            r.border_image_slice_left = nums[3];
        }
    }

    // 4. Parse width part (if present)
    if (!width_part.empty()) {
        std::istringstream iss(width_part);
        std::vector<float> nums;
        std::string part;
        while (iss >> part) {
            std::string lower = part;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower == "stretch" || lower == "repeat" || lower == "round") {
                repeat_str += (repeat_str.empty() ? "" : " ") + lower;
                continue;
            }
            nums.push_back(parseFloatHelper(part));
        }
        if (nums.size() == 1) {
            r.border_image_width_top = r.border_image_width_right =
                r.border_image_width_bottom = r.border_image_width_left = nums[0];
        } else if (nums.size() == 2) {
            r.border_image_width_top = r.border_image_width_bottom = nums[0];
            r.border_image_width_right = r.border_image_width_left = nums[1];
        } else if (nums.size() == 3) {
            r.border_image_width_top = nums[0];
            r.border_image_width_right = r.border_image_width_left = nums[1];
            r.border_image_width_bottom = nums[2];
        } else if (nums.size() >= 4) {
            r.border_image_width_top = nums[0];
            r.border_image_width_right = nums[1];
            r.border_image_width_bottom = nums[2];
            r.border_image_width_left = nums[3];
        }
    }

    // 5. Parse repeat keywords (if collected)
    if (!repeat_str.empty()) {
        auto parseRepeat = [](const std::string& s) -> ComputedStyle::BorderImageRepeat {
            if (s == "repeat") return ComputedStyle::BorderImageRepeat::Repeat;
            if (s == "round") return ComputedStyle::BorderImageRepeat::Round;
            return ComputedStyle::BorderImageRepeat::Stretch;
        };
        std::istringstream riss(repeat_str);
        std::string h_str, v_str;
        riss >> h_str;
        r.border_image_repeat_h = parseRepeat(h_str);
        if (riss >> v_str) {
            r.border_image_repeat_v = parseRepeat(v_str);
        } else {
            r.border_image_repeat_v = r.border_image_repeat_h;
        }
    }
}

inline void parseFlexShorthandHelper(const std::string& value, ComputedStyle& style) {
    if (value == "none") {
        style.flex_grow = 0.0f;
        style.flex_shrink = 0.0f;
        style.flex_basis = CSSValue(0.0f, CSSValue::Unit::AUTO);
        return;
    }
    if (value == "auto") {
        style.flex_grow = 1.0f;
        style.flex_shrink = 1.0f;
        style.flex_basis = CSSValue(0.0f, CSSValue::Unit::AUTO);
        return;
    }
    
    std::istringstream iss(value);
    std::vector<std::string> parts;
    std::string part;
    while (iss >> part) parts.push_back(part);
    
    if (parts.size() == 1) {
        style.flex_grow = parseFloatHelper(parts[0]);
        style.flex_shrink = 1.0f;
        style.flex_basis = CSSValue(0.0f, CSSValue::Unit::PIXEL);
    } else if (parts.size() == 2) {
        style.flex_grow = parseFloatHelper(parts[0]);
        if (parts[1].find('%') != std::string::npos || parts[1].find("px") != std::string::npos) {
            style.flex_basis = CSSParser::parseValue(parts[1]);
        } else {
            style.flex_shrink = parseFloatHelper(parts[1]);
        }
    } else if (parts.size() >= 3) {
        style.flex_grow = parseFloatHelper(parts[0]);
        style.flex_shrink = parseFloatHelper(parts[1]);
        style.flex_basis = CSSParser::parseValue(parts[2]);
    }
}

inline void parseBackgroundShorthandHelper(const std::string& value, ComputedStyle& style) {
    // Handle gradients
    if (value.find("gradient") != std::string::npos) {
        auto& r = style.mutRare();
        r.background_gradients.clear();
        r.background_image.clear();
        r.background_gradients.push_back(CSSParser::parseGradient(value));
        return;
    }

    // Reset previous background layers only if StyleRareData was already allocated
    if (style.hasRare()) {
        auto& r = style.mutRare();
        r.background_gradients.clear();
        r.background_image.clear();
    }

    // Split by spaces but respect parentheses
    std::vector<std::string> parts;
    std::string current;
    int paren_depth = 0;

    for (char c : value) {
        if (c == '(') { ++paren_depth; current += c; }
        else if (c == ')') { --paren_depth; current += c; }
        else if (c == ' ' && paren_depth == 0) {
            if (!current.empty()) { parts.push_back(current); current.clear(); }
        } else { current += c; }
    }
    if (!current.empty()) parts.push_back(current);

    for (const auto& part : parts) {
        if (part.empty()) continue;
        if (part.find("url(") != std::string::npos) {
            style.mutRare().background_image = part;
        } else if (part == "repeat" || part == "no-repeat" || part == "repeat-x" || part == "repeat-y") {
            style.mutRare().background_repeat = backgroundRepeatFromString(part);
        } else if (part.find("color-mix(") == std::string::npos &&
                   (part == "cover" || part == "contain" || part.find('%') != std::string::npos)) {
            style.mutRare().background_size = part;
        } else if (part == "none") {
            style.background_color = "transparent";
        } else {
            style.background_color = CSSParser::parseColor(part);
        }
    }
}

inline void parseFontShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::istringstream iss(value);
    std::string part;
    bool found_size = false;
    
    while (iss >> part) {
        if (part == "italic" || part == "oblique") {
            style.font_style = fontStyleFromString(part);
        } else if (part == "bold" || part == "bolder" || part == "lighter" ||
                   part == "100" || part == "200" || part == "300" || part == "400" ||
                   part == "500" || part == "600" || part == "700" || part == "800" || part == "900") {
            style.font_weight = fontWeightFromString(part);
        } else if (part == "small-caps") {
            style.font_variant = fontVariantFromString(part);
        } else if (!found_size) {
            // Try to parse as font-size (handles both numbers and keywords)
            // Check for line-height (e.g., "16px/1.5" or "medium/1.5")
            size_t slash = part.find('/');
            if (slash != std::string::npos) {
                style.font_size = parseFontSizeHelper(part.substr(0, slash));
                std::string lh = part.substr(slash + 1);
                style.line_height = parseFloatHelper(lh);
                style.has_line_height = true;
                style.line_height_is_unitless = (lh.find("px") == std::string::npos);
                found_size = true;
            } else {
                // Check if this looks like a font-size (number or keyword)
                std::string lower = part;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c) { return std::tolower(c); });
                bool is_size_keyword = (lower == "xx-small" || lower == "x-small" ||
                                       lower == "small" || lower == "medium" ||
                                       lower == "large" || lower == "x-large" ||
                                       lower == "xx-large" || lower == "smaller" ||
                                       lower == "larger");
                if (std::isdigit(static_cast<unsigned char>(part[0])) || part[0] == '.' || is_size_keyword) {
                    style.font_size = parseFontSizeHelper(part);
                    found_size = true;
                }
            }
        } else if (found_size) {
            // Everything after size is font-family
            std::string family = part;
            while (iss >> part) { family += " " + part; }
            // Remove quotes
            if (family.size() >= 2 && 
                ((family.front() == '"' && family.back() == '"') ||
                 (family.front() == '\'' && family.back() == '\''))) {
                family = family.substr(1, family.size() - 2);
            }
            style.font_family = family;
            break;
        }
    }
}

// Logical property shorthand helpers implementation
inline void parseInsetInlineShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::istringstream iss(value);
    std::vector<std::string> parts;
    std::string part;
    while (iss >> part) parts.push_back(part);

    if (parts.size() == 1) {
        auto v = CSSParser::parseValue(parts[0]);
        style.left = style.right = v;
    } else if (parts.size() >= 2) {
        style.left = CSSParser::parseValue(parts[0]);
        style.right = CSSParser::parseValue(parts[1]);
    }
}

inline void parseInsetBlockShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::istringstream iss(value);
    std::vector<std::string> parts;
    std::string part;
    while (iss >> part) parts.push_back(part);

    if (parts.size() == 1) {
        auto v = CSSParser::parseValue(parts[0]);
        style.top = style.bottom = v;
    } else if (parts.size() >= 2) {
        style.top = CSSParser::parseValue(parts[0]);
        style.bottom = CSSParser::parseValue(parts[1]);
    }
}

// Place shorthand property implementations
inline void parsePlaceItemsShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::istringstream iss(value);
    std::vector<std::string> parts;
    std::string part;
    while (iss >> part) parts.push_back(part);

    if (parts.size() == 1) {
        style.align_items = alignItemsFromString(parts[0]);
        style.justify_items = alignItemsFromString(parts[0]);
    } else if (parts.size() == 2) {
        style.align_items = alignItemsFromString(parts[0]);
        style.justify_items = alignItemsFromString(parts[1]);
    }
}

inline void parsePlaceContentShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::istringstream iss(value);
    std::vector<std::string> parts;
    std::string part;
    while (iss >> part) parts.push_back(part);

    if (parts.size() == 1) {
        style.align_content = alignContentFromString(parts[0]);
        style.justify_content = justifyContentFromString(parts[0]);
    } else if (parts.size() == 2) {
        style.align_content = alignContentFromString(parts[0]);
        style.justify_content = justifyContentFromString(parts[1]);
    }
}

inline void parsePlaceSelfShorthandHelper(const std::string& value, ComputedStyle& style) {
    std::istringstream iss(value);
    std::vector<std::string> parts;
    std::string part;
    while (iss >> part) parts.push_back(part);

    if (parts.size() == 1) {
        style.align_self = alignSelfFromString(parts[0]);
        style.justify_self = alignSelfFromString(parts[0]);
    } else if (parts.size() == 2) {
        style.align_self = alignSelfFromString(parts[0]);
        style.justify_self = alignSelfFromString(parts[1]);
    }
}

} // anonymous namespace

void CSSParser::applyProperty(CSSPropertyId id, const std::string& value,
                              ComputedStyle& style) {
    const size_t idx = static_cast<size_t>(id);
    if (id == CSSPropertyId::Invalid || id == CSSPropertyId::Custom ||
        idx >= static_cast<size_t>(CSSPropertyId::Count)) {
        return;
    }

    // Normalize value: remove trailing semicolon and trim whitespace
    std::string val = value;
    if (!val.empty() && val.back() == ';') {
        val.pop_back();
    }
    size_t first = val.find_first_not_of(" \t\n\r");
    if (first == std::string::npos) {
        val.clear();
    } else {
        size_t last = val.find_last_not_of(" \t\n\r");
        val = val.substr(first, last - first + 1);
    }

    // Resolve var() if referenced
    if (val.find("var(") != std::string::npos) {
        const CSSVariables* vars = style.getVariablesIfAny();
        val = vars ? vars->resolveVarReferences(val)
                   : CSSVariables().resolveVarReferences(val);
        if (val.empty()) {
            return;
        }
    }

    // Handle CSS global keywords: inherit, initial, unset (case-insensitive)
    if (val.size() >= 5 && val.size() <= 7) {
        std::string lower_kw = val;
        std::transform(lower_kw.begin(), lower_kw.end(), lower_kw.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (lower_kw == "inherit" || lower_kw == "initial" || lower_kw == "unset") {
            style.setGlobalKeyword(id, std::move(lower_kw));
            style.markExplicitlySet(id);
            return;
        }
    }

    // Concrete value clears any previously recorded global keyword for this property
    style.clearGlobalKeyword(id);

    // O(1) direct array dispatch
    static const auto& handlers = getPropertyHandlers();
    if (PropertyHandler fn = handlers[idx]) {
        fn(val, style);
    }
}

void CSSParser::applyProperty(const std::string& property, const std::string& value,
                              ComputedStyle& style) {
    // Handle CSS custom properties (--*): names are case-sensitive per CSS Custom Properties Level 1
    if (property.size() >= 2 && property[0] == '-' && property[1] == '-') {
        std::string val = value;
        if (!val.empty() && val.back() == ';') {
            val.pop_back();
        }
        size_t first = val.find_first_not_of(" \t\n\r");
        if (first == std::string::npos) {
            val.clear();
        } else {
            size_t last = val.find_last_not_of(" \t\n\r");
            val = val.substr(first, last - first + 1);
        }
        style.getVariables().set(property, val);
        return;
    }

    const CSSPropertyId id = cssPropertyIdFromName(property);
    if (id != CSSPropertyId::Invalid && id != CSSPropertyId::Custom) {
        applyProperty(id, value, style);
    }
}


} // namespace dong::dom
