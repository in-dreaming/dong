#pragma once

#include "../dom/css/css_value.hpp"
#include "../dom/css/computed_style.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dong::dom {
class DOMNode;
class StyleEngine;
using DOMNodePtr = std::shared_ptr<DOMNode>;
}

namespace dong::animation {

// Easing functions
enum class EasingType {
    LINEAR,
    EASE,
    EASE_IN,
    EASE_OUT,
    EASE_IN_OUT,
    EASE_IN_QUAD,
    EASE_OUT_QUAD,
    EASE_IN_OUT_QUAD,
    EASE_IN_CUBIC,
    EASE_OUT_CUBIC,
    EASE_IN_OUT_CUBIC,
    CUBIC_BEZIER
};

// Cubic bezier parameters
struct CubicBezier {
    float x1 = 0.0f, y1 = 0.0f;
    float x2 = 1.0f, y2 = 1.0f;
};

// Parse timing function string to easing type
EasingType parseTimingFunction(const std::string& timing, CubicBezier* bezier = nullptr);

// Apply easing function
float applyEasing(float t, EasingType type, const CubicBezier* bezier = nullptr);

// Result of AnimationController::update() distinguishing paint-only vs layout-affecting changes
struct AnimationUpdateResult {
    bool any_paint_dirty = false;
    bool any_layout_dirty = false;
};

// Animation state for a single property
struct PropertyAnimation {
    std::string property;
    std::string from_value;
    std::string to_value;
    float current_value = 0.0f;
};

// Active animation instance
struct ActiveAnimation {
    uint64_t id = 0;
    std::weak_ptr<dong::dom::DOMNode> target;
    dong::dom::CSSAnimation definition;

    // Runtime state (per-instance; no static maps)
    double start_time = -1.0;
    double current_time = 0.0;
    float progress = 0.0f;  // 0.0 to 1.0
    int current_iteration = 0;
    int last_reported_iteration = 0;
    bool is_playing = true;
    bool is_finished = false;
    bool is_reversed = false;
    bool holds_forwards_fill = false;

    // Properties written to target's AnimatedStyleOverrides by this animation
    std::vector<std::string> animated_properties;
    std::vector<PropertyAnimation> properties;
};

// Active transition instance
struct ActiveTransition {
    uint64_t id = 0;
    std::weak_ptr<dong::dom::DOMNode> target;
    std::string property;

    // Values
    std::string from_value;
    std::string to_value;
    float from_numeric = 0.0f;
    float to_numeric = 0.0f;
    bool is_numeric = false;
    bool is_color = false;
    bool is_transform = false;

    // Timing
    float duration = 0.0f;  // seconds
    float delay = 0.0f;     // seconds
    EasingType easing = EasingType::EASE;
    CubicBezier bezier;

    // Runtime state
    double start_time = -1.0;
    float progress = 0.0f;
    bool is_finished = false;
};

// Per-view animation controller (owned by EngineView; no process-global singleton)
class AnimationController {
public:
    AnimationController();
    ~AnimationController();

    AnimationController(const AnimationController&) = delete;
    AnimationController& operator=(const AnimationController&) = delete;

    // Advance all active animations and transitions to current_time (seconds).
    // Applies values via non-destructive DOMNode animated style overrides and returns
    // whether any paint-only or layout-affecting properties changed.
    AnimationUpdateResult update(double current_time);

    // Synchronize animations (@keyframes) and CSS transitions on a node after style cascade.
    // prev_style: computed style before this restyle (may include in-flight animated values).
    // new_style: newly cascaded base computed style (without animated overrides).
    // allow_transitions: pass false on initial style computation to avoid spurious load transitions.
    void syncNodeAnimations(const dong::dom::DOMNodePtr& node,
                            const dong::dom::StyleEngine* style_engine,
                            const dong::dom::ComputedStyle& prev_style,
                            const dong::dom::ComputedStyle& new_style,
                            double now_sec,
                            bool allow_transitions = true);

