// SPDX-License-Identifier: MIT
// Unified @dong/ui Host Bridge (tsfg v1.0.0-rc.8).
// Encodes DOM mutations directly into fixed 32-byte `DongDomMutation` records with
// u32 string/atom arenas (zero u16 truncation, zero concat churn), routes SceneGraph
// directly into `dong_scene_*`, and preserves zero-GC ScratchArena DirectDraw.

// ============================================================================
// DirectDraw zero-GC ScratchByteWriter opcodes (kept in sync with dong_host_abi.d.ts)
// ============================================================================
export const CMD_OVERLAY_CLEAR: u8 = 0x20;
export const CMD_OVERLAY_RECT: u8 = 0x21;
export const CMD_OVERLAY_CIRCLE: u8 = 0x22;
export const CMD_OVERLAY_TEXT: u8 = 0x23;

// ============================================================================
// DongDomMutationOpValue constants (matches include/dong_tsfg_abi.h 1:1)
// ============================================================================
export const DONG_MUT_NOP: u16 = 0;
export const DONG_MUT_CREATE_ELEMENT: u16 = 1;
export const DONG_MUT_CREATE_TEXT: u16 = 2;
export const DONG_MUT_DESTROY_NODE: u16 = 3;
export const DONG_MUT_SET_TEXT: u16 = 4;
export const DONG_MUT_SET_ATTR: u16 = 5;
export const DONG_MUT_REMOVE_ATTR: u16 = 6;
export const DONG_MUT_APPEND_CHILD: u16 = 7;
export const DONG_MUT_INSERT_BEFORE: u16 = 8;
export const DONG_MUT_REMOVE: u16 = 9;
export const DONG_MUT_CLEAR_CHILDREN: u16 = 10;
export const DONG_MUT_SET_ELEMENT_TEXT: u16 = 11;
export const DONG_MUT_SET_VALUE: u16 = 12;
export const DONG_MUT_SET_INNER_HTML: u16 = 13;
export const DONG_MUT_SET_BOOL_STATE: u16 = 14;
export const DONG_MUT_DOM_ACTION: u16 = 15;
export const DONG_MUT_STYLE_SET_PX: u16 = 16;
export const DONG_MUT_STYLE_SET_PERCENT: u16 = 17;
export const DONG_MUT_STYLE_SET_F32: u16 = 18;
export const DONG_MUT_STYLE_SET_I32: u16 = 19;
export const DONG_MUT_STYLE_SET_COLOR_RGBA8: u16 = 20;
export const DONG_MUT_STYLE_SET_ENUM: u16 = 21;
export const DONG_MUT_STYLE_SET_AUTO: u16 = 22;
export const DONG_MUT_STYLE_UNSET: u16 = 23;
export const DONG_MUT_STYLE_SET_CLASS_ATOMS: u16 = 24;
export const DONG_MUT_STYLE_ADD_CLASS_ATOM: u16 = 25;
export const DONG_MUT_STYLE_REMOVE_CLASS_ATOM: u16 = 26;
export const DONG_MUT_STYLE_SET_RAW_VALUE: u16 = 27;
export const DONG_MUT_STYLE_TOGGLE_CLASS_ATOM: u16 = 28;
export const DONG_MUT_SET_SCROLL: u16 = 29;

export const DONG_BOOL_STATE_CHECKED: u32 = 0;
export const DONG_BOOL_STATE_DISABLED: u32 = 1;

export const DONG_DOM_ACTION_FOCUS: u32 = 0;
export const DONG_DOM_ACTION_BLUR: u32 = 1;
export const DONG_DOM_ACTION_CLICK: u32 = 2;
export const DONG_DOM_ACTION_DIALOG_SHOW: u32 = 3;
export const DONG_DOM_ACTION_DIALOG_SHOW_MODAL: u32 = 4;
export const DONG_DOM_ACTION_DIALOG_CLOSE: u32 = 5;

