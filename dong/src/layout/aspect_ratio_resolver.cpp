#include "aspect_ratio_resolver.hpp"
#include "../core/log.h"
#include <cmath>

namespace dong::layout {

void resolveAspectRatio(dom::DOMNodePtr node, YGNodeRef yoga_node) {
    if (!node || !yoga_node) return;

    const auto& style = node->getComputedStyle();
    const float ratio = style.aspect_ratio;

    if (!std::isfinite(ratio) || ratio <= 0.0f) return;

    auto isAutoOrUnset = [](const dom::CSSValue& v) -> bool {
        return v.unit == dom::CSSValue::Unit::AUTO ||
               v.unit == dom::CSSValue::Unit::UNSET ||
               v.unit == dom::CSSValue::Unit::INHERIT;
    };

    const bool width_is_auto = isAutoOrUnset(style.width);
    const bool height_is_auto = isAutoOrUnset(style.height);

    // If width is auto and height is explicitly constrained (px, %, vw/vh, em/rem, calc),
    // ensure Yoga width stays auto rather than the block 100% fallback so Yoga solves
    // width = height * aspect_ratio cleanly alongside min/max constraints.
    if (width_is_auto && !height_is_auto) {
        YGNodeStyleSetWidthAuto(yoga_node);
    }

    // Delegate aspect-ratio solving directly to Yoga so percentage widths/heights,
    // flex sizing, and min/max constraints are resolved accurately in border-box space.
    YGNodeStyleSetAspectRatio(yoga_node, ratio);
    DONG_LOG_DEBUG("Aspect ratio: delegated ratio=%.3f to Yoga (w_unit=%d, h_unit=%d)",
                   ratio, static_cast<int>(style.width.unit), static_cast<int>(style.height.unit));
}

}  // namespace dong::layout
