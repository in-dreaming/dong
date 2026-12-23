#include "animation_v2.hpp"

#include <algorithm>
#include <cmath>

namespace dong::dom {
namespace {

inline float lerpf(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

inline StyleColor lerpColor(StyleColor a, StyleColor b, float t) noexcept {
    const auto cl = [](float v) -> uint8_t {
        if (!(v > 0.0f)) return 0u;
        if (v >= 255.0f) return 255u;
        return static_cast<uint8_t>(v + 0.5f);
    };
    return StyleColor::fromRgba(
        cl(lerpf(static_cast<float>(a.r()), static_cast<float>(b.r()), t)),
        cl(lerpf(static_cast<float>(a.g()), static_cast<float>(b.g()), t)),
        cl(lerpf(static_cast<float>(a.b()), static_cast<float>(b.b()), t)),
        cl(lerpf(static_cast<float>(a.a()), static_cast<float>(b.a()), t)));
}

inline CompactLength lerpLength(CompactLength a, CompactLength b, float t) noexcept {
    if (a.unit() == b.unit() && !a.isAuto() && !a.isNone()) {
        return CompactLength::make(lerpf(a.value(), b.value(), t), a.unit());
    }
    return (t < 0.5f) ? a : b;
}

inline float evalCubicBezierY(float x1, float y1, float x2, float y2, float x) noexcept {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    const float cx = 3.0f * x1;
    const float bx = 3.0f * (x2 - x1) - cx;
    const float ax = 1.0f - cx - bx;
    const float cy = 3.0f * y1;
    const float by = 3.0f * (y2 - y1) - cy;
    const float ay = 1.0f - cy - by;

    auto sampleX = [&](float u) noexcept { return ((ax * u + bx) * u + cx) * u; };
    auto sampleDX = [&](float u) noexcept { return (3.0f * ax * u + 2.0f * bx) * u + cx; };
    auto sampleY = [&](float u) noexcept { return ((ay * u + by) * u + cy) * u; };

    float u = x;
    for (int i = 0; i < 6; ++i) {
        const float err = sampleX(u) - x;
        if (std::fabs(err) < 1e-5f) break;
        const float dx = sampleDX(u);
        if (std::fabs(dx) < 1e-5f) break;
        u = std::clamp(u - err / dx, 0.0f, 1.0f);
    }
    if (std::fabs(sampleX(u) - x) > 1e-4f) {
        float lo = 0.0f, hi = 1.0f;
        u = x;
        for (int i = 0; i < 12; ++i) {
            const float sx = sampleX(u);
            if (sx < x) lo = u;
            else hi = u;
            u = 0.5f * (lo + hi);
        }
    }
    return sampleY(u);
}

inline bool stylePropChanged(DongPropertyId prop,
                             const ComputedStyleCore& a,
                             const ComputedStyleCore& b) noexcept {
    switch (prop) {
        case DONG_PROP_OPACITY: return a.opacity != b.opacity;
        case DONG_PROP_COLOR: return !(a.color == b.color);
        case DONG_PROP_BACKGROUND_COLOR: return !(a.background_color == b.background_color);
        case DONG_PROP_BORDER_COLOR: return !(a.border_color == b.border_color);
        case DONG_PROP_WIDTH: return !(a.width == b.width);
        case DONG_PROP_HEIGHT: return !(a.height == b.height);
        case DONG_PROP_FONT_SIZE: return std::fabs(a.font_size - b.font_size) > 0.01f;
        case DONG_PROP_BORDER_RADIUS:
            for (int c = 0; c < 4; ++c) {
                if (a.isBorderRadiusPercent(c) != b.isBorderRadiusPercent(c)) return true;
                if (a.isBorderRadiusPercent(c)) {
                    if (std::fabs(a.borderRadiusPercent(c) - b.borderRadiusPercent(c)) > 0.01f) return true;
                } else {
                    if (std::fabs(a.borderRadiusPx(c) - b.borderRadiusPx(c)) > 0.01f) return true;
                }
            }
            return false;
        case DONG_PROP_TRANSFORM: {
            const auto& ra = a.rare();
            const auto& rb = b.rare();
            return std::fabs(ra.transform_tx - rb.transform_tx) > 0.001f ||
                   std::fabs(ra.transform_ty - rb.transform_ty) > 0.001f ||
                   std::fabs(ra.transform_sx - rb.transform_sx) > 0.0005f ||
                   std::fabs(ra.transform_sy - rb.transform_sy) > 0.0005f ||
                   std::fabs(ra.transform_rotate - rb.transform_rotate) > 0.001f ||
                   std::fabs(ra.transform_skew_x - rb.transform_skew_x) > 0.001f ||
                   std::fabs(ra.transform_skew_y - rb.transform_skew_y) > 0.001f;
        }
        case DONG_PROP_TOP: return !(a.rare().inset[0] == b.rare().inset[0]);
        case DONG_PROP_RIGHT: return !(a.rare().inset[1] == b.rare().inset[1]);
        case DONG_PROP_BOTTOM: return !(a.rare().inset[2] == b.rare().inset[2]);
        case DONG_PROP_LEFT: return !(a.rare().inset[3] == b.rare().inset[3]);
        case DONG_PROP_MARGIN_TOP: return !(a.margin[0] == b.margin[0]);
        case DONG_PROP_MARGIN_RIGHT: return !(a.margin[1] == b.margin[1]);
        case DONG_PROP_MARGIN_BOTTOM: return !(a.margin[2] == b.margin[2]);
        case DONG_PROP_MARGIN_LEFT: return !(a.margin[3] == b.margin[3]);
        case DONG_PROP_PADDING_TOP: return !(a.padding[0] == b.padding[0]);
        case DONG_PROP_PADDING_RIGHT: return !(a.padding[1] == b.padding[1]);
        case DONG_PROP_PADDING_BOTTOM: return !(a.padding[2] == b.padding[2]);
        case DONG_PROP_PADDING_LEFT: return !(a.padding[3] == b.padding[3]);
        default: return false;
    }
}

constexpr DongPropertyId kTransitionableProps[] = {
    DONG_PROP_OPACITY,
    DONG_PROP_COLOR,
    DONG_PROP_BACKGROUND_COLOR,
    DONG_PROP_BORDER_COLOR,
    DONG_PROP_TRANSFORM,
    DONG_PROP_BORDER_RADIUS,
    DONG_PROP_WIDTH,
    DONG_PROP_HEIGHT,
    DONG_PROP_FONT_SIZE,
    DONG_PROP_TOP,
    DONG_PROP_RIGHT,
    DONG_PROP_BOTTOM,
    DONG_PROP_LEFT,
    DONG_PROP_MARGIN_TOP,
    DONG_PROP_MARGIN_RIGHT,
    DONG_PROP_MARGIN_BOTTOM,
    DONG_PROP_MARGIN_LEFT,
    DONG_PROP_PADDING_TOP,
    DONG_PROP_PADDING_RIGHT,
    DONG_PROP_PADDING_BOTTOM,
    DONG_PROP_PADDING_LEFT,
};

} // namespace

void AnimationControllerV2::reset() {
    transitions_.clear();
    animations_.clear();
}

float AnimationControllerV2::evaluateTiming(const TimingFunctionV2& tf, float t) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    switch (tf.kind) {
        case TimingFunctionV2::Kind::Linear:
            return t;
        case TimingFunctionV2::Kind::Ease:
            return evalCubicBezierY(0.25f, 0.1f, 0.25f, 1.0f, t);
        case TimingFunctionV2::Kind::EaseIn:
            return evalCubicBezierY(0.42f, 0.0f, 1.0f, 1.0f, t);
        case TimingFunctionV2::Kind::EaseOut:
            return evalCubicBezierY(0.0f, 0.0f, 0.58f, 1.0f, t);
        case TimingFunctionV2::Kind::EaseInOut:
            return evalCubicBezierY(0.42f, 0.0f, 0.58f, 1.0f, t);
        case TimingFunctionV2::Kind::CubicBezier:
            return evalCubicBezierY(tf.x1, tf.y1, tf.x2, tf.y2, t);
        case TimingFunctionV2::Kind::Steps: {
            const float n = static_cast<float>(std::max<uint16_t>(tf.steps, 1u));
            const float step = std::floor(t * n) + (tf.step_start ? 1.0f : 0.0f);
            return std::clamp(step / n, 0.0f, 1.0f);
        }
    }
    return t;
}

bool AnimationControllerV2::isLayoutProperty(DongPropertyId prop) noexcept {
    switch (prop) {
        case DONG_PROP_WIDTH:
        case DONG_PROP_HEIGHT:
        case DONG_PROP_FONT_SIZE:
        case DONG_PROP_TOP:
        case DONG_PROP_RIGHT:
        case DONG_PROP_BOTTOM:
        case DONG_PROP_LEFT:
        case DONG_PROP_INSET:
        case DONG_PROP_MARGIN:
        case DONG_PROP_MARGIN_TOP:
        case DONG_PROP_MARGIN_RIGHT:
        case DONG_PROP_MARGIN_BOTTOM:
        case DONG_PROP_MARGIN_LEFT:
        case DONG_PROP_PADDING:
        case DONG_PROP_PADDING_TOP:
        case DONG_PROP_PADDING_RIGHT:
        case DONG_PROP_PADDING_BOTTOM:
        case DONG_PROP_PADDING_LEFT:
            return true;
        default:
            return false;
    }
}

void AnimationControllerV2::applyInterpolatedProp(DongPropertyId prop,
                                                  const ComputedStyleCore& a,
                                                  const ComputedStyleCore& b,
                                                  float t,
                                                  ComputedStyleCore& out) {
    switch (prop) {
        case DONG_PROP_OPACITY:
            out.setOpacityFloat(lerpf(a.opacityFloat(), b.opacityFloat(), t));
            break;
        case DONG_PROP_COLOR:
            out.color = lerpColor(a.color, b.color, t);
            break;
        case DONG_PROP_BACKGROUND_COLOR:
        case DONG_PROP_BACKGROUND:
            out.background_color = lerpColor(a.background_color, b.background_color, t);
            break;
        case DONG_PROP_BORDER_COLOR:
        case DONG_PROP_BORDER:
            out.border_color = lerpColor(a.border_color, b.border_color, t);
            break;
        case DONG_PROP_WIDTH:
            out.width = lerpLength(a.width, b.width, t);
            break;
        case DONG_PROP_HEIGHT:
            out.height = lerpLength(a.height, b.height, t);
            break;
        case DONG_PROP_FONT_SIZE:
            out.font_size = std::max(1.0f, lerpf(a.font_size, b.font_size, t));
            break;
        case DONG_PROP_BORDER_RADIUS:
            for (int c = 0; c < 4; ++c) {
                if (a.isBorderRadiusPercent(c) && b.isBorderRadiusPercent(c)) {
                    out.setBorderRadiusPercent(c, lerpf(a.borderRadiusPercent(c), b.borderRadiusPercent(c), t));
                } else {
                    out.setBorderRadiusPx(c, std::max(0.0f, lerpf(a.borderRadiusPx(c), b.borderRadiusPx(c), t)));
                }
            }
            break;
        case DONG_PROP_TRANSFORM: {
            const auto& ra = a.rare();
            const auto& rb = b.rare();
            auto& ro = out.rareMut();
            ro.transform_tx = lerpf(ra.transform_tx, rb.transform_tx, t);
            ro.transform_ty = lerpf(ra.transform_ty, rb.transform_ty, t);
            ro.transform_tx_pct = (t < 0.5f) ? ra.transform_tx_pct : rb.transform_tx_pct;
            ro.transform_ty_pct = (t < 0.5f) ? ra.transform_ty_pct : rb.transform_ty_pct;
            ro.transform_sx = lerpf(ra.transform_sx, rb.transform_sx, t);
            ro.transform_sy = lerpf(ra.transform_sy, rb.transform_sy, t);
            ro.transform_rotate = lerpf(ra.transform_rotate, rb.transform_rotate, t);
            ro.transform_skew_x = lerpf(ra.transform_skew_x, rb.transform_skew_x, t);
            ro.transform_skew_y = lerpf(ra.transform_skew_y, rb.transform_skew_y, t);
            css_detail::syncTransformMatrixFromScalars(ro);
            break;
        }
        case DONG_PROP_TOP: out.rareMut().inset[0] = lerpLength(a.rare().inset[0], b.rare().inset[0], t); break;
        case DONG_PROP_RIGHT: out.rareMut().inset[1] = lerpLength(a.rare().inset[1], b.rare().inset[1], t); break;
        case DONG_PROP_BOTTOM: out.rareMut().inset[2] = lerpLength(a.rare().inset[2], b.rare().inset[2], t); break;
        case DONG_PROP_LEFT: out.rareMut().inset[3] = lerpLength(a.rare().inset[3], b.rare().inset[3], t); break;
        case DONG_PROP_MARGIN_TOP: out.margin[0] = lerpLength(a.margin[0], b.margin[0], t); break;
        case DONG_PROP_MARGIN_RIGHT: out.margin[1] = lerpLength(a.margin[1], b.margin[1], t); break;
        case DONG_PROP_MARGIN_BOTTOM: out.margin[2] = lerpLength(a.margin[2], b.margin[2], t); break;
        case DONG_PROP_MARGIN_LEFT: out.margin[3] = lerpLength(a.margin[3], b.margin[3], t); break;
        case DONG_PROP_PADDING_TOP: out.padding[0] = lerpLength(a.padding[0], b.padding[0], t); break;
        case DONG_PROP_PADDING_RIGHT: out.padding[1] = lerpLength(a.padding[1], b.padding[1], t); break;
        case DONG_PROP_PADDING_BOTTOM: out.padding[2] = lerpLength(a.padding[2], b.padding[2], t); break;
        case DONG_PROP_PADDING_LEFT: out.padding[3] = lerpLength(a.padding[3], b.padding[3], t); break;
        case DONG_PROP_BOX_SHADOW: {
            const auto& sa = a.rare().box_shadows;
            const auto& sb = b.rare().box_shadows;
            if (!sa.empty() && sa.size() == sb.size()) {
                auto& dst = out.rareMut().box_shadows;
                dst.resize(sa.size());
                for (size_t i = 0; i < sa.size(); ++i) {
                    dst[i].offset_x = lerpf(sa[i].offset_x, sb[i].offset_x, t);
                    dst[i].offset_y = lerpf(sa[i].offset_y, sb[i].offset_y, t);
                    dst[i].blur = std::max(0.0f, lerpf(sa[i].blur, sb[i].blur, t));
                    dst[i].spread = lerpf(sa[i].spread, sb[i].spread, t);
                    dst[i].color = lerpColor(sa[i].color, sb[i].color, t);
                    dst[i].inset = (t < 0.5f) ? sa[i].inset : sb[i].inset;
                }
            } else {
                out.rareMut().box_shadows = (t < 0.5f) ? sa : sb;
            }
            break;
        }
        case DONG_PROP_FILTER:
        case DONG_PROP_BACKDROP_FILTER: {
            const bool bd = (prop == DONG_PROP_BACKDROP_FILTER);
            const auto& fa = bd ? a.rare().backdrop_filters : a.rare().filters;
            const auto& fb = bd ? b.rare().backdrop_filters : b.rare().filters;
            auto& dst = bd ? out.rareMut().backdrop_filters : out.rareMut().filters;
            if (!fa.empty() && fa.size() == fb.size()) {
                dst.resize(fa.size());
                for (size_t i = 0; i < fa.size(); ++i) {
                    dst[i].kind = (t < 0.5f) ? fa[i].kind : fb[i].kind;
                    dst[i].amount = (fa[i].kind == fb[i].kind)
                                        ? lerpf(fa[i].amount, fb[i].amount, t)
                                        : ((t < 0.5f) ? fa[i].amount : fb[i].amount);
                }
            } else {
                dst = (t < 0.5f) ? fa : fb;
            }
            break;
        }
        default:
            break;
    }
}

void AnimationControllerV2::interpolateStyles(const ComputedStyleCore& a,
                                              const ComputedStyleCore& b,
                                              float t,
                                              const PropertyBitset& mask,
                                              ComputedStyleCore& out,
                                              bool& out_touched_layout) {
    static constexpr DongPropertyId kAnimatableProps[] = {
        DONG_PROP_OPACITY, DONG_PROP_COLOR, DONG_PROP_BACKGROUND_COLOR, DONG_PROP_BACKGROUND,
        DONG_PROP_BORDER_COLOR, DONG_PROP_BORDER, DONG_PROP_TRANSFORM, DONG_PROP_BORDER_RADIUS,
        DONG_PROP_WIDTH, DONG_PROP_HEIGHT, DONG_PROP_FONT_SIZE,
        DONG_PROP_TOP, DONG_PROP_RIGHT, DONG_PROP_BOTTOM, DONG_PROP_LEFT,
        DONG_PROP_MARGIN_TOP, DONG_PROP_MARGIN_RIGHT, DONG_PROP_MARGIN_BOTTOM, DONG_PROP_MARGIN_LEFT,
        DONG_PROP_PADDING_TOP, DONG_PROP_PADDING_RIGHT, DONG_PROP_PADDING_BOTTOM, DONG_PROP_PADDING_LEFT,
        DONG_PROP_BOX_SHADOW, DONG_PROP_FILTER, DONG_PROP_BACKDROP_FILTER,
    };
    for (DongPropertyId pid : kAnimatableProps) {
        if (mask.test(pid)) {
            applyInterpolatedProp(pid, a, b, t, out);
            if (isLayoutProperty(pid)) out_touched_layout = true;
        }
    }
    if (mask.test(DONG_PROP_MARGIN)) {
        for (int i = 0; i < 4; ++i) out.margin[i] = lerpLength(a.margin[i], b.margin[i], t);
        out_touched_layout = true;
    }
    if (mask.test(DONG_PROP_PADDING)) {
        for (int i = 0; i < 4; ++i) out.padding[i] = lerpLength(a.padding[i], b.padding[i], t);
        out_touched_layout = true;
    }
}

void AnimationControllerV2::syncAfterCascade(const DOMArena& arena,
                                             const std::vector<ComputedStyleCore>& prev_styles,
                                             std::vector<ComputedStyleCore>& target_styles,
                                             const StyleSheetV2& sheet,
                                             AtomTable& atoms,
                                             const StyleResolveContext& resolve_ctx,
                                             AnimEventEmitFn emit_fn,
                                             void* emit_user) {
    // 1. Prune dead slots from active maps.
    for (auto it = transitions_.begin(); it != transitions_.end();) {
        const uint32_t slot = it->first;
        const bool alive = (slot < target_styles.size() && !it->second.empty() &&
                            arena.isAlive(it->second.front().node));
        if (!alive) it = transitions_.erase(it);
        else ++it;
    }
    for (auto it = animations_.begin(); it != animations_.end();) {
        const uint32_t slot = it->first;
        const bool alive = (slot < target_styles.size() && !it->second.empty() &&
                            arena.isAlive(it->second.front().node));
        if (!alive) it = animations_.erase(it);
        else ++it;
    }

    const size_t n = target_styles.size();
    for (uint32_t slot = 1u; slot < n; ++slot) {
        const NodeHeader* hdr = arena.headerBySlot(slot);
        if (!hdr || hdr->kind != DONG_NODE_ELEMENT || hdr->generation == 0u) continue;
        const DongNodeHandle handle{slot, hdr->generation};
        if (!arena.isAlive(handle)) continue;

        const ComputedStyleCore& target = target_styles[slot];

        // 2. Sync CSS transitions (requires previous style to diff against).
        if (!target.hasDefaultRare() && !target.rare().transitions.empty() && slot < prev_styles.size()) {
            const ComputedStyleCore& prev = prev_styles[slot];
            const auto& specs = target.rare().transitions;
            auto& active_vec = transitions_[slot];

            auto findSpecForProp = [&](DongPropertyId pid) -> const TransitionSpecV2* {
                const TransitionSpecV2* match = nullptr;
                for (const auto& s : specs) {
                    if (s.none) continue;
                    if (s.all_props || s.prop_id == pid) match = &s;
                }
                return match;
            };

            for (DongPropertyId pid : kTransitionableProps) {
                const TransitionSpecV2* sp = findSpecForProp(pid);
                if (!sp || sp->duration_sec <= 0.0f) continue;

                // Check if already transitioning this property.
                ActiveTransition* existing = nullptr;
                for (auto& at : active_vec) {
                    if (at.prop_id == pid) { existing = &at; break; }
                }

                if (existing) {
                    if (stylePropChanged(pid, existing->to_style, target)) {
                        // Retarget smoothly from current interpolated state.
                        const float raw_p = (existing->elapsed_sec <= existing->delay_sec)
                                                ? 0.0f
                                                : std::clamp((existing->elapsed_sec - existing->delay_sec) /
                                                                 std::max(existing->duration_sec, 1e-4f),
                                                             0.0f, 1.0f);
                        const float eased = evaluateTiming(existing->timing, raw_p);
                        ComputedStyleCore cur = existing->from_style;
                        applyInterpolatedProp(pid, existing->from_style, existing->to_style, eased, cur);
                        existing->from_style = cur;
                        existing->to_style = target;
                        existing->elapsed_sec = 0.0f;
                        existing->duration_sec = sp->duration_sec;
                        existing->delay_sec = sp->delay_sec;
                        existing->timing = sp->timing;
                    }
                } else if (stylePropChanged(pid, prev, target)) {
                    ActiveTransition at{};
                    at.node = handle;
                    at.prop_id = pid;
                    at.from_style = prev;
                    at.to_style = target;
                    at.elapsed_sec = 0.0f;
                    at.duration_sec = sp->duration_sec;
                    at.delay_sec = sp->delay_sec;
                    at.timing = sp->timing;
                    at.started_event_sent = true;
                    active_vec.push_back(std::move(at));
                    if (emit_fn) emit_fn(emit_user, handle, DONG_EVT_TRANSITION_RUN);
                }
            }
            if (active_vec.empty()) transitions_.erase(slot);
        }

        // 3. Sync @keyframes animations.
        if (!target.hasDefaultRare() && !target.rare().animations.empty()) {
            const auto& specs = target.rare().animations;
            auto& existing = animations_[slot];
            std::vector<ActiveAnimation> next_anims;
            next_anims.reserve(specs.size());

            for (const auto& sp : specs) {
                if (sp.name.empty() || !sheet.findKeyframes(sp.name)) continue;
                bool reused = false;
                for (auto& old : existing) {
                    if (old.spec.name == sp.name && old.node.generation == handle.generation) {
                        old.spec = sp;
                        next_anims.push_back(std::move(old));
                        reused = true;
                        break;
                    }
                }
                if (!reused) {
                    ActiveAnimation aa{};
                    aa.node = handle;
                    aa.spec = sp;
                    aa.elapsed_sec = 0.0f;
                    next_anims.push_back(std::move(aa));
                }
            }
            if (next_anims.empty()) animations_.erase(slot);
            else existing = std::move(next_anims);
        } else {
            animations_.erase(slot);
        }
    }

    // Apply t=0 snapshot immediately so initial keyframe / transition start takes effect without a 1-frame flash.
    if (hasActiveAnimations()) {
        const std::vector<ComputedStyleCore> base_copy = target_styles;
        (void)tick(0.0, arena, base_copy, target_styles, sheet, atoms, resolve_ctx, emit_fn, emit_user);
    }
}

void AnimationControllerV2::syncDirtySlotsAfterCascade(
    const DOMArena& arena,
    const std::vector<DirtySlotPrevStyle>& dirty_slots,
    const std::vector<ComputedStyleCore>& base_styles,
    std::vector<ComputedStyleCore>& target_styles,
    const StyleSheetV2& sheet,
    AtomTable& atoms,
    const StyleResolveContext& resolve_ctx,
    AnimEventEmitFn emit_fn,
    void* emit_user) {
    // 1. Prune dead slots from active maps (O(active_animations)).
    for (auto it = transitions_.begin(); it != transitions_.end();) {
        const uint32_t slot = it->first;
        const bool alive = (slot < target_styles.size() && !it->second.empty() &&
                            arena.isAlive(it->second.front().node));
        if (!alive) it = transitions_.erase(it);
        else ++it;
    }
    for (auto it = animations_.begin(); it != animations_.end();) {
        const uint32_t slot = it->first;
        const bool alive = (slot < target_styles.size() && !it->second.empty() &&
                            arena.isAlive(it->second.front().node));
        if (!alive) it = animations_.erase(it);
        else ++it;
    }

    bool started_any = false;
    for (const DirtySlotPrevStyle& ds : dirty_slots) {
        const uint32_t slot = ds.slot;
        if (slot == 0u || slot >= target_styles.size()) continue;
        const NodeHeader* hdr = arena.headerBySlot(slot);
        if (!hdr || hdr->kind != DONG_NODE_ELEMENT || hdr->generation == 0u) {
            transitions_.erase(slot);
            animations_.erase(slot);
            continue;
        }
        const DongNodeHandle handle{slot, hdr->generation};
        if (!arena.isAlive(handle)) continue;

        const ComputedStyleCore& target = target_styles[slot];

        // 2. Sync CSS transitions for this dirty slot.
        if (!target.hasDefaultRare() && !target.rare().transitions.empty() && ds.had_prev) {
            const ComputedStyleCore& prev = ds.prev_style;
            const auto& specs = target.rare().transitions;
            auto& active_vec = transitions_[slot];

            auto findSpecForProp = [&](DongPropertyId pid) -> const TransitionSpecV2* {
                const TransitionSpecV2* match = nullptr;
                for (const auto& s : specs) {
                    if (s.none) continue;
                    if (s.all_props || s.prop_id == pid) match = &s;
                }
                return match;
            };

            for (DongPropertyId pid : kTransitionableProps) {
                const TransitionSpecV2* sp = findSpecForProp(pid);
                if (!sp || sp->duration_sec <= 0.0f) continue;

                ActiveTransition* existing = nullptr;
                for (auto& at : active_vec) {
                    if (at.prop_id == pid) { existing = &at; break; }
                }

                if (existing) {
                    if (stylePropChanged(pid, existing->to_style, target)) {
                        const float raw_p = (existing->elapsed_sec <= existing->delay_sec)
                                                ? 0.0f
                                                : std::clamp((existing->elapsed_sec - existing->delay_sec) /
                                                                 std::max(existing->duration_sec, 1e-4f),
                                                             0.0f, 1.0f);
                        const float eased = evaluateTiming(existing->timing, raw_p);
                        ComputedStyleCore cur = existing->from_style;
                        applyInterpolatedProp(pid, existing->from_style, existing->to_style, eased, cur);
                        existing->from_style = cur;
                        existing->to_style = target;
                        existing->elapsed_sec = 0.0f;
                        existing->duration_sec = sp->duration_sec;
                        existing->delay_sec = sp->delay_sec;
                        existing->timing = sp->timing;
                        started_any = true;
                    }
                } else if (stylePropChanged(pid, prev, target)) {
                    ActiveTransition at{};
                    at.node = handle;
                    at.prop_id = pid;
                    at.from_style = prev;
                    at.to_style = target;
                    at.elapsed_sec = 0.0f;
                    at.duration_sec = sp->duration_sec;
                    at.delay_sec = sp->delay_sec;
                    at.timing = sp->timing;
                    at.started_event_sent = true;
                    active_vec.push_back(std::move(at));
                    if (emit_fn) emit_fn(emit_user, handle, DONG_EVT_TRANSITION_RUN);
                    started_any = true;
                }
            }
            if (active_vec.empty()) transitions_.erase(slot);
        } else if (target.hasDefaultRare() || target.rare().transitions.empty()) {
            transitions_.erase(slot);
        }

        // 3. Sync @keyframes animations for this dirty slot.
        if (!target.hasDefaultRare() && !target.rare().animations.empty()) {
            const auto& specs = target.rare().animations;
            auto& existing = animations_[slot];
            std::vector<ActiveAnimation> next_anims;
            next_anims.reserve(specs.size());

            for (const auto& sp : specs) {
                if (sp.name.empty() || !sheet.findKeyframes(sp.name)) continue;
                bool reused = false;
                for (auto& old : existing) {
                    if (old.spec.name == sp.name && old.node.generation == handle.generation) {
                        old.spec = sp;
                        next_anims.push_back(std::move(old));
                        reused = true;
                        break;
                    }
                }
                if (!reused) {
                    ActiveAnimation aa{};
                    aa.node = handle;
                    aa.spec = sp;
                    aa.elapsed_sec = 0.0f;
                    next_anims.push_back(std::move(aa));
                    started_any = true;
                }
            }
            if (next_anims.empty()) animations_.erase(slot);
            else existing = std::move(next_anims);
        } else {
            animations_.erase(slot);
        }
    }

    if (started_any || hasActiveAnimations()) {
        (void)tick(0.0, arena, base_styles, target_styles, sheet, atoms, resolve_ctx, emit_fn, emit_user);
    }
}

AnimationTickResultV2 AnimationControllerV2::tick(double dt_seconds,
                                                  const DOMArena& arena,
                                                  const std::vector<ComputedStyleCore>& base_styles,
                                                  std::vector<ComputedStyleCore>& styles,
                                                  const StyleSheetV2& sheet,
                                                  AtomTable& atoms,
                                                  const StyleResolveContext& resolve_ctx,
                                                  AnimEventEmitFn emit_fn,
                                                  void* emit_user) {
    AnimationTickResultV2 res{};
    if (transitions_.empty() && animations_.empty()) return res;

    const float dt = static_cast<float>(std::clamp(dt_seconds, 0.0, 0.25));

    // 1. Advance active transitions.
    for (auto it = transitions_.begin(); it != transitions_.end();) {
        const uint32_t slot = it->first;
        auto& vec = it->second;
        if (slot >= styles.size() || slot >= base_styles.size()) {
            it = transitions_.erase(it);
            continue;
        }

        // Start from base style for this slot before applying active transitions.
        styles[slot] = base_styles[slot];
        size_t keep = 0;
        for (size_t i = 0; i < vec.size(); ++i) {
            auto& tr = vec[i];
            if (!arena.isAlive(tr.node)) continue;
            tr.elapsed_sec += dt;
            const float active_t = tr.elapsed_sec - tr.delay_sec;
            if (active_t >= tr.duration_sec) {
                applyInterpolatedProp(tr.prop_id, tr.from_style, tr.to_style, 1.0f, styles[slot]);
                res.any_changed = true;
                if (isLayoutProperty(tr.prop_id)) res.layout_changed = true;
                if (emit_fn) emit_fn(emit_user, tr.node, DONG_EVT_TRANSITION_END);
                continue;
            }
            const float raw_p = (active_t <= 0.0f)
                                    ? 0.0f
                                    : std::clamp(active_t / std::max(tr.duration_sec, 1e-4f), 0.0f, 1.0f);
            const float eased = evaluateTiming(tr.timing, raw_p);
            applyInterpolatedProp(tr.prop_id, tr.from_style, tr.to_style, eased, styles[slot]);
            res.any_changed = true;
            if (isLayoutProperty(tr.prop_id)) res.layout_changed = true;
            if (keep != i) vec[keep] = std::move(tr);
            ++keep;
        }
        vec.resize(keep);
        if (vec.empty()) it = transitions_.erase(it);
        else ++it;
    }

    // 2. Advance active @keyframes animations.
    const auto& all_decls = sheet.declarations();
    const std::string_view arena_str = sheet.stringArena();

    for (auto it = animations_.begin(); it != animations_.end();) {
        const uint32_t slot = it->first;
        auto& vec = it->second;
        if (slot >= styles.size() || slot >= base_styles.size()) {
            it = animations_.erase(it);
            continue;
        }

        // Only reset to base_styles if no transition already modified this slot.
        if (transitions_.find(slot) == transitions_.end()) {
            styles[slot] = base_styles[slot];
        }

        bool any_alive = false;
        for (auto& aa : vec) {
            if (!arena.isAlive(aa.node)) continue;
            const KeyframesRuleV2* kf = sheet.findKeyframes(aa.spec.name);
            if (!kf || kf->stops.empty()) continue;
            any_alive = true;

            const bool paused = (aa.spec.play_state == AnimationSpecV2::PlayState::Paused);
            if (!paused && !aa.finished) {
                aa.elapsed_sec += dt;
            }

            const float dur = aa.spec.duration_sec;
            const float active_time = aa.elapsed_sec - aa.spec.delay_sec;
            const bool infinite = (aa.spec.iteration_count < 0.0f);
            const float total_iters = infinite ? 1e9f : std::max(0.0f, aa.spec.iteration_count);
            const float total_dur = infinite ? 1e9f : (dur * total_iters);

            bool should_apply = false;
            float prog = 0.0f;

            if (active_time < 0.0f) {
                if (aa.spec.fill_mode == AnimationSpecV2::FillMode::Backwards ||
                    aa.spec.fill_mode == AnimationSpecV2::FillMode::Both) {
                    should_apply = true;
                    const bool rev = (aa.spec.direction == AnimationSpecV2::Direction::Reverse ||
                                      aa.spec.direction == AnimationSpecV2::Direction::AlternateReverse);
                    prog = rev ? 1.0f : 0.0f;
                }
            } else {
                if (!aa.start_sent) {
                    aa.start_sent = true;
                    if (emit_fn) emit_fn(emit_user, aa.node, DONG_EVT_ANIMATION_START);
                }
                if (!infinite && (dur <= 0.0f || active_time >= total_dur)) {
                    const bool just_finished = !aa.finished;
                    aa.finished = true;
                    if (just_finished && !aa.end_sent) {
                        aa.end_sent = true;
                        if (emit_fn) emit_fn(emit_user, aa.node, DONG_EVT_ANIMATION_END);
                    }
                    if (aa.spec.fill_mode == AnimationSpecV2::FillMode::Forwards ||
                        aa.spec.fill_mode == AnimationSpecV2::FillMode::Both) {
                        should_apply = true;
                        const int32_t last_iter = std::max(0, static_cast<int32_t>(std::ceil(total_iters)) - 1);
                        float frac = total_iters - std::floor(total_iters);
                        if (frac <= 1e-5f) frac = 1.0f;
                        const bool flip =
                            (aa.spec.direction == AnimationSpecV2::Direction::Reverse) ||
                            (aa.spec.direction == AnimationSpecV2::Direction::Alternate && (last_iter % 2 == 1)) ||
                            (aa.spec.direction == AnimationSpecV2::Direction::AlternateReverse && (last_iter % 2 == 0));
                        prog = flip ? (1.0f - frac) : frac;
                    }
                } else if (dur > 0.0f) {
                    should_apply = true;
                    const int32_t iter_idx = static_cast<int32_t>(std::floor(active_time / dur));
                    if (aa.last_iteration >= 0 && iter_idx > aa.last_iteration) {
                        if (emit_fn) emit_fn(emit_user, aa.node, DONG_EVT_ANIMATION_ITERATION);
                    }
                    aa.last_iteration = iter_idx;
                    const float local_p = std::fmod(active_time, dur) / dur;
                    const bool flip =
                        (aa.spec.direction == AnimationSpecV2::Direction::Reverse) ||
                        (aa.spec.direction == AnimationSpecV2::Direction::Alternate && (iter_idx % 2 == 1)) ||
                        (aa.spec.direction == AnimationSpecV2::Direction::AlternateReverse && (iter_idx % 2 == 0));
                    prog = flip ? (1.0f - local_p) : local_p;
                }
            }

            if (!should_apply) continue;

            // Find surrounding keyframe stops [s0, s1] bracketing prog.
            const auto& stops = kf->stops;
            size_t idx0 = 0;
            size_t idx1 = stops.size() - 1u;
            for (size_t s = 0; s < stops.size(); ++s) {
                if (stops[s].offset <= prog) idx0 = s;
                if (stops[s].offset >= prog) { idx1 = s; break; }
            }

            const KeyframeStopV2& st0 = stops[idx0];
            const KeyframeStopV2& st1 = stops[idx1];

            ComputedStyleCore style0 = base_styles[slot];
            ComputedStyleCore style1 = base_styles[slot];
            PropertyBitset mask{};

            auto applyStop = [&](const KeyframeStopV2& st, ComputedStyleCore& dst) {
                const uint32_t end_d = std::min<uint32_t>(st.decl_offset + st.decl_count,
                                                          static_cast<uint32_t>(all_decls.size()));
                for (uint32_t d = st.decl_offset; d < end_d; ++d) {
                    applyDeclaration(all_decls[d], arena_str, atoms, dst, &resolve_ctx);
                    mask.set(all_decls[d].prop_id);
                }
            };

            applyStop(st0, style0);
            if (idx1 != idx0) {
                applyStop(st1, style1);
            } else {
                style1 = style0;
            }

            float seg_t = 0.0f;
            const float span = st1.offset - st0.offset;
            if (span > 1e-5f) {
                seg_t = std::clamp((prog - st0.offset) / span, 0.0f, 1.0f);
            } else if (prog >= st1.offset) {
                seg_t = 1.0f;
            }
            const float eased = evaluateTiming(aa.spec.timing, seg_t);

            bool touched_layout = false;
            interpolateStyles(style0, style1, eased, mask, styles[slot], touched_layout);
            if (!aa.finished || dt == 0.0f) {
                res.any_changed = true;
                if (touched_layout) res.layout_changed = true;
            }
        }

        if (!any_alive) it = animations_.erase(it);
        else ++it;
    }

    return res;
}

bool AnimationControllerV2::hasActiveAnimations() const noexcept {
    if (!transitions_.empty()) return true;
    for (const auto& kv : animations_) {
        for (const auto& aa : kv.second) {
            if (!aa.finished && aa.spec.play_state == AnimationSpecV2::PlayState::Running) {
                return true;
            }
        }
    }
    return false;
}

} // namespace dong::dom