// ============================================================================
// Core DongPropertyIdValue constants (matches include/dong_dom_abi.h 1:1)
// ============================================================================
export const DONG_PROP_DISPLAY: u16 = 1;
export const DONG_PROP_POSITION: u16 = 2;
export const DONG_PROP_WIDTH: u16 = 3;
export const DONG_PROP_HEIGHT: u16 = 4;
export const DONG_PROP_MIN_WIDTH: u16 = 5;
export const DONG_PROP_MAX_WIDTH: u16 = 6;
export const DONG_PROP_MIN_HEIGHT: u16 = 7;
export const DONG_PROP_MAX_HEIGHT: u16 = 8;
export const DONG_PROP_MARGIN: u16 = 9;
export const DONG_PROP_MARGIN_TOP: u16 = 10;
export const DONG_PROP_MARGIN_RIGHT: u16 = 11;
export const DONG_PROP_MARGIN_BOTTOM: u16 = 12;
export const DONG_PROP_MARGIN_LEFT: u16 = 13;
export const DONG_PROP_PADDING: u16 = 20;
export const DONG_PROP_PADDING_TOP: u16 = 21;
export const DONG_PROP_PADDING_RIGHT: u16 = 22;
export const DONG_PROP_PADDING_BOTTOM: u16 = 23;
export const DONG_PROP_PADDING_LEFT: u16 = 24;
export const DONG_PROP_TOP: u16 = 31;
export const DONG_PROP_RIGHT: u16 = 32;
export const DONG_PROP_BOTTOM: u16 = 33;
export const DONG_PROP_LEFT: u16 = 34;
export const DONG_PROP_INSET: u16 = 35;
export const DONG_PROP_Z_INDEX: u16 = 36;
export const DONG_PROP_COLOR: u16 = 37;
export const DONG_PROP_BACKGROUND_COLOR: u16 = 38;
export const DONG_PROP_BACKGROUND_IMAGE: u16 = 39;
export const DONG_PROP_BACKGROUND: u16 = 40;
export const DONG_PROP_OPACITY: u16 = 50;
export const DONG_PROP_BORDER: u16 = 51;
export const DONG_PROP_BORDER_WIDTH: u16 = 52;
export const DONG_PROP_BORDER_COLOR: u16 = 53;
export const DONG_PROP_BORDER_STYLE: u16 = 54;
export const DONG_PROP_BORDER_TOP_WIDTH: u16 = 77;
export const DONG_PROP_BORDER_RIGHT_WIDTH: u16 = 78;
export const DONG_PROP_BORDER_BOTTOM_WIDTH: u16 = 79;
export const DONG_PROP_BORDER_LEFT_WIDTH: u16 = 80;
export const DONG_PROP_BORDER_TOP_COLOR: u16 = 81;
export const DONG_PROP_BORDER_RIGHT_COLOR: u16 = 82;
export const DONG_PROP_BORDER_BOTTOM_COLOR: u16 = 83;
export const DONG_PROP_BORDER_LEFT_COLOR: u16 = 84;
export const DONG_PROP_BORDER_TOP_STYLE: u16 = 85;
export const DONG_PROP_BORDER_RIGHT_STYLE: u16 = 86;
export const DONG_PROP_BORDER_BOTTOM_STYLE: u16 = 87;
export const DONG_PROP_BORDER_LEFT_STYLE: u16 = 88;
export const DONG_PROP_BORDER_RADIUS: u16 = 89;
export const DONG_PROP_BORDER_TOP_LEFT_RADIUS: u16 = 90;
export const DONG_PROP_BORDER_TOP_RIGHT_RADIUS: u16 = 91;
export const DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS: u16 = 92;
export const DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS: u16 = 93;
export const DONG_PROP_OUTLINE_WIDTH: u16 = 128;
export const DONG_PROP_OUTLINE_COLOR: u16 = 129;
export const DONG_PROP_OUTLINE_STYLE: u16 = 130;
export const DONG_PROP_OUTLINE_OFFSET: u16 = 131;
export const DONG_PROP_OVERFLOW: u16 = 132;
export const DONG_PROP_OVERFLOW_X: u16 = 133;
export const DONG_PROP_OVERFLOW_Y: u16 = 134;
export const DONG_PROP_VISIBILITY: u16 = 139;
export const DONG_PROP_CURSOR: u16 = 140;
export const DONG_PROP_BOX_SIZING: u16 = 141;
export const DONG_PROP_ASPECT_RATIO: u16 = 142;
export const DONG_PROP_FONT_FAMILY: u16 = 148;
export const DONG_PROP_FONT_SIZE: u16 = 149;
export const DONG_PROP_FONT_WEIGHT: u16 = 150;
export const DONG_PROP_FONT_STYLE: u16 = 151;
export const DONG_PROP_TEXT_ALIGN: u16 = 154;
export const DONG_PROP_TEXT_DECORATION: u16 = 156;
export const DONG_PROP_LETTER_SPACING: u16 = 161;
export const DONG_PROP_WORD_SPACING: u16 = 162;
export const DONG_PROP_LINE_HEIGHT: u16 = 163;
export const DONG_PROP_TEXT_TRANSFORM: u16 = 164;
export const DONG_PROP_TEXT_OVERFLOW: u16 = 165;
export const DONG_PROP_WHITE_SPACE: u16 = 166;
export const DONG_PROP_WORD_BREAK: u16 = 167;
export const DONG_PROP_OVERFLOW_WRAP: u16 = 168;
export const DONG_PROP_VERTICAL_ALIGN: u16 = 171;
export const DONG_PROP_DIRECTION: u16 = 172;
export const DONG_PROP_TEXT_INDENT: u16 = 174;
export const DONG_PROP_FLEX_DIRECTION: u16 = 178;
export const DONG_PROP_FLEX_WRAP: u16 = 179;
export const DONG_PROP_JUSTIFY_CONTENT: u16 = 181;
export const DONG_PROP_ALIGN_ITEMS: u16 = 184;
export const DONG_PROP_ALIGN_CONTENT: u16 = 185;
export const DONG_PROP_ALIGN_SELF: u16 = 186;
export const DONG_PROP_FLEX: u16 = 190;
export const DONG_PROP_FLEX_GROW: u16 = 191;
export const DONG_PROP_FLEX_SHRINK: u16 = 192;
export const DONG_PROP_FLEX_BASIS: u16 = 193;
export const DONG_PROP_ORDER: u16 = 194;
export const DONG_PROP_GAP: u16 = 195;
export const DONG_PROP_ROW_GAP: u16 = 196;
export const DONG_PROP_COLUMN_GAP: u16 = 197;
export const DONG_PROP_TRANSFORM: u16 = 219;
export const DONG_PROP_POINTER_EVENTS: u16 = 240;
export const DONG_PROP_USER_SELECT: u16 = 241;
export const DONG_PROP_FLOAT: u16 = 244;
export const DONG_PROP_CLEAR: u16 = 245;

// ============================================================================
// SceneGraph node kinds & properties (matches include/dong_tsfg_abi.h 1:1)
// ============================================================================
export const DONG_SCENE_KIND_BOX: u32 = 0;
export const DONG_SCENE_KIND_TEXT: u32 = 1;
export const DONG_SCENE_KIND_IMAGE: u32 = 2;

export const DONG_SCENE_PROP_X: u32 = 1;
export const DONG_SCENE_PROP_Y: u32 = 2;
export const DONG_SCENE_PROP_WIDTH: u32 = 3;
export const DONG_SCENE_PROP_HEIGHT: u32 = 4;
export const DONG_SCENE_PROP_Z_ORDER: u32 = 5;
export const DONG_SCENE_PROP_BORDER_WIDTH: u32 = 6;
export const DONG_SCENE_PROP_BORDER_TOP_WIDTH: u32 = 7;
export const DONG_SCENE_PROP_BORDER_RIGHT_WIDTH: u32 = 8;
export const DONG_SCENE_PROP_BORDER_BOTTOM_WIDTH: u32 = 9;
export const DONG_SCENE_PROP_BORDER_LEFT_WIDTH: u32 = 10;
export const DONG_SCENE_PROP_BORDER_RADIUS: u32 = 11;
export const DONG_SCENE_PROP_OPACITY: u32 = 12;
export const DONG_SCENE_PROP_FONT_SIZE: u32 = 13;
export const DONG_SCENE_PROP_LINE_HEIGHT: u32 = 14;
export const DONG_SCENE_PROP_ROTATION: u32 = 15;
export const DONG_SCENE_PROP_BACKGROUND_COLOR: u32 = 16;
export const DONG_SCENE_PROP_BORDER_COLOR: u32 = 17;
export const DONG_SCENE_PROP_BORDER_TOP_COLOR: u32 = 18;
export const DONG_SCENE_PROP_BORDER_RIGHT_COLOR: u32 = 19;
export const DONG_SCENE_PROP_BORDER_BOTTOM_COLOR: u32 = 20;
export const DONG_SCENE_PROP_BORDER_LEFT_COLOR: u32 = 21;
export const DONG_SCENE_PROP_TEXT_COLOR: u32 = 22;
export const DONG_SCENE_PROP_TEXT: u32 = 24;
export const DONG_SCENE_PROP_NAME: u32 = 25;
export const DONG_SCENE_PROP_FONT_FAMILY: u32 = 26;
export const DONG_SCENE_PROP_FONT_WEIGHT: u32 = 27;
export const DONG_SCENE_PROP_TEXT_ALIGN: u32 = 28;
export const DONG_SCENE_PROP_IMAGE_SRC: u32 = 29;
export const DONG_SCENE_PROP_VISIBLE: u32 = 32;

// ============================================================================
// Synchronous Getter Property / Metric Enums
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

// UI Event Modifier Bitflags & Phase Masks
export const DONG_EV_MOD_SHIFT: u32 = 1;
export const DONG_EV_MOD_CTRL: u32 = 2;
export const DONG_EV_MOD_ALT: u32 = 4;
export const DONG_EV_MOD_META: u32 = 8;
export const DONG_EV_MOD_REPEAT: u32 = 16;
export const DONG_EV_MOD_TRUSTED: u32 = 32;

