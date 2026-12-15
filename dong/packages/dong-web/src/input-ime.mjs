// SPDX-License-Identifier: MIT
/**
 * Browser DOM input (mouse, wheel, pointer/touch, keyboard, IME composition)
 * bridge translating DOM events into Dong's platform-neutral input ABI.
 *
 * Scroll wheel convention: `delta_y > 0` = scroll down (content moves up).
 */

export const DONG_KEY = Object.freeze({
  UNKNOWN: 0,
  BACKSPACE: 8,
  TAB: 9,
  ENTER: 13,
  ESCAPE: 27,
  SPACE: 32,
  DELETE: 127,
  INSERT: 0x100,
  HOME: 0x101,
  END: 0x102,
  PAGE_UP: 0x103,
  PAGE_DOWN: 0x104,
  LEFT: 0x105,
  RIGHT: 0x106,
  UP: 0x107,
  DOWN: 0x108,
  KP_ENTER: 0x109,
  F1: 0x110,
  F2: 0x111,
  F3: 0x112,
  F4: 0x113,
  F5: 0x114,
  F6: 0x115,
  F7: 0x116,
  F8: 0x117,
  F9: 0x118,
  F10: 0x119,
  F11: 0x11a,
  F12: 0x11b,
  LEFT_CTRL: 0x120,
  LEFT_SHIFT: 0x121,
  LEFT_ALT: 0x122,
  LEFT_META: 0x123,
  RIGHT_CTRL: 0x124,
  RIGHT_SHIFT: 0x125,
  RIGHT_ALT: 0x126,
  RIGHT_META: 0x127,
});

const CODE_MAP = Object.freeze({
  Backspace: DONG_KEY.BACKSPACE,
  Tab: DONG_KEY.TAB,
  Enter: DONG_KEY.ENTER,
  NumpadEnter: DONG_KEY.KP_ENTER,
  Escape: DONG_KEY.ESCAPE,
  Space: DONG_KEY.SPACE,
  Delete: DONG_KEY.DELETE,
  Insert: DONG_KEY.INSERT,
  Home: DONG_KEY.HOME,
  End: DONG_KEY.END,
  PageUp: DONG_KEY.PAGE_UP,
  PageDown: DONG_KEY.PAGE_DOWN,
  ArrowLeft: DONG_KEY.LEFT,
  ArrowRight: DONG_KEY.RIGHT,
  ArrowUp: DONG_KEY.UP,
  ArrowDown: DONG_KEY.DOWN,
  F1: DONG_KEY.F1,
  F2: DONG_KEY.F2,
  F3: DONG_KEY.F3,
  F4: DONG_KEY.F4,
  F5: DONG_KEY.F5,
  F6: DONG_KEY.F6,
  F7: DONG_KEY.F7,
  F8: DONG_KEY.F8,
  F9: DONG_KEY.F9,
  F10: DONG_KEY.F10,
  F11: DONG_KEY.F11,
  F12: DONG_KEY.F12,
  ControlLeft: DONG_KEY.LEFT_CTRL,
  ShiftLeft: DONG_KEY.LEFT_SHIFT,
  AltLeft: DONG_KEY.LEFT_ALT,
  MetaLeft: DONG_KEY.LEFT_META,
  ControlRight: DONG_KEY.RIGHT_CTRL,
  ShiftRight: DONG_KEY.RIGHT_SHIFT,
  AltRight: DONG_KEY.RIGHT_ALT,
  MetaRight: DONG_KEY.RIGHT_META,
});

const KEY_NAME_MAP = Object.freeze({
  Backspace: DONG_KEY.BACKSPACE,
  Tab: DONG_KEY.TAB,
  Enter: DONG_KEY.ENTER,
  Escape: DONG_KEY.ESCAPE,
  " ": DONG_KEY.SPACE,
  Delete: DONG_KEY.DELETE,
  Insert: DONG_KEY.INSERT,
  Home: DONG_KEY.HOME,
  End: DONG_KEY.END,
  PageUp: DONG_KEY.PAGE_UP,
  PageDown: DONG_KEY.PAGE_DOWN,
  ArrowLeft: DONG_KEY.LEFT,
  ArrowRight: DONG_KEY.RIGHT,
  ArrowUp: DONG_KEY.UP,
  ArrowDown: DONG_KEY.DOWN,
  Control: DONG_KEY.LEFT_CTRL,
  Shift: DONG_KEY.LEFT_SHIFT,
  Alt: DONG_KEY.LEFT_ALT,
  Meta: DONG_KEY.LEFT_META,
});

