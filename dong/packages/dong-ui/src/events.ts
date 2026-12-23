// SPDX-License-Identifier: MIT
// Closure-based UI event, timer, requestAnimationFrame, frame tick, and fetch dispatchers.

import {
  DONG_EV_MASK_BUBBLE,
  DONG_EV_MASK_CAPTURE,
  DONG_EV_MASK_TARGET,
  DONG_EV_MOD_ALT,
  DONG_EV_MOD_CTRL,
  DONG_EV_MOD_META,
  DONG_EV_MOD_REPEAT,
  DONG_EV_MOD_SHIFT,
  DONG_EV_MOD_TRUSTED,
  hostClearCmds,
  hostFetchStart,
  hostFlushCmds,
  hostListen,
  hostRafCancel,
  hostRafRequest,
  hostTimerClear,
  hostTimerSet,
  hostUnlisten,
} from "./host";

export class UiEvent {
  targetId: u64;
  currentTargetId: u64;
  relatedId: u64;
  type: string;
  x: i32;
  y: i32;
  offsetX: i32;
  offsetY: i32;
  button: i32;
  deltaX: f32;
  deltaY: f32;
  keyCode: u32;
  key: string;
  code: string;
  modifiers: u32;
  inputType: string;
  data: string;
  defaultPrevented: bool;
  propagationStopped: bool;
  immediatePropagationStopped: bool;

  constructor() {
    this.targetId = 0;
    this.currentTargetId = 0;
    this.relatedId = 0;
    this.type = "";
    this.x = 0;
    this.y = 0;
    this.offsetX = 0;
    this.offsetY = 0;
    this.button = 0;
    this.deltaX = 0.0;
    this.deltaY = 0.0;
    this.keyCode = 0;
    this.key = "";
    this.code = "";
    this.modifiers = 0;
    this.inputType = "";
    this.data = "";
    this.defaultPrevented = false;
    this.propagationStopped = false;
    this.immediatePropagationStopped = false;
  }

  preventDefault(): void {
    this.defaultPrevented = true;
  }

  stopPropagation(): void {
    this.propagationStopped = true;
  }

  stopImmediatePropagation(): void {
    this.immediatePropagationStopped = true;
    this.propagationStopped = true;
  }

  shiftKey(): bool {
    return (this.modifiers & DONG_EV_MOD_SHIFT) !== 0;
  }

  ctrlKey(): bool {
    return (this.modifiers & DONG_EV_MOD_CTRL) !== 0;
  }

  altKey(): bool {
    return (this.modifiers & DONG_EV_MOD_ALT) !== 0;
  }

  metaKey(): bool {
    return (this.modifiers & DONG_EV_MOD_META) !== 0;
  }

  repeat(): bool {
    return (this.modifiers & DONG_EV_MOD_REPEAT) !== 0;
  }

  isTrusted(): bool {
    return (this.modifiers & DONG_EV_MOD_TRUSTED) !== 0;
  }

  controlMask(): i32 {
    let m: i32 = 0;
    if (this.defaultPrevented) m = m | 1;
    if (this.propagationStopped) m = m | 2;
    if (this.immediatePropagationStopped) m = m | 4;
    return m;
  }
}

export class FetchResponse {
  reqId: u32;
  status: i32;
  ok: bool;
  body: string;
  error: string;

  constructor(reqId: u32, status: i32, ok: bool, body: string, error: string) {
    this.reqId = reqId;
    this.status = status;
    this.ok = ok;
    this.body = body;
    this.error = error;
  }
}

export type UiEventHandler = (ev: UiEvent) => void;
export type TimerHandler = () => void;
export type RafHandler = (timestampMs: f64) => void;
export type FrameHandler = (viewId: u32, dtMs: f32) => void;
export type FetchHandler = (res: FetchResponse) => void;

const gListeners: Map<u32, UiEventHandler> = new Map<u32, UiEventHandler>();
let gNextListenerId: u32 = 1;

const gTimers: Map<u32, TimerHandler> = new Map<u32, TimerHandler>();
const gTimerRepeat: Map<u32, bool> = new Map<u32, bool>();
let gNextTimerId: u32 = 1;

const gRafs: Map<u32, RafHandler> = new Map<u32, RafHandler>();
let gNextRafId: u32 = 1;

const gFetches: Map<u32, FetchHandler> = new Map<u32, FetchHandler>();
let gNextFetchId: u32 = 1;

const gFrameHandlers: Map<u32, FrameHandler> = new Map<u32, FrameHandler>();
let gGlobalFrameHandler: FrameHandler | null = null;

// Reentrant event stack populated before each __dong_on_event dispatch
const MAX_EVENT_STACK_DEPTH: u32 = 64;
const gEventStack: UiEvent[] = [];

export function addEventListenerForNode(
  viewId: u32,
  nodeId: u64,
  eventType: string,
  handler: UiEventHandler,
  capture: bool = false,
): () => void {
  const id: u32 = gNextListenerId;
  gNextListenerId = gNextListenerId + 1;
  gListeners.set(id, handler);
  const phaseMask: u32 = capture
    ? DONG_EV_MASK_CAPTURE
    : (DONG_EV_MASK_TARGET | DONG_EV_MASK_BUBBLE);
  hostListen(viewId, nodeId, eventType, id, phaseMask);
  return (): void => {
    if (gListeners.has(id)) {
      gListeners.delete(id);
      hostUnlisten(viewId, nodeId, eventType, id);
    }
  };
}