export const DONG_EV_MASK_CAPTURE: u32 = 1;
export const DONG_EV_MASK_TARGET: u32 = 2;
export const DONG_EV_MASK_BUBBLE: u32 = 4;

// DirectDraw material & flag constants (matches include/dong_tsfg_abi.h)
export const DONG_QUAD_MAT_SOLID: u16 = 0;
export const DONG_QUAD_MAT_ROUNDED: u16 = 1;
export const DONG_QUAD_MAT_SHADOW: u16 = 2;
export const DONG_QUAD_MAT_TEXTURED: u16 = 3;
export const DONG_QUAD_MAT_ROUNDED4: u16 = 4;
export const DONG_QUAD_MAT_SDF_GLYPH: u16 = 5;

// ============================================================================
// Direct Host FFI Imports (matches packages/dong-ui/src/dong_host_abi.d.ts 1:1)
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
// Reusable Fixed-Layout DongDomMutationBatch Buffers (Zero concat, Zero u16 cap)
// ============================================================================
const MUTATION_RECORD_BYTES: u32 = 32;
const MAX_BATCH_BYTES: u32 = 0x10000000;

let gDefaultViewId: u32 = 1;
let gMutActiveViewId: u32 = 0;

let gMutBuf: u8[] = [];
let gMutCount: u32 = 0;
let gStrBuf: u8[] = [];
let gStrLen: u32 = 0;
let gAtomBuf: u8[] = [];
let gAtomCount: u32 = 0;

const gAtomCaches: Map<u32, Map<string, u32>> = new Map<u32, Map<string, u32>>();
const gPropIdMap: Map<string, u16> = new Map<string, u16>();
let gPropMapReady: bool = false;

function setByte(buf: u8[], pos: u32, v: u8): void {
  if (pos < toU32(buf.length)) {
    buf[pos] = v;
  } else {
    while (toU32(buf.length) < pos) {
      buf.push(0);
    }
    buf.push(v);
  }
}

function writeU16At(buf: u8[], pos: u32, v: u16): void {
  const u: u32 = toU32(v);
  setByte(buf, pos, wrapU8(u & 0xFF));
  setByte(buf, pos + 1, wrapU8((u >>> 8) & 0xFF));
}

function writeU32At(buf: u8[], pos: u32, v: u32): void {
  setByte(buf, pos, wrapU8(v & 0xFF));
  setByte(buf, pos + 1, wrapU8((v >>> 8) & 0xFF));
  setByte(buf, pos + 2, wrapU8((v >>> 16) & 0xFF));
  setByte(buf, pos + 3, wrapU8((v >>> 24) & 0xFF));
}

function writeU64At(buf: u8[], pos: u32, v: u64): void {
  writeU32At(buf, pos, wrapU32(v));
  writeU32At(buf, pos + 4, wrapU32(v >>> 32));
}

function appendStrSlice(text: string): u32 {
  const sv: StringView = stringView(text);
  const len: u32 = sv.byteLength;
  if (len === 0) {
    return 0;
  }
  if (len > MAX_BATCH_BYTES || gStrLen > MAX_BATCH_BYTES - len) {
    throw new Error("Mutation string arena overflow");
  }
  const offset: u32 = gStrLen;
  for (let i: u32 = 0; i < len; i = i + 1) {
    setByte(gStrBuf, offset + i, sv.byteAt(i));
  }
  gStrLen = offset + len;
  return len;
}

function prepareMutView(viewId: u32): u32 {
  const vid: u32 = viewId !== 0 ? viewId : gDefaultViewId;
  if (gMutCount > 0 && gMutActiveViewId !== 0 && gMutActiveViewId !== vid) {
    hostFlushCmds();
  }
  gMutActiveViewId = vid;
  return vid;
}

function pushMutation(
  viewId: u32,
  op: u16,
  propId: u16,
  atom: u32,
  target: u64,
  node: u64,
  payLo: u32,
  payHi: u32,
): void {
  prepareMutView(viewId);
  const base: u32 = gMutCount * MUTATION_RECORD_BYTES;
  if (base > MAX_BATCH_BYTES - MUTATION_RECORD_BYTES) {
    hostFlushCmds();
    gMutActiveViewId = viewId !== 0 ? viewId : gDefaultViewId;
  }
  const pos: u32 = gMutCount * MUTATION_RECORD_BYTES;
  writeU16At(gMutBuf, pos + 0, op);
  writeU16At(gMutBuf, pos + 2, propId);
  writeU32At(gMutBuf, pos + 4, atom);
  writeU64At(gMutBuf, pos + 8, target);
  writeU64At(gMutBuf, pos + 16, node);
  writeU32At(gMutBuf, pos + 24, payLo);
  writeU32At(gMutBuf, pos + 28, payHi);
  gMutCount = gMutCount + 1;
}

function pushMutationStr(
  viewId: u32,
  op: u16,
  propId: u16,
  atom: u32,
  target: u64,
  node: u64,
  text: string,
): void {
  prepareMutView(viewId);
  const offset: u32 = gStrLen;
  const len: u32 = appendStrSlice(text);
  pushMutation(viewId, op, propId, atom, target, node, offset, len);
}

export function hostInternAtom(viewId: u32, text: string): u32 {
  const vid: u32 = viewId !== 0 ? viewId : gDefaultViewId;
  let cache = gAtomCaches.get(vid);
  if (cache === undefined) {
    cache = new Map<string, u32>();
    gAtomCaches.set(vid, cache);
  }
  const hit = cache.get(text);
  if (hit !== undefined) {
    return hit;
  }
  const atomId: u32 = dong_host_intern_atom(vid, text);
  if (atomId !== 0) {
    cache.set(text, atomId);
  }
  return atomId;
}

export function hostEnsureCmdBuffer(minCapacity: u32): void {
  const target: u32 = minCapacity > 1024 ? minCapacity : 1024;
  if (target > MAX_BATCH_BYTES) {
    throw new Error("Command buffer capacity exceeded");
  }
  // Grow on demand via pushU8; no concat churn.
}

export function hostSelectView(viewId: u32): void {
  if (viewId !== 0) {
    prepareMutView(viewId);
  }
}

@no_alloc
@no_gc
@no_host_io
export function hostClearCmds(): void {
  gMutCount = 0;
  gStrLen = 0;
  gAtomCount = 0;
  gMutActiveViewId = 0;
}

export function hostFlushCmds(): u32 {
  if (gMutCount === 0) {
    return 0;
  }
  // Reset cursors BEFORE crossing FFI so reentrant callbacks (e.g. DONG_DOM_ACTION_CLICK)
  // never re-flush the outer mutation batch.
  const vid: u32 = gMutActiveViewId !== 0 ? gMutActiveViewId : gDefaultViewId;
  const mc: u32 = gMutCount;
  const sl: u32 = gStrLen;
  const ac: u32 = gAtomCount;
  gMutCount = 0;
  gStrLen = 0;
  gAtomCount = 0;
  gMutActiveViewId = 0;
  return dong_host_apply_mutations(vid, gMutBuf, mc, gStrBuf, sl, gAtomBuf, ac);
}

