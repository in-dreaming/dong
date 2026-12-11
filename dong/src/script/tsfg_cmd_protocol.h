#pragma once

// Shared binary batch command protocol and property/metric/event constants
// between TypeScript (@dong/ui) and C++ (dong::script::TsfgCmdDecoder / ScriptHostBridge).
//
// Wire format rules:
//   - All multi-byte integers (u16, u32, u64) and IEEE-754 floats (f32) are LITTLE-ENDIAN.
//   - Colors (`rgba: u32`) are packed as 0xRRGGBBAA:
//       R = (rgba >> 24) & 0xFF
//       G = (rgba >> 16) & 0xFF
//       B = (rgba >> 8)  & 0xFF
//       A =  rgba        & 0xFF
//     and serialized as a little-endian u32 into the command stream.
//   - UTF-8 byte strings are NOT null-terminated in the buffer; length precedes payload.
//   - Commands are packed back-to-back with no padding: [opcode:u8][payload...].

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Binary Batch Command Opcodes (u8)
// ============================================================================

enum DongCmdOpcode {
    // --- DOM Mutations (0x01..0x0D) ---

    // 0x01: [nodeId:u64][strLen:u32][utf8Bytes:strLen]
    CMD_DOM_SET_TEXT       = 0x01,

    // 0x02: [nodeId:u64][strLen:u32][utf8Bytes:strLen]
    CMD_DOM_SET_VALUE      = 0x02,

    // 0x03: [nodeId:u64][propLen:u16][valLen:u16][propBytes:propLen][valBytes:valLen]
    CMD_DOM_SET_STYLE      = 0x03,

    // 0x04: [nodeId:u64][nameLen:u16][valLen:u16][nameBytes:nameLen][valBytes:valLen]
    CMD_DOM_SET_ATTR       = 0x04,

    // 0x05: [nodeId:u64][nameLen:u16][nameBytes:nameLen]
    CMD_DOM_REMOVE_ATTR    = 0x05,

    // 0x06: [nodeId:u64][op:u8 (0=add,1=remove,2=toggle)][clsLen:u16][clsBytes:clsLen]
    CMD_DOM_CLASS_OP       = 0x06,

    // 0x07: [nodeId:u64][prop:u8 (0=checked,1=disabled)][val:u8 (0=false,nonzero=true)]
    CMD_DOM_SET_BOOL       = 0x07,

    // 0x08: [parentId:u64][childId:u64]
    CMD_DOM_APPEND         = 0x08,

    // 0x09: [parentId:u64][newId:u64][refId:u64 (0=append at end)]
    CMD_DOM_INSERT_BEFORE  = 0x09,

    // 0x0A: [nodeId:u64]
    CMD_DOM_REMOVE         = 0x0A,

    // 0x0B: [nodeId:u64][scrollTop:f32][scrollLeft:f32]
    CMD_DOM_SCROLL         = 0x0B,

    // 0x0C: [nodeId:u64][htmlLen:u32][utf8Bytes:htmlLen]
    CMD_DOM_SET_INNER_HTML = 0x0C,

    // 0x0D: [nodeId:u64][action:u8 (DongDomAction)]
    CMD_DOM_ACTION         = 0x0D,

    // 0x0E: [clientNodeId:u64][tagLen:u16][tagBytes:tagLen]
    CMD_DOM_CREATE_ELEMENT = 0x0E,

    // 0x0F: [clientNodeId:u64][textLen:u32][textBytes:textLen]
    CMD_DOM_CREATE_TEXT    = 0x0F,

    // --- Scene Graph (0x10..0x15) ---

    // 0x10: [sceneId:u32][x:f32][y:f32][w:f32][h:f32][rot:f32][opacity:f32]
    CMD_SCENE_SET_TRANSFORM = 0x10,

    // 0x11: [sceneId:u32][rgba:u32 (0xRRGGBBAA)]
    CMD_SCENE_SET_COLOR     = 0x11,

    // 0x12: [sceneId:u32]
    CMD_SCENE_REMOVE        = 0x12,

    // 0x13: (no payload)
    CMD_SCENE_CLEAR         = 0x13,

    // 0x14: [sceneId:u32][visible:u8]
    CMD_SCENE_SET_VISIBLE   = 0x14,

    // 0x15: [clientSceneId:u32][kind:u8 (DongSceneKind)][parentId:u32][nameLen:u16][nameBytes:nameLen]
    CMD_SCENE_ADD           = 0x15,

    // --- Direct Draw Overlay (0x20..0x23) ---

    // 0x20: (no payload)
    CMD_OVERLAY_CLEAR       = 0x20,

    // 0x21: [x:f32][y:f32][w:f32][h:f32][radius:f32][rgba:u32 (0xRRGGBBAA)]
    CMD_OVERLAY_RECT        = 0x21,

    // 0x22: [cx:f32][cy:f32][r:f32][rgba:u32 (0xRRGGBBAA)]
    CMD_OVERLAY_CIRCLE      = 0x22,

    // 0x23: [x:f32][y:f32][size:f32][rgba:u32 (0xRRGGBBAA)][len:u16][utf8Bytes:len]
    CMD_OVERLAY_TEXT        = 0x23,

