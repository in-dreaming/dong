#pragma once

#include <cstddef>
#include <cstdint>

#include "tsfg_runtime.h"

namespace dong::script {

class ScriptEngine;

// RAII moving-GC shadow frame protector for packed TsfgVal arrays on the C++ stack.
// Any TsfgVal stored in `slots[0..count-1]` will have its managed GcObject* payload
// relocated automatically if a moving minor GC occurs while this guard is alive.
class ScopedTsfgShadowFrame {
public:
    ScopedTsfgShadowFrame(TsfgEngineHandle eng, TsfgVal* slots, size_t count)
        : eng_(eng) {
        frame_.code_id = 0; // packed TsfgVal array mode
        frame_.pc_offset = 0;
        frame_.reserved = 0;
        frame_.frame_mem = reinterpret_cast<uint8_t*>(slots);
        frame_.frame_len = count * sizeof(TsfgVal);
        frame_.prev = nullptr;
        if (eng_ && slots && count > 0) {
            tsfg_rt_push_shadow_frame(eng_, &frame_);
            active_ = true;
        }
    }

    ~ScopedTsfgShadowFrame() {
        if (active_ && eng_) {
            tsfg_rt_pop_shadow_frame(eng_, &frame_);
        }
    }

    ScopedTsfgShadowFrame(const ScopedTsfgShadowFrame&) = delete;
    ScopedTsfgShadowFrame& operator=(const ScopedTsfgShadowFrame&) = delete;

private:
    TsfgEngineHandle eng_ = nullptr;
    TsfgAotShadowFrame frame_{};
    bool active_ = false;
};

// Associate a TsfgEngineHandle with its owning dong::script::ScriptEngine instance
// so host native callbacks can resolve view bridges safely without storing raw
// pointers in GC-managed objects.
void registerTsfgEngineOwner(TsfgEngineHandle eng, ScriptEngine* owner);
void unregisterTsfgEngineOwner(TsfgEngineHandle eng);
ScriptEngine* lookupTsfgEngineOwner(TsfgEngineHandle eng);

// Register all `dong_host_*` native callbacks once on `eng` via `tsfg_rt_register_host_fn`.
// Works identically in BOTH VM `.tbc` (`OP_CALL_HOST`) and AOT `hot-dll` (`tsfg_rt_call_host_fn`).
bool registerDongHostCallbacks(TsfgEngineHandle eng);

} // namespace dong::script