@no_alloc
@no_gc
export function hostFlushScratch(viewId: u32, buf: ReadScratchSpan<u8>, byteLen: u32): u32 {
  if (byteLen === 0) {
    return 0;
  }
  const vid: u32 = viewId !== 0 ? viewId : gDefaultViewId;
  return dong_host_flush_scratch(vid, buf, byteLen);
}

@no_alloc
@no_gc
export function hostDirectDrawClear(viewId: u32): void {
  const vid: u32 = viewId !== 0 ? viewId : gDefaultViewId;
  dong_host_direct_draw_clear(vid);
}

@no_alloc
@no_gc
export function hostDirectDrawQuadsLayered(
  viewId: u32,
  layerZ: i32,
  clipId: u32,
  quadBytes: ReadScratchSpan<u8>,
  quadCount: u32,
): u32 {
  if (quadCount === 0) {
    return 0;
  }
  const vid: u32 = viewId !== 0 ? viewId : gDefaultViewId;
  return dong_host_direct_draw_quads_layered(vid, layerZ, clipId, quadBytes, quadCount);
}

export function hostDefaultViewId(): u32 {
  return gDefaultViewId;
}

export function hostCmdByteLen(): u32 {
  return gMutCount * MUTATION_RECORD_BYTES + gStrLen + gAtomCount * 4;
}

export function emitHostEvent(eventName: string, payload: string): void {
  dong_host_emit_event(gDefaultViewId, eventName, payload);
}

// ============================================================================
// Unified Lifecycle Exports (called by C++ ScriptEngine in both VM and AOT)
// ============================================================================
export function __dong_init(defaultViewId: u32): i32 {
  if (defaultViewId !== 0) {
    gDefaultViewId = defaultViewId;
  }
  ensurePropIdMap();
  return 0;
}

export function __dong_flush_cmds(): i32 {
  return toI32(hostFlushCmds());
}

@no_alloc
@no_gc
@no_host_io
export function __dong_clear_cmds(): i32 {
  gMutCount = 0;
  gStrLen = 0;
  gAtomCount = 0;
  gMutActiveViewId = 0;
  return 0;
}

// ============================================================================
// Synchronous Queries, Traversal & Resource Creation
// ============================================================================
export function hostGetView(name: string): u32 {
  return dong_host_get_view(name);
}

export function hostGetById(viewId: u32, id: string): u64 {
  hostFlushCmds();
  return dong_host_get_by_id(viewId, id);
}

export function hostQuerySelector(viewId: u32, rootId: u64, selector: string): u64 {
  hostFlushCmds();
  return dong_host_query_selector(viewId, rootId, selector);
}

export function hostQuerySelectorAll(viewId: u32, rootId: u64, selector: string): u64[] {
  const out: u64[] = [];
  hostFlushCmds();
  dong_host_query_selector_all(viewId, rootId, selector, out);
  return out;
}

export function hostCreateElement(viewId: u32, tag: string): u64 {
  return dong_host_create_element(viewId, tag.toLowerCase());
}

export function hostCreateTextNode(viewId: u32, text: string): u64 {
  return dong_host_create_text(viewId, text);
}

export function hostCloneNode(viewId: u32, nodeId: u64, deep: bool): u64 {
  hostFlushCmds();
  return dong_host_clone_node(viewId, nodeId, deep);
}

export function hostGetParent(viewId: u32, nodeId: u64): u64 {
  hostFlushCmds();
  return dong_host_get_parent(viewId, nodeId);
}

export function hostGetFirstChild(viewId: u32, nodeId: u64): u64 {
  hostFlushCmds();
  return dong_host_get_first_child(viewId, nodeId);
}

export function hostGetNextSibling(viewId: u32, nodeId: u64): u64 {
  hostFlushCmds();
  return dong_host_get_next_sibling(viewId, nodeId);
}

export function hostGetStrProp(viewId: u32, nodeId: u64, kind: u32, key: string): string {
  hostFlushCmds();
  return dong_host_get_str_prop(viewId, nodeId, kind, key);
}

export function hostGetBoolProp(viewId: u32, nodeId: u64, kind: u32, key: string): bool {
  hostFlushCmds();
  return dong_host_get_bool_prop(viewId, nodeId, kind, key);
}

export function hostGetMetric(viewId: u32, nodeId: u64, metricId: u32): f64 {
  hostFlushCmds();
  return dong_host_get_metric(viewId, nodeId, metricId);
}

export function hostMeasureText(viewId: u32, text: string, fontSize: f32, maxWidth: f32): Vec2f {
  return dong_host_measure_text(viewId, text, fontSize, maxWidth);
}

export function hostSceneAdd(viewId: u32, kind: u32, parentId: u32, name: string): u32 {
  return dong_host_scene_add(viewId, kind, parentId, name);
}

export function hostSceneRemove(viewId: u32, sceneId: u32): void {
  dong_host_scene_remove(viewId, sceneId);
}

export function hostSceneClear(viewId: u32): void {
  dong_host_scene_clear(viewId);
}

export function hostSceneFind(viewId: u32, name: string): u32 {
  return dong_host_scene_find(viewId, name);
}

export function hostSceneSetF32(viewId: u32, sceneId: u32, propId: u32, value: f32): void {
  dong_host_scene_set_f32(viewId, sceneId, propId, value);
}

export function hostSceneSetColor(viewId: u32, sceneId: u32, propId: u32, rgba: u32): void {
  dong_host_scene_set_color(viewId, sceneId, propId, rgba);
}

export function hostSceneSetText(viewId: u32, sceneId: u32, propId: u32, text: string): void {
  dong_host_scene_set_text(viewId, sceneId, propId, text);
}

export function hostSceneSetBool(viewId: u32, sceneId: u32, propId: u32, value: bool): void {
  dong_host_scene_set_bool(viewId, sceneId, propId, value);
}

export function hostFetchStart(viewId: u32, reqId: u32, url: string): void {
  dong_host_fetch_start(viewId, reqId, url);
}

export function hostListen(
  viewId: u32,
  nodeId: u64,
  evType: string,
  listenerId: u32,
  phaseMask: u32,
): void {
  hostFlushCmds();
  dong_host_listen(viewId, nodeId, evType, listenerId, phaseMask);
}

export function hostUnlisten(viewId: u32, nodeId: u64, evType: string, listenerId: u32): void {
  dong_host_unlisten(viewId, nodeId, evType, listenerId);
}

export function hostTimerSet(viewId: u32, timerId: u32, delayMs: f64, repeat: bool): void {
  dong_host_timer_set(viewId, timerId, delayMs, repeat);
}

export function hostTimerClear(viewId: u32, timerId: u32): void {
  dong_host_timer_clear(viewId, timerId);
}

export function hostRafRequest(viewId: u32, rafId: u32): void {
  dong_host_raf_request(viewId, rafId);
}

export function hostRafCancel(viewId: u32, rafId: u32): void {
  dong_host_raf_cancel(viewId, rafId);
}

