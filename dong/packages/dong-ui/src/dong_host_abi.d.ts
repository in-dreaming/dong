// SPDX-License-Identifier: MIT
// Canonical single-file @dong/ui FFI contract for `tsfgc bindgen --lang cpp`.
// Generates BOTH `dong::script::gen::DongHostBindings<Host>` (direct host imports)
// and `dong::script::gen::DongScriptExports` (all 9 @dong/ui lifecycle exports).

// ============================================================================
// DirectDraw zero-GC ScratchByteWriter opcodes (retained for ScratchArena stream)
// ============================================================================
export const CMD_OVERLAY_CLEAR: u8 = 0x20;
export const CMD_OVERLAY_RECT: u8 = 0x21;
export const CMD_OVERLAY_CIRCLE: u8 = 0x22;
export const CMD_OVERLAY_TEXT: u8 = 0x23;

// ============================================================================
// SceneGraph node kinds
// ============================================================================
export const DONG_SCENE_KIND_BOX: u32 = 0;
export const DONG_SCENE_KIND_TEXT: u32 = 1;
export const DONG_SCENE_KIND_IMAGE: u32 = 2;

// ============================================================================
// Synchronous getter property & layout metric enums
// ============================================================================
export const DONG_STR_PROP_TEXT_CONTENT: u32 = 0;
export const DONG_STR_PROP_VALUE: u32 = 1;
export const DONG_STR_PROP_ATTR: u32 = 2;
export const DONG_STR_PROP_STYLE: u32 = 3;
export const DONG_STR_PROP_COMPUTED_STYLE: u32 = 4;
export const DONG_STR_PROP_TAG_NAME: u32 = 5;
export const DONG_STR_PROP_ID: u32 = 6;
export const DONG_STR_PROP_CLASS_NAME: u32 = 7;
export const DONG_STR_PROP_DIALOG_RETURN_VALUE: u32 = 8;

export const DONG_BOOL_PROP_CHECKED: u32 = 0;
export const DONG_BOOL_PROP_DISABLED: u32 = 1;
export const DONG_BOOL_PROP_CLASS_CONTAINS: u32 = 2;
export const DONG_BOOL_PROP_MATCHES: u32 = 3;
export const DONG_BOOL_PROP_DIALOG_OPEN: u32 = 4;
export const DONG_BOOL_PROP_HAS_ATTR: u32 = 5;

export const DONG_METRIC_OFFSET_WIDTH: u32 = 0;
export const DONG_METRIC_OFFSET_HEIGHT: u32 = 1;
export const DONG_METRIC_OFFSET_TOP: u32 = 2;
export const DONG_METRIC_OFFSET_LEFT: u32 = 3;
export const DONG_METRIC_CLIENT_WIDTH: u32 = 4;
export const DONG_METRIC_CLIENT_HEIGHT: u32 = 5;
export const DONG_METRIC_SCROLL_WIDTH: u32 = 6;
export const DONG_METRIC_SCROLL_HEIGHT: u32 = 7;
export const DONG_METRIC_SCROLL_TOP: u32 = 8;
export const DONG_METRIC_SCROLL_LEFT: u32 = 9;
export const DONG_METRIC_RECT_X: u32 = 10;
export const DONG_METRIC_RECT_Y: u32 = 11;
export const DONG_METRIC_RECT_W: u32 = 12;
export const DONG_METRIC_RECT_H: u32 = 13;

// ============================================================================
// UI Event modifier bitflags & phase masks
// ============================================================================
export const DONG_EV_MOD_SHIFT: u32 = 1;
export const DONG_EV_MOD_CTRL: u32 = 2;
export const DONG_EV_MOD_ALT: u32 = 4;
export const DONG_EV_MOD_META: u32 = 8;
export const DONG_EV_MOD_REPEAT: u32 = 16;
export const DONG_EV_MOD_TRUSTED: u32 = 32;

export const DONG_EV_MASK_CAPTURE: u32 = 1;
export const DONG_EV_MASK_TARGET: u32 = 2;
export const DONG_EV_MASK_BUBBLE: u32 = 4;

// ============================================================================
// Direct Host FFI Imports (backed by dong_tsfg_abi.h C ABI in C++)
// ============================================================================
declare function dong_host_get_view(name: string): u32;
declare function dong_host_intern_atom(viewId: u32, text: string): u32;

