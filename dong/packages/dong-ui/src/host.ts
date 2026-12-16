// SPDX-License-Identifier: MIT
// Unified @dong/ui Host Bridge (tsfg v1.0.0-rc.8).
// Single-transport direct `declare function dong_host_*` FFI (source of truth for `tsfgc bindgen`)
// + binary batch command encoder matching tsfg_cmd_protocol.h identically across VM (.tbc) and AOT (hot-dll).

// ============================================================================
// Binary Batch Command Opcodes (u8) — matches tsfg_cmd_protocol.h
// ============================================================================
export const CMD_DOM_SET_TEXT: u8 = 0x01;
export const CMD_DOM_SET_VALUE: u8 = 0x02;
export const CMD_DOM_SET_STYLE: u8 = 0x03;
export const CMD_DOM_SET_ATTR: u8 = 0x04;
export const CMD_DOM_REMOVE_ATTR: u8 = 0x05;
export const CMD_DOM_CLASS_OP: u8 = 0x06;
export const CMD_DOM_SET_BOOL: u8 = 0x07;
export const CMD_DOM_APPEND: u8 = 0x08;
export const CMD_DOM_INSERT_BEFORE: u8 = 0x09;
export const CMD_DOM_REMOVE: u8 = 0x0A;
export const CMD_DOM_SCROLL: u8 = 0x0B;
export const CMD_DOM_SET_INNER_HTML: u8 = 0x0C;
export const CMD_DOM_ACTION: u8 = 0x0D;

export const CMD_SCENE_SET_TRANSFORM: u8 = 0x10;
export const CMD_SCENE_SET_COLOR: u8 = 0x11;
export const CMD_SCENE_REMOVE: u8 = 0x12;
export const CMD_SCENE_CLEAR: u8 = 0x13;
export const CMD_SCENE_SET_VISIBLE: u8 = 0x14;

export const CMD_OVERLAY_CLEAR: u8 = 0x20;
export const CMD_OVERLAY_RECT: u8 = 0x21;
export const CMD_OVERLAY_CIRCLE: u8 = 0x22;
export const CMD_OVERLAY_TEXT: u8 = 0x23;

export const CMD_HOST_RAF_CANCEL: u8 = 0x35;
export const CMD_HOST_VIEW_SELECT: u8 = 0x36;

// Command Sub-Op Enums
export const DONG_CLASS_OP_ADD: u8 = 0;
export const DONG_CLASS_OP_REMOVE: u8 = 1;
export const DONG_CLASS_OP_TOGGLE: u8 = 2;

export const DONG_BOOL_SET_CHECKED: u8 = 0;
export const DONG_BOOL_SET_DISABLED: u8 = 1;

export const DONG_DOM_ACTION_FOCUS: u8 = 0;
export const DONG_DOM_ACTION_BLUR: u8 = 1;
export const DONG_DOM_ACTION_CLICK: u8 = 2;
export const DONG_DOM_ACTION_DIALOG_SHOW: u8 = 3;
export const DONG_DOM_ACTION_DIALOG_SHOW_MODAL: u8 = 4;
export const DONG_DOM_ACTION_DIALOG_CLOSE: u8 = 5;

export const DONG_SCENE_KIND_BOX: u32 = 0;
export const DONG_SCENE_KIND_TEXT: u32 = 1;
export const DONG_SCENE_KIND_IMAGE: u32 = 2;

// Synchronous Getter Property / Metric Enums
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

// UI Event Modifier Bitflags
export const DONG_EV_MOD_SHIFT: u32 = 1;
export const DONG_EV_MOD_CTRL: u32 = 2;
export const DONG_EV_MOD_ALT: u32 = 4;
export const DONG_EV_MOD_META: u32 = 8;
export const DONG_EV_MOD_REPEAT: u32 = 16;
export const DONG_EV_MOD_TRUSTED: u32 = 32;

// ============================================================================
// Direct Host FFI Imports (registered via tsfg_rt_register_host_fn in C++)
// Identical direct dispatch in both VM (.tbc) and AOT (hot-dll / hot-so).
// ============================================================================
declare function dong_host_get_view(name: string): u32;
declare function dong_host_get_by_id(viewId: u32, id: string): u64;
declare function dong_host_query_selector(viewId: u32, rootId: u64, sel: string): u64;
declare function dong_host_query_selector_all(viewId: u32, rootId: u64, sel: string, outIds: u64[]): u32;
declare function dong_host_create_element(viewId: u32, tag: string): u64;
declare function dong_host_create_text(viewId: u32, text: string): u64;
declare function dong_host_clone_node(viewId: u32, nodeId: u64, deep: bool): u64;