/**
 * Maps a DOM `KeyboardEvent`-like object to `dong_key_code_t`.
 * @param {{ key?: string, code?: string }} evt
 * @returns {number}
 */
export function mapDomKeyToDong(evt) {
  if (evt.code && CODE_MAP[evt.code] !== undefined) {
    return CODE_MAP[evt.code];
  }
  const key = evt.key || "";
  if (KEY_NAME_MAP[key] !== undefined) {
    return KEY_NAME_MAP[key];
  }
  if (/^F([1-9]|1[0-2])$/.test(key)) {
    return DONG_KEY.F1 + (Number(key.slice(1)) - 1);
  }
  if (key.length === 1) {
    const ch = key.charCodeAt(0);
    if (ch >= 0x41 && ch <= 0x5a) return ch + 32; // A-Z -> lowercase a-z per dong.h
    if (ch >= 0x21 && ch <= 0x7e) return ch;
  }
  return DONG_KEY.UNKNOWN;
}

/**
 * Normalizes a DOM `WheelEvent` delta into Dong's scroll convention (`deltaY > 0` = scroll down).
 * @param {{ deltaX?: number, deltaY?: number, deltaMode?: number }} evt
 * @returns {{ deltaX: number, deltaY: number }}
 */
export function normalizeWheelDelta(evt) {
  const mode = evt.deltaMode | 0;
  const scale = mode === 1 ? 16 : mode === 2 ? 400 : 1;
  return {
    deltaX: (Number(evt.deltaX) || 0) * scale,
    deltaY: (Number(evt.deltaY) || 0) * scale,
  };
}

/**
 * Attaches DOM pointer/mouse/wheel/keyboard/IME listeners to `canvas` (and optional `imeInput`)
 * forwarding events to `target` (`createDongWebApp` handle).
 *
 * @param {object} options
 * @param {any} options.canvas
 * @param {any} [options.imeTarget]
 * @param {{
 *   sendMouseMove: (x: number, y: number) => void,
 *   sendMouseButton: (btn: number, pressed: boolean) => void,
 *   sendMouseWheel: (dx: number, dy: number) => void,
 *   sendKey: (keyCode: number, pressed: boolean) => void,
 *   sendText: (text: string) => void,
 *   sendTextEditing: (text: string, cursor: number, selLen: number) => void,
 *   getCursor?: (x: number, y: number) => string,
 * }} options.target
 */
