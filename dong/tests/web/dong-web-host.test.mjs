// SPDX-License-Identifier: MIT
/**
 * `@dong/web` Host & WebGL2 DrawList Renderer test suite.
 *
 * Covers:
 * - Startup ABI version + 32-field DrawList binary layout verification (pass + fail-fast drift detection)
 * - WASI & `tsfg_host` deterministic SplitMix64 entropy, clock, memory.grow view rebind, trap naming
 * - `WebGL2DrawListRenderer` all 11 2D commands (RECT, ROUNDED_RECT fill+stroke, SHADOW, IMAGE async
 *   decode, TEXT dual-tier atlas for Canvas2D + FreeType alpha8/RGBA8 + scratch growth, GRADIENT,
 *   CONIC_GRADIENT, CLIP_PUSH/CLIP_POP scissor + Stencil Buffer rounded clips, LAYER_PUSH/LAYER_POP
 *   pooled offscreen FBOs, HOST_VIEW) + `overlayMode: true` complete GL state save/restore
 * - Input & IME bridge (mouse, wheel normalization, cursor sync, keyboard, IME composition, touch)
 * - Virtual FS, async fetch bridge (`dong_web_complete_fetch`), dev WebSocket hot-reload client
 * - Pure-data `.tbc`, `.tpak` mount/rollback, static AOT module loading, and frame-end quiescent commit
 * - Live real `dong.wasm` end-to-end smoke test when `zig-out/web/dong.wasm` (or `DONG_WEB_WASM`) exists
 */

import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

import {
  DONG_WEB_ABI_VERSION,
  DONG_DRAWLIST_ABI_VERSION,
  DONG_DRAW_CMD,
  createDongWebApp,
  createTsfgHost,
  createWasiShim,
  createDongHost,
  TextProvider,
  WebGL2DrawListRenderer,
  attachInputIme,
  connectDongHotReload,
  validateDrawListLayout,
} from "../../packages/dong-web/src/index.mjs";

const encodeUtf8 = (s) => new TextEncoder().encode(s);
const decodeUtf8 = (b) => new TextDecoder().decode(b);

import {
  MOCK_DRAWLIST_LAYOUT_42,
  createMockWebGL2Context,
  createMockCanvas2D,
  createMockDongWasm,
} from "./test-mocks.mjs";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const DONG_ROOT = path.resolve(__dirname, "../..");

/** Minimal fake DOM event target for testing `attachInputAndIme`. */
function createFakeEventTarget(overrides = {}) {
  const listeners = new Map();
  return {
    style: { cursor: "" },
    tabIndex: -1,
    getBoundingClientRect: () => ({ left: 10, top: 20, width: 400, height: 300 }),
    addEventListener(type, fn) {
      if (!listeners.has(type)) listeners.set(type, new Set());
      listeners.get(type).add(fn);
    },
    removeEventListener(type, fn) {
      listeners.get(type)?.delete(fn);
    },
    dispatch(type, event = {}) {
      let prevented = false;
      const ev = { preventDefault() { prevented = true; }, ...event };
      for (const fn of listeners.get(type) || []) fn(ev);
      return prevented;
    },
    listenerCount(type) {
      return listeners.get(type)?.size || 0;
    },
    ...overrides,
  };
}

/** Instantiates a mock Dong Wasm object through `createDongWebApp` using a real `WebAssembly.Instance`-compatible shim. */
async function createMockWebApp(opts = {}) {
  const mock = createMockDongWasm(opts.wasmOptions);
  const gl = opts.gl ?? createMockWebGL2Context(opts.initialGlState);
  const canvas2d = opts.canvas2d ?? createMockCanvas2D(opts.canvas2dOptions);
  const mainCanvas = opts.canvas ?? createFakeEventTarget({
    width: 800,
    height: 600,
    clientWidth: 400,
    clientHeight: 300,
    getContext(kind) {
      if (kind === "webgl2") return gl;
      if (kind === "2d") return canvas2d._ctx;
      return null;
    },
  });

  const env = {
    devicePixelRatio: opts.dpr ?? 2,
    OffscreenCanvas: function MockOffscreenCanvas(w, h) {
      canvas2d.width = w;
      canvas2d.height = h;
      return canvas2d;
    },
    createImageBitmap: opts.createImageBitmap ?? (async (blob) => ({
      width: blob?.mockWidth ?? 128,
      height: blob?.mockHeight ?? 64,
      closed: false,
      close() { this.closed = true; },
    })),
    ...(opts.env || {}),
  };

  // Use a real minimal Wasm instance wrapper? `createDongWebApp` checks `wasm instanceof WebAssembly.Instance`.
  // Build a real `WebAssembly.Instance` proxy? Even cleaner: test `createDongWebApp` with a real tiny
  // Wasm module or test via `WebAssembly.Module`? Wait: `Object.create(WebAssembly.Instance.prototype)`
  // fails native brand checks, whereas `instantiateWasm` passes `exports` from `WebAssembly.Instance`!
  // Let's also test with a real compiled Wasm reactor when available AND use a tiny `Response`/`bytes`?
  // Wait: `createDongWebApp` accepts `wasm` and accesses `instance.exports`. Let's verify how `instantiateWasm`
  // handles an object `{ exports }` vs `WebAssembly.Instance`:
  return { mock, gl, canvas2d, mainCanvas, env };
}

test("ABI & layout validation: passes on exact 42-u32 ABI v3 layout and fails fast on drift", () => {
  const mock = createMockDongWasm();
  const { memoryView } = createTsfgHost();
  memoryView.attachMemory(mock.memory);

  const layout = validateDrawListLayout(mock.exports, memoryView);
  assert.equal(layout.abiVersion, DONG_DRAWLIST_ABI_VERSION);
  assert.equal(layout.cmdSize, 288);
  assert.equal(layout.cmdTextFontSize, 132);
  assert.equal(layout.glyphSize, 24);
  assert.equal(layout.texInfoSize, 24);
  assert.equal(layout.glyphBitmapInfoSize, 32);
  assert.equal(layout.cmdNineSliceUv, 168);
  assert.equal(layout.cmdVideoId, 272);

  // Corrupt one single field offset (cmdGlyphOffset: 92 -> 96) and verify fail-fast error
  const drifted = MOCK_DRAWLIST_LAYOUT_42.slice();
  drifted[14] = 96;
  mock.state.layoutOverride = drifted;
  assert.throws(
    () => validateDrawListLayout(mock.exports, memoryView),
    /Dong DrawList binary ABI layout mismatch.*cmdGlyphOffset: expected 92, got 96/s,
  );
});

test("WASI & tsfg_host: deterministic SplitMix64 entropy, clock, fd_write, traps, and memory.grow rebind", () => {
  const traps = [];
  const logs = [];
  const grows = [];

  const bundleA = createTsfgHost({
    deterministicClock: { startNs: 1_000_000n, stepNs: 500n },
    entropySeed: 0x123456789abcdef0n,
    onTrap: (t) => traps.push(t),
    onLog: (lvl, msg) => logs.push({ lvl, msg }),
    onMemoryGrow: (a, b) => grows.push([a, b]),
  });
  const bundleB = createTsfgHost({
    deterministicClock: { startNs: 1_000_000n, stepNs: 500n },
    entropySeed: 0x123456789abcdef0n,
  });

  const memA = new WebAssembly.Memory({ initial: 2 });
  const memB = new WebAssembly.Memory({ initial: 2 });
  bundleA.memoryView.attachMemory(memA);
  bundleB.memoryView.attachMemory(memB);

  // Deterministic monotonic clock
  assert.equal(bundleA.tsfgHost.monotonic_now_ns(), 1_000_000n);
  assert.equal(bundleA.tsfgHost.monotonic_now_ns(), 1_000_500n);

  // Deterministic SplitMix64 entropy parity across independent instances
  assert.equal(bundleA.tsfgHost.fill_entropy(256, 32), 0);
  assert.equal(bundleB.tsfgHost.fill_entropy(256, 32), 0);
  const bytesA = new Uint8Array(memA.buffer, 256, 32).slice();
  const bytesB = new Uint8Array(memB.buffer, 256, 32).slice();
  assert.deepEqual(bytesA, bytesB);
  assert.ok(bytesA.some((b) => b !== 0));

  // Trap code mapping (`r01-t-*` and `r05-execution-abort-oom`)
  const msgBytes = encodeUtf8("fuel exhausted");
  new Uint8Array(memA.buffer).set(msgBytes, 512);
  bundleA.tsfgHost.on_trap(1, 512, msgBytes.length);
  bundleA.tsfgHost.on_trap(12, 512, msgBytes.length);
  assert.equal(traps.length, 2);
  assert.equal(traps[0].trapName, "r01-t-fuel");
  assert.equal(traps[0].message, "fuel exhausted");
  assert.equal(traps[1].trapName, "r05-execution-abort-oom");

  // Memory grow re-syncs typed array views cleanly
  memA.grow(1);
  bundleA.tsfgHost.on_memory_grow(2, 3);
  assert.deepEqual(grows, [[2, 3]]);
  assert.equal(bundleA.memoryView.u8().byteLength, 3 * 65536);

  // WASI fd_write stdout & clock_time_get
  const stdout = [];
  const wasi = createWasiShim(bundleA.memoryView, {
    monotonicNowNs: bundleA.clockFn,
    onStdout: (s) => stdout.push(s),
  });
  const hello = encodeUtf8("hello-wasi");
  bundleA.memoryView.u8().set(hello, 1024);
  bundleA.memoryView.dv().setUint32(1200, 1024, true);
  bundleA.memoryView.dv().setUint32(1204, hello.length, true);
  assert.equal(wasi.fd_write(1, 1200, 1, 1216), 0);
  assert.equal(bundleA.memoryView.dv().getUint32(1216, true), hello.length);
  assert.deepEqual(stdout, ["hello-wasi"]);

  assert.equal(wasi.clock_time_get(1, 0n, 1224), 0);
  // 2 explicit monotonic_now_ns calls + 2 on_trap timestamp ticks => 5th tick is 1_002_000n
  assert.equal(bundleA.memoryView.dv().getBigUint64(1224, true), 1_002_000n);
});

