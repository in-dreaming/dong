#pragma once

// Shared binary batch command protocol and property/metric/event constants
// between TypeScript (@dong/ui) and C++ (dong::script::TsfgCmdDecoder / ScriptHostBridge).
//
// Single source of truth: all 73 shared constants are auto-generated directly from
// `packages/dong-ui/src/host.ts` via `tsfgc bindgen --lang cpp` into
// `tsfg_host_bindings_gen.hpp` (regenerate with `zig build tsfg-bindgen`).
//
// Wire format rules:
//   - All multi-byte integers (u16, u32, u64) and IEEE-754 floats (f32) are LITTLE-ENDIAN.
//   - Colors (`rgba: u32`) are packed as 0xRRGGBBAA and serialized as a little-endian u32.
//   - UTF-8 byte strings are NOT null-terminated in the buffer; length precedes payload.
//   - Commands are packed back-to-back with no padding: [opcode:u8][payload...].

#ifndef __cplusplus
#error "tsfg_cmd_protocol.h requires C++ (uses dong::script::gen constexpr definitions)"
#endif

#include <cstdint>

#include "tsfg_host_bindings_gen.hpp"

namespace dong::script {

// Import all 73 shared protocol constants generated from `packages/dong-ui/src/host.ts`.
using namespace dong::script::gen;

// C++-only decoder extensions (not emitted by `packages/dong-ui/src/host.ts`, retained in
// TsfgCmdDecoder for client-allocated IDs and binary stream control opcodes).
constexpr uint8_t CMD_DOM_CREATE_ELEMENT = 0x0Eu;
constexpr uint8_t CMD_DOM_CREATE_TEXT    = 0x0Fu;
constexpr uint8_t CMD_SCENE_ADD          = 0x15u;
constexpr uint8_t CMD_HOST_LISTEN        = 0x30u;
constexpr uint8_t CMD_HOST_UNLISTEN      = 0x31u;
constexpr uint8_t CMD_HOST_TIMER_SET     = 0x32u;
constexpr uint8_t CMD_HOST_TIMER_CLEAR   = 0x33u;
constexpr uint8_t CMD_HOST_RAF_REQUEST   = 0x34u;
constexpr uint8_t CMD_HOST_FETCH_START   = 0x37u;

} // namespace dong::script