export function attachInputIme(options) {
  const { canvas, target } = options;
  const imeTarget = options.imeTarget || canvas;
  let composing = false;
  let activeTouchId = null;

  function toLogicalCoords(clientX, clientY) {
    const rect = typeof canvas.getBoundingClientRect === "function"
      ? canvas.getBoundingClientRect()
      : { left: 0, top: 0 };
    return {
      x: Math.round(clientX - rect.left),
      y: Math.round(clientY - rect.top),
    };
  }

  function updateCursor(x, y) {
    if (typeof target.getCursor === "function" && canvas.style) {
      const cssCursor = target.getCursor(x, y);
      if (cssCursor && canvas.style.cursor !== cssCursor) {
        canvas.style.cursor = cssCursor;
      }
    }
  }

  const onMouseMove = (e) => {
    const { x, y } = toLogicalCoords(e.clientX, e.clientY);
    target.sendMouseMove(x, y);
    updateCursor(x, y);
  };

  const onMouseDown = (e) => {
    const { x, y } = toLogicalCoords(e.clientX, e.clientY);
    target.sendMouseMove(x, y);
    target.sendMouseButton(e.button | 0, true);
    if (typeof imeTarget.focus === "function") {
      try { imeTarget.focus(); } catch {}
    }
  };

  const onMouseUp = (e) => {
    const { x, y } = toLogicalCoords(e.clientX, e.clientY);
    target.sendMouseMove(x, y);
    target.sendMouseButton(e.button | 0, false);
  };

  const onWheel = (e) => {
    const { deltaX, deltaY } = normalizeWheelDelta(e);
    target.sendMouseWheel(deltaX, deltaY);
    if (typeof e.preventDefault === "function") e.preventDefault();
  };

  const onTouchStart = (e) => {
    const touch = e.changedTouches?.[0];
    if (!touch) return;
    activeTouchId = touch.identifier;
    const { x, y } = toLogicalCoords(touch.clientX, touch.clientY);
    target.sendMouseMove(x, y);
    target.sendMouseButton(0, true);
  };

  const onTouchMove = (e) => {
    const touches = e.changedTouches || [];
    for (let i = 0; i < touches.length; i += 1) {
      const t = touches[i];
      if (activeTouchId === null || t.identifier === activeTouchId) {
        const { x, y } = toLogicalCoords(t.clientX, t.clientY);
        target.sendMouseMove(x, y);
        break;
      }
    }
  };

  const onTouchEnd = (e) => {
    const touches = e.changedTouches || [];
    for (let i = 0; i < touches.length; i += 1) {
      const t = touches[i];
      if (activeTouchId === null || t.identifier === activeTouchId) {
        const { x, y } = toLogicalCoords(t.clientX, t.clientY);
        target.sendMouseMove(x, y);
        target.sendMouseButton(0, false);
        activeTouchId = null;
        break;
      }
    }
  };

  const onKeyDown = (e) => {
    if (composing || e.isComposing) return;
    const keyCode = mapDomKeyToDong(e);
    if (keyCode !== DONG_KEY.UNKNOWN) {
      target.sendKey(keyCode, true);
    }
    if (typeof e.key === "string" && e.key.length === 1 && !e.ctrlKey && !e.metaKey && !e.altKey) {
      target.sendText(e.key);
    }
  };

  const onKeyUp = (e) => {
    if (composing || e.isComposing) return;
    const keyCode = mapDomKeyToDong(e);
    if (keyCode !== DONG_KEY.UNKNOWN) {
      target.sendKey(keyCode, false);
    }
  };

  const onCompositionStart = (e) => {
    composing = true;
    const data = typeof e.data === "string" ? e.data : "";
    target.sendTextEditing(data, data.length, 0);
  };

  const onCompositionUpdate = (e) => {
    composing = true;
    const data = typeof e.data === "string" ? e.data : "";
    target.sendTextEditing(data, data.length, 0);
  };

  const onCompositionEnd = (e) => {
    composing = false;
    const data = typeof e.data === "string" ? e.data : "";
    target.sendTextEditing("", 0, 0);
    if (data.length > 0) {
      target.sendText(data);
    }
  };

  const bindings = [
    [canvas, "mousemove", onMouseMove, false],
    [canvas, "mousedown", onMouseDown, false],
    [canvas, "mouseup", onMouseUp, false],
    [canvas, "wheel", onWheel, { passive: false }],
    [canvas, "touchstart", onTouchStart, { passive: true }],
    [canvas, "touchmove", onTouchMove, { passive: true }],
    [canvas, "touchend", onTouchEnd, { passive: true }],
    [canvas, "touchcancel", onTouchEnd, { passive: true }],
    [imeTarget, "keydown", onKeyDown, false],
    [imeTarget, "keyup", onKeyUp, false],
    [imeTarget, "compositionstart", onCompositionStart, false],
    [imeTarget, "compositionupdate", onCompositionUpdate, false],
    [imeTarget, "compositionend", onCompositionEnd, false],
  ];

  for (const [el, evtName, fn, opts] of bindings) {
    if (el && typeof el.addEventListener === "function") {
      el.addEventListener(evtName, fn, opts);
    }
  }

  return {
    detach() {
      for (const [el, evtName, fn, opts] of bindings) {
        if (el && typeof el.removeEventListener === "function") {
          el.removeEventListener(evtName, fn, opts);
        }
      }
    },
  };
}