declare function dong_host_get_str_prop(viewId: u32, nodeId: u64, propKind: u32, key: string): string;
declare function dong_host_get_bool_prop(viewId: u32, nodeId: u64, propKind: u32, key: string): bool;
declare function dong_host_get_metric(viewId: u32, nodeId: u64, metricId: u32): f64;
declare function dong_host_measure_text(viewId: u32, text: string, fontSize: f32, maxWidth: f32): Vec2f;
declare function dong_host_scene_add(viewId: u32, kind: u32, parentId: u32, name: string): u32;
declare function dong_host_fetch_start(viewId: u32, reqId: u32, url: string): void;

declare function dong_host_listen(viewId: u32, nodeId: u64, eventType: string, listenerId: u32): void;
declare function dong_host_unlisten(viewId: u32, nodeId: u64, eventType: string, listenerId: u32): void;
declare function dong_host_timer_set(viewId: u32, timerId: u32, delayMs: f64, repeat: bool): void;
declare function dong_host_timer_clear(viewId: u32, timerId: u32): void;
declare function dong_host_raf_request(viewId: u32, rafId: u32): void;

declare function dong_host_flush_cmds(viewId: u32, buf: u8[], byteLen: u32): u32;
declare function dong_host_flush_scratch(viewId: u32, buf: ReadScratchSpan<u8>, byteLen: u32): u32;
declare function dong_host_emit_event(viewId: u32, eventName: string, payload: string): void;

// ============================================================================
// Pre-Allocated Binary Command Buffer (Channel 2 Batch Writes)
// ============================================================================
let gDefaultViewId: u32 = 1;
let gCmdActiveViewId: u32 = 0;

const INITIAL_CMD_CAP: u32 = 1024;
const MAX_CMD_BUF_CAP: u32 = 0x10000000;
let gCmdBuf: u8[] = [];
let gCmdLen: u32 = 0;
let gCmdInitialized: bool = false;

function growCmdBufTo(target: u32): void {
  if (toU32(gCmdBuf.length) >= target) {
    return;
  }
  if (gCmdBuf.length === 0) {
    gCmdBuf = [0, 0, 0, 0, 0, 0, 0, 0];
  }
  while (toU32(gCmdBuf.length) < target) {
    const cur: u32 = toU32(gCmdBuf.length);
    if (cur <= (target >>> 1)) {
      gCmdBuf = gCmdBuf.concat(gCmdBuf);
    } else {
      const need: u32 = target - cur;
      if (need >= cur) {
        gCmdBuf = gCmdBuf.concat(gCmdBuf);
      } else {
        const pad: u8[] = gCmdBuf.slice(0, toI32(need));
        for (let i: u32 = 0; i < need; i = i + 1) {
          pad[i] = 0;
        }
        gCmdBuf = gCmdBuf.concat(pad);
      }
    }
  }
}

export function hostEnsureCmdBuffer(minCapacity: u32): void {
  if (minCapacity > MAX_CMD_BUF_CAP) {
    throw new Error("Command buffer capacity exceeded");
  }
  if (!gCmdInitialized) {
    const target: u32 = minCapacity > INITIAL_CMD_CAP ? minCapacity : INITIAL_CMD_CAP;
    growCmdBufTo(target);
    gCmdInitialized = true;
    return;
  }
  if (toU32(gCmdBuf.length) < minCapacity) {
    let nextCap: u32 = toU32(gCmdBuf.length);
    if (nextCap < INITIAL_CMD_CAP) {
      nextCap = INITIAL_CMD_CAP;
    }
    while (nextCap < minCapacity) {
      if (nextCap > (MAX_CMD_BUF_CAP >>> 1)) {
        nextCap = minCapacity;
        break;
      }
      nextCap = nextCap * 2;
    }
    growCmdBufTo(nextCap);
  }
}

function ensureCmdSpace(extra: u32): void {
  if (extra > MAX_CMD_BUF_CAP || gCmdLen > MAX_CMD_BUF_CAP - extra) {
    throw new Error("Command buffer size overflow");
  }
  const needed: u32 = gCmdLen + extra;
  if (!gCmdInitialized || needed > toU32(gCmdBuf.length)) {
    hostEnsureCmdBuffer(needed);
  }
}