    // Start animation on a node
    uint64_t startAnimation(dong::dom::DOMNodePtr node, const dong::dom::CSSAnimation& animation);

    // Start transition on a node
    uint64_t startTransition(dong::dom::DOMNodePtr node, const std::string& property,
                             const std::string& from_value, const std::string& to_value,
                             const dong::dom::CSSTransition& transition);

    // Stop animation/transition
    void stopAnimation(uint64_t id);
    void stopTransition(uint64_t id);
    void stopAllAnimations(dong::dom::DOMNodePtr node);
    void stopAllTransitions(dong::dom::DOMNodePtr node);

    // Pause/resume
    void pauseAnimation(uint64_t id);
    void resumeAnimation(uint64_t id);

    // Clear all active animations and transitions (e.g. on DOM reload)
    void clear();

    // Query state
    bool hasActiveAnimations() const;
    size_t getAnimationCount() const { return active_animations_.size(); }
    size_t getTransitionCount() const { return active_transitions_.size(); }

    // Classify whether animating a CSS property requires relayout (true) or paint-only (false)
    static bool isLayoutAffectingProperty(const std::string& property);

    // Interpolate CSS colors (#hex, rgb(), rgba(), named colors)
    static std::string interpolateColor(const std::string& from, const std::string& to, float t);

    // Callbacks
    using AnimationCallback = std::function<void(uint64_t id, const std::string& event)>;
    void setAnimationCallback(AnimationCallback callback) { animation_callback_ = std::move(callback); }

    using AnimationDomEventCallback = std::function<void(const dong::dom::DOMNodePtr& node, const std::string& event_name)>;
    void setDomEventCallback(AnimationDomEventCallback cb) { dom_event_callback_ = std::move(cb); }

private:
    struct PendingEvent {
        uint64_t id = 0;
        dong::dom::DOMNodePtr node;
        std::string event_name;
    };

    std::vector<ActiveAnimation> active_animations_;
    std::vector<ActiveTransition> active_transitions_;
    uint64_t next_id_ = 1;
    AnimationCallback animation_callback_;
    AnimationDomEventCallback dom_event_callback_;

    // Internal helpers
    void dispatchPendingEvents(std::vector<PendingEvent>& pending_events);
    uint64_t startAnimationInternal(dong::dom::DOMNodePtr node,
                                    const dong::dom::CSSAnimation& animation,
                                    std::vector<PendingEvent>* pending_events);
    bool isPropertyOwnedByOther(const dong::dom::DOMNodePtr& node,
                                const std::string& norm_prop,
                                uint64_t ignore_anim_id,
                                uint64_t ignore_trans_id) const;
    void updateAnimation(ActiveAnimation& anim, double current_time,
                         AnimationUpdateResult& result,
                         std::vector<PendingEvent>& pending_events);
    void updateTransition(ActiveTransition& trans, double current_time,
                          AnimationUpdateResult& result,
                          std::vector<PendingEvent>& pending_events);
    void applyAnimationFrame(ActiveAnimation& anim, AnimationUpdateResult& result);
    void applyTransitionFrame(ActiveTransition& trans, AnimationUpdateResult& result);
    void applyAnimatedPropertyToNode(const dong::dom::DOMNodePtr& node,
                                     const std::string& property,
                                     const std::string& value,
                                     AnimationUpdateResult& result);
    void releasePropertyOverrideIfUnused(const dong::dom::DOMNodePtr& node,
                                         const std::string& property,
                                         uint64_t ignore_anim_id,
                                         uint64_t ignore_trans_id,
                                         AnimationUpdateResult& result);

    // Interpolation helpers
    static float interpolateNumeric(float from, float to, float t);
    static std::string interpolateTransform(const std::string& from, const std::string& to, float t);
    static bool parseNumericValue(const std::string& value, float& out);
    static bool isColorString(const std::string& value);

    // Find keyframes for current progress
    std::pair<const dong::dom::CSSKeyframe*, const dong::dom::CSSKeyframe*>
        findKeyframes(const ActiveAnimation& anim, float progress) const;
};

} // namespace dong::animation
