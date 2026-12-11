#pragma once

#include <cstddef>
#include <cstdint>

namespace dong::script {

class ScriptHostBridge;

// Decodes and executes a packed binary command stream (tsfg_cmd_protocol.h)
// against the given ScriptHostBridge in a single bounds-checked pass.
//
// Numeric commands (CMD_DOM_APPEND/INSERT_BEFORE/REMOVE/SCROLL/SET_BOOL/ACTION,
// CMD_SCENE_SET_TRANSFORM/COLOR/REMOVE/CLEAR/VISIBLE,
// CMD_OVERLAY_CLEAR/RECT/CIRCLE) perform zero heap allocations.
//
// Returns the number of commands executed before reaching `len` or hitting a
// truncated/unknown opcode (in which case decoding stops safely and logs a warning).
uint32_t executeTsfgCommandBuffer(ScriptHostBridge* bridge,
                                  const uint8_t* data,
                                  size_t len);

} // namespace dong::script
