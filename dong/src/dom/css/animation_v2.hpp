#pragma once

#include "../../../include/dong_dom_abi.h"
#include "../../../include/dong_tsfg_abi.h"
#include "../dom_arena.hpp"
#include "style_v2.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace dong::dom {

struct AnimationTickResultV2 {
    bool any_changed = false;
    bool layout_changed = false;
};

using AnimEventEmitFn = void (*)(void* user_data,
                                 DongNodeHandle target,
                                 DongUiEventKind kind);

// Per-View CSS @keyframes animation & transition engine (zero global state, Wasm-safe).
class AnimationControllerV2 {
public:
    AnimationControllerV2() = default;

    void reset();

    // Reconcile transitions & @keyframes animations after a style cascade pass.
    // `prev_styles` holds the computed styles before this cascade (if available).
    // `target_styles` holds the newly cascaded styles (also updated in place with
    // active initial animated/transitioned values).
    void syncAfterCascade(const DOMArena& arena,
                          const std::vector<ComputedStyleCore>& prev_styles,
                          std::vector<ComputedStyleCore>& target_styles,
                          const StyleSheetV2& sheet,
                          AtomTable& atoms,
                          const StyleResolveContext& resolve_ctx,
                          AnimEventEmitFn emit_fn,
                          void* emit_user);

    // Incremental O(K) reconciliation for ONLY the slots recomputed during a partial cascade.
    struct DirtySlotPrevStyle {
        uint32_t slot = 0;
        bool had_prev = false;
        ComputedStyleCore prev_style;
    };
    void syncDirtySlotsAfterCascade(const DOMArena& arena,
                                    const std::vector<DirtySlotPrevStyle>& dirty_slots,
                                    const std::vector<ComputedStyleCore>& base_styles,
                                    std::vector<ComputedStyleCore>& target_styles,
                                    const StyleSheetV2& sheet,
                                    AtomTable& atoms,
                                    const StyleResolveContext& resolve_ctx,
                                    AnimEventEmitFn emit_fn,
                                    void* emit_user);

    // Advance active animations & transitions by `dt_seconds` and apply interpolated
    // values onto `styles` (reading baseline properties from `base_styles`).
    AnimationTickResultV2 tick(double dt_seconds,
                               const DOMArena& arena,
                               const std::vector<ComputedStyleCore>& base_styles,
                               std::vector<ComputedStyleCore>& styles,
                               const StyleSheetV2& sheet,
                               AtomTable& atoms,
                               const StyleResolveContext& resolve_ctx,
                               AnimEventEmitFn emit_fn,
                               void* emit_user);

    bool hasActiveAnimations() const noexcept;

    static float evaluateTiming(const TimingFunctionV2& tf, float t) noexcept;

private:
    struct ActiveTransition {
        DongNodeHandle node = DONG_NODE_HANDLE_INVALID;
        DongPropertyId prop_id = DONG_PROP_NONE;
        ComputedStyleCore from_style;
        ComputedStyleCore to_style;
        float elapsed_sec = 0.0f;
        float duration_sec = 0.0f;
        float delay_sec = 0.0f;
        TimingFunctionV2 timing{};
        bool started_event_sent = false;
    };

    struct ActiveAnimation {
        DongNodeHandle node = DONG_NODE_HANDLE_INVALID;
        AnimationSpecV2 spec;
        float elapsed_sec = 0.0f;
        int32_t last_iteration = -1;
        bool start_sent = false;
        bool end_sent = false;
        bool finished = false;
    };

    static bool isLayoutProperty(DongPropertyId prop) noexcept;
    static void applyInterpolatedProp(DongPropertyId prop,
                                      const ComputedStyleCore& a,
                                      const ComputedStyleCore& b,
                                      float t,
                                      ComputedStyleCore& out);
    static void interpolateStyles(const ComputedStyleCore& a,
                                  const ComputedStyleCore& b,
                                  float t,
                                  const PropertyBitset& mask,
                                  ComputedStyleCore& out,
                                  bool& out_touched_layout);

    std::unordered_map<uint32_t, std::vector<ActiveTransition>> transitions_;
    std::unordered_map<uint32_t, std::vector<ActiveAnimation>> animations_;
};

} // namespace dong::dom