function writeU8Raw(v: u8): void {
  ensureCmdSpace(1);
  gCmdBuf[gCmdLen] = v;
  gCmdLen = gCmdLen + 1;
}

function writeU16LERaw(v: u16): void {
  ensureCmdSpace(2);
  const u: u32 = toU32(v);
  gCmdBuf[gCmdLen] = wrapU8(u & 0xFF);
  gCmdBuf[gCmdLen + 1] = wrapU8((u >>> 8) & 0xFF);
  gCmdLen = gCmdLen + 2;
}

function writeU32LERaw(v: u32): void {
  ensureCmdSpace(4);
  gCmdBuf[gCmdLen] = wrapU8(v & 0xFF);
  gCmdBuf[gCmdLen + 1] = wrapU8((v >>> 8) & 0xFF);
  gCmdBuf[gCmdLen + 2] = wrapU8((v >>> 16) & 0xFF);
  gCmdBuf[gCmdLen + 3] = wrapU8((v >>> 24) & 0xFF);
  gCmdLen = gCmdLen + 4;
}

function writeU64LERaw(v: u64): void {
  ensureCmdSpace(8);
  const lo: u32 = wrapU32(v);
  const hi: u32 = wrapU32(v >>> 32);
  gCmdBuf[gCmdLen] = wrapU8(lo & 0xFF);
  gCmdBuf[gCmdLen + 1] = wrapU8((lo >>> 8) & 0xFF);
  gCmdBuf[gCmdLen + 2] = wrapU8((lo >>> 16) & 0xFF);
  gCmdBuf[gCmdLen + 3] = wrapU8((lo >>> 24) & 0xFF);
  gCmdBuf[gCmdLen + 4] = wrapU8(hi & 0xFF);
  gCmdBuf[gCmdLen + 5] = wrapU8((hi >>> 8) & 0xFF);
  gCmdBuf[gCmdLen + 6] = wrapU8((hi >>> 16) & 0xFF);
  gCmdBuf[gCmdLen + 7] = wrapU8((hi >>> 24) & 0xFF);
  gCmdLen = gCmdLen + 8;
}

function writeF32LERaw(v: f32): void {
  writeU32LERaw(f32ToU32Bits(v));
}

function strUtf8ByteLen(s: string): u32 {
  const sv: StringView = stringView(s);
  return sv.byteLength;
}

function writeUtf8BytesRaw(s: string, len: u32): void {
  ensureCmdSpace(len);
  const sv: StringView = stringView(s);
  const base: u32 = gCmdLen;
  const n: u32 = sv.byteLength < len ? sv.byteLength : len;
  for (let i: u32 = 0; i < n; i = i + 1) {
    gCmdBuf[base + i] = sv.byteAt(i);
  }
  gCmdLen = base + n;
}

export function hostSelectView(viewId: u32): void {
  if (viewId !== 0 && viewId !== gCmdActiveViewId) {
    writeU8Raw(CMD_HOST_VIEW_SELECT);
    writeU32LERaw(viewId);
    gCmdActiveViewId = viewId;
  }
}

@no_alloc
@no_gc
@no_host_io
export function hostClearCmds(): void {
  gCmdLen = 0;
  gCmdActiveViewId = 0;
}

export function hostFlushCmds(): u32 {
  if (gCmdLen === 0) {
    return 0;
  }
  // Reset cursor BEFORE calling native flush so synchronous reentrant callbacks
  // (e.g. CMD_DOM_ACTION_CLICK) never re-flush the outer buffer.
  const len: u32 = gCmdLen;
  gCmdLen = 0;
  gCmdActiveViewId = 0;
  return dong_host_flush_cmds(gDefaultViewId, gCmdBuf, len);
}

/**
 * Zero-copy, zero-GC command flush directly from a ValueArena ScratchSpan<u8>.
 * Avoids copying into `u8[]` and performs 0 GenGc allocations in both VM and AOT.
 */
@no_alloc
@no_gc
export function hostFlushScratch(viewId: u32, buf: ReadScratchSpan<u8>, byteLen: u32): u32 {
  if (byteLen === 0) {
    return 0;
  }
  const vid: u32 = viewId !== 0 ? viewId : gDefaultViewId;
  return dong_host_flush_scratch(vid, buf, byteLen);
}