declare function dong_host_get_by_id(viewId: u32, id: string): u64;
declare function dong_host_query_selector(viewId: u32, rootId: u64, sel: string): u64;
declare function dong_host_query_selector_all(viewId: u32, rootId: u64, sel: string, outIds: u64[]): u32;
declare function dong_host_create_element(viewId: u32, tag: string): u64;
declare function dong_host_create_text(viewId: u32, text: string): u64;
declare function dong_host_clone_node(viewId: u32, nodeId: u64, deep: bool): u64;
declare function dong_host_get_parent(viewId: u32, nodeId: u64): u64;
declare function dong_host_get_first_child(viewId: u32, nodeId: u64): u64;
declare function dong_host_get_next_sibling(viewId: u32, nodeId: u64): u64;

declare function dong_host_get_str_prop(viewId: u32, nodeId: u64, propKind: u32, key: string): string;
declare function dong_host_get_bool_prop(viewId: u32, nodeId: u64, propKind: u32, key: string): bool;
declare function dong_host_get_metric(viewId: u32, nodeId: u64, metricId: u32): f64;
declare function dong_host_measure_text(viewId: u32, text: string, fontSize: f32, maxWidth: f32): Vec2f;

declare function dong_host_apply_mutations(
  viewId: u32,
  mutBytes: u8[],
  mutCount: u32,
  strBytes: u8[],
  strLen: u32,
  atomBytes: u8[],
  atomCount: u32,
): u32;

declare function dong_host_scene_add(viewId: u32, kind: u32, parentId: u32, name: string): u32;
declare function dong_host_scene_remove(viewId: u32, sceneId: u32): void;
declare function dong_host_scene_clear(viewId: u32): void;
declare function dong_host_scene_find(viewId: u32, name: string): u32;
declare function dong_host_scene_set_f32(viewId: u32, sceneId: u32, propId: u32, value: f32): void;
declare function dong_host_scene_set_color(viewId: u32, sceneId: u32, propId: u32, rgba: u32): void;
declare function dong_host_scene_set_text(viewId: u32, sceneId: u32, propId: u32, text: string): void;
declare function dong_host_scene_set_bool(viewId: u32, sceneId: u32, propId: u32, value: bool): void;

declare function dong_host_direct_draw_clear(viewId: u32): void;
declare function dong_host_direct_draw_quads_layered(
  viewId: u32,
  layerZ: i32,
  clipId: u32,
  quadBytes: ReadScratchSpan<u8>,
  quadCount: u32,
): u32;
declare function dong_host_flush_scratch(viewId: u32, buf: ReadScratchSpan<u8>, byteLen: u32): u32;

declare function dong_host_fetch_start(viewId: u32, reqId: u32, url: string): void;
declare function dong_host_listen(
  viewId: u32,
  nodeId: u64,
  eventType: string,
  listenerId: u32,
  phaseMask: u32,
): void;
declare function dong_host_unlisten(viewId: u32, nodeId: u64, eventType: string, listenerId: u32): void;
declare function dong_host_timer_set(viewId: u32, timerId: u32, delayMs: f64, repeat: bool): void;
declare function dong_host_timer_clear(viewId: u32, timerId: u32): void;
declare function dong_host_raf_request(viewId: u32, rafId: u32): void;
declare function dong_host_raf_cancel(viewId: u32, rafId: u32): void;
declare function dong_host_emit_event(viewId: u32, eventName: string, payload: string): void;

// ============================================================================
// Unified 9 @dong/ui Lifecycle Exports (invoked by C++ ScriptEngine)
// ============================================================================
export function __dong_init(defaultViewId: u32): i32;
export function __dong_flush_cmds(): i32;
export function __dong_clear_cmds(): i32;
export function __dong_set_event_info(
  targetId: u64,
  currentTargetId: u64,
  relatedId: u64,
  evType: string,
  x: i32,
  y: i32,
  offsetX: i32,
  offsetY: i32,
  button: i32,
  deltaX: f32,
  deltaY: f32,
  keyCode: u32,
  key: string,
  code: string,
  modifiers: u32,
  inputType: string,
  data: string,
): i32;
export function __dong_on_event(viewId: i32, listenerId: i32): i32;
export function __dong_on_timer(viewId: i32, timerId: i32): i32;
export function __dong_on_raf(rafId: i32, timestampMs: f64): i32;
export function __dong_on_frame(viewId: i32, dtMs: f32): i32;
export function __dong_on_fetch(
  reqId: u32,
  status: i32,
  ok: bool,
  body: string,
  err: string,
): i32;