// ============================================================================
// Typed Style Parser -> DongDomMutation (Zero CSS string reparsing in C++)
// ============================================================================
function ensurePropIdMap(): void {
  if (gPropMapReady) {
    return;
  }
  gPropMapReady = true;
  gPropIdMap.set("display", DONG_PROP_DISPLAY);
  gPropIdMap.set("position", DONG_PROP_POSITION);
  gPropIdMap.set("width", DONG_PROP_WIDTH);
  gPropIdMap.set("height", DONG_PROP_HEIGHT);
  gPropIdMap.set("min-width", DONG_PROP_MIN_WIDTH);
  gPropIdMap.set("max-width", DONG_PROP_MAX_WIDTH);
  gPropIdMap.set("min-height", DONG_PROP_MIN_HEIGHT);
  gPropIdMap.set("max-height", DONG_PROP_MAX_HEIGHT);
  gPropIdMap.set("margin", DONG_PROP_MARGIN);
  gPropIdMap.set("margin-top", DONG_PROP_MARGIN_TOP);
  gPropIdMap.set("margin-right", DONG_PROP_MARGIN_RIGHT);
  gPropIdMap.set("margin-bottom", DONG_PROP_MARGIN_BOTTOM);
  gPropIdMap.set("margin-left", DONG_PROP_MARGIN_LEFT);
  gPropIdMap.set("padding", DONG_PROP_PADDING);
  gPropIdMap.set("padding-top", DONG_PROP_PADDING_TOP);
  gPropIdMap.set("padding-right", DONG_PROP_PADDING_RIGHT);
  gPropIdMap.set("padding-bottom", DONG_PROP_PADDING_BOTTOM);
  gPropIdMap.set("padding-left", DONG_PROP_PADDING_LEFT);
  gPropIdMap.set("top", DONG_PROP_TOP);
  gPropIdMap.set("right", DONG_PROP_RIGHT);
  gPropIdMap.set("bottom", DONG_PROP_BOTTOM);
  gPropIdMap.set("left", DONG_PROP_LEFT);
  gPropIdMap.set("inset", DONG_PROP_INSET);
  gPropIdMap.set("z-index", DONG_PROP_Z_INDEX);
  gPropIdMap.set("color", DONG_PROP_COLOR);
  gPropIdMap.set("background-color", DONG_PROP_BACKGROUND_COLOR);
  gPropIdMap.set("background-image", DONG_PROP_BACKGROUND_IMAGE);
  gPropIdMap.set("background", DONG_PROP_BACKGROUND);
  gPropIdMap.set("opacity", DONG_PROP_OPACITY);
  gPropIdMap.set("border", DONG_PROP_BORDER);
  gPropIdMap.set("border-width", DONG_PROP_BORDER_WIDTH);
  gPropIdMap.set("border-color", DONG_PROP_BORDER_COLOR);
  gPropIdMap.set("border-style", DONG_PROP_BORDER_STYLE);
  gPropIdMap.set("border-top-width", DONG_PROP_BORDER_TOP_WIDTH);
  gPropIdMap.set("border-right-width", DONG_PROP_BORDER_RIGHT_WIDTH);
  gPropIdMap.set("border-bottom-width", DONG_PROP_BORDER_BOTTOM_WIDTH);
  gPropIdMap.set("border-left-width", DONG_PROP_BORDER_LEFT_WIDTH);
  gPropIdMap.set("border-top-color", DONG_PROP_BORDER_TOP_COLOR);
  gPropIdMap.set("border-right-color", DONG_PROP_BORDER_RIGHT_COLOR);
  gPropIdMap.set("border-bottom-color", DONG_PROP_BORDER_BOTTOM_COLOR);
  gPropIdMap.set("border-left-color", DONG_PROP_BORDER_LEFT_COLOR);
  gPropIdMap.set("border-top-style", DONG_PROP_BORDER_TOP_STYLE);
  gPropIdMap.set("border-right-style", DONG_PROP_BORDER_RIGHT_STYLE);
  gPropIdMap.set("border-bottom-style", DONG_PROP_BORDER_BOTTOM_STYLE);
  gPropIdMap.set("border-left-style", DONG_PROP_BORDER_LEFT_STYLE);
  gPropIdMap.set("border-radius", DONG_PROP_BORDER_RADIUS);
  gPropIdMap.set("border-top-left-radius", DONG_PROP_BORDER_TOP_LEFT_RADIUS);
  gPropIdMap.set("border-top-right-radius", DONG_PROP_BORDER_TOP_RIGHT_RADIUS);
  gPropIdMap.set("border-bottom-left-radius", DONG_PROP_BORDER_BOTTOM_LEFT_RADIUS);
  gPropIdMap.set("border-bottom-right-radius", DONG_PROP_BORDER_BOTTOM_RIGHT_RADIUS);
  gPropIdMap.set("outline-width", DONG_PROP_OUTLINE_WIDTH);
  gPropIdMap.set("outline-color", DONG_PROP_OUTLINE_COLOR);
  gPropIdMap.set("outline-style", DONG_PROP_OUTLINE_STYLE);
  gPropIdMap.set("outline-offset", DONG_PROP_OUTLINE_OFFSET);
  gPropIdMap.set("overflow", DONG_PROP_OVERFLOW);
  gPropIdMap.set("overflow-x", DONG_PROP_OVERFLOW_X);
  gPropIdMap.set("overflow-y", DONG_PROP_OVERFLOW_Y);
  gPropIdMap.set("visibility", DONG_PROP_VISIBILITY);
  gPropIdMap.set("cursor", DONG_PROP_CURSOR);
  gPropIdMap.set("box-sizing", DONG_PROP_BOX_SIZING);
  gPropIdMap.set("aspect-ratio", DONG_PROP_ASPECT_RATIO);
  gPropIdMap.set("font-family", DONG_PROP_FONT_FAMILY);
  gPropIdMap.set("font-size", DONG_PROP_FONT_SIZE);
  gPropIdMap.set("font-weight", DONG_PROP_FONT_WEIGHT);
  gPropIdMap.set("font-style", DONG_PROP_FONT_STYLE);
  gPropIdMap.set("text-align", DONG_PROP_TEXT_ALIGN);
  gPropIdMap.set("text-decoration", DONG_PROP_TEXT_DECORATION);
  gPropIdMap.set("letter-spacing", DONG_PROP_LETTER_SPACING);
  gPropIdMap.set("word-spacing", DONG_PROP_WORD_SPACING);
  gPropIdMap.set("line-height", DONG_PROP_LINE_HEIGHT);
  gPropIdMap.set("text-transform", DONG_PROP_TEXT_TRANSFORM);
  gPropIdMap.set("text-overflow", DONG_PROP_TEXT_OVERFLOW);
  gPropIdMap.set("white-space", DONG_PROP_WHITE_SPACE);
  gPropIdMap.set("word-break", DONG_PROP_WORD_BREAK);
  gPropIdMap.set("overflow-wrap", DONG_PROP_OVERFLOW_WRAP);
  gPropIdMap.set("vertical-align", DONG_PROP_VERTICAL_ALIGN);
  gPropIdMap.set("direction", DONG_PROP_DIRECTION);
  gPropIdMap.set("text-indent", DONG_PROP_TEXT_INDENT);
  gPropIdMap.set("flex-direction", DONG_PROP_FLEX_DIRECTION);
  gPropIdMap.set("flex-wrap", DONG_PROP_FLEX_WRAP);
  gPropIdMap.set("justify-content", DONG_PROP_JUSTIFY_CONTENT);
  gPropIdMap.set("align-items", DONG_PROP_ALIGN_ITEMS);
  gPropIdMap.set("align-content", DONG_PROP_ALIGN_CONTENT);
  gPropIdMap.set("align-self", DONG_PROP_ALIGN_SELF);
  gPropIdMap.set("flex", DONG_PROP_FLEX);
  gPropIdMap.set("flex-grow", DONG_PROP_FLEX_GROW);
  gPropIdMap.set("flex-shrink", DONG_PROP_FLEX_SHRINK);
  gPropIdMap.set("flex-basis", DONG_PROP_FLEX_BASIS);
  gPropIdMap.set("order", DONG_PROP_ORDER);
  gPropIdMap.set("gap", DONG_PROP_GAP);
  gPropIdMap.set("row-gap", DONG_PROP_ROW_GAP);
  gPropIdMap.set("column-gap", DONG_PROP_COLUMN_GAP);
  gPropIdMap.set("transform", DONG_PROP_TRANSFORM);
  gPropIdMap.set("pointer-events", DONG_PROP_POINTER_EVENTS);
  gPropIdMap.set("user-select", DONG_PROP_USER_SELECT);
  gPropIdMap.set("float", DONG_PROP_FLOAT);
  gPropIdMap.set("clear", DONG_PROP_CLEAR);
}