    // --- Host Control Commands (0x30..0x37) ---

    // 0x30: [nodeId:u64][listenerId:u32][typeLen:u16][typeBytes:typeLen]
    CMD_HOST_LISTEN         = 0x30,

    // 0x31: [nodeId:u64][listenerId:u32][typeLen:u16][typeBytes:typeLen]
    CMD_HOST_UNLISTEN       = 0x31,

    // 0x32: [timerId:u32][delayMs:f64][repeat:u8]
    CMD_HOST_TIMER_SET      = 0x32,

    // 0x33: [timerId:u32]
    CMD_HOST_TIMER_CLEAR    = 0x33,

    // 0x34: [rafId:u32]
    CMD_HOST_RAF_REQUEST    = 0x34,

    // 0x35: [rafId:u32]
    CMD_HOST_RAF_CANCEL     = 0x35,

    // 0x36: [viewId:u32] (switches active target view bridge for subsequent commands)
    CMD_HOST_VIEW_SELECT    = 0x36,

    // 0x37: [reqId:u32][urlLen:u16][urlBytes:urlLen]
    CMD_HOST_FETCH_START    = 0x37,
};

// ============================================================================
// Command Sub-Op Enums
// ============================================================================

enum DongClassOp {
    DONG_CLASS_OP_ADD    = 0,
    DONG_CLASS_OP_REMOVE = 1,
    DONG_CLASS_OP_TOGGLE = 2,
};

enum DongBoolSetProp {
    DONG_BOOL_SET_CHECKED  = 0,
    DONG_BOOL_SET_DISABLED = 1,
};

enum DongDomAction {
    DONG_DOM_ACTION_FOCUS             = 0,
    DONG_DOM_ACTION_BLUR              = 1,
    DONG_DOM_ACTION_CLICK             = 2,
    DONG_DOM_ACTION_DIALOG_SHOW       = 3,
    DONG_DOM_ACTION_DIALOG_SHOW_MODAL = 4,
    DONG_DOM_ACTION_DIALOG_CLOSE      = 5,
};

enum DongSceneKind {
    DONG_SCENE_KIND_BOX   = 0,
    DONG_SCENE_KIND_TEXT  = 1,
    DONG_SCENE_KIND_IMAGE = 2,
};

// ============================================================================
// Synchronous Getter Property / Metric Enums (Channel 1 Host Callbacks)
// ============================================================================

// Used by host_get_str_prop(viewId, nodeId, propKind, key)
enum DongStrPropKind {
    DONG_STR_PROP_TEXT_CONTENT        = 0,
    DONG_STR_PROP_VALUE               = 1,
    DONG_STR_PROP_ATTR                = 2,
    DONG_STR_PROP_STYLE               = 3,
    DONG_STR_PROP_COMPUTED_STYLE      = 4,
    DONG_STR_PROP_TAG_NAME            = 5,
    DONG_STR_PROP_ID                  = 6,
    DONG_STR_PROP_CLASS_NAME          = 7,
    DONG_STR_PROP_DIALOG_RETURN_VALUE = 8,
};

// Used by host_get_bool_prop(viewId, nodeId, propKind, key)
enum DongBoolPropKind {
    DONG_BOOL_PROP_CHECKED        = 0,
    DONG_BOOL_PROP_DISABLED       = 1,
    DONG_BOOL_PROP_CLASS_CONTAINS = 2,
    DONG_BOOL_PROP_MATCHES        = 3,
    DONG_BOOL_PROP_DIALOG_OPEN    = 4,
    DONG_BOOL_PROP_HAS_ATTR       = 5,
};

// Used by host_get_metric(viewId, nodeId, metricId)
enum DongMetricId {
    DONG_METRIC_OFFSET_WIDTH  = 0,
    DONG_METRIC_OFFSET_HEIGHT = 1,
    DONG_METRIC_OFFSET_TOP    = 2,
    DONG_METRIC_OFFSET_LEFT   = 3,
    DONG_METRIC_CLIENT_WIDTH  = 4,
    DONG_METRIC_CLIENT_HEIGHT = 5,
    DONG_METRIC_SCROLL_WIDTH  = 6,
    DONG_METRIC_SCROLL_HEIGHT = 7,
    DONG_METRIC_SCROLL_TOP    = 8,
    DONG_METRIC_SCROLL_LEFT   = 9,
    DONG_METRIC_RECT_X        = 10,
    DONG_METRIC_RECT_Y        = 11,
    DONG_METRIC_RECT_W        = 12,
    DONG_METRIC_RECT_H        = 13,
};

// ============================================================================
// UI Event Modifier Bitflags (DongUiEventInfo::modifiers)
// ============================================================================

#define DONG_EV_MOD_SHIFT   (1u << 0)
#define DONG_EV_MOD_CTRL    (1u << 1)
#define DONG_EV_MOD_ALT     (1u << 2)
#define DONG_EV_MOD_META    (1u << 3)
#define DONG_EV_MOD_REPEAT  (1u << 4)
#define DONG_EV_MOD_TRUSTED (1u << 5)

#ifdef __cplusplus
} // extern "C"
#endif