export function hostDefaultViewId(): u32 {
  return gDefaultViewId;
}

export function hostCmdByteLen(): u32 {
  return gCmdLen;
}

/**
 * Emit a custom event directly to the host embedding engine (e.g. Godot `tsfg_event` signal
 * or native C callback registered via `dong_engine_set_host_event_callback`).
 */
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
  hostEnsureCmdBuffer(INITIAL_CMD_CAP);
  return 0;
}

export function __dong_flush_cmds(): i32 {
  return toI32(hostFlushCmds());
}

@no_alloc
@no_gc
@no_host_io
export function __dong_clear_cmds(): i32 {
  gCmdLen = 0;
  gCmdActiveViewId = 0;
  return 0;
}

// ============================================================================
// Channel 1: Direct Synchronous Queries & Resource Creation (VM & AOT unified)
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

export function hostFetchStart(viewId: u32, reqId: u32, url: string): void {
  dong_host_fetch_start(viewId, reqId, url);
}

export function hostListen(viewId: u32, nodeId: u64, evType: string, listenerId: u32): void {
  hostFlushCmds();
  dong_host_listen(viewId, nodeId, evType, listenerId);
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
  hostSelectView(viewId);
  writeU8Raw(CMD_HOST_RAF_CANCEL);
  writeU32LERaw(rafId);
}

// ============================================================================
// Channel 2: Binary Batch Command Encoders (DOM, Scene, DirectDraw)
// ============================================================================
export function cmdDomSetText(viewId: u32, nodeId: u64, text: string): void {
  hostSelectView(viewId);
  const len: u32 = strUtf8ByteLen(text);
  writeU8Raw(CMD_DOM_SET_TEXT);
  writeU64LERaw(nodeId);
  writeU32LERaw(len);
  writeUtf8BytesRaw(text, len);
}

export function cmdDomSetValue(viewId: u32, nodeId: u64, value: string): void {
  hostSelectView(viewId);
  const len: u32 = strUtf8ByteLen(value);
  writeU8Raw(CMD_DOM_SET_VALUE);
  writeU64LERaw(nodeId);
  writeU32LERaw(len);
  writeUtf8BytesRaw(value, len);
}

export function cmdDomSetStyle(viewId: u32, nodeId: u64, prop: string, value: string): void {
  hostSelectView(viewId);
  const pLen: u16 = toU16(strUtf8ByteLen(prop));
  const vLen: u16 = toU16(strUtf8ByteLen(value));
  writeU8Raw(CMD_DOM_SET_STYLE);
  writeU64LERaw(nodeId);
  writeU16LERaw(pLen);
  writeU16LERaw(vLen);
  writeUtf8BytesRaw(prop, toU32(pLen));
  writeUtf8BytesRaw(value, toU32(vLen));
}

export function cmdDomSetAttr(viewId: u32, nodeId: u64, name: string, value: string): void {
  hostSelectView(viewId);
  const nLen: u16 = toU16(strUtf8ByteLen(name));
  const vLen: u16 = toU16(strUtf8ByteLen(value));
  writeU8Raw(CMD_DOM_SET_ATTR);
  writeU64LERaw(nodeId);
  writeU16LERaw(nLen);
  writeU16LERaw(vLen);
  writeUtf8BytesRaw(name, toU32(nLen));
  writeUtf8BytesRaw(value, toU32(vLen));
}

export function cmdDomRemoveAttr(viewId: u32, nodeId: u64, name: string): void {
  hostSelectView(viewId);
  const nLen: u16 = toU16(strUtf8ByteLen(name));
  writeU8Raw(CMD_DOM_REMOVE_ATTR);
  writeU64LERaw(nodeId);
  writeU16LERaw(nLen);
  writeUtf8BytesRaw(name, toU32(nLen));
}

export function cmdDomClassOp(viewId: u32, nodeId: u64, op: u8, cls: string): void {
  hostSelectView(viewId);
  const cLen: u16 = toU16(strUtf8ByteLen(cls));
  writeU8Raw(CMD_DOM_CLASS_OP);
  writeU64LERaw(nodeId);
  writeU8Raw(op);
  writeU16LERaw(cLen);
  writeUtf8BytesRaw(cls, toU32(cLen));
}