function camelToKebab(name: string): string {
  const len: i32 = toI32(name.length);
  let hasUpper: bool = false;
  for (let i: i32 = 0; i < len; i = i + 1) {
    const ch: i32 = toI32(name.charCodeAt(i));
    if (ch >= 65 && ch <= 90) {
      hasUpper = true;
      break;
    }
  }
  if (!hasUpper) {
    return name;
  }
  let out: string = "";
  for (let i: i32 = 0; i < len; i = i + 1) {
    const ch: i32 = toI32(name.charCodeAt(i));
    if (ch >= 65 && ch <= 90) {
      out = out + "-" + name.substring(i, i + 1).toLowerCase();
    } else {
      out = out + name.substring(i, i + 1);
    }
  }
  return out;
}

function hexNib(ch: i32): i32 {
  if (ch >= 48 && ch <= 57) return ch - 48;
  if (ch >= 65 && ch <= 70) return 10 + (ch - 65);
  if (ch >= 97 && ch <= 102) return 10 + (ch - 97);
  return -1;
}

function tryParseHexColor(v: string): i64 {
  if (v.length === 0 || v.charCodeAt(0) !== 35) {
    return -1;
  }
  const n: i32 = toI32(v.length) - 1;
  if (n === 3 || n === 4) {
    const r: i32 = hexNib(toI32(v.charCodeAt(1)));
    const g: i32 = hexNib(toI32(v.charCodeAt(2)));
    const b: i32 = hexNib(toI32(v.charCodeAt(3)));
    const a: i32 = n === 4 ? hexNib(toI32(v.charCodeAt(4))) : 15;
    if (r < 0 || g < 0 || b < 0 || a < 0) return -1;
    const rgba: u32 =
      (toU32(r * 17) << 24) | (toU32(g * 17) << 16) | (toU32(b * 17) << 8) | toU32(a * 17);
    return toI64(rgba);
  }
  if (n === 6 || n === 8) {
    let rgba: u32 = 0;
    const digits: i32 = n === 8 ? 8 : 6;
    for (let i: i32 = 0; i < digits; i = i + 1) {
      const d: i32 = hexNib(toI32(v.charCodeAt(1 + i)));
      if (d < 0) return -1;
      rgba = (rgba << 4) | toU32(d);
    }
    if (n === 6) {
      rgba = (rgba << 8) | 0xFF;
    }
    return toI64(rgba);
  }
  return -1;
}

function tryParseSimpleNumber(s: string): bool {
  const n: i32 = toI32(s.length);
  if (n === 0) return false;
  let i: i32 = 0;
  if (s.charCodeAt(0) === 45 || s.charCodeAt(0) === 43) {
    i = 1;
    if (i >= n) return false;
  }
  let sawDigit: bool = false;
  let sawDot: bool = false;
  while (i < n) {
    const ch: i32 = toI32(s.charCodeAt(i));
    if (ch >= 48 && ch <= 57) {
      sawDigit = true;
    } else if (ch === 46 && !sawDot) {
      sawDot = true;
    } else {
      return false;
    }
    i = i + 1;
  }
  return sawDigit;
}

function parseSimpleFloat(s: string): f64 {
  const n: i32 = toI32(s.length);
  let i: i32 = 0;
  let neg: bool = false;
  if (i < n && s.charCodeAt(i) === 45) {
    neg = true;
    i = i + 1;
  } else if (i < n && s.charCodeAt(i) === 43) {
    i = i + 1;
  }
  let whole: f64 = 0.0;
  let frac: f64 = 0.0;
  let div: f64 = 1.0;
  let inFrac: bool = false;
  while (i < n) {
    const ch: i32 = toI32(s.charCodeAt(i));
    if (ch >= 48 && ch <= 57) {
      const d: f64 = toF64(ch - 48);
      if (inFrac) {
        div = div * 10.0;
        frac = frac + d / div;
      } else {
        whole = whole * 10.0 + d;
      }
    } else if (ch === 46) {
      inFrac = true;
    }
    i = i + 1;
  }
  const v: f64 = whole + frac;
  return neg ? -v : v;
}