export function scheduleTimer(
  viewId: u32,
  handler: TimerHandler,
  delayMs: f64,
  repeat: bool,
): u32 {
  const id: u32 = gNextTimerId;
  gNextTimerId = gNextTimerId + 1;
  gTimers.set(id, handler);
  gTimerRepeat.set(id, repeat);
  hostTimerSet(viewId, id, delayMs, repeat);
  return id;
}

export function cancelTimer(viewId: u32, timerId: u32): void {
  gTimers.delete(timerId);
  gTimerRepeat.delete(timerId);
  hostTimerClear(viewId, timerId);
}

export function scheduleRaf(viewId: u32, handler: RafHandler): u32 {
  const id: u32 = gNextRafId;
  gNextRafId = gNextRafId + 1;
  gRafs.set(id, handler);
  hostRafRequest(viewId, id);
  return id;
}

export function cancelRaf(viewId: u32, rafId: u32): void {
  gRafs.delete(rafId);
  hostRafCancel(viewId, rafId);
}

export function setFrameHandler(handler: FrameHandler | null): void {
  gGlobalFrameHandler = handler;
}

export function setViewFrameHandler(viewId: u32, handler: FrameHandler | null): void {
  if (viewId === 0) {
    gGlobalFrameHandler = handler;
    return;
  }
  if (handler === null) {
    gFrameHandlers.delete(viewId);
  } else {
    gFrameHandlers.set(viewId, handler);
  }
}

export function startFetchRequest(viewId: u32, url: string, handler: FetchHandler): u32 {
  const id: u32 = gNextFetchId;
  gNextFetchId = gNextFetchId + 1;
  gFetches.set(id, handler);
  hostFetchStart(viewId, id, url);
  return id;
}

// ============================================================================
// Exported Lifecycle Dispatch Entrypoints (identical in VM and AOT)
// ============================================================================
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
): i32 {
  const ev = new UiEvent();
  ev.targetId = targetId;
  ev.currentTargetId = currentTargetId;
  ev.relatedId = relatedId;
  ev.type = evType;
  ev.x = x;
  ev.y = y;
  ev.offsetX = offsetX;
  ev.offsetY = offsetY;
  ev.button = button;
  ev.deltaX = deltaX;
  ev.deltaY = deltaY;
  ev.keyCode = keyCode;
  ev.key = key;
  ev.code = code;
  ev.modifiers = modifiers;
  ev.inputType = inputType;
  ev.data = data;
  if (toU32(gEventStack.length) >= MAX_EVENT_STACK_DEPTH) {
    gEventStack.shift();
  }
  gEventStack.push(ev);
  return 0;
}

export function __dong_on_event(_viewId: i32, listenerId: i32): i32 {
  const hasPushed: bool = gEventStack.length > 0;
  const ev: UiEvent = hasPushed ? gEventStack[toU32(gEventStack.length) - 1] : new UiEvent();
  try {
    if (listenerId <= 0) {
      return 0;
    }
    const lid: u32 = toU32(listenerId);
    const handler = gListeners.get(lid);
    if (handler === undefined) {
      return 0;
    }
    handler(ev);
    hostFlushCmds();
    return ev.controlMask();
  } catch (err: unknown) {
    hostClearCmds();
    throw err;
  } finally {
    if (hasPushed && gEventStack.length > 0) {
      gEventStack.pop();
    }
  }
}

export function __dong_on_timer(_viewId: i32, timerId: i32): i32 {
  if (timerId <= 0) {
    return 0;
  }
  const tid: u32 = toU32(timerId);
  const handler = gTimers.get(tid);
  if (handler === undefined) {
    return 0;
  }
  const isRepeat = gTimerRepeat.get(tid);
  if (isRepeat !== true) {
    gTimers.delete(tid);
    gTimerRepeat.delete(tid);
  }
  try {
    handler();
    hostFlushCmds();
  } catch (err: unknown) {
    hostClearCmds();
    throw err;
  }
  return 1;
}

export function __dong_on_raf(rafId: i32, timestampMs: f64): i32 {
  if (rafId <= 0) {
    return 0;
  }
  const rid: u32 = toU32(rafId);
  const handler = gRafs.get(rid);
  if (handler === undefined) {
    return 0;
  }
  gRafs.delete(rid);
  try {
    handler(timestampMs);
    hostFlushCmds();
  } catch (err: unknown) {
    hostClearCmds();
    throw err;
  }
  return 1;
}

export function __dong_on_frame(viewId: i32, dtMs: f32): i32 {
  const vid: u32 = viewId > 0 ? toU32(viewId) : 1;
  const viewHandler = gFrameHandlers.get(vid);
  const globalHandler = gGlobalFrameHandler;
  if (viewHandler === undefined && globalHandler === null) {
    return 0;
  }
  try {
    if (viewHandler !== undefined) {
      viewHandler(vid, dtMs);
    }
    if (globalHandler !== null) {
      globalHandler(vid, dtMs);
    }
    hostFlushCmds();
  } catch (err: unknown) {
    hostClearCmds();
    throw err;
  }
  return 1;
}

export function __dong_on_fetch(
  reqId: u32,
  status: i32,
  ok: bool,
  body: string,
  err: string,
): i32 {
  const handler = gFetches.get(reqId);
  if (handler === undefined) {
    return 0;
  }
  gFetches.delete(reqId);
  try {
    handler(new FetchResponse(reqId, status, ok, body, err));
    hostFlushCmds();
  } catch (exc: unknown) {
    hostClearCmds();
    throw exc;
  }
  return 1;
}