export function cmdDomSetBool(viewId: u32, nodeId: u64, prop: u8, val: bool): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_DOM_SET_BOOL);
  writeU64LERaw(nodeId);
  writeU8Raw(prop);
  writeU8Raw(val ? 1 : 0);
}

export function cmdDomAppend(viewId: u32, parentId: u64, childId: u64): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_DOM_APPEND);
  writeU64LERaw(parentId);
  writeU64LERaw(childId);
}

export function cmdDomInsertBefore(viewId: u32, parentId: u64, newId: u64, refId: u64): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_DOM_INSERT_BEFORE);
  writeU64LERaw(parentId);
  writeU64LERaw(newId);
  writeU64LERaw(refId);
}

export function cmdDomRemove(viewId: u32, nodeId: u64): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_DOM_REMOVE);
  writeU64LERaw(nodeId);
}

export function cmdDomScroll(viewId: u32, nodeId: u64, scrollTop: f32, scrollLeft: f32): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_DOM_SCROLL);
  writeU64LERaw(nodeId);
  writeF32LERaw(scrollTop);
  writeF32LERaw(scrollLeft);
}

export function cmdDomSetInnerHTML(viewId: u32, nodeId: u64, html: string): void {
  hostSelectView(viewId);
  const len: u32 = strUtf8ByteLen(html);
  writeU8Raw(CMD_DOM_SET_INNER_HTML);
  writeU64LERaw(nodeId);
  writeU32LERaw(len);
  writeUtf8BytesRaw(html, len);
}

export function cmdDomAction(viewId: u32, nodeId: u64, action: u8): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_DOM_ACTION);
  writeU64LERaw(nodeId);
  writeU8Raw(action);
}

export function cmdSceneSetTransform(
  viewId: u32,
  sceneId: u32,
  x: f32,
  y: f32,
  w: f32,
  h: f32,
  rot: f32,
  opacity: f32,
): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_SCENE_SET_TRANSFORM);
  writeU32LERaw(sceneId);
  writeF32LERaw(x);
  writeF32LERaw(y);
  writeF32LERaw(w);
  writeF32LERaw(h);
  writeF32LERaw(rot);
  writeF32LERaw(opacity);
}

export function cmdSceneSetColor(viewId: u32, sceneId: u32, rgba: u32): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_SCENE_SET_COLOR);
  writeU32LERaw(sceneId);
  writeU32LERaw(rgba);
}

export function cmdSceneRemove(viewId: u32, sceneId: u32): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_SCENE_REMOVE);
  writeU32LERaw(sceneId);
}

export function cmdSceneClear(viewId: u32): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_SCENE_CLEAR);
}

export function cmdSceneSetVisible(viewId: u32, sceneId: u32, visible: bool): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_SCENE_SET_VISIBLE);
  writeU32LERaw(sceneId);
  writeU8Raw(visible ? 1 : 0);
}

export function cmdOverlayClear(viewId: u32): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_OVERLAY_CLEAR);
}

export function cmdOverlayRect(
  viewId: u32,
  x: f32,
  y: f32,
  w: f32,
  h: f32,
  radius: f32,
  rgba: u32,
): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_OVERLAY_RECT);
  writeF32LERaw(x);
  writeF32LERaw(y);
  writeF32LERaw(w);
  writeF32LERaw(h);
  writeF32LERaw(radius);
  writeU32LERaw(rgba);
}

export function cmdOverlayCircle(viewId: u32, cx: f32, cy: f32, r: f32, rgba: u32): void {
  hostSelectView(viewId);
  writeU8Raw(CMD_OVERLAY_CIRCLE);
  writeF32LERaw(cx);
  writeF32LERaw(cy);
  writeF32LERaw(r);
  writeU32LERaw(rgba);
}

export function cmdOverlayText(
  viewId: u32,
  x: f32,
  y: f32,
  size: f32,
  rgba: u32,
  text: string,
): void {
  hostSelectView(viewId);
  const len: u16 = toU16(strUtf8ByteLen(text));
  writeU8Raw(CMD_OVERLAY_TEXT);
  writeF32LERaw(x);
  writeF32LERaw(y);
  writeF32LERaw(size);
  writeU32LERaw(rgba);
  writeU16LERaw(len);
  writeUtf8BytesRaw(text, toU32(len));
}