function tryParseEnumValue(propId: u16, val: string): i32 {
  if (propId === DONG_PROP_DISPLAY) {
    if (val === "block") return 0;
    if (val === "inline") return 1;
    if (val === "inline-block") return 2;
    if (val === "flex") return 3;
    if (val === "inline-flex") return 4;
    if (val === "none") return 5;
    if (val === "flow-root") return 6;
    if (val === "contents") return 7;
    if (val === "grid") return 19;
    if (val === "inline-grid") return 20;
  } else if (propId === DONG_PROP_POSITION) {
    if (val === "static") return 0;
    if (val === "relative") return 1;
    if (val === "absolute") return 2;
    if (val === "fixed") return 3;
    if (val === "sticky") return 4;
  } else if (propId === DONG_PROP_BOX_SIZING) {
    if (val === "content-box") return 0;
    if (val === "border-box") return 1;
  } else if (propId === DONG_PROP_OVERFLOW || propId === DONG_PROP_OVERFLOW_X || propId === DONG_PROP_OVERFLOW_Y) {
    if (val === "visible") return 0;
    if (val === "hidden") return 1;
    if (val === "scroll") return 2;
    if (val === "auto") return 3;
    if (val === "clip") return 4;
  } else if (propId === DONG_PROP_VISIBILITY) {
    if (val === "visible") return 0;
    if (val === "hidden") return 1;
    if (val === "collapse") return 2;
  } else if (propId === DONG_PROP_POINTER_EVENTS) {
    if (val === "auto") return 0;
    if (val === "none") return 1;
  } else if (propId === DONG_PROP_USER_SELECT) {
    if (val === "auto") return 0;
    if (val === "none") return 1;
    if (val === "text") return 2;
    if (val === "all") return 3;
  } else if (propId === DONG_PROP_FLEX_DIRECTION) {
    if (val === "row") return 0;
    if (val === "row-reverse") return 1;
    if (val === "column") return 2;
    if (val === "column-reverse") return 3;
  } else if (propId === DONG_PROP_FLEX_WRAP) {
    if (val === "nowrap") return 0;
    if (val === "wrap") return 1;
    if (val === "wrap-reverse") return 2;
  } else if (propId === DONG_PROP_JUSTIFY_CONTENT) {
    if (val === "flex-start") return 0;
    if (val === "flex-end") return 1;
    if (val === "center") return 2;
    if (val === "space-between") return 3;
    if (val === "space-around") return 4;
    if (val === "space-evenly") return 5;
    if (val === "start") return 6;
    if (val === "end") return 7;
  } else if (propId === DONG_PROP_ALIGN_ITEMS) {
    if (val === "stretch") return 0;
    if (val === "normal") return 1;
    if (val === "flex-start") return 2;
    if (val === "flex-end") return 3;
    if (val === "center") return 4;
    if (val === "baseline") return 5;
    if (val === "start") return 6;
    if (val === "end") return 7;
  } else if (propId === DONG_PROP_ALIGN_CONTENT) {
    if (val === "stretch") return 0;
    if (val === "normal") return 1;
    if (val === "flex-start") return 2;
    if (val === "flex-end") return 3;
    if (val === "center") return 4;
    if (val === "space-between") return 5;
    if (val === "space-around") return 6;
    if (val === "start") return 7;
    if (val === "end") return 8;
  } else if (propId === DONG_PROP_ALIGN_SELF) {
    if (val === "auto") return 0;
    if (val === "stretch") return 1;
    if (val === "flex-start") return 2;
    if (val === "flex-end") return 3;
    if (val === "center") return 4;
    if (val === "baseline") return 5;
    if (val === "start") return 6;
    if (val === "end") return 7;
  } else if (propId === DONG_PROP_TEXT_ALIGN) {
    if (val === "left") return 0;
    if (val === "right") return 1;
    if (val === "center") return 2;
    if (val === "justify") return 3;
    if (val === "start") return 4;
    if (val === "end") return 5;
  } else if (propId === DONG_PROP_TEXT_TRANSFORM) {
    if (val === "none") return 0;
    if (val === "uppercase") return 1;
    if (val === "lowercase") return 2;
    if (val === "capitalize") return 3;
  } else if (propId === DONG_PROP_TEXT_OVERFLOW) {
    if (val === "clip") return 0;
    if (val === "ellipsis") return 1;
  } else if (propId === DONG_PROP_WHITE_SPACE) {
    if (val === "normal") return 0;
    if (val === "nowrap") return 1;
    if (val === "pre") return 2;
    if (val === "pre-wrap") return 3;
    if (val === "pre-line") return 4;
    if (val === "break-spaces") return 5;
  } else if (propId === DONG_PROP_DIRECTION) {
    if (val === "ltr") return 0;
    if (val === "rtl") return 1;
  } else if (propId === DONG_PROP_FONT_STYLE) {
    if (val === "normal") return 0;
    if (val === "italic") return 1;
    if (val === "oblique") return 2;
  } else if (propId === DONG_PROP_FONT_WEIGHT) {
    if (val === "normal" || val === "400") return 0;
    if (val === "bold" || val === "700") return 1;
    if (val === "bolder") return 2;
    if (val === "lighter") return 3;
    if (val === "100") return 4;
    if (val === "200") return 5;
    if (val === "300") return 6;
    if (val === "500") return 8;
    if (val === "600") return 9;
    if (val === "800") return 11;
    if (val === "900") return 12;
  }
  return -1;
}

// ============================================================================
// Typed DOM Mutation Encoders (32-byte DongDomMutation records)
// ============================================================================
export function cmdDomSetText(viewId: u32, nodeId: u64, text: string): void {
  pushMutationStr(viewId, DONG_MUT_SET_ELEMENT_TEXT, 0, 0, nodeId, 0, text);
}

export function cmdDomSetValue(viewId: u32, nodeId: u64, value: string): void {
  pushMutationStr(viewId, DONG_MUT_SET_VALUE, 0, 0, nodeId, 0, value);
}

export function cmdDomSetStylePx(viewId: u32, nodeId: u64, propId: u16, px: f32): void {
  pushMutation(viewId, DONG_MUT_STYLE_SET_PX, propId, 0, nodeId, 0, f32ToU32Bits(px), 0);
}

export function cmdDomSetStylePercent(viewId: u32, nodeId: u64, propId: u16, pct: f32): void {
  pushMutation(viewId, DONG_MUT_STYLE_SET_PERCENT, propId, 0, nodeId, 0, f32ToU32Bits(pct), 0);
}

export function cmdDomSetStyleF32(viewId: u32, nodeId: u64, propId: u16, val: f32): void {
  pushMutation(viewId, DONG_MUT_STYLE_SET_F32, propId, 0, nodeId, 0, f32ToU32Bits(val), 0);
}

export function cmdDomSetStyleI32(viewId: u32, nodeId: u64, propId: u16, val: i32): void {
  pushMutation(viewId, DONG_MUT_STYLE_SET_I32, propId, 0, nodeId, 0, wrapU32(val), 0);
}

export function cmdDomSetStyleColor(viewId: u32, nodeId: u64, propId: u16, rgba8: u32): void {
  pushMutation(viewId, DONG_MUT_STYLE_SET_COLOR_RGBA8, propId, 0, nodeId, 0, rgba8, 0);
}

export function cmdDomSetStyleEnum(viewId: u32, nodeId: u64, propId: u16, enumVal: u16): void {
  pushMutation(viewId, DONG_MUT_STYLE_SET_ENUM, propId, 0, nodeId, 0, toU32(enumVal), 0);
}

export function cmdDomSetStyleAuto(viewId: u32, nodeId: u64, propId: u16): void {
  pushMutation(viewId, DONG_MUT_STYLE_SET_AUTO, propId, 0, nodeId, 0, 0, 0);
}

export function cmdDomUnsetStyle(viewId: u32, nodeId: u64, propId: u16): void {
  pushMutation(viewId, DONG_MUT_STYLE_UNSET, propId, 0, nodeId, 0, 0, 0);
}

