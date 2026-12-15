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
 * Maps DOM `MouseEvent.button` (`0`=left, `1`=middle, `2`=right) to Dong's input ABI
 * (`1`=left/primary, `2`=right/contextmenu, `3`=middle).
 * @param {number} button
 * @returns {number}
 */
export function mapDomMouseButtonToDong(button) {
  const b = button | 0;
  return b === 0 ? 1 : b === 2 ? 2 : b === 1 ? 3 : b;
}

/**
 * Normalizes a DOM `WheelEvent` delta into Dong's scroll notch units (`deltaY > 0` = scroll down).
 * Dong's `InputController` multiplies by `kScrollSpeed = 20.0f` px/notch.
 * @param {{ deltaX?: number, deltaY?: number, deltaMode?: number }} evt
 * @returns {{ deltaX: number, deltaY: number }}
 */
export function normalizeWheelDelta(evt) {
  const mode = evt.deltaMode | 0;
  const scale = mode === 1 ? 0.8 : mode === 2 ? 20 : 0.05;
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
 * @param {() => number} [options.nowMs]
 * @param {number} [options.dpr]
 * @param {{
 *   width?: number,
 *   height?: number,
 *   dpr?: number,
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
  const nowMs = typeof options.nowMs === "function" ? options.nowMs : () => Date.now();
  const TOUCH_MOUSE_GUARD_MS = 500;
  let composing = false;
  let activeTouchId = null;
  let lastTouchMs = -Infinity;
  let keyDownSentText = "";
  let keyDownSentBackspace = false;

  function clearImeValue() {
    if (imeTarget && typeof imeTarget.value === "string" && imeTarget.value.length > 0) {
      try { imeTarget.value = ""; } catch {}
    }
  }

  function focusImeTarget() {
    if (imeTarget && typeof imeTarget.focus === "function") {
      try { imeTarget.focus(); } catch {}
    }
  }

  function isSyntheticMouseEvent() {
    return nowMs() - lastTouchMs < TOUCH_MOUSE_GUARD_MS;
  }

  function toLogicalCoords(clientX, clientY) {
    const rect = typeof canvas.getBoundingClientRect === "function"
      ? canvas.getBoundingClientRect()
      : { left: 0, top: 0, width: 0, height: 0 };
    const rectW = Number(rect.width) || 0;
    const rectH = Number(rect.height) || 0;
    const dprDiv = Number(target.dpr ?? options.dpr) || 1;
    const logicalW = Number(target.width) > 0
      ? Number(target.width)
      : (Number(canvas.width) > 0 && rectW > 0 ? Number(canvas.width) / dprDiv : 0);
    const logicalH = Number(target.height) > 0
      ? Number(target.height)
      : (Number(canvas.height) > 0 && rectH > 0 ? Number(canvas.height) / dprDiv : 0);
    const scaleX = logicalW > 0 && rectW > 0 ? logicalW / rectW : 1;
    const scaleY = logicalH > 0 && rectH > 0 ? logicalH / rectH : 1;
    return {
      x: Math.round((clientX - (Number(rect.left) || 0)) * scaleX),
      y: Math.round((clientY - (Number(rect.top) || 0)) * scaleY),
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
    if (isSyntheticMouseEvent()) return;
    const { x, y } = toLogicalCoords(e.clientX, e.clientY);
    target.sendMouseMove(x, y);
    updateCursor(x, y);
  };

  const onMouseDown = (e) => {
    if (isSyntheticMouseEvent()) return;
    const { x, y } = toLogicalCoords(e.clientX, e.clientY);
    target.sendMouseMove(x, y);
    target.sendMouseButton(mapDomMouseButtonToDong(e.button), true);
    focusImeTarget();
  };

  const onMouseUp = (e) => {
    if (isSyntheticMouseEvent()) return;
    const { x, y } = toLogicalCoords(e.clientX, e.clientY);
    target.sendMouseMove(x, y);
    target.sendMouseButton(mapDomMouseButtonToDong(e.button), false);
  };

  const onWheel = (e) => {
    const { deltaX, deltaY } = normalizeWheelDelta(e);
    target.sendMouseWheel(deltaX, deltaY);
    if (typeof e.preventDefault === "function") e.preventDefault();
  };

  const onTouchStart = (e) => {
    lastTouchMs = nowMs();
    const touch = e.changedTouches?.[0] || e.touches?.[0];
    if (!touch) return;
    activeTouchId = touch.identifier;
    const { x, y } = toLogicalCoords(touch.clientX, touch.clientY);
    target.sendMouseMove(x, y);
    target.sendMouseButton(1, true);
    focusImeTarget();
  };

  const onTouchMove = (e) => {
    lastTouchMs = nowMs();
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
    lastTouchMs = nowMs();
    const touches = e.changedTouches || [];
    for (let i = 0; i < touches.length; i += 1) {
      const t = touches[i];
      if (activeTouchId === null || t.identifier === activeTouchId) {
        const { x, y } = toLogicalCoords(t.clientX, t.clientY);
        target.sendMouseMove(x, y);
        target.sendMouseButton(1, false);
        activeTouchId = null;
        break;
      }
    }
  };

  const onKeyDown = (e) => {
    keyDownSentText = "";
    keyDownSentBackspace = false;
    if (composing || e.isComposing || e.keyCode === 229 || e.key === "Process") return;
    const keyCode = mapDomKeyToDong(e);
    if (keyCode === DONG_KEY.TAB && typeof e.preventDefault === "function") {
      e.preventDefault();
    }
    if (keyCode !== DONG_KEY.UNKNOWN) {
      target.sendKey(keyCode, true);
      if (keyCode === DONG_KEY.BACKSPACE) keyDownSentBackspace = true;
    }
    if (typeof e.key === "string" && e.key.length === 1 && !e.ctrlKey && !e.metaKey && !e.altKey) {
      keyDownSentText = e.key;
      target.sendText(e.key);
    }
  };

  const onKeyUp = (e) => {
    keyDownSentText = "";
    keyDownSentBackspace = false;
    if (composing || e.isComposing || e.keyCode === 229 || e.key === "Process") return;
    const keyCode = mapDomKeyToDong(e);
    if (keyCode !== DONG_KEY.UNKNOWN) {
      target.sendKey(keyCode, false);
    }
  };

  const onInput = (e) => {
    if (composing || e.isComposing || e.inputType === "insertCompositionText" || e.inputType === "insertFromComposition") {
      if (!composing && !e.isComposing) clearImeValue();
      return;
    }
    if (e.inputType === "deleteContentBackward") {
      if (!keyDownSentBackspace) {
        target.sendKey(DONG_KEY.BACKSPACE, true);
        target.sendKey(DONG_KEY.BACKSPACE, false);
      }
      keyDownSentBackspace = false;
      clearImeValue();
      return;
    }
    const text = typeof e.data === "string"
      ? e.data
      : (typeof imeTarget?.value === "string" ? imeTarget.value : "");
    if (text.length > 0 && text !== keyDownSentText) {
      target.sendText(text);
    }
    keyDownSentText = "";
    clearImeValue();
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
    clearImeValue();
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
    [imeTarget, "input", onInput, false],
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