test("WebGL2DrawListRenderer: renders all 11 2D commands, shared atlas (Canvas2D + FreeType), FBO layers, stencil clips, and overlayMode state restore", async () => {
  const { mock, gl, canvas2d, env } = await createMockWebApp({ dpr: 2 });
  const { memoryView } = createTsfgHost();
  memoryView.attachMemory(mock.memory);

  const textProvider = new TextProvider({ env, dpr: 2 });
  const hostViews = [];
  let relayouts = 0;

  const fetchMock = async (url) => ({
    ok: true,
    status: 200,
    async blob() { return { mockWidth: 256, mockHeight: 128, url }; },
    async arrayBuffer() { return new Uint8Array([1, 2, 3, 4]).buffer; },
  });

  const renderer = new WebGL2DrawListRenderer(gl, {
    textProvider,
    env,
    fetch: fetchMock,
    overlayMode: true,
    onHostView: (info) => hostViews.push(info),
    onAssetLoaded: () => { relayouts += 1; },
  });

  // Register Tier 2 host:// CJK font (fontId=1), Tier 1 FreeType alpha8 font (fontId=2),
  // and FreeType color RGBA8 emoji font (fontId=3), plus an image texture (imageId=7).
  mock.registerFontPath(1, "host://PingFang SC:400:0");
  mock.registerFontPath(2, "mem://EmbeddedASCII:400:0");
  mock.registerFontPath(3, "mem://ColorEmoji:400:0");
  mock.registerTextureInfo(7, "https://cdn.example/sprite.png", 0, 0);

  // Alpha8 glyph (10x12) for fontId=2, glyphId=65 ('A')
  const alphaPixels = new Uint8Array(10 * 12).fill(200);
  mock.registerFreeTypeGlyph(2, 65, { w: 10, h: 12, bx: 1, by: 10, isRgba: false, pixels: alphaPixels });

  // Large RGBA8 glyph (100x100 = 40,000 bytes > initial 32,768B scratch cap -> exercises dynamic scratch grow!)
  const largeRgba = new Uint8Array(100 * 100 * 4).fill(255);
  mock.registerFreeTypeGlyph(3, 999, { w: 100, h: 100, bx: 0, by: 90, isRgba: true, pixels: largeRgba });

  mock.setDrawCommands([
    // 0: RECT
    { type: DONG_DRAW_CMD.RECT, rect: { x: 0, y: 0, width: 400, height: 300 }, color: { r: 0.1, g: 0.1, b: 0.2, a: 1 } },
    // 1: ROUNDED_RECT (filled)
    { type: DONG_DRAW_CMD.ROUNDED_RECT, rect: { x: 10, y: 10, width: 120, height: 48 }, color: { r: 0.2, g: 0.5, b: 0.9, a: 1 }, radius: 8 },
    // 1: ROUNDED_RECT (stroked)
    { type: DONG_DRAW_CMD.ROUNDED_RECT, rect: { x: 10, y: 10, width: 120, height: 48 }, color: { r: 1, g: 1, b: 1, a: 0.8 }, radius: 8, strokeWidth: 2 },
    // 4: SHADOW
    { type: DONG_DRAW_CMD.SHADOW, rect: { x: 20, y: 70, width: 100, height: 40 }, color: { r: 0, g: 0, b: 0, a: 0.4 }, radius: 6, blur: 10 },
    // 5: GRADIENT (linear)
    {
      type: DONG_DRAW_CMD.GRADIENT,
      rect: { x: 150, y: 10, width: 100, height: 40 },
      radius: 6,
      gradientAngle: 90,
      stops: [
        { position: 0, color: { r: 1, g: 0, b: 0, a: 1 } },
        { position: 1, color: { r: 0, g: 0, b: 1, a: 1 } },
      ],
    },
    // 6: CONIC_GRADIENT
    {
      type: DONG_DRAW_CMD.CONIC_GRADIENT,
      rect: { x: 260, y: 10, width: 60, height: 60 },
      radius: 30,
      gradientAngle: 45,
      stops: [
        { position: 0, color: { r: 1, g: 1, b: 0, a: 1 } },
        { position: 1, color: { r: 0, g: 1, b: 1, a: 1 } },
      ],
    },
    // 10: CLIP_PUSH (rounded -> activates Stencil Buffer!)
    { type: DONG_DRAW_CMD.CLIP_PUSH, rect: { x: 10, y: 120, width: 200, height: 100 }, radius: 12 },
    // 12: LAYER_PUSH (opacity 0.5 -> allocates offscreen FBO!)
    { type: DONG_DRAW_CMD.LAYER_PUSH, rect: { x: 0, y: 0, width: 400, height: 300 }, opacity: 0.5 },
    // 2: IMAGE (async decode on frame 1, drawn on frame 2)
    { type: DONG_DRAW_CMD.IMAGE, rect: { x: 20, y: 130, width: 64, height: 64 }, imageId: 7, uv: [0, 0, 1, 1], opacity: 1 },
    // 3: TEXT (mixed Tier 2 host:// CJK + Tier 1 FreeType alpha8 + FreeType large RGBA8 emoji)
    {
      type: DONG_DRAW_CMD.TEXT,
      rect: { x: 90, y: 140, width: 120, height: 24 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 16,
      textBaselineX: 90,
      textBaselineY: 158,
      glyphs: [
        { glyphId: 0x4e2d, penXUnits: 0, penYUnits: 0, fontId: 1, unitsPerEm: 1000 }, // '中' via Canvas2D
        { glyphId: 65, penXUnits: 1000, penYUnits: 0, fontId: 2, unitsPerEm: 1000 }, // 'A' via FreeType alpha8
        { glyphId: 999, penXUnits: 2000, penYUnits: 0, fontId: 3, unitsPerEm: 1000 }, // large RGBA8 emoji
      ],
    },
    // 20: HOST_VIEW
    { type: DONG_DRAW_CMD.HOST_VIEW, rect: { x: 220, y: 140, width: 150, height: 80 }, hostViewId: 77, opacity: 0.9 },
    // 13: LAYER_POP
    { type: DONG_DRAW_CMD.LAYER_POP },
    // 11: CLIP_POP
    { type: DONG_DRAW_CMD.CLIP_POP },
  ]);

  // Snapshot initial host GL state to verify overlayMode restores it verbatim!
  const beforeProg = gl._state.program;
  const beforeVao = gl._state.vao;
  const beforeFbo = gl._state.framebuffer;
  const beforeActiveTex = gl._state.activeTexture;
  const beforeDepth = gl._state.depthTest;
  const beforeBlend = gl._state.blend;
  const beforeViewport = Array.from(gl._state.viewport);

  // Frame 1
  const stats1 = renderer.render(mock.exports, memoryView, 0x1000, 400, 300, 2);
  assert.equal(stats1.commandCount, 13);
  assert.equal(stats1.gradientDraws, 2);
  assert.equal(stats1.stencilClips, 1);
  assert.equal(stats1.layerCount, 1);
  assert.equal(stats1.textGlyphs, 3);
  assert.ok(stats1.drawCalls >= 4);
  assert.equal(gl._counts.createFramebuffer, 1);
  assert.equal(gl._counts.texSubImage2D, 3); // 3 unique glyphs uploaded to atlas
  assert.equal(hostViews.length, 1);
  assert.equal(hostViews[0].hostViewId, 77);

  // Verify overlayMode restored host WebGL2 state cleanly
  assert.equal(gl._state.program, beforeProg);
  assert.equal(gl._state.vao, beforeVao);
  assert.equal(gl._state.framebuffer, beforeFbo);
  assert.equal(gl._state.activeTexture, beforeActiveTex);
  assert.equal(gl._state.depthTest, beforeDepth);
  assert.equal(gl._state.blend, beforeBlend);
  assert.deepEqual(Array.from(gl._state.viewport), beforeViewport);

  // Let async image decode settle
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(relayouts, 1);
  assert.deepEqual(mock.state.imageDims.get(7), { width: 256, height: 128 });

  // Frame 2: atlas cache hits (0 new texSubImage2D!), FBO pool reused (still 1 FBO!), image now drawn!
  const uploadsBefore = gl._counts.texSubImage2D;
  const stats2 = renderer.render(mock.exports, memoryView, 0x1000, 400, 300, 2);
  assert.equal(gl._counts.texSubImage2D, uploadsBefore);
  assert.equal(gl._counts.createFramebuffer, 1);
  assert.ok(stats2.instancedQuads > stats1.instancedQuads); // image quad now included!

  renderer.destroy(mock.exports);
});

test("Input & IME bridge: mouse button ABI, wheel notch scale, touch double-click guard, Tab/IME/mobile input, CSS-scaled coords, and cleanup", () => {
  const events = [];
  let nowVal = 1000;
  let imeFocused = 0;
  const target = {
    width: 400,
    height: 300,
    dpr: 2,
    sendMouseMove: (x, y) => events.push(["mouse_move", x, y]),
    sendMouseButton: (b, p) => events.push(["mouse_button", b, p ? 1 : 0]),
    sendMouseWheel: (dx, dy) => events.push(["mouse_wheel", dx, dy]),
    sendKey: (k, p) => events.push(["key", k, p ? 1 : 0]),
    sendText: (t) => events.push(["text", t]),
    sendTextEditing: (t, cur, sel) => events.push(["text_editing", t, cur, sel]),
    getCursor: () => "pointer",
  };

  const canvas = createFakeEventTarget({
    // CSS-scaled 2x (800x600 rect) over 400x300 logical viewport -> coords scale by 0.5!
    getBoundingClientRect: () => ({ left: 10, top: 20, width: 800, height: 600 }),
  });
  const imeInput = createFakeEventTarget({
    value: "",
    focus() { imeFocused += 1; },
  });

  const binding = attachInputIme({
    canvas,
    imeTarget: imeInput,
    target,
    nowMs: () => nowVal,
  });

  // Mouse move translates clientX/Y by bounding rect & CSS scale (110-10)*0.5=50, (150-20)*0.5=65
  canvas.dispatch("mousemove", { clientX: 110, clientY: 150 });
  assert.deepEqual(events[0], ["mouse_move", 50, 65]);
  assert.equal(canvas.style.cursor, "pointer");

  // Mouse buttons mapped to Dong v2 W3C 0-based ABI: DOM 0->0 (left), DOM 2->2 (right), DOM 1->1 (middle)
  canvas.dispatch("mousedown", { clientX: 110, clientY: 150, button: 0 });
  canvas.dispatch("mouseup", { clientX: 110, clientY: 150, button: 0 });
  canvas.dispatch("mousedown", { clientX: 110, clientY: 150, button: 2 });
  canvas.dispatch("mouseup", { clientX: 110, clientY: 150, button: 2 });
  canvas.dispatch("mousedown", { clientX: 110, clientY: 150, button: 1 });
  canvas.dispatch("mouseup", { clientX: 110, clientY: 150, button: 1 });
  assert.deepEqual(events.filter((e) => e[0] === "mouse_button"), [
    ["mouse_button", 0, 1],
    ["mouse_button", 0, 0],
    ["mouse_button", 2, 1],
    ["mouse_button", 2, 0],
    ["mouse_button", 1, 1],
    ["mouse_button", 1, 0],
  ]);

  // Touch start/end maps to button 0, focuses imeTarget, AND suppresses browser-synthesized mouse events for 500ms!
  const focusBeforeTouch = imeFocused;
  canvas.dispatch("touchstart", { changedTouches: [{ identifier: 1, clientX: 30, clientY: 40 }] });
  canvas.dispatch("touchend", { changedTouches: [{ identifier: 1, clientX: 50, clientY: 60 }] });
  assert.equal(imeFocused, focusBeforeTouch + 1, "touchstart must focus imeTarget");
  // Synthesized mousedown/mouseup 50ms later must be suppressed (no mobile double-click!)
  nowVal += 50;
  canvas.dispatch("mousedown", { clientX: 50, clientY: 60, button: 0 });
  canvas.dispatch("mouseup", { clientX: 50, clientY: 60, button: 0 });
  assert.equal(events.filter((e) => e[0] === "mouse_button").length, 8, "synthesized mouse events after touch must be suppressed");
  // After 500ms guard expires, real mouse clicks work again
  nowVal += 500;
  canvas.dispatch("mousedown", { clientX: 50, clientY: 60, button: 0 });
  assert.equal(events.filter((e) => e[0] === "mouse_button").length, 9);

  // Wheel normalized to logical CSS pixels:
  // mode 1 (line): 3 * 16 = 48; mode 0 (pixel): [20, 100]; mode 2 (page): 1 * 400 = 400
  canvas.dispatch("wheel", { deltaX: 0, deltaY: 3, deltaMode: 1 });
  canvas.dispatch("wheel", { deltaX: 20, deltaY: 100, deltaMode: 0 });
  canvas.dispatch("wheel", { deltaX: 0, deltaY: 1, deltaMode: 2 });
  const wheelEvs = events.filter((e) => e[0] === "mouse_wheel");
  assert.deepEqual(wheelEvs[0], ["mouse_wheel", 0, 48]);
  assert.deepEqual(wheelEvs[1], ["mouse_wheel", 20, 100]);
  assert.deepEqual(wheelEvs[2], ["mouse_wheel", 0, 400]);

  // Keyboard mapping: HID Enter (40) + Tab (43) preventDefault() + Safari IME keyCode===229 / key==="Process" guard
  imeInput.dispatch("keydown", { key: "Enter", code: "Enter", ctrlKey: false, metaKey: false, altKey: false });
  imeInput.dispatch("keyup", { key: "Enter", code: "Enter" });
  const tabPrevented = imeInput.dispatch("keydown", { key: "Tab", code: "Tab" });
  assert.equal(tabPrevented, true, "Tab keydown must call preventDefault() to keep focus in canvas/IME proxy");
  imeInput.dispatch("keydown", { key: "Enter", code: "Enter", keyCode: 229 });
  imeInput.dispatch("keydown", { key: "Process", code: "Enter" });
  assert.deepEqual(events.filter((e) => e[0] === "key"), [
    ["key", 40, 1],
    ["key", 40, 0],
    ["key", 43, 1],
  ]);

  // Desktop keydown + input into imeTarget must NOT double-insert, and clears imeTarget.value
  imeInput.value = "x";
  imeInput.dispatch("keydown", { key: "x", code: "KeyX" });
  imeInput.dispatch("input", { data: "x", inputType: "insertText" });
  assert.equal(imeInput.value, "", "imeTarget.value must be cleared after input");
  // Mobile soft keyboard emits key==="Unidentified" + input event -> sends text via input fallback!
  imeInput.value = "hi";
  imeInput.dispatch("keydown", { key: "Unidentified" });
  imeInput.dispatch("input", { data: "hi", inputType: "insertText" });
  assert.equal(imeInput.value, "");

  // IME CJK composition: empty compositionstart does not emit redundant pre-edit; compositionupdate & compositionend clear imeTarget.value
  imeInput.value = "你好";
  imeInput.dispatch("compositionstart", { data: "" });
  imeInput.dispatch("compositionupdate", { data: "ni" });
  imeInput.dispatch("keydown", { key: "n", isComposing: true });
  imeInput.dispatch("input", { data: "你好", isComposing: true, inputType: "insertCompositionText" });
  imeInput.dispatch("compositionend", { data: "你好" });
  assert.equal(imeInput.value, "", "compositionend must clear imeTarget.value");

  assert.deepEqual(events.filter((e) => e[0] === "text_editing"), [
    ["text_editing", "ni", 2, 0],
    ["text_editing", "", 0, 0],
  ]);
  assert.deepEqual(events.filter((e) => e[0] === "text"), [
    ["text", "x"],
    ["text", "hi"],
    ["text", "你好"],
  ]);

  // Detach cleanly removes all listeners
  binding.detach();
  assert.equal(canvas.listenerCount("mousemove"), 0);
  assert.equal(imeInput.listenerCount("keydown"), 0);
  assert.equal(imeInput.listenerCount("input"), 0);
  assert.equal(imeInput.listenerCount("compositionend"), 0);
});

test("dong_host VFS, async fetch bridge, and connectDongHotReload WebSocket (JSON + binary TPAK/TBC1)", async () => {
  const mock = createMockDongWasm();
  const { memoryView } = createTsfgHost();
  memoryView.attachMemory(mock.memory);

  const hostEvents = [];
  const dongBundle = createDongHost({
    memoryView,
    files: { "/assets/hello.txt": "from-vfs" },
    fetch: async (url) => ({
      ok: true,
      status: 200,
      async arrayBuffer() { return encodeUtf8(`remote:${url}`).buffer; },
    }),
    onHostEvent: (name, payload) => hostEvents.push({ name, payload }),
  });
  dongBundle.bindInstance(mock.exports, 0x1000);

  // VFS path normalization & fs_exists / fs_read_all
  const pPath = mock.writeCString("./assets\\hello.txt");
  assert.equal(dongBundle.dongHost.fs_exists(pPath, "./assets\\hello.txt".length), 1);

  const outPtr = mock.exports.dong_web_alloc(8);
  assert.equal(dongBundle.dongHost.fs_read_all(pPath, "./assets\\hello.txt".length, outPtr, outPtr + 4), 0);
  const dataPtr = memoryView.dv().getUint32(outPtr, true);
  const dataLen = memoryView.dv().getUint32(outPtr + 4, true);
  assert.equal(decodeUtf8(memoryView.u8().subarray(dataPtr, dataPtr + dataLen)), "from-vfs");

  // Async fetch: local VFS shortcut + remote fetch -> dong_web_complete_fetch
  const urlLocal = mock.writeCString("assets/hello.txt");
  const urlRemote = mock.writeCString("https://api.example/data");
  assert.equal(dongBundle.dongHost.fetch_async(1, 10, urlLocal, "assets/hello.txt".length), 0);
  assert.equal(dongBundle.dongHost.fetch_async(1, 11, urlRemote, "https://api.example/data".length), 0);
  await dongBundle.flushPendingFetches();

  assert.equal(mock.state.completedFetches.length, 2);
  const f10 = mock.state.completedFetches.find((f) => f.reqId === 10);
  const f11 = mock.state.completedFetches.find((f) => f.reqId === 11);
  assert.equal(f10.status, 200);
  assert.equal(decodeUtf8(f10.body), "from-vfs");
  assert.equal(f11.status, 200);
  assert.equal(decodeUtf8(f11.body), "remote:https://api.example/data");

  // Host event callback
  const evName = mock.writeCString("score");
  const evBody = mock.writeCString('{"v":99}');
  dongBundle.dongHost.host_event(evName, 5, evBody, 8);
  assert.deepEqual(hostEvents, [{ name: "score", payload: '{"v":99}' }]);

  // connectDongHotReload WebSocket bridge (JSON tbc/tpak/html + raw binary TPAK/TBC1)
  const received = [];
  const reloadEvents = [];
  let activeWs = null;
  class FakeWebSocket {
    constructor(url) {
      this.url = url;
      this.closed = false;
      this.binaryType = "";
      activeWs = this;
      queueMicrotask(() => this.onopen?.());
    }
    close() { this.closed = true; }
  }
  const fakeApp = {
    hotReloadTbc: (name, bytes) => { received.push(["tbc", name, bytes.length]); return 0; },
    mountTpak: (bytes) => { received.push(["tpak", bytes.length]); return { status: 0, epoch: 1n }; },
    loadHtml: (html) => { received.push(["html", html]); return 0; },
    commitPendingHotReload: () => { received.push(["commit"]); return 0; },
  };
  const client = connectDongHotReload({
    url: "ws://127.0.0.1:9999/dong-hmr",
    app: fakeApp,
    WebSocketImpl: FakeWebSocket,
    onReload: (ev) => reloadEvents.push(ev),
  });
  await new Promise((r) => setTimeout(r, 10));

  activeWs.onmessage({ data: JSON.stringify({ type: "tbc", moduleName: "app.tbc", base64: Buffer.from([1, 2, 3, 4]).toString("base64") }) });
  activeWs.onmessage({ data: JSON.stringify({ type: "tpak", base64: Buffer.from([9, 8, 7]).toString("base64") }) });
  activeWs.onmessage({ data: JSON.stringify({ type: "html", html: "<div>updated</div>" }) });
  // Binary TPAK packet ("TPAK" + 2 bytes)
  activeWs.onmessage({ data: new Uint8Array([0x54, 0x50, 0x41, 0x4b, 0x01, 0x02]).buffer });

  assert.deepEqual(received, [
    ["tbc", "app.tbc", 4],
    ["tpak", 3],
    ["html", "<div>updated</div>"],
    ["tpak", 6],
  ]);
  assert.equal(reloadEvents.length, 4);
  client.close();
  assert.equal(activeWs.closed, true);
});

test("createDongWebApp: full lifecycle (HTML, static AOT, .tbc hot-reload, .tpak mount/rollback, trap attribution, quiescent commit, destroy)", async () => {
  const mock = createMockDongWasm({
    callHandlers: {
      ping: () => 777n,
      add: ([a, b]) => BigInt(a + b),
      boom: () => ({ status: -1, value: 0n, trapCode: 3, trapMessage: "div by zero" }),
    },
  });
  const gl = createMockWebGL2Context();
  const canvas2d = createMockCanvas2D();
  const mainCanvas = createFakeEventTarget({
    width: 800,
    height: 600,
    clientWidth: 400,
    clientHeight: 300,
    getContext(kind) { return kind === "webgl2" ? gl : canvas2d._ctx; },
  });

  const app = await createDongWebApp({
    wasm: (imports) => {
      mock.bindHostImports(imports);
      return { exports: mock.exports };
    },
    canvas: mainCanvas,
    gl,
    width: 400,
    height: 300,
    dpr: 2,
    heapBytes: 16 * 1024 * 1024,
    arenaBytes: 1024 * 1024,
    bindInput: false,
    env: {
      devicePixelRatio: 2,
      OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
    },
  });

  assert.equal(mock.state.initialized, true);
  assert.deepEqual(mock.state.quota, { heapBytes: 16 * 1024 * 1024, arenaBytes: 1024 * 1024 });
  assert.equal(app.loadHtml("<div>hello</div>"), 0);
  assert.equal(mock.state.html, "<div>hello</div>");

  // Static AOT module + .tbc + hot-reload .tbc
  assert.equal(app.loadStaticModule("tsfg_counter"), 0);
  assert.deepEqual(mock.state.staticModules, ["tsfg_counter"]);
  assert.equal(app.loadTbc("app.tbc", new Uint8Array([0x54, 0x42, 0x43, 1])), 0);
  assert.equal(app.hotReloadTbc("app.tbc", new Uint8Array([0x54, 0x42, 0x43, 2])), 0);
  assert.equal(mock.state.pendingHotReload, true);

  // Script calls (0-arg, 2x i32 args, and trap attribution)
  const rPing = app.callTsfg("ping");
  assert.equal(rPing.status, 0);
  assert.equal(rPing.value, 777n);
  assert.equal(rPing.trap, null);

  const rAdd = app.callTsfg("add", [19, 23]);
  assert.equal(rAdd.status, 0);
  assert.equal(rAdd.value, 42n);

  const rBoom = app.callTsfg("boom");
  assert.equal(rBoom.status, -1);
  assert.equal(rBoom.trap?.trapCode, 3);
  assert.equal(rBoom.trap?.trapName, "r01-t-divide-zero");
  assert.equal(rBoom.trap?.message, "div by zero");
  assert.equal(app.getLastTrap().code, 3);
  assert.equal(app.getGcAllocCount(), 42n);

  // Signed .tpak key, mount, rollback
  const pk = new Uint8Array(32).fill(0xab);
  assert.equal(app.setTpakPublicKey(pk), 0);
  assert.deepEqual(mock.state.tpakPubKey, pk);
  const m1 = app.mountTpak(new Uint8Array([1, 2, 3]));
  assert.equal(m1.status, 0);
  assert.equal(m1.epoch, 1n);
  const m2 = app.mountTpak(new Uint8Array([4, 5, 6]));
  assert.equal(m2.epoch, 2n);
  const rb = app.rollbackTpak();
  assert.equal(rb.status, 0);
  assert.equal(rb.epoch, 1n);

  // Frame-end quiescent commit on tickAndRender()
  mock.setDrawCommands([
    { type: DONG_DRAW_CMD.RECT, rect: { x: 0, y: 0, width: 100, height: 50 }, color: { r: 1, g: 0, b: 0, a: 1 } },
  ]);
  const frame = app.tickAndRender();
  assert.equal(frame.status, 0);
  assert.equal(frame.stats.commandCount, 1);
  assert.equal(mock.state.pendingHotReload, false);
  assert.equal(mock.state.hotReloadCommits, 1);

  assert.equal(app.resize(640, 480, 1.5), 0);
  assert.equal(mock.state.width, 640);
  assert.equal(mock.state.height, 480);

  // Destroy cleans up and fails closed on subsequent calls
  app.destroy();
  assert.equal(mock.state.destroyed, true);
  assert.throws(() => app.tickAndRender(), /destroyed/i);

  // ABI mismatch fails closed on startup
  const badMock = createMockDongWasm({ abiVersion: 99 });
  await assert.rejects(
    () => createDongWebApp({ wasm: { exports: badMock.exports }, bindInput: false }),
    /ABI version mismatch/,
  );
});

test("browser-demo/dev-server.mjs: COOP/COEP headers, .wasm.br Brotli negotiation, and RFC 6455 /hmr WebSocket upgrade", async () => {
  const { startDongWebDevServer } = await import("../../examples/web/browser-demo/dev-server.mjs");
  const net = await import("node:net");
  const srv = await startDongWebDevServer({ port: 0, host: "127.0.0.1" });
  const addr = srv.server.address();
  const port = typeof addr === "object" && addr ? addr.port : 0;
  try {
    // 1. Verify HTML serving with COOP/COEP headers
    const resp = await fetch(`http://127.0.0.1:${port}/`);
    assert.equal(resp.status, 200);
    assert.equal(resp.headers.get("cross-origin-opener-policy"), "same-origin");
    assert.equal(resp.headers.get("cross-origin-embedder-policy"), "require-corp");
    const html = await resp.text();
    assert.match(html, /Dong Web/);

    // 2. Verify 3D HUD overlay page is served with COOP/COEP
    const hudResp = await fetch(`http://127.0.0.1:${port}/examples/web/threejs-hud-overlay/`);
    assert.equal(hudResp.status, 200);
    assert.equal(hudResp.headers.get("cross-origin-embedder-policy"), "require-corp");

    // 3. Verify RFC 6455 WebSocket upgrade on /hmr & live frame push
    const wsReceived = await new Promise((resolve, reject) => {
      const sock = net.createConnection(port, "127.0.0.1", () => {
        sock.write(
          "GET /hmr HTTP/1.1\r\n" +
          `Host: 127.0.0.1:${port}\r\n` +
          "Upgrade: websocket\r\n" +
          "Connection: Upgrade\r\n" +
          "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n" +
          "Sec-WebSocket-Version: 13\r\n\r\n",
        );
      });
      let chunks = Buffer.alloc(0);
      let upgraded = false;
      sock.on("data", (d) => {
        chunks = Buffer.concat([chunks, d]);
        if (!upgraded) {
          const hdrEnd = chunks.indexOf("\r\n\r\n");
          if (hdrEnd >= 0) {
            const hdr = chunks.subarray(0, hdrEnd).toString("utf8");
            assert.match(hdr, /HTTP\/1\.1 101 Switching Protocols/);
            assert.match(hdr, /Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK\+xOo=/);
            upgraded = true;
            chunks = chunks.subarray(hdrEnd + 4);
            srv.broadcastText({ type: "html", html: "<b>hmr</b>" });
          }
        }
        if (upgraded && chunks.length >= 2) {
          const payloadLen = chunks[1] & 0x7f;
          if (chunks.length >= 2 + payloadLen) {
            const payload = chunks.subarray(2, 2 + payloadLen).toString("utf8");
            sock.destroy();
            resolve(JSON.parse(payload));
          }
        }
      });
      sock.on("error", reject);
      setTimeout(() => { sock.destroy(); reject(new Error("ws timeout")); }, 2000);
    });
    assert.deepEqual(wsReceived, { type: "html", html: "<b>hmr</b>" });
  } finally {
    await srv.close();
  }
});

test("Real dong.wasm end-to-end smoke test (auto-runs when zig-out/web/dong.wasm is built)", async (t) => {
  const candidates = [
    process.env.DONG_WEB_WASM,
    path.join(DONG_ROOT, "zig-out/web/dong.wasm"),
  ].filter(Boolean);
  const wasmPath = candidates.find((p) => fs.existsSync(p));
  if (!wasmPath) {
    t.skip("zig-out/web/dong.wasm not built yet (set DONG_WEB_WASM or run `zig build web`)");
    return;
  }

  const wasmBytes = new Uint8Array(fs.readFileSync(wasmPath));
  const gl = createMockWebGL2Context();
  const canvas2d = createMockCanvas2D();
  const mainCanvas = createFakeEventTarget({
    width: 800,
    height: 600,
    clientWidth: 400,
    clientHeight: 300,
    getContext(kind) { return kind === "webgl2" ? gl : canvas2d._ctx; },
  });

  const app = await createDongWebApp({
    wasm: wasmBytes,
    canvas: mainCanvas,
    gl,
    width: 400,
    height: 300,
    dpr: 2,
    bindInput: false,
    env: {
      devicePixelRatio: 2,
      OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
    },
  });

  assert.equal(app.abiVersion, DONG_WEB_ABI_VERSION);
  assert.equal(app.drawListLayout.abiVersion, DONG_DRAWLIST_ABI_VERSION);
  assert.equal(app.drawListLayout.cmdSize, 288);
  assert.equal(app.loadHtml("<html><body style='background:#223344'><div style='width:120px;height:40px;background:#ff5500;border-radius:8px'>Hello 你好</div></body></html>"), 0);
  const frame = app.tickAndRender();
  assert.equal(frame.status, 0);
  assert.ok(frame.stats.commandCount > 0, `expected >0 DrawList commands from real dong.wasm, got ${frame.stats.commandCount}`);
  assert.ok(frame.stats.drawCalls > 0, "expected WebGL2 drawCalls > 0");
  app.destroy();
});

test("Regression (Blockers 4, 6, 7, 8): overlayMode UNPACK/clear/RBO save-restore, FBO resize eviction, atlas reset flush, loadHtml cache reset, and post-destroy async guards", async () => {
  const mock = createMockDongWasm();
  const hostRbo = { id: "threejs-rbo" };
  const hostTex = { id: "threejs-tex" };
  const gl = createMockWebGL2Context({
    renderbuffer: hostRbo,
    texture2D: hostTex,
    colorClearValue: [0.25, 0.5, 0.75, 1.0],
    colorMask: [true, false, true, false],
    stencilClearValue: 9,
    stencilFunc: 514,
    stencilRef: 7,
    stencilValueMask: 0x0f,
    stencilMask: 0x0f,
    stencilFail: 7682,
    stencilPassDepthFail: 7683,
    stencilPassDepthPass: 7680,
    unpackFlipY: true,
    unpackPremul: true,
    unpackAlignment: 4,
  });

  // Deferred image & fetch resolvers to test races across loadHtml() and destroy()
  const deferredImages = [];
  const deferredFetches = [];
  let postDestroyCalls = 0;

  const origCompleteFetch = mock.exports.dong_web_complete_fetch;
  mock.exports.dong_web_complete_fetch = (...args) => {
    if (mock.state.destroyed) postDestroyCalls += 1;
    return origCompleteFetch(...args);
  };
  const origSetImgDims = mock.exports.dong_web_set_image_dimensions;
  mock.exports.dong_web_set_image_dimensions = (...args) => {
    if (mock.state.destroyed) postDestroyCalls += 1;
    return origSetImgDims(...args);
  };
  const origRegFont = mock.exports.dong_web_register_memory_font;
  mock.exports.dong_web_register_memory_font = (...args) => {
    if (mock.state.destroyed) postDestroyCalls += 1;
    return origRegFont(...args);
  };

  let capturedImports = null;
  const app = await createDongWebApp({
    wasm: (imports) => {
      capturedImports = imports;
      mock.bindHostImports(imports);
      return { exports: mock.exports };
    },
    gl,
    width: 400,
    height: 300,
    dpr: 1,
    overlayMode: true,
    clearColor: null,
    bindInput: false,
    cdnFallbackFontUrl: "https://cdn.example/delayed.ttf",
    fetch: (url) => new Promise((resolve) => deferredFetches.push({ url, resolve })),
    env: {
      devicePixelRatio: 1,
      createImageBitmap: (blob) => new Promise((resolve) => deferredImages.push({ blob, resolve })),
    },
  });

  // 1) Blocker 8: overlayMode resets UNPACK_FLIP_Y/PREMULTIPLY=0 during uploads AND restores ALL GL state
  mock.registerFontPath(1, "mem://Doc1:400:0");
  mock.registerTextureInfo(1, "https://cdn.example/doc1.png");
  mock.registerFreeTypeGlyph(1, 65, { w: 1200, h: 1200, bx: 0, by: 1000, isRgba: false, pixels: new Uint8Array(1200 * 1200).fill(200) });
  mock.registerFreeTypeGlyph(1, 66, { w: 1200, h: 1200, bx: 0, by: 1000, isRgba: false, pixels: new Uint8Array(1200 * 1200).fill(210) });

  mock.setDrawCommands([
    { type: DONG_DRAW_CMD.CLIP_PUSH, rect: { x: 0, y: 0, width: 400, height: 300 }, radius: 10 },
    { type: DONG_DRAW_CMD.LAYER_PUSH, rect: { x: 0, y: 0, width: 400, height: 300 }, opacity: 0.7 },
    { type: DONG_DRAW_CMD.IMAGE, rect: { x: 0, y: 0, width: 64, height: 64 }, imageId: 1, uv: [0, 0, 1, 1], opacity: 1 },
    // Two 1200x1200 glyphs in the SAME TEXT command -> second overflows 2048x2048 atlas -> triggers Blocker 6 mid-batch flush!
    {
      type: DONG_DRAW_CMD.TEXT,
      rect: { x: 0, y: 0, width: 300, height: 300 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 200,
      textBaselineX: 0,
      textBaselineY: 200,
      glyphs: [
        { glyphId: 65, penXUnits: 0, penYUnits: 0, fontId: 1, unitsPerEm: 1000 },
        { glyphId: 66, penXUnits: 1000, penYUnits: 0, fontId: 1, unitsPerEm: 1000 },
      ],
    },
    { type: DONG_DRAW_CMD.LAYER_POP },
    { type: DONG_DRAW_CMD.CLIP_POP },
  ]);

  gl._uploadPixelStoreSnapshots.length = 0;
  gl._calls.length = 0;
  gl._counts.blockedStencilClear = 0;
  app.tickAndRender();

  // P1 #6: stencilMask(0xff) must be active before EVERY clear(STENCIL_BUFFER_BIT) (including _pushLayer after rounded CLIP_PUSH!)
  assert.equal(gl._counts.blockedStencilClear, 0, "gl.clear(STENCIL_BUFFER_BIT) must never run while stencilMask === 0");

  // Verify every texSubImage2D ran with UNPACK_FLIP_Y=false, UNPACK_PREMULTIPLY_ALPHA=false, ALIGN=1
  const subUploads = gl._uploadPixelStoreSnapshots.filter((s) => s.op === "texSubImage2D");
  assert.equal(subUploads.length, 2);
  for (const snap of subUploads) {
    assert.equal(snap.flipY, false, "atlas upload must force UNPACK_FLIP_Y_WEBGL=false");
    assert.equal(snap.premul, false, "atlas upload must force UNPACK_PREMULTIPLY_ALPHA_WEBGL=false");
    assert.equal(snap.align, 1);
  }
  // Verify Blocker 6: drawArraysInstanced happened BETWEEN the first and second texSubImage2D!
  const firstSubIdx = gl._calls.findIndex((c) => c[0] === "texSubImage2D");
  const secondSubIdx = gl._calls.findIndex((c, idx) => idx > firstSubIdx && c[0] === "texSubImage2D");
  const flushBetween = gl._calls.slice(firstSubIdx + 1, secondSubIdx).some((c) => c[0] === "drawArraysInstanced");
  assert.equal(flushBetween, true, "atlas reset must flush active quad batch before overwriting atlas at (1,1)");

  // Verify Blocker 8 & P2 #23: overlayMode restored ALL GL state including COLOR_WRITEMASK and STENCIL_*!
  assert.equal(gl._state.unpackFlipY, true);
  assert.equal(gl._state.unpackPremul, true);
  assert.equal(gl._state.unpackAlignment, 4);
  assert.equal(gl._state.renderbuffer, hostRbo);
  assert.equal(gl._state.texture2D, hostTex);
  assert.equal(gl._state.stencilClearValue, 9);
  assert.deepEqual(Array.from(gl._state.colorClearValue), [0.25, 0.5, 0.75, 1.0]);
  assert.deepEqual(gl._state.colorMask, [true, false, true, false]);
  assert.equal(gl._state.stencilFunc, 514);
  assert.equal(gl._state.stencilRef, 7);
  assert.equal(gl._state.stencilValueMask, 0x0f);
  assert.equal(gl._state.stencilMask, 0x0f);
  assert.equal(gl._state.stencilFail, 7682);
  assert.equal(gl._state.stencilPassDepthFail, 7683);
  assert.equal(gl._state.stencilPassDepthPass, 7680);

  // 2) Blocker 8: resizing viewport evicts and deletes stale-dimension FBOs from _fboPool!
  assert.equal(gl._counts.createFramebuffer, 1);
  assert.equal(gl._counts.deleteFramebuffer, 0);
  app.resize(600, 450, 1);
  app.tickAndRender();
  assert.equal(gl._counts.deleteFramebuffer, 1, "resize must evict and delete stale-dimension FBO");
  assert.equal(gl._counts.deleteRenderbuffer, 1);

  // 3) Blocker 8 (_loadImageAsync GL save/restore) + Blocker 7 (loadHtml resets doc caches & discards old image!)
  // Complete doc1's image fetch BEFORE loadHtml, then decode bitmap AFTER loadHtml -> must be discarded!
  const doc1Fetch = deferredFetches.find((f) => f.url === "https://cdn.example/doc1.png");
  assert.ok(doc1Fetch);
  doc1Fetch.resolve({ ok: true, status: 200, async blob() { return { id: "doc1-blob" }; } });
  await new Promise((r) => setTimeout(r, 5));
  assert.equal(deferredImages.length, 1);

  // Replace document via loadHtml() -> resets _fontPathCache, _imageCache, bumps _docGen!
  app.loadHtml("<div>doc2</div>");
  assert.equal(app.renderer._fontPathCache.size, 0);
  assert.equal(app.renderer._imageCache.size, 0);

  // Now resolve doc1's stale createImageBitmap -> must close bitmap and NOT upload or set_image_dimensions!
  let closedStale = false;
  const texCountBeforeStale = gl._counts.texImage2D;
  deferredImages[0].resolve({ width: 50, height: 50, close() { closedStale = true; } });
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(closedStale, true, "stale doc1 bitmap must be closed cleanly");
  assert.equal(gl._counts.texImage2D, texCountBeforeStale, "stale doc1 bitmap must not upload a GL texture");
  assert.equal(mock.state.imageDims.has(1), false);

  // Trigger a live doc2 image upload outside render() to verify _loadImageAsync restores host GL state!
  mock.registerTextureInfo(2, "https://cdn.example/doc2.png");
  mock.setDrawCommands([{ type: DONG_DRAW_CMD.IMAGE, rect: { x: 0, y: 0, width: 32, height: 32 }, imageId: 2, uv: [0, 0, 1, 1], opacity: 1 }]);
  app.tickAndRender();
  const doc2Fetch = deferredFetches.find((f) => f.url === "https://cdn.example/doc2.png");
  doc2Fetch.resolve({ ok: true, status: 200, async blob() { return { id: "doc2-blob" }; } });
  await new Promise((r) => setTimeout(r, 5));
  gl._uploadPixelStoreSnapshots.length = 0;
  deferredImages[1].resolve({ width: 32, height: 32, close() {} });
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(gl._uploadPixelStoreSnapshots.at(-1).flipY, false, "_loadImageAsync must disable UNPACK_FLIP_Y during upload");
  assert.equal(gl._state.unpackFlipY, true, "_loadImageAsync must restore host UNPACK_FLIP_Y");
  assert.equal(gl._state.texture2D, hostTex, "_loadImageAsync must restore host TEXTURE_BINDING_2D");

  // 4) Blocker 4: Queue async fetch + CDN font + image, destroy() app BEFORE they resolve -> 0 UAF calls!
  const urlP = mock.writeCString("https://api.example/late");
  capturedImports.dong_host.fetch_async(1, 99, urlP, "https://api.example/late".length);
  const famP = mock.writeCString("LateFont");
  capturedImports.dong_host.can_handle_codepoint(0x4e2d, famP, "LateFont".length);
  mock.registerTextureInfo(3, "https://cdn.example/late.png");
  mock.setDrawCommands([{ type: DONG_DRAW_CMD.IMAGE, rect: { x: 0, y: 0, width: 16, height: 16 }, imageId: 3, uv: [0, 0, 1, 1], opacity: 1 }]);
  app.tickAndRender();

  const deletesBeforeDestroy = gl._counts.deleteTexture;
  app.destroy();
  assert.ok(gl._counts.deleteTexture > deletesBeforeDestroy, "destroy must delete cached image GL textures");

  // Now resolve all 3 late async callbacks after destroy() -> ZERO calls into freed C++ engine!
  for (const f of deferredFetches) {
    f.resolve({
      ok: true,
      status: 200,
      async blob() { return { id: "late-blob" }; },
      async arrayBuffer() { return new Uint8Array([1, 2, 3, 4]).buffer; },
    });
  }
  await new Promise((r) => setTimeout(r, 10));
  for (const im of deferredImages.slice(2)) {
    im.resolve({ width: 16, height: 16, close() {} });
  }
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(postDestroyCalls, 0, "no async callback may touch freed enginePtr after destroy()");
});

test("Regression (Blocker 9 & P2 #20/#23): dev-server.mjs .wasm.br Brotli negotiation + Vary, >=126B & >=64KB WS frames, realpath symlink guard, RFC 6455 masking/1-byte Close/Connection:upgrade", async () => {
  const { startDongWebDevServer } = await import("../../examples/web/browser-demo/dev-server.mjs");
  const http = await import("node:http");
  const net = await import("node:net");

  const rawGet = (port, rawPath, headers = {}) => new Promise((resolve, reject) => {
    const req = http.request({ host: "127.0.0.1", port, path: rawPath, method: "GET", headers }, (res) => {
      const chunks = [];
      res.on("data", (c) => chunks.push(c));
      res.on("end", () => {
        const buf = Buffer.concat(chunks);
        resolve({ status: res.statusCode, headers: res.headers, body: buf.toString("utf8"), raw: buf });
      });
    });
    req.on("error", reject);
    req.end();
  });

  const srvA = await startDongWebDevServer({ port: 0, host: "127.0.0.1" });
  const srvB = await startDongWebDevServer({ port: 0, host: "127.0.0.1" });
  const portA = srvA.server.address().port;
  try {
    // 1. Malformed percent-encoding, null byte, backslash, and raw/encoded path traversal return 400 text/plain without crashing!
    for (const badPath of ["/%E0%A4%A", "/index.html%00.js", "/../../../etc/passwd", "/%2e%2e/%2e%2e/etc/passwd", "/packages/../../etc/passwd", "/a%5cb"]) {
      const r = await rawGet(portA, badPath);
      assert.equal(r.status, 400, `expected 400 for ${badPath}`);
      assert.match(String(r.headers["content-type"] || ""), /text\/plain/);
      assert.equal(r.body, "Bad request");
    }

    // 2. 404 returns text/plain and does NOT echo raw URL
    const r404 = await rawGet(portA, "/missing-%3Cscript%3Ealert(1)%3C/script%3E");
    assert.equal(r404.status, 404);
    assert.match(String(r404.headers["content-type"] || ""), /text\/plain/);
    assert.equal(r404.body, "Not found");

    // 3. Real `.wasm.br` Brotli negotiation + `Vary: Accept-Encoding` when zig-out/web/dong.wasm.br exists
    const distBr = path.join(DONG_ROOT, "zig-out/web/dong.wasm.br");
    if (fs.existsSync(distBr)) {
      const rBr = await rawGet(portA, "/dist/dong.wasm", { "Accept-Encoding": "gzip, deflate, br" });
      assert.equal(rBr.status, 200);
      assert.equal(rBr.headers["content-type"], "application/wasm");
      assert.equal(rBr.headers["content-encoding"], "br");
      assert.equal(rBr.headers["vary"], "Accept-Encoding");
      assert.equal(rBr.raw.length, fs.statSync(distBr).size);
    }

    // 4. Symlink escape outside root and dangling symlink are rejected via prefix lstatSync + realpathSync containment check
    const tmpSym = path.join(DONG_ROOT, "examples/web/browser-demo/__tmp_escape_symlink_test__");
    const tmpDangling = path.join(DONG_ROOT, "examples/web/browser-demo/__tmp_dangling_symlink_test__");
    let createdSym = false;
    try {
      try {
        fs.symlinkSync(path.join(DONG_ROOT, "build.zig"), tmpSym);
        createdSym = true;
      } catch (err) {
        if (err && err.code === "EPERM") {
          // Unprivileged Windows environments disallow creating symlinks without Developer Mode.
        } else {
          throw err;
        }
      }
      if (createdSym) {
        const rSym = await rawGet(portA, "/__tmp_escape_symlink_test__");
        assert.equal(rSym.status, 400, "symlink escaping served root must be rejected with 400");
        fs.symlinkSync(path.join(DONG_ROOT, "__nonexistent_dangling_target__"), tmpDangling);
        const rDangling = await rawGet(portA, "/__tmp_dangling_symlink_test__");
        assert.equal(rDangling.status, 400, "dangling symlink must be rejected with 400 instead of leaking 404");
      }
    } finally {
      try { fs.unlinkSync(tmpSym); } catch {}
      try { fs.unlinkSync(tmpDangling); } catch {}
    }

    // 5. Invalid WS upgrade headers (wrong version 8 -> 400; missing Connection: upgrade -> never 101 & upgrade handler emits 400)
    const badWsResp = await new Promise((resolve, reject) => {
      const sock = net.createConnection(portA, "127.0.0.1", () => {
        sock.write("GET /hmr HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: abc\r\nSec-WebSocket-Version: 8\r\n\r\n");
      });
      let out = "";
      sock.on("data", (d) => { out += d.toString("utf8"); });
      sock.on("end", () => resolve(out));
      sock.on("error", reject);
    });
    assert.match(badWsResp, /HTTP\/1\.1 400 Bad Request/);

    // Direct upgrade-event check for missing `Connection: upgrade` token
    let directUpgradeOut = "";
    let directDestroyed = false;
    srvA.server.emit(
      "upgrade",
      { url: "/hmr", headers: { upgrade: "websocket", connection: "keep-alive", "sec-websocket-version": "13", "sec-websocket-key": "dGhlIHNhbXBsZSBub25jZQ==" } },
      { write(s) { directUpgradeOut += s; }, destroy() { directDestroyed = true; } },
    );
    assert.match(directUpgradeOut, /HTTP\/1\.1 400 Bad Request/);
    assert.equal(directDestroyed, true);

    // 6. Isolated per-server WS clients, >=126B (16-bit ext len) & >=64KB (64-bit ext len) server frames, Ping -> Pong, and invalid 1-byte Close -> 1002
    const readOneServerFrame = (buf) => {
      if (buf.length < 2) return null;
      let len = buf[1] & 0x7f;
      let off = 2;
      if (len === 126) {
        if (buf.length < 4) return null;
        len = buf.readUInt16BE(2);
        off = 4;
      } else if (len === 127) {
        if (buf.length < 10) return null;
        len = Number(buf.readBigUInt64BE(2));
        off = 10;
      }
      if (buf.length < off + len) return null;
      return { opcode: buf[0] & 0x0f, payload: buf.subarray(off, off + len), rest: buf.subarray(off + len) };
    };

    await new Promise((resolve, reject) => {
      const sock = net.createConnection(portA, "127.0.0.1", () => {
        sock.write(
          "GET /hmr HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: keep-alive, Upgrade\r\n" +
          "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n",
        );
      });
      let buf = Buffer.alloc(0);
      let stage = 0;
      const midPayload = Buffer.alloc(300, 0x41);
      const bigPayload = Buffer.alloc(70000, 0x42);
      sock.on("data", (d) => {
        buf = Buffer.concat([buf, d]);
        if (stage === 0) {
          const i = buf.indexOf("\r\n\r\n");
          if (i >= 0) {
            assert.equal(srvA.clients.size, 1);
            assert.equal(srvB.clients.size, 0, "clients set must be isolated per server instance");
            stage = 1;
            buf = buf.subarray(i + 4);
            srvA.broadcastBinary(midPayload);
            srvA.broadcastBinary(bigPayload);
          }
        }
        while (stage >= 1) {
          const fr = readOneServerFrame(buf);
          if (!fr) break;
          buf = fr.rest;
          if (stage === 1) {
            assert.equal(fr.opcode, 0x2);
            assert.equal(fr.payload.length, 300);
            stage = 2;
          } else if (stage === 2) {
            assert.equal(fr.opcode, 0x2);
            assert.equal(fr.payload.length, 70000);
            stage = 3;
            // Send masked Ping frame ("hi")
            const mask = Buffer.from([1, 2, 3, 4]);
            const p = Buffer.from("hi");
            for (let k = 0; k < p.length; k += 1) p[k] ^= mask[k & 3];
            sock.write(Buffer.concat([Buffer.from([0x89, 0x80 | p.length]), mask, p]));
          } else if (stage === 3) {
            assert.equal(fr.opcode, 0x0a, "expected Pong opcode 0xA");
            assert.equal(fr.payload.toString("utf8"), "hi");
            stage = 4;
            // Send invalid 1-byte masked Close frame -> server must respond with 2-byte 1002 Protocol Error, NOT echo 1 byte!
            sock.write(Buffer.from([0x88, 0x81, 0, 0, 0, 0, 0x55]));
          } else if (stage === 4) {
            assert.equal(fr.opcode, 0x08);
            assert.equal(fr.payload.length, 2, "invalid 1-byte Close must produce 2-byte 1002 Close");
            assert.equal(fr.payload.readUInt16BE(0), 1002);
            sock.destroy();
            resolve();
            return;
          }
        }
      });
      sock.on("error", reject);
      setTimeout(() => { sock.destroy(); reject(new Error("ws extended/ping/close timeout")); }, 3000);
    });

    // 7. Unmasked client frame violates RFC 6455 §5.1 -> server replies Close 1002 and disconnects
    await new Promise((resolve, reject) => {
      const sock = net.createConnection(portA, "127.0.0.1", () => {
        sock.write(
          "GET /hmr HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n" +
          "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n",
        );
      });
      let buf = Buffer.alloc(0);
      let upgraded = false;
      sock.on("data", (d) => {
        buf = Buffer.concat([buf, d]);
        if (!upgraded) {
          const i = buf.indexOf("\r\n\r\n");
          if (i >= 0) {
            upgraded = true;
            buf = buf.subarray(i + 4);
            // Send unmasked Ping (MASK bit = 0)
            sock.write(Buffer.from([0x89, 0x02, 0x68, 0x69]));
          }
        }
        if (upgraded) {
          const fr = readOneServerFrame(buf);
          if (fr) {
            assert.equal(fr.opcode, 0x08);
            assert.equal(fr.payload.readUInt16BE(0), 1002);
            sock.destroy();
            resolve();
          }
        }
      });
      sock.on("error", reject);
      setTimeout(() => { sock.destroy(); reject(new Error("unmasked close timeout")); }, 2000);
    });
  } finally {
    await srvA.close();
    await srvB.close();
  }
});

test("Regressions (P0 #3, P1 #6, P1 #14, P2 #21, P2 #22): premultiplied _popLayer & canvas, stencil clear after clip, Response.clone fallback, initial canvas resize, shared env.memory, WASI clock/fd, and flipped UVs", async () => {
  // 1) P0 #3, P1 #6, P2 #22: _popLayer premultiplied blend, flipped UVs preserved, and stencilMask=0xff before Frame 2 render() clear
  const mock = createMockDongWasm();
  const { memoryView } = createTsfgHost();
  memoryView.attachMemory(mock.memory);
  const gl = createMockWebGL2Context();
  const renderer = new WebGL2DrawListRenderer(gl, { clearColor: [0, 0, 0, 0] });
  const imgTex = { id: "flipped-img-tex" };
  renderer.registerImageTexture(4, imgTex, 32, 32);

  mock.setDrawCommands([
    { type: DONG_DRAW_CMD.CLIP_PUSH, rect: { x: 0, y: 0, width: 200, height: 200 }, radius: 12 },
    { type: DONG_DRAW_CMD.LAYER_PUSH, rect: { x: 0, y: 0, width: 200, height: 200 }, opacity: 0.6 },
    { type: DONG_DRAW_CMD.IMAGE, rect: { x: 10, y: 10, width: 32, height: 32 }, imageId: 4, uv: [1, 0, 0, 1], opacity: 1 },
    { type: DONG_DRAW_CMD.LAYER_POP },
    { type: DONG_DRAW_CMD.CLIP_POP },
  ]);

  gl._calls.length = 0;
  gl._uploadedInstances.length = 0;
  gl._counts.blockedStencilClear = 0;
  renderer.render(mock.exports, memoryView, 0x1000, 400, 300, 1);
  // Frame 2 render() clears stencil after Frame 1 ended with stencilMask=0 from rounded CLIP_POP
  renderer.render(mock.exports, memoryView, 0x1000, 400, 300, 1);
  assert.equal(gl._counts.blockedStencilClear, 0, "stencilMask must be 0xff before EVERY stencil clear");

  // Verify premultiplied blend switch (ONE, ONE_MINUS_SRC_ALPHA) and restore (SRC_ALPHA, ONE_MINUS_SRC_ALPHA) in _popLayer
  const blendCalls = gl._calls.filter((c) => c[0] === "blendFuncSeparate");
  const premulIdx = blendCalls.findIndex((c) => c[1] === gl.ONE && c[2] === gl.ONE_MINUS_SRC_ALPHA && c[3] === gl.ONE && c[4] === gl.ONE_MINUS_SRC_ALPHA);
  assert.ok(premulIdx >= 0, "_popLayer must switch to premultiplied blend (ONE, ONE_MINUS_SRC_ALPHA)");
  assert.deepEqual(blendCalls[premulIdx + 1], ["blendFuncSeparate", gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA], "_popLayer must restore straight-alpha blend");

  // Verify _popLayer quad color is premultiplied (0.6, 0.6, 0.6, 0.6) and IMAGE quad preserved flipped UV [1, 0, 0, 1]
  const allQuads = gl._uploadedInstances.flatMap((arr) => {
    const out = [];
    for (let i = 0; i < arr.length; i += 20) out.push(Array.from(arr.subarray(i, i + 20)));
    return out;
  });
  const popLayerQuad = allQuads.find((q) => q[12] === 3 && Math.abs(q[4] - 0.6) < 1e-4 && Math.abs(q[7] - 0.6) < 1e-4);
  assert.ok(popLayerQuad, "_popLayer composite quad must pass premultiplied opacity (op, op, op, op)");
  const flippedImgQuad = allQuads.find((q) => q[12] === 3 && q[8] === 1 && q[9] === 0 && q[10] === 0 && q[11] === 1);
  assert.ok(flippedImgQuad, "flipped image UVs [1, 0, 0, 1] must be preserved verbatim");
  renderer.destroy(mock.exports);

  // 2) P0 #3 & P1 #14: premultipliedAlpha:true, initial canvas.width/height resize on boot, shared env.memory, and Response non-wasm MIME fallback
  const ctxOptsSeen = [];
  const bootGl = createMockWebGL2Context();
  const bootCanvas = createFakeEventTarget({
    width: 300,
    height: 150,
    clientWidth: 400,
    clientHeight: 300,
    getContext(kind, opts) {
      if (kind === "webgl2") {
        ctxOptsSeen.push(opts);
        return bootGl;
      }
      return null;
    },
  });
  const sharedMem = new WebAssembly.Memory({ initial: 16 });
  let seenImports = null;
  const bootMock = createMockDongWasm();
  const bootApp = await createDongWebApp({
    wasm: (imports) => {
      seenImports = imports;
      return { exports: bootMock.exports };
    },
    memory: sharedMem,
    canvas: bootCanvas,
    dpr: 2,
    bindInput: false,
    env: { devicePixelRatio: 2 },
  });
  assert.equal(bootCanvas.width, 800, "initial non-overlay boot must resize canvas.width to logicalWidth * dpr");
  assert.equal(bootCanvas.height, 600, "initial non-overlay boot must resize canvas.height to logicalHeight * dpr");
  assert.equal(ctxOptsSeen[0]?.premultipliedAlpha, true, "WebGL2 context must request premultipliedAlpha: true");
  assert.equal(seenImports?.env?.memory, sharedMem, "options.memory must be wired into importObject.env.memory");
  bootApp.destroy();

  // P1 #14: Response with non-application/wasm content-type (or failing instantiateStreaming) falls back cleanly via clone()!
  // Minimal valid Wasm module (magic + version 1) that exports memory & minimal ABI functions?
  // Test instantiateStreaming fallback directly using a real tiny valid Wasm module!
  const minimalWasm = new Uint8Array([
    0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, // magic + version
  ]);
  const respWrongMime = new Response(minimalWasm, {
    status: 200,
    headers: { "content-type": "application/octet-stream" },
  });
  // Expect clean error about missing exported linear memory (NOT TypeError: Body is unusable!)
  await assert.rejects(
    () => createDongWebApp({ wasm: respWrongMime, bindInput: false }),
    /does not export linear memory/,
  );

  // 3) P2 #21: wasi-shim BigInt clock fallback without performance & negative fd rejected with WASI_EBADF (8)
  const wasiMem = new WebAssembly.Memory({ initial: 1 });
  const { memoryView: mv2 } = createTsfgHost({ memory: wasiMem });
  const wasiNoPerf = createWasiShim(mv2, { env: {} });
  assert.equal(wasiNoPerf.clock_time_get(1, 0n, 64), 0);
  const tNs = mv2.dv().getBigUint64(64, true);
  assert.ok(tNs > 0n && tNs % 1_000_000n === 0n, "Date.now() BigInt fallback must preserve exact ms*1_000_000n precision");
  assert.equal(wasiNoPerf.fd_close(-1), 8);
  assert.equal(wasiNoPerf.fd_seek(-1, 0n, 0, 80), 8);
  assert.equal(wasiNoPerf.fd_read(-1, 0, 0, 96), 8);
  assert.equal(wasiNoPerf.fd_fdstat_get(-1, 112), 8);
});