export function cmdDomSetStyle(viewId: u32, nodeId: u64, prop: string, value: string): void {
  ensurePropIdMap();
  const kebab: string = camelToKebab(prop.trim());
  const propIdOpt = gPropIdMap.get(kebab);
  if (propIdOpt === undefined) {
    return;
  }
  const propId: u16 = propIdOpt;
  const trimmed: string = value.trim();
  if (trimmed.length === 0) {
    cmdDomUnsetStyle(viewId, nodeId, propId);
    return;
  }
  const lower: string = trimmed.toLowerCase();
  const isColorProp: bool =
    propId === DONG_PROP_COLOR ||
    propId === DONG_PROP_BACKGROUND_COLOR ||
    propId === DONG_PROP_BORDER_COLOR ||
    propId === DONG_PROP_BORDER_TOP_COLOR ||
    propId === DONG_PROP_BORDER_RIGHT_COLOR ||
    propId === DONG_PROP_BORDER_BOTTOM_COLOR ||
    propId === DONG_PROP_BORDER_LEFT_COLOR ||
    propId === DONG_PROP_OUTLINE_COLOR;
  if (isColorProp) {
    if (lower === "transparent") {
      cmdDomSetStyleColor(viewId, nodeId, propId, 0);
      return;
    }
    const hex: i64 = tryParseHexColor(lower);
    if (hex >= 0) {
      cmdDomSetStyleColor(viewId, nodeId, propId, wrapU32(toU64(hex)));
      return;
    }
  }
  const enumVal: i32 = tryParseEnumValue(propId, lower);
  if (enumVal >= 0) {
    cmdDomSetStyleEnum(viewId, nodeId, propId, toU16(enumVal));
    return;
  }
  if (lower === "auto") {
    cmdDomSetStyleAuto(viewId, nodeId, propId);
    return;
  }
  const vLen: i32 = toI32(lower.length);
  if (vLen > 2 && lower.substring(vLen - 2, vLen) === "px") {
    const numPart: string = lower.substring(0, vLen - 2).trim();
    if (tryParseSimpleNumber(numPart)) {
      cmdDomSetStylePx(viewId, nodeId, propId, toF32(parseSimpleFloat(numPart)));
      return;
    }
  }
  if (vLen > 1 && lower.substring(vLen - 1, vLen) === "%") {
    const numPart: string = lower.substring(0, vLen - 1).trim();
    if (tryParseSimpleNumber(numPart)) {
      cmdDomSetStylePercent(viewId, nodeId, propId, toF32(parseSimpleFloat(numPart)));
      return;
    }
  }
  if (tryParseSimpleNumber(lower)) {
    const fval: f64 = parseSimpleFloat(lower);
    if (propId === DONG_PROP_Z_INDEX || propId === DONG_PROP_ORDER) {
      cmdDomSetStyleI32(viewId, nodeId, propId, toI32(fval));
      return;
    }
    if (
      propId === DONG_PROP_OPACITY ||
      propId === DONG_PROP_FLEX_GROW ||
      propId === DONG_PROP_FLEX_SHRINK ||
      propId === DONG_PROP_ASPECT_RATIO
    ) {
      cmdDomSetStyleF32(viewId, nodeId, propId, toF32(fval));
      return;
    }
  }
  // Complex CSS syntax escape hatch (gradients, transforms, shorthands, shadows) with u32 slice.
  pushMutationStr(viewId, DONG_MUT_STYLE_SET_RAW_VALUE, propId, 0, nodeId, 0, trimmed);
}

export function cmdDomSetAttr(viewId: u32, nodeId: u64, name: string, value: string): void {
  const atom: u32 = hostInternAtom(viewId, name);
  pushMutationStr(viewId, DONG_MUT_SET_ATTR, 0, atom, nodeId, 0, value);
}

export function cmdDomRemoveAttr(viewId: u32, nodeId: u64, name: string): void {
  const atom: u32 = hostInternAtom(viewId, name);
  pushMutation(viewId, DONG_MUT_REMOVE_ATTR, 0, atom, nodeId, 0, 0, 0);
}

export function cmdDomClassAdd(viewId: u32, nodeId: u64, cls: string): void {
  const atom: u32 = hostInternAtom(viewId, cls);
  if (atom !== 0) {
    pushMutation(viewId, DONG_MUT_STYLE_ADD_CLASS_ATOM, 0, atom, nodeId, 0, 0, 0);
  }
}

export function cmdDomClassRemove(viewId: u32, nodeId: u64, cls: string): void {
  const atom: u32 = hostInternAtom(viewId, cls);
  if (atom !== 0) {
    pushMutation(viewId, DONG_MUT_STYLE_REMOVE_CLASS_ATOM, 0, atom, nodeId, 0, 0, 0);
  }
}

export function cmdDomClassToggle(viewId: u32, nodeId: u64, cls: string): void {
  const atom: u32 = hostInternAtom(viewId, cls);
  if (atom !== 0) {
    pushMutation(viewId, DONG_MUT_STYLE_TOGGLE_CLASS_ATOM, 0, atom, nodeId, 0, 0, 0);
  }
}

export function cmdDomSetBool(viewId: u32, nodeId: u64, stateId: u32, val: bool): void {
  pushMutation(viewId, DONG_MUT_SET_BOOL_STATE, 0, stateId, nodeId, 0, val ? 1 : 0, 0);
}

export function cmdDomAppend(viewId: u32, parentId: u64, childId: u64): void {
  pushMutation(viewId, DONG_MUT_APPEND_CHILD, 0, 0, parentId, childId, 0, 0);
}

export function cmdDomInsertBefore(viewId: u32, parentId: u64, newId: u64, refId: u64): void {
  pushMutation(
    viewId,
    DONG_MUT_INSERT_BEFORE,
    0,
    0,
    parentId,
    newId,
    wrapU32(refId),
    wrapU32(refId >>> 32),
  );
}

export function cmdDomRemove(viewId: u32, nodeId: u64): void {
  pushMutation(viewId, DONG_MUT_REMOVE, 0, 0, nodeId, 0, 0, 0);
}

export function cmdDomClearChildren(viewId: u32, parentId: u64): void {
  pushMutation(viewId, DONG_MUT_CLEAR_CHILDREN, 0, 0, parentId, 0, 0, 0);
}

export function cmdDomScroll(viewId: u32, nodeId: u64, scrollTop: f32, scrollLeft: f32): void {
  pushMutation(
    viewId,
    DONG_MUT_SET_SCROLL,
    0,
    0,
    nodeId,
    0,
    f32ToU32Bits(scrollTop),
    f32ToU32Bits(scrollLeft),
  );
}

export function cmdDomSetInnerHTML(viewId: u32, nodeId: u64, html: string): void {
  pushMutationStr(viewId, DONG_MUT_SET_INNER_HTML, 0, 0, nodeId, 0, html);
}

export function cmdDomAction(viewId: u32, nodeId: u64, actionId: u32): void {
  pushMutation(viewId, DONG_MUT_DOM_ACTION, 0, actionId, nodeId, 0, 0, 0);
}
