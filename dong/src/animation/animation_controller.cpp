#include "animation_controller.hpp"
#include "../dom/dom/dom_node.hpp"
#include "../dom/css/css_parser.hpp"
#include "../dom/css/style_engine.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <optional>
#include <sstream>
#include <unordered_set>

namespace dong::animation {

namespace {

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string trimCopy(const std::string& s) {
    size_t first = s.find_first_not_of(" \t\n\r");
    if (first == std::string::npos) return {};
    size_t last = s.find_last_not_of(" \t\n\r");
    return s.substr(first, last - first + 1);
}

struct ParsedRGBA {
    int r = 0;
    int g = 0;
    int b = 0;
    int a = 255;
};

bool parseHexDigit(char c, int& out) {
    if (c >= '0' && c <= '9') { out = c - '0'; return true; }
    if (c >= 'a' && c <= 'f') { out = 10 + (c - 'a'); return true; }
    if (c >= 'A' && c <= 'F') { out = 10 + (c - 'A'); return true; }
    return false;
}

bool parseHexByte(const std::string& s, size_t offset, int& out) {
    int hi = 0, lo = 0;
    if (offset + 1 >= s.size() || !parseHexDigit(s[offset], hi) || !parseHexDigit(s[offset + 1], lo)) {
        return false;
    }
    out = (hi << 4) | lo;
    return true;
}

bool parseRgbaColor(const std::string& raw, ParsedRGBA& out) {
    std::string c = trimCopy(toLowerCopy(raw));
    if (c.empty()) return false;

    // Resolve named colors (e.g. "red", "white", "transparent") via CSSParser::parseColor
    if (c[0] != '#' && c.rfind("rgb", 0) != 0) {
        std::string resolved = trimCopy(toLowerCopy(dong::dom::CSSParser::parseColor(c)));
        if (resolved == "transparent") {
            out = {0, 0, 0, 0};
            return true;
        }
        if (resolved == c) {
            return false; // Unknown named color
        }
        c = std::move(resolved);
    }

    if (c == "transparent") {
        out = {0, 0, 0, 0};
        return true;
    }

    // #rgb, #rgba, #rrggbb, #rrggbbaa
    if (c[0] == '#') {
        out.a = 255;
        if (c.size() == 4) {
            int r = 0, g = 0, b = 0;
            if (!parseHexDigit(c[1], r) || !parseHexDigit(c[2], g) || !parseHexDigit(c[3], b)) return false;
            out.r = r * 17; out.g = g * 17; out.b = b * 17;
            return true;
        }
        if (c.size() == 5) {
            int r = 0, g = 0, b = 0, a = 0;
            if (!parseHexDigit(c[1], r) || !parseHexDigit(c[2], g) ||
                !parseHexDigit(c[3], b) || !parseHexDigit(c[4], a)) return false;
            out.r = r * 17; out.g = g * 17; out.b = b * 17; out.a = a * 17;
            return true;
        }
        if (c.size() == 7) {
            return parseHexByte(c, 1, out.r) && parseHexByte(c, 3, out.g) && parseHexByte(c, 5, out.b);
        }
        if (c.size() == 9) {
            return parseHexByte(c, 1, out.r) && parseHexByte(c, 3, out.g) &&
                   parseHexByte(c, 5, out.b) && parseHexByte(c, 7, out.a);
        }
        return false;
    }

    // rgb(...) / rgba(...) — supports comma-separated and CSS Color 4 space/slash syntax
    if (c.rfind("rgb(", 0) == 0 || c.rfind("rgba(", 0) == 0) {
        size_t lparen = c.find('(');
        size_t rparen = c.rfind(')');
        if (lparen == std::string::npos || rparen == std::string::npos || rparen <= lparen + 1) {
            return false;
        }
        std::string inner = c.substr(lparen + 1, rparen - lparen - 1);
        for (char& ch : inner) {
            if (ch == ',' || ch == '/') ch = ' ';
        }
        std::istringstream iss(inner);
        std::vector<std::string> parts;
        std::string tok;
        while (iss >> tok) parts.push_back(tok);
        if (parts.size() < 3) return false;

        auto parseChannel = [](const std::string& token, int& dst) -> bool {
            try {
                float v = std::stof(token);
                if (token.find('%') != std::string::npos) {
                    v = v * 2.55f;
                }
                dst = std::clamp(static_cast<int>(std::lround(v)), 0, 255);
                return true;
            } catch (...) {
                return false;
            }
        };

        if (!parseChannel(parts[0], out.r) ||
            !parseChannel(parts[1], out.g) ||
            !parseChannel(parts[2], out.b)) {
            return false;
        }
        out.a = 255;
        if (parts.size() >= 4) {
            try {
                float av = std::stof(parts[3]);
                if (parts[3].find('%') != std::string::npos) {
                    av = av / 100.0f;
                }
                out.a = std::clamp(static_cast<int>(std::lround(av * 255.0f)), 0, 255);
            } catch (...) {
                return false;
            }
        }
        return true;
    }

    return false;
}

std::string formatFloatCompact(float v) {
    if (std::abs(v) < 1e-5f) v = 0.0f;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.4f", v);
    std::string s(buf);
    size_t dot = s.find('.');
    if (dot != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s;
}

std::string formatCssValue(const dong::dom::CSSValue& v) {
    using Unit = dong::dom::CSSValue::Unit;
    switch (v.unit) {
        case Unit::PIXEL:   return formatFloatCompact(v.value) + "px";
        case Unit::PERCENT: return formatFloatCompact(v.value) + "%";
        case Unit::EM:      return formatFloatCompact(v.value) + "em";
        case Unit::REM:     return formatFloatCompact(v.value) + "rem";
        case Unit::VW:      return formatFloatCompact(v.value) + "vw";
        case Unit::VH:      return formatFloatCompact(v.value) + "vh";
        default:            return {};
    }
}

std::string formatTransform(const dong::dom::ComputedStyle& s) {
    std::string out;
    auto append = [&](const std::string& part) {
        if (!out.empty()) out += ' ';
        out += part;
    };
    if (s.transform_translate_x != 0.0f || s.transform_translate_y != 0.0f ||
        s.transform_translate_x_is_percent || s.transform_translate_y_is_percent) {
        std::string ux = s.transform_translate_x_is_percent ? "%" : "px";
        std::string uy = s.transform_translate_y_is_percent ? "%" : "px";
        append("translate(" + formatFloatCompact(s.transform_translate_x) + ux + ", " +
               formatFloatCompact(s.transform_translate_y) + uy + ")");
    }
    if (s.transform_scale_x != 1.0f || s.transform_scale_y != 1.0f) {
        append("scale(" + formatFloatCompact(s.transform_scale_x) + ", " +
               formatFloatCompact(s.transform_scale_y) + ")");
    }
    if (s.transform_rotate != 0.0f) {
        append("rotate(" + formatFloatCompact(s.transform_rotate) + "deg)");
    }
    if (s.transform_skew_x != 0.0f || s.transform_skew_y != 0.0f) {
        append("skew(" + formatFloatCompact(s.transform_skew_x) + "deg, " +
               formatFloatCompact(s.transform_skew_y) + "deg)");
    }
    return out.empty() ? "none" : out;
}

std::optional<std::string> extractAnimatableProperty(const dong::dom::ComputedStyle& s,
                                                     const std::string& prop) {
    // Paint-only properties
    if (prop == "opacity") return formatFloatCompact(s.opacity);
    if (prop == "color") return s.color;
    if (prop == "background-color") return s.background_color;
    if (prop == "border-color") return s.border_color;
    if (prop == "border-top-color") return s.border_top_color.empty() ? s.border_color : s.border_top_color;
    if (prop == "border-right-color") return s.border_right_color.empty() ? s.border_color : s.border_right_color;
    if (prop == "border-bottom-color") return s.border_bottom_color.empty() ? s.border_color : s.border_bottom_color;
    if (prop == "border-left-color") return s.border_left_color.empty() ? s.border_color : s.border_left_color;
    if (prop == "outline-color") return s.outline_color;
    if (prop == "outline-width") return formatFloatCompact(s.outline_width) + "px";
    if (prop == "outline-offset") return formatFloatCompact(s.outline_offset) + "px";
    if (prop == "border-radius") return formatFloatCompact(s.border_radius) + "px";
    if (prop == "transform") return formatTransform(s);

    // Layout-affecting properties
    if (prop == "width") { auto r = formatCssValue(s.width); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "height") { auto r = formatCssValue(s.height); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "min-width") { auto r = formatCssValue(s.min_width); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "max-width") { auto r = formatCssValue(s.max_width); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "min-height") { auto r = formatCssValue(s.min_height); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "max-height") { auto r = formatCssValue(s.max_height); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "margin-top") { auto r = formatCssValue(s.margin_top); return r.empty() ? std::optional<std::string>("0px") : std::optional(r); }
    if (prop == "margin-right") { auto r = formatCssValue(s.margin_right); return r.empty() ? std::optional<std::string>("0px") : std::optional(r); }
    if (prop == "margin-bottom") { auto r = formatCssValue(s.margin_bottom); return r.empty() ? std::optional<std::string>("0px") : std::optional(r); }
    if (prop == "margin-left") { auto r = formatCssValue(s.margin_left); return r.empty() ? std::optional<std::string>("0px") : std::optional(r); }
    if (prop == "padding-top") { auto r = formatCssValue(s.padding_top); return r.empty() ? std::optional<std::string>("0px") : std::optional(r); }
    if (prop == "padding-right") { auto r = formatCssValue(s.padding_right); return r.empty() ? std::optional<std::string>("0px") : std::optional(r); }
    if (prop == "padding-bottom") { auto r = formatCssValue(s.padding_bottom); return r.empty() ? std::optional<std::string>("0px") : std::optional(r); }
    if (prop == "padding-left") { auto r = formatCssValue(s.padding_left); return r.empty() ? std::optional<std::string>("0px") : std::optional(r); }
    if (prop == "top") { auto r = formatCssValue(s.top); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "right") { auto r = formatCssValue(s.right); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "bottom") { auto r = formatCssValue(s.bottom); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "left") { auto r = formatCssValue(s.left); return r.empty() ? std::nullopt : std::optional(r); }
    if (prop == "border-width") return formatFloatCompact(std::max(0.0f, s.border_width)) + "px";
    if (prop == "font-size") return formatFloatCompact(s.font_size) + "px";
    if (prop == "gap") return formatFloatCompact(s.gap) + "px";
    if (prop == "row-gap") return formatFloatCompact(s.row_gap) + "px";
    if (prop == "column-gap") return formatFloatCompact(s.column_gap) + "px";
    if (prop == "flex-grow") return formatFloatCompact(s.flex_grow);
    if (prop == "flex-shrink") return formatFloatCompact(s.flex_shrink);

    return std::nullopt;
}

const std::vector<std::string>& allTransitionableProperties() {
    static const std::vector<std::string> kProps = {
        "opacity", "color", "background-color", "border-color",
        "border-top-color", "border-right-color", "border-bottom-color", "border-left-color",
        "outline-color", "outline-width", "outline-offset", "border-radius", "transform",
        "width", "height", "min-width", "max-width", "min-height", "max-height",
        "margin-top", "margin-right", "margin-bottom", "margin-left",
        "padding-top", "padding-right", "padding-bottom", "padding-left",
        "top", "right", "bottom", "left", "border-width", "font-size",
        "gap", "row-gap", "column-gap", "flex-grow", "flex-shrink"
    };
    return kProps;
}

std::string extractUnitSuffix(const std::string& val) {
    if (val.find("px") != std::string::npos) return "px";
    if (val.find('%') != std::string::npos) return "%";
    if (val.find("rem") != std::string::npos) return "rem";
    if (val.find("em") != std::string::npos) return "em";
    if (val.find("vw") != std::string::npos) return "vw";
    if (val.find("vh") != std::string::npos) return "vh";
    if (val.find("deg") != std::string::npos) return "deg";
    return {};
}

} // anonymous namespace

// Easing function implementations
EasingType parseTimingFunction(const std::string& timing, CubicBezier* bezier) {
    if (timing.empty() || timing == "linear") return EasingType::LINEAR;
    if (timing == "ease") return EasingType::EASE;
    if (timing == "ease-in") return EasingType::EASE_IN;
    if (timing == "ease-out") return EasingType::EASE_OUT;
    if (timing == "ease-in-out") return EasingType::EASE_IN_OUT;

    // Parse cubic-bezier(x1, y1, x2, y2)
    if (timing.find("cubic-bezier") == 0 && bezier) {
        size_t start = timing.find('(');
        size_t end = timing.find(')');
        if (start != std::string::npos && end != std::string::npos && end > start) {
            std::string params = timing.substr(start + 1, end - start - 1);
            std::stringstream ss(params);
            char comma;
            if (ss >> bezier->x1 >> comma >> bezier->y1 >> comma >> bezier->x2 >> comma >> bezier->y2) {
                return EasingType::CUBIC_BEZIER;
            }
        }
    }

    return EasingType::EASE;
}

static float cubicBezier(float t, float p1, float p2) {
    float t2 = t * t;
    float t3 = t2 * t;
    float mt = 1.0f - t;
    float mt2 = mt * mt;
    return 3.0f * mt2 * t * p1 + 3.0f * mt * t2 * p2 + t3;
}

static float solveCubicBezierX(float x, float x1, float x2, float epsilon = 0.0001f) {
    float t = x;
    for (int i = 0; i < 8; ++i) {
        float currentX = cubicBezier(t, x1, x2);
        float diff = currentX - x;
        if (std::abs(diff) < epsilon) break;

        float derivative = 3.0f * (1.0f - t) * (1.0f - t) * x1 +
                           6.0f * (1.0f - t) * t * (x2 - x1) +
                           3.0f * t * t * (1.0f - x2);
        if (std::abs(derivative) < epsilon) break;
        t -= diff / derivative;
        t = std::clamp(t, 0.0f, 1.0f);
    }
    return t;
}

float applyEasing(float t, EasingType type, const CubicBezier* bezier) {
    t = std::clamp(t, 0.0f, 1.0f);

    switch (type) {
        case EasingType::LINEAR:
            return t;
        case EasingType::EASE: {
            float solvedT = solveCubicBezierX(t, 0.25f, 0.25f);
            return cubicBezier(solvedT, 0.1f, 1.0f);
        }
        case EasingType::EASE_IN: {
            float solvedT = solveCubicBezierX(t, 0.42f, 1.0f);
            return cubicBezier(solvedT, 0.0f, 1.0f);
        }
        case EasingType::EASE_OUT: {
            float solvedT = solveCubicBezierX(t, 0.0f, 0.58f);
            return cubicBezier(solvedT, 0.0f, 1.0f);
        }
        case EasingType::EASE_IN_OUT: {
            float solvedT = solveCubicBezierX(t, 0.42f, 0.58f);
            return cubicBezier(solvedT, 0.0f, 1.0f);
        }
        case EasingType::EASE_IN_QUAD:
            return t * t;
        case EasingType::EASE_OUT_QUAD:
            return t * (2.0f - t);
        case EasingType::EASE_IN_OUT_QUAD:
            return t < 0.5f ? 2.0f * t * t : -1.0f + (4.0f - 2.0f * t) * t;
        case EasingType::EASE_IN_CUBIC:
            return t * t * t;
        case EasingType::EASE_OUT_CUBIC: {
            float f = t - 1.0f;
            return f * f * f + 1.0f;
        }
        case EasingType::EASE_IN_OUT_CUBIC:
            return t < 0.5f ? 4.0f * t * t * t : (t - 1.0f) * (2.0f * t - 2.0f) * (2.0f * t - 2.0f) + 1.0f;
        case EasingType::CUBIC_BEZIER:
            if (bezier) {
                float solvedT = solveCubicBezierX(t, bezier->x1, bezier->x2);
                return cubicBezier(solvedT, bezier->y1, bezier->y2);
            }
            return t;
        default:
            return t;
    }
}

AnimationController::AnimationController() = default;
AnimationController::~AnimationController() = default;

bool AnimationController::isLayoutAffectingProperty(const std::string& property) {
    static const std::unordered_set<std::string> kPaintOnlyProperties = {
        "opacity",
        "color",
        "background-color",
        "border-color",
        "border-top-color",
        "border-right-color",
        "border-bottom-color",
        "border-left-color",
        "outline-color",
        "outline-width",
        "outline-offset",
        "outline-style",
        "border-radius",
        "border-top-left-radius",
        "border-top-right-radius",
        "border-bottom-left-radius",
        "border-bottom-right-radius",
        "transform",
        "transform-origin",
        "filter",
        "backdrop-filter",
        "box-shadow",
        "text-shadow",
        "visibility",
        "z-index",
        "background-position",
        "background-size",
        "caret-color",
        "accent-color",
        "clip-path",
        "mix-blend-mode",
        "text-decoration-color"
    };
    const std::string lower = toLowerCopy(property);
    return kPaintOnlyProperties.count(lower) == 0;
}

bool AnimationController::hasActiveAnimations() const {
    for (const auto& anim : active_animations_) {
        if (!anim.is_finished && anim.is_playing && !anim.target.expired()) {
            return true;
        }
    }
    for (const auto& trans : active_transitions_) {
        if (!trans.is_finished && !trans.target.expired()) {
            return true;
        }
    }
    return false;
}

void AnimationController::clear() {
    for (auto& anim : active_animations_) {
        if (auto node = anim.target.lock()) {
            node->clearAnimatedStyleOverrides();
        }
    }
    for (auto& trans : active_transitions_) {
        if (auto node = trans.target.lock()) {
            node->clearAnimatedStyleOverrides();
        }
    }
    active_animations_.clear();
    active_transitions_.clear();
}

void AnimationController::dispatchPendingEvents(std::vector<PendingEvent>& pending_events) {
    for (const auto& ev : pending_events) {
        if (auto cb = animation_callback_) {
            cb(ev.id, ev.event_name);
        }
        if (ev.node) {
            if (auto dom_cb = dom_event_callback_) {
                dom_cb(ev.node, ev.event_name);
            }
        }
    }
}

AnimationUpdateResult AnimationController::update(double current_time) {
    AnimationUpdateResult result;
    std::vector<PendingEvent> pending_events;

    // Update active animations
    for (auto& anim : active_animations_) {
        if (!anim.is_finished && anim.is_playing) {
            updateAnimation(anim, current_time, result, pending_events);
        } else if (anim.target.expired()) {
            anim.is_finished = true;
            anim.holds_forwards_fill = false;
        }
    }

    // Update active transitions
    for (auto& trans : active_transitions_) {
        if (!trans.is_finished) {
            updateTransition(trans, current_time, result, pending_events);
        }
    }

    // Prune finished animations (retain entries holding forwards/both fill state until target dies or animation-name is removed)
    active_animations_.erase(
        std::remove_if(active_animations_.begin(), active_animations_.end(),
                       [](const ActiveAnimation& a) {
                           return a.target.expired() || (a.is_finished && !a.holds_forwards_fill);
                       }),
        active_animations_.end());

    // Prune finished or orphaned transitions
    active_transitions_.erase(
        std::remove_if(active_transitions_.begin(), active_transitions_.end(),
                       [](const ActiveTransition& t) {
                           return t.is_finished || t.target.expired();
                       }),
        active_transitions_.end());

    // Dispatch all callbacks strictly AFTER iterating and pruning active_animations_/active_transitions_
    // so re-entrant callbacks mutating the controller never invalidate iterators.
    dispatchPendingEvents(pending_events);

    return result;
}

void AnimationController::syncNodeAnimations(const dong::dom::DOMNodePtr& node,
                                             const dong::dom::StyleEngine* style_engine,
                                             const dong::dom::ComputedStyle& prev_style,
                                             const dong::dom::ComputedStyle& new_style,
                                             double now_sec,
                                             bool allow_transitions) {
    if (!node) return;
    AnimationUpdateResult scratch_result;
    std::vector<PendingEvent> pending_events;

    // --- 1. Sync CSS @keyframes animations ---
    const auto& new_animations = new_style.rare().animations;
    std::unordered_set<std::string> desired_names;
    for (const auto& def : new_animations) {
        if (!def.name.empty() && def.name != "none" && def.duration > 0.0f) {
            desired_names.insert(def.name);
        }
    }

    // Cancel animations no longer declared on this node
    for (auto& anim : active_animations_) {
        auto target = anim.target.lock();
        if (target.get() != node.get()) continue;
        if (desired_names.count(anim.definition.name) == 0) {
            anim.is_finished = true;
            anim.holds_forwards_fill = false;
            for (const auto& prop : anim.animated_properties) {
                releasePropertyOverrideIfUnused(node, prop, anim.id, 0, scratch_result);
            }
        }
    }
    active_animations_.erase(
        std::remove_if(active_animations_.begin(), active_animations_.end(),
                       [](const ActiveAnimation& a) {
                           return a.target.expired() || (a.is_finished && !a.holds_forwards_fill);
                       }),
        active_animations_.end());

    // Start new animations or sync play-state on existing ones
    for (const auto& def : new_animations) {
        if (def.name.empty() || def.name == "none" || def.duration <= 0.0f) continue;

        ActiveAnimation* existing = nullptr;
        for (auto& anim : active_animations_) {
            auto target = anim.target.lock();
            if (target.get() == node.get() && anim.definition.name == def.name) {
                existing = &anim;
                break;
            }
        }

        if (existing) {
            existing->definition.play_state = def.play_state;
            existing->is_playing = (def.play_state != "paused");
            continue;
        }

        dong::dom::CSSAnimation resolved_def = def;
        if (resolved_def.keyframes.empty() && style_engine) {
            if (const auto* kf_rule = style_engine->getKeyframes(def.name)) {
                resolved_def.keyframes = kf_rule->keyframes;
                std::sort(resolved_def.keyframes.begin(), resolved_def.keyframes.end(),
                          [](const dong::dom::CSSKeyframe& a, const dong::dom::CSSKeyframe& b) {
                              return a.offset < b.offset;
                          });
            }
        }
        if (resolved_def.keyframes.empty()) continue;

        uint64_t id = startAnimationInternal(node, resolved_def, &pending_events);
        if (id != 0) {
            for (auto& active : active_animations_) {
                if (active.id == id) {
                    active.start_time = now_sec + static_cast<double>(active.definition.delay);
                    // Apply initial keyframe immediately if delay <= 0 or fill-mode includes backwards
                    if (active.definition.delay <= 0.0f ||
                        active.definition.fill_mode == "backwards" ||
                        active.definition.fill_mode == "both") {
                        const bool starts_reversed =
                            (active.definition.direction == "reverse" ||
                             active.definition.direction == "alternate-reverse");
                        active.progress = starts_reversed ? 1.0f : 0.0f;
                        applyAnimationFrame(active, scratch_result);
                    }
                    break;
                }
            }
        }
    }

    // --- 2. Sync CSS transitions ---
    const auto& new_transitions = new_style.rare().transitions;
    auto expandTransitionProp = [](const std::string& raw_prop) -> std::vector<std::string> {
        const std::string p = toLowerCopy(trimCopy(raw_prop));
        if (p.empty() || p == "none") return {};
        if (p == "all") return allTransitionableProperties();
        if (p == "margin") return {"margin-top", "margin-right", "margin-bottom", "margin-left"};
        if (p == "padding") return {"padding-top", "padding-right", "padding-bottom", "padding-left"};
        return {p};
    };

    std::unordered_set<std::string> desired_transition_props;
    for (const auto& trans : new_transitions) {
        if (trans.duration <= 0.0f) continue;
        for (const auto& prop : expandTransitionProp(trans.property)) {
            desired_transition_props.insert(prop);
        }
    }

    // Cancel in-flight transitions when transition: none (new_transitions.empty()) or
    // when a property was removed from transition-property (or its duration became <= 0).
    bool canceled_any_transition = false;
    for (auto& active : active_transitions_) {
        auto target = active.target.lock();
        if (target.get() != node.get()) continue;
        if (new_transitions.empty() || desired_transition_props.count(active.property) == 0) {
            active.is_finished = true;
            releasePropertyOverrideIfUnused(node, active.property, 0, active.id, scratch_result);
            canceled_any_transition = true;
        }
    }
    if (canceled_any_transition) {
        active_transitions_.erase(
            std::remove_if(active_transitions_.begin(), active_transitions_.end(),
                           [](const ActiveTransition& t) {
                               return t.is_finished || t.target.expired();
                           }),
            active_transitions_.end());
    }

    if (allow_transitions && !new_transitions.empty()) {
        bool canceled_reverted = false;
        for (const auto& trans : new_transitions) {
            if (trans.duration <= 0.0f) continue;

            const auto props = expandTransitionProp(trans.property);
            for (const auto& prop : props) {
                auto old_val = extractAnimatableProperty(prev_style, prop);
                auto new_val = extractAnimatableProperty(new_style, prop);
                if (!old_val || !new_val) continue;

                // Check if a transition is already active for (node, prop)
                ActiveTransition* existing = nullptr;
                for (auto& active : active_transitions_) {
                    auto target = active.target.lock();
                    if (target.get() == node.get() && active.property == prop && !active.is_finished) {
                        existing = &active;
                        break;
                    }
                }

                if (existing) {
                    // Already transitioning toward the same target value: keep it running smoothly
                    if (existing->to_value == *new_val) {
                        continue;
                    }
                    // Target reverted to current rendered value (*old_val): cancel the in-flight transition
                    if (*old_val == *new_val) {
                        existing->is_finished = true;
                        releasePropertyOverrideIfUnused(node, prop, 0, existing->id, scratch_result);
                        canceled_reverted = true;
                        continue;
                    }
                    // Target changed mid-flight: retarget smoothly from current rendered value
                    existing->from_value = *old_val;
                    existing->to_value = *new_val;
                    existing->duration = trans.duration;
                    existing->delay = trans.delay;
                    existing->easing = parseTimingFunction(trans.timing_function, &existing->bezier);
                    existing->start_time = now_sec + static_cast<double>(trans.delay);
                    existing->progress = 0.0f;
                    existing->is_transform = (prop == "transform");
                    existing->is_numeric = !existing->is_transform &&
                                           parseNumericValue(*old_val, existing->from_numeric) &&
                                           parseNumericValue(*new_val, existing->to_numeric);
                    existing->is_color = !existing->is_transform && !existing->is_numeric &&
                                         isColorString(*old_val) && isColorString(*new_val);
                    applyTransitionFrame(*existing, scratch_result);
                    continue;
                }

                if (*old_val == *new_val) continue;

                uint64_t tid = startTransition(node, prop, *old_val, *new_val, trans);
                if (tid != 0) {
                    // Look up by returned tid (startTransition may reuse a slot in-place rather than pushing back)
                    for (auto& active : active_transitions_) {
                        if (active.id == tid) {
                            active.start_time = now_sec + static_cast<double>(active.delay);
                            active.progress = 0.0f;
                            applyTransitionFrame(active, scratch_result);
                            break;
                        }
                    }
                }
            }
        }

        if (canceled_reverted) {
            active_transitions_.erase(
                std::remove_if(active_transitions_.begin(), active_transitions_.end(),
                               [](const ActiveTransition& t) {
                                   return t.is_finished || t.target.expired();
                               }),
                active_transitions_.end());
        }
    }

    dispatchPendingEvents(pending_events);
}

uint64_t AnimationController::startAnimationInternal(dong::dom::DOMNodePtr node,
                                                     const dong::dom::CSSAnimation& animation,
                                                     std::vector<PendingEvent>* pending_events) {
    if (!node || animation.name.empty() || animation.duration <= 0.0f) {
        return 0;
    }

    ActiveAnimation anim;
    anim.id = next_id_++;
    anim.target = node;
    anim.definition = animation;
    // Ensure keyframes are sorted by offset
    std::sort(anim.definition.keyframes.begin(), anim.definition.keyframes.end(),
              [](const dong::dom::CSSKeyframe& a, const dong::dom::CSSKeyframe& b) {
                  return a.offset < b.offset;
              });
    // Record all property names touched by this animation
    std::unordered_set<std::string> seen;
    for (const auto& kf : anim.definition.keyframes) {
        for (const auto& [prop, _] : kf.properties) {
            std::string lp = toLowerCopy(prop);
            if (seen.insert(lp).second) {
                anim.animated_properties.push_back(std::move(lp));
            }
        }
    }
    anim.start_time = -1.0;
    anim.is_playing = (animation.play_state != "paused");

    const uint64_t id = anim.id;
    active_animations_.push_back(std::move(anim));

    if (pending_events) {
        pending_events->push_back({id, std::move(node), "animationstart"});
    }

    return id;
}

uint64_t AnimationController::startAnimation(dong::dom::DOMNodePtr node,
                                             const dong::dom::CSSAnimation& animation) {
    std::vector<PendingEvent> pending;
    const uint64_t id = startAnimationInternal(std::move(node), animation, &pending);
    dispatchPendingEvents(pending);
    return id;
}

uint64_t AnimationController::startTransition(dong::dom::DOMNodePtr node,
                                              const std::string& property,
                                              const std::string& from_value,
                                              const std::string& to_value,
                                              const dong::dom::CSSTransition& transition) {
    if (!node || property.empty() || transition.duration <= 0.0f) {
        return 0;
    }

    const std::string norm_prop = toLowerCopy(property);

    // Retarget existing transition for this property if present
    for (auto& existing : active_transitions_) {
        auto target = existing.target.lock();
        if (target.get() == node.get() && existing.property == norm_prop) {
            existing.from_value = from_value;
            existing.to_value = to_value;
            existing.duration = transition.duration;
            existing.delay = transition.delay;
            existing.easing = parseTimingFunction(transition.timing_function, &existing.bezier);
            existing.start_time = -1.0;
            existing.progress = 0.0f;
            existing.is_finished = false;
            existing.is_transform = (norm_prop == "transform");
            existing.is_numeric = !existing.is_transform &&
                                  parseNumericValue(from_value, existing.from_numeric) &&
                                  parseNumericValue(to_value, existing.to_numeric);
            existing.is_color = !existing.is_transform && !existing.is_numeric &&
                                isColorString(from_value) && isColorString(to_value);
            return existing.id;
        }
    }

    ActiveTransition trans;
    trans.id = next_id_++;
    trans.target = node;
    trans.property = norm_prop;
    trans.from_value = from_value;
    trans.to_value = to_value;
    trans.duration = transition.duration;
    trans.delay = transition.delay;
    trans.easing = parseTimingFunction(transition.timing_function, &trans.bezier);
    trans.start_time = -1.0;
    trans.is_transform = (norm_prop == "transform");
    trans.is_numeric = !trans.is_transform &&
                       parseNumericValue(from_value, trans.from_numeric) &&
                       parseNumericValue(to_value, trans.to_numeric);
    trans.is_color = !trans.is_transform && !trans.is_numeric &&
                     isColorString(from_value) && isColorString(to_value);

    const uint64_t id = trans.id;
    active_transitions_.push_back(std::move(trans));
    return id;
}

void AnimationController::stopAnimation(uint64_t id) {
    AnimationUpdateResult scratch;
    bool canceled = false;
    for (auto& anim : active_animations_) {
        if (anim.id == id) {
            anim.is_finished = true;
            anim.holds_forwards_fill = false;
            if (auto node = anim.target.lock()) {
                for (const auto& prop : anim.animated_properties) {
                    releasePropertyOverrideIfUnused(node, prop, anim.id, 0, scratch);
                }
            }
            canceled = true;
            break;
        }
    }
    if (canceled) {
        if (auto cb = animation_callback_) {
            cb(id, "animationcancel");
        }
    }
}

void AnimationController::stopTransition(uint64_t id) {
    AnimationUpdateResult scratch;
    for (auto& trans : active_transitions_) {
        if (trans.id == id) {
            trans.is_finished = true;
            if (auto node = trans.target.lock()) {
                releasePropertyOverrideIfUnused(node, trans.property, 0, trans.id, scratch);
            }
            break;
        }
    }
}

void AnimationController::stopAllAnimations(dong::dom::DOMNodePtr node) {
    if (!node) return;
    AnimationUpdateResult scratch;
    for (auto& anim : active_animations_) {
        auto target = anim.target.lock();
        if (target.get() == node.get()) {
            anim.is_finished = true;
            anim.holds_forwards_fill = false;
            for (const auto& prop : anim.animated_properties) {
                releasePropertyOverrideIfUnused(node, prop, anim.id, 0, scratch);
            }
        }
    }
}

void AnimationController::stopAllTransitions(dong::dom::DOMNodePtr node) {
    if (!node) return;
    AnimationUpdateResult scratch;
    for (auto& trans : active_transitions_) {
        auto target = trans.target.lock();
        if (target.get() == node.get()) {
            trans.is_finished = true;
            releasePropertyOverrideIfUnused(node, trans.property, 0, trans.id, scratch);
        }
    }
}

void AnimationController::pauseAnimation(uint64_t id) {
    for (auto& anim : active_animations_) {
        if (anim.id == id) {
            anim.is_playing = false;
            break;
        }
    }
}

void AnimationController::resumeAnimation(uint64_t id) {
    for (auto& anim : active_animations_) {
        if (anim.id == id) {
            anim.is_playing = true;
            break;
        }
    }
}

void AnimationController::applyAnimatedPropertyToNode(const dong::dom::DOMNodePtr& node,
                                                      const std::string& property,
                                                      const std::string& value,
                                                      AnimationUpdateResult& result) {
    if (!node) return;
    const std::string norm_prop = toLowerCopy(property);

    // Non-destructive override: NEVER mutates inline_styles_ or attributes_["style"]
    node->setAnimatedStyleOverride(norm_prop, value);

    auto& cs = node->getComputedStyle();
    if (!cs.isImportant(norm_prop)) {
        dong::dom::CSSParser::applyProperty(norm_prop, value, cs);
        cs.layout_mode = dong::dom::deriveLayoutModeFromDisplay(cs.display);
    }

    node->markPaintDirty();
    result.any_paint_dirty = true;

    if (isLayoutAffectingProperty(norm_prop)) {
        node->markLayoutDirty();
        result.any_layout_dirty = true;
    }
}

bool AnimationController::isPropertyOwnedByOther(const dong::dom::DOMNodePtr& node,
                                                 const std::string& norm_prop,
                                                 uint64_t ignore_anim_id,
                                                 uint64_t ignore_trans_id) const {
    if (!node) return false;
    for (const auto& a : active_animations_) {
        if (a.id == ignore_anim_id) continue;
        if (a.is_finished && !a.holds_forwards_fill) continue;
        auto t = a.target.lock();
        if (t.get() != node.get()) continue;
        for (const auto& p : a.animated_properties) {
            if (p == norm_prop) return true;
        }
    }
    for (const auto& tr : active_transitions_) {
        if (tr.id == ignore_trans_id || tr.is_finished) continue;
        auto t = tr.target.lock();
        if (t.get() == node.get() && tr.property == norm_prop) return true;
    }
    return false;
}

void AnimationController::releasePropertyOverrideIfUnused(const dong::dom::DOMNodePtr& node,
                                                          const std::string& property,
                                                          uint64_t ignore_anim_id,
                                                          uint64_t ignore_trans_id,
                                                          AnimationUpdateResult& result) {
    if (!node) return;
    const std::string norm_prop = toLowerCopy(property);

    // Keep override if another still-active animation or transition owns this property
    if (isPropertyOwnedByOther(node, norm_prop, ignore_anim_id, ignore_trans_id)) {
        return;
    }

    node->removeAnimatedStyleOverride(norm_prop);
    node->markStyleDirty();
    node->markPaintDirty();
    result.any_paint_dirty = true;
    if (isLayoutAffectingProperty(norm_prop)) {
        node->markLayoutDirty();
        result.any_layout_dirty = true;
    }
}

void AnimationController::updateAnimation(ActiveAnimation& anim,
                                          double current_time,
                                          AnimationUpdateResult& result,
                                          std::vector<PendingEvent>& pending_events) {
    auto node = anim.target.lock();
    if (!node) {
        anim.is_finished = true;
        anim.holds_forwards_fill = false;
        return;
    }

    if (anim.start_time < 0.0) {
        anim.start_time = current_time + static_cast<double>(anim.definition.delay);
    }

    // Still in delay phase
    if (current_time < anim.start_time) {
        if (anim.definition.fill_mode == "backwards" || anim.definition.fill_mode == "both") {
            const bool starts_reversed =
                (anim.definition.direction == "reverse" ||
                 anim.definition.direction == "alternate-reverse");
            anim.progress = starts_reversed ? 1.0f : 0.0f;
            applyAnimationFrame(anim, result);
        }
        return;
    }

    anim.current_time = current_time;
    const double elapsed = current_time - anim.start_time;
    const double iteration_duration = static_cast<double>(anim.definition.duration);

    if (iteration_duration <= 0.0) {
        anim.is_finished = true;
        return;
    }

    const int iteration = static_cast<int>(elapsed / iteration_duration);

    // Check completion for finite iteration_count
    if (anim.definition.iteration_count >= 0 && iteration >= anim.definition.iteration_count) {
        anim.is_finished = true;

        const bool keep_forwards =
            (anim.definition.fill_mode == "forwards" || anim.definition.fill_mode == "both");
        if (keep_forwards) {
            const int last_iter = std::max(0, anim.definition.iteration_count - 1);
            bool end_reversed = false;
            if (anim.definition.direction == "reverse") {
                end_reversed = true;
            } else if (anim.definition.direction == "alternate") {
                end_reversed = (last_iter % 2 == 1);
            } else if (anim.definition.direction == "alternate-reverse") {
                end_reversed = (last_iter % 2 == 0);
            }
            anim.progress = end_reversed ? 0.0f : 1.0f;
            anim.holds_forwards_fill = true;
            applyAnimationFrame(anim, result);
        } else {
            anim.holds_forwards_fill = false;
            for (const auto& prop : anim.animated_properties) {
                releasePropertyOverrideIfUnused(node, prop, anim.id, 0, result);
            }
        }

        pending_events.push_back({anim.id, node, "animationend"});
        return;
    }

    float raw_progress = static_cast<float>(std::fmod(elapsed, iteration_duration) / iteration_duration);

    bool should_reverse = false;
    if (anim.definition.direction == "reverse") {
        should_reverse = true;
    } else if (anim.definition.direction == "alternate") {
        should_reverse = (iteration % 2 == 1);
    } else if (anim.definition.direction == "alternate-reverse") {
        should_reverse = (iteration % 2 == 0);
    }
    if (should_reverse) {
        raw_progress = 1.0f - raw_progress;
    }

    CubicBezier bezier;
    EasingType easing = parseTimingFunction(anim.definition.timing_function, &bezier);
    anim.progress = applyEasing(raw_progress, easing, &bezier);
    anim.current_iteration = iteration;
    anim.is_reversed = should_reverse;

    // Per-instance iteration tracking (no static map!)
    if (anim.last_reported_iteration != iteration) {
        anim.last_reported_iteration = iteration;
        if (iteration > 0) {
            pending_events.push_back({anim.id, node, "animationiteration"});
        }
    }

    applyAnimationFrame(anim, result);
}

void AnimationController::updateTransition(ActiveTransition& trans,
                                           double current_time,
                                           AnimationUpdateResult& result,
                                           std::vector<PendingEvent>& pending_events) {
    auto node = trans.target.lock();
    if (!node) {
        trans.is_finished = true;
        return;
    }

    if (trans.start_time < 0.0) {
        trans.start_time = current_time + static_cast<double>(trans.delay);
    }

    if (current_time < trans.start_time) {
        return;
    }

    const double elapsed = current_time - trans.start_time;
    const float raw_progress = static_cast<float>(elapsed / static_cast<double>(trans.duration));

    if (raw_progress >= 1.0f) {
        trans.progress = 1.0f;
        trans.is_finished = true;
        // Apply final target value if no concurrent animation/transition owns this property,
        // then release the override only if unused (preserving concurrent @keyframes overrides).
        if (!isPropertyOwnedByOther(node, trans.property, 0, trans.id)) {
            applyTransitionFrame(trans, result);
        }
        releasePropertyOverrideIfUnused(node, trans.property, 0, trans.id, result);
        pending_events.push_back({trans.id, node, "transitionend"});
        return;
    }

    trans.progress = applyEasing(raw_progress, trans.easing, &trans.bezier);
    applyTransitionFrame(trans, result);
}

void AnimationController::applyAnimationFrame(ActiveAnimation& anim, AnimationUpdateResult& result) {
    auto node = anim.target.lock();
    if (!node) return;

    const auto& keyframes = anim.definition.keyframes;
    if (keyframes.empty()) return;

    auto [prev_kf, next_kf] = findKeyframes(anim, anim.progress);
    if (!prev_kf || !next_kf) return;

    float local_progress = 0.0f;
    if (next_kf->offset > prev_kf->offset) {
        local_progress = std::clamp(
            (anim.progress - prev_kf->offset) / (next_kf->offset - prev_kf->offset),
            0.0f, 1.0f);
    }

    for (const auto& [raw_prop, to_value] : next_kf->properties) {
        const std::string prop = toLowerCopy(raw_prop);
        auto it = prev_kf->properties.find(raw_prop);
        if (it == prev_kf->properties.end()) {
            it = prev_kf->properties.find(prop);
        }
        const std::string from_value = (it != prev_kf->properties.end()) ? it->second : to_value;

        std::string interpolated;
        float from_num = 0.0f, to_num = 0.0f;
        if (prop == "transform") {
            interpolated = interpolateTransform(from_value, to_value, local_progress);
        } else if (parseNumericValue(from_value, from_num) && parseNumericValue(to_value, to_num)) {
            const float val = interpolateNumeric(from_num, to_num, local_progress);
            std::string unit = extractUnitSuffix(from_value);
            if (unit.empty()) unit = extractUnitSuffix(to_value);
            interpolated = formatFloatCompact(val) + unit;
        } else if (isColorString(from_value) && isColorString(to_value)) {
            interpolated = interpolateColor(from_value, to_value, local_progress);
        } else {
            interpolated = (local_progress >= 0.5f) ? to_value : from_value;
        }

        applyAnimatedPropertyToNode(node, prop, interpolated, result);
    }
}

void AnimationController::applyTransitionFrame(ActiveTransition& trans, AnimationUpdateResult& result) {
    auto node = trans.target.lock();
    if (!node) return;

    std::string interpolated;
    if (trans.is_transform) {
        interpolated = interpolateTransform(trans.from_value, trans.to_value, trans.progress);
    } else if (trans.is_numeric) {
        const float val = interpolateNumeric(trans.from_numeric, trans.to_numeric, trans.progress);
        std::string unit = extractUnitSuffix(trans.from_value);
        if (unit.empty()) unit = extractUnitSuffix(trans.to_value);
        interpolated = formatFloatCompact(val) + unit;
    } else if (trans.is_color) {
        interpolated = interpolateColor(trans.from_value, trans.to_value, trans.progress);
    } else {
        interpolated = (trans.progress >= 0.5f) ? trans.to_value : trans.from_value;
    }

    applyAnimatedPropertyToNode(node, trans.property, interpolated, result);
}

float AnimationController::interpolateNumeric(float from, float to, float t) {
    return from + (to - from) * t;
}

bool AnimationController::isColorString(const std::string& value) {
    ParsedRGBA tmp;
    return parseRgbaColor(value, tmp);
}

std::string AnimationController::interpolateColor(const std::string& from, const std::string& to, float t) {
    ParsedRGBA c1, c2;
    const bool ok1 = parseRgbaColor(from, c1);
    const bool ok2 = parseRgbaColor(to, c2);
    if (!ok1 && !ok2) {
        return (t >= 0.5f) ? to : from;
    }
    if (!ok1) c1 = {c2.r, c2.g, c2.b, 0};
    if (!ok2) c2 = {c1.r, c1.g, c1.b, 0};

    const float clamped_t = std::clamp(t, 0.0f, 1.0f);
    const int r = std::clamp(static_cast<int>(std::lround(c1.r + (c2.r - c1.r) * clamped_t)), 0, 255);
    const int g = std::clamp(static_cast<int>(std::lround(c1.g + (c2.g - c1.g) * clamped_t)), 0, 255);
    const int b = std::clamp(static_cast<int>(std::lround(c1.b + (c2.b - c1.b) * clamped_t)), 0, 255);
    const int a = std::clamp(static_cast<int>(std::lround(c1.a + (c2.a - c1.a) * clamped_t)), 0, 255);

    char buf[64];
    if (a == 255) {
        std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
    } else {
        const float alpha = static_cast<float>(a) / 255.0f;
        std::snprintf(buf, sizeof(buf), "rgba(%d, %d, %d, %.4f)", r, g, b, alpha);
    }
    return buf;
}

std::string AnimationController::interpolateTransform(const std::string& from, const std::string& to, float t) {
    dong::dom::ComputedStyle s1, s2, out;
    dong::dom::CSSParser::parseTransform(from, s1);
    dong::dom::CSSParser::parseTransform(to, s2);

    out.transform_translate_x = interpolateNumeric(s1.transform_translate_x, s2.transform_translate_x, t);
    out.transform_translate_y = interpolateNumeric(s1.transform_translate_y, s2.transform_translate_y, t);
    out.transform_translate_x_is_percent = s1.transform_translate_x_is_percent || s2.transform_translate_x_is_percent;
    out.transform_translate_y_is_percent = s1.transform_translate_y_is_percent || s2.transform_translate_y_is_percent;
    out.transform_scale_x = interpolateNumeric(s1.transform_scale_x, s2.transform_scale_x, t);
    out.transform_scale_y = interpolateNumeric(s1.transform_scale_y, s2.transform_scale_y, t);
    out.transform_rotate = interpolateNumeric(s1.transform_rotate, s2.transform_rotate, t);
    out.transform_skew_x = interpolateNumeric(s1.transform_skew_x, s2.transform_skew_x, t);
    out.transform_skew_y = interpolateNumeric(s1.transform_skew_y, s2.transform_skew_y, t);

    return formatTransform(out);
}

bool AnimationController::parseNumericValue(const std::string& value, float& out) {
    std::string trimmed = trimCopy(value);
    if (trimmed.empty()) return false;
    // Reject colors or CSS functions (like rgb(), calc(), translate())
    char c0 = trimmed[0];
    if (!(std::isdigit(static_cast<unsigned char>(c0)) || c0 == '-' || c0 == '+' || c0 == '.')) {
        return false;
    }

    try {
        size_t pos = 0;
        float parsed = std::stof(trimmed, &pos);
        // Ensure remainder is empty or a simple unit (not a space-separated list like "10px 20px")
        std::string tail = trimmed.substr(pos);
        for (char ch : tail) {
            if (std::isspace(static_cast<unsigned char>(ch)) || ch == ',' || ch == '(' || ch == ')') {
                return false;
            }
        }
        out = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

std::pair<const dong::dom::CSSKeyframe*, const dong::dom::CSSKeyframe*>
AnimationController::findKeyframes(const ActiveAnimation& anim, float progress) const {
    const auto& keyframes = anim.definition.keyframes;
    if (keyframes.empty()) return {nullptr, nullptr};

    if (progress <= keyframes.front().offset) {
        return {&keyframes.front(), &keyframes.front()};
    }
    if (progress >= keyframes.back().offset) {
        return {&keyframes.back(), &keyframes.back()};
    }

    const dong::dom::CSSKeyframe* prev = &keyframes.front();
    const dong::dom::CSSKeyframe* next = &keyframes.back();

    for (size_t i = 0; i < keyframes.size(); ++i) {
        if (keyframes[i].offset <= progress) {
            prev = &keyframes[i];
        }
        if (keyframes[i].offset >= progress) {
            next = &keyframes[i];
            break;
        }
    }

    return {prev, next};
}

} // namespace dong::animation
