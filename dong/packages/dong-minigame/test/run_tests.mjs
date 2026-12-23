// SPDX-License-Identifier: MIT
/**
 * Automated unit test suite for `@dong/minigame`.
 * Covers: built bundle import/exports, 2D transform matrix & AABB math,
 * cumulative keyboard input diff (`wx.onKeyboardInput`), WebGL2 transform stack /
 * FBO / stencil / repeating gradient uniforms, Canvas2D fallback rendering,
 * word/run text measurement cache & invalidation, clipboard bridge, fetch error
 * propagation, `dong_web_tick_dt` forwarding, and bundle size reporting.
 */

import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import zlib from "node:zlib";
import { fileURLToPath } from "node:url";
import {
  DONG_DRAW_CMD,
  DONG_DRAW_FLAG,
  DONG_KEY,
  IDENTITY_MATRIX,
  createDongMinigameApp,
  createMinigameHostImports,
  diffCumulativeInput,
  multiplyMatrix2d,
  transformRectAabb,
  validateStaticWasmPath,
} from "../src/index.mjs";

const PKG_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const BUNDLE_PATH = path.join(PKG_ROOT, "src", "index.mjs");
const LAYOUT_HEADER = [3, 32, 288, 0, 4, 8, 24, 40, 56, 60, 64, 68, 72, 76, 92, 96];

let passed = 0;
async function test(name, fn) {
  await fn();
  passed += 1;
  console.log(`  PASS: ${name}`);
}

function writeCmd(dv, base, spec) {
  dv.setUint32(base + 0, spec.type, true);
  dv.setUint32(base + 4, spec.flags || 0, true);
  const r = spec.rect || [0, 0, 100, 50];
  for (let i = 0; i < 4; i += 1) dv.setFloat32(base + 8 + i * 4, r[i], true);
  const c = spec.color || [1, 0, 0, 1];
  for (let i = 0; i < 4; i += 1) dv.setFloat32(base + 24 + i * 4, c[i], true);
  const rad = spec.radii || [0, 0, 0, 0];
  for (let i = 0; i < 4; i += 1) dv.setFloat32(base + 40 + i * 4, rad[i], true);
  dv.setFloat32(base + 56, spec.strokeWidth || 0, true);
  dv.setFloat32(base + 60, spec.blur || 0, true);
  dv.setFloat32(base + 64, spec.spread || 0, true);
  dv.setFloat32(base + 68, spec.opacity ?? 1, true);
  dv.setUint32(base + 72, spec.imageId || 0, true);
  const uv = spec.uv || [0, 0, 0, 0];
  for (let i = 0; i < 4; i += 1) dv.setFloat32(base + 76 + i * 4, uv[i], true);
  dv.setUint32(base + 92, spec.glyphOffset || 0, true);
  dv.setUint32(base + 96, spec.glyphCount || 0, true);
  dv.setFloat32(base + 100, spec.gradientAngle || 0, true);
  dv.setFloat32(base + 104, spec.gradCx ?? 0.5, true);
  dv.setFloat32(base + 108, spec.gradCy ?? 0.5, true);
  dv.setFloat32(base + 112, spec.gradRx ?? 0.5, true);
  dv.setFloat32(base + 116, spec.gradRy ?? 0.5, true);
  dv.setUint32(base + 120, spec.stopOffset || 0, true);
  dv.setUint32(base + 124, spec.stopCount || 0, true);
  dv.setUint32(base + 128, spec.hostViewId || 0, true);
  dv.setFloat32(base + 132, spec.textFontSize || 0, true);
  dv.setFloat32(base + 136, spec.textBaselineX || 0, true);
  dv.setFloat32(base + 140, spec.textBaselineY || 0, true);
  const xf = spec.transform || [1, 0, 0, 1, 0, 0];
  for (let i = 0; i < 6; i += 1) dv.setFloat32(base + 144 + i * 4, xf[i], true);
  const nsUv = spec.nineSliceUv || [0, 0, 0, 0];
  for (let i = 0; i < 4; i += 1) dv.setFloat32(base + 168 + i * 4, nsUv[i], true);
  const nsBd = spec.nineSliceBorder || [0, 0, 0, 0];
  for (let i = 0; i < 4; i += 1) dv.setFloat32(base + 184 + i * 4, nsBd[i], true);
  dv.setFloat32(base + 200, spec.filterBlur || 0, true);
  dv.setFloat32(base + 204, spec.filterOpacity ?? 1, true);
  const mtx = spec.filterColorMtx || [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
  for (let i = 0; i < 16; i += 1) dv.setFloat32(base + 208 + i * 4, mtx[i], true);
  dv.setUint32(base + 272, spec.videoId || 0, true);
}

function makeFakeWasm(cmds = [], stops = []) {
  const mem = new WebAssembly.Memory({ initial: 2 });
  let cursor = 1024;
  const alloc = (sz) => {
    const p = cursor;
    cursor += (Math.max(1, sz) + 15) & ~15;
    return p;
  };
  const cmdPtr = alloc(Math.max(1, cmds.length) * 288);
  const stopPtr = alloc(Math.max(1, stops.length) * 20);
  const dv = new DataView(mem.buffer);
  cmds.forEach((cmd, i) => writeCmd(dv, cmdPtr + i * 288, cmd));
  stops.forEach((st, i) => {
    const p = stopPtr + i * 20;
    dv.setFloat32(p + 0, st.pos, true);
    for (let k = 0; k < 4; k += 1) dv.setFloat32(p + 4 + k * 4, st.color[k], true);
  });

  const events = [];
  const fetchResults = [];
  const readUtf8 = (ptr, len) => new TextDecoder().decode(new Uint8Array(mem.buffer, ptr, len));
  const exports = {
    memory: mem,
    dong_web_abi_version: () => 2,
    dong_web_drawlist_layout_info(ptr) {
      const d = new DataView(mem.buffer);
      LAYOUT_HEADER.forEach((v, i) => d.setUint32(ptr + i * 4, v, true));
      return LAYOUT_HEADER.length;
    },
    dong_web_alloc: alloc,
    dong_web_free: () => {},
    dong_web_create: () => 1,
    dong_web_destroy: () => {},
    dong_web_invalidate_commands: () => {},
    dong_web_register_memory_font: () => 0,
    dong_web_clear_memory_fonts: () => events.push(["clear_fonts"]),
    dong_web_load_html: () => 0,
    dong_web_tick_dt: (_eng, dt) => {
      events.push(["tick_dt", dt]);
      return 0;
    },
    dong_web_mouse_move: (_eng, x, y) => {
      events.push(["move", x, y]);
      return 0;
    },
    dong_web_mouse_button: (_eng, btn, pressed) => {
      events.push(["btn", btn, pressed]);
      return 0;
    },
    dong_web_key: (_eng, code, pressed) => {
      events.push(["key", code, pressed]);
      return 0;
    },
    dong_web_text: (_eng, ptr, len) => {
      events.push(["text", readUtf8(ptr, len)]);
      return 0;
    },
    dong_web_complete_fetch: (_eng, reqId, status, _bp, _bl, ep, el) => {
      fetchResults.push({ reqId, status, err: el ? readUtf8(ep, el) : "" });
      return 0;
    },
    dong_web_get_drawlist(_eng, ptr) {
      const d = new DataView(mem.buffer);
      d.setUint32(ptr + 0, cmdPtr, true);
      d.setUint32(ptr + 4, cmds.length, true);
      d.setUint32(ptr + 8, 0, true);
      d.setUint32(ptr + 12, 0, true);
      d.setUint32(ptr + 16, stopPtr, true);
      d.setUint32(ptr + 20, stops.length, true);
      return 0;
    },
  };
  return { mem, exports, events, fetchResults };
}

function makeMockGl() {
  const calls = [];
  let id = 1;
  const gl = {
    createProgram: () => ({ id: id++ }),
    createShader: () => ({ id: id++ }),
    shaderSource: () => {},
    compileShader: () => {},
    getShaderParameter: () => true,
    attachShader: () => {},
    deleteShader: () => {},
    bindAttribLocation: () => {},
    linkProgram: () => {},
    getProgramParameter: () => true,
    deleteProgram: () => {},
    getUniformLocation: (_p, name) => ({ name }),
    createBuffer: () => ({ id: id++ }),
    bindBuffer: () => {},
    bufferData: () => {},
    bufferSubData: () => {},
    deleteBuffer: () => {},
    createVertexArray: () => ({ id: id++ }),
    bindVertexArray: () => {},
    deleteVertexArray: () => {},
    enableVertexAttribArray: () => {},
    vertexAttribPointer: () => {},
    vertexAttribDivisor: () => {},
    pixelStorei: () => {},
    createTexture: () => {
      const tex = { id: id++ };
      calls.push(["createTexture", tex]);
      return tex;
    },
    bindTexture: (_t, tex) => calls.push(["bindTexture", tex]),
    texParameteri: () => {},
    texImage2D: () => {},
    texSubImage2D: () => {},
    copyTexSubImage2D: (...a) => calls.push(["copyTexSubImage2D", ...a]),
    deleteTexture: () => {},
    createFramebuffer: () => {
      const fb = { id: id++ };
      calls.push(["createFramebuffer", fb.id]);
      return fb;
    },
    bindFramebuffer: (_t, fb) => calls.push(["bindFramebuffer", fb ? fb.id : 0]),
    deleteFramebuffer: () => {},
    createRenderbuffer: () => ({ id: id++ }),
    bindRenderbuffer: () => {},
    renderbufferStorage: () => {},
    framebufferTexture2D: () => {},
    framebufferRenderbuffer: () => {},
    deleteRenderbuffer: () => {},
    activeTexture: () => {},
    useProgram: () => {},
    viewport: () => {},
    scissor: (...a) => calls.push(["scissor", ...a]),
    enable: (c) => calls.push(["enable", c]),
    disable: (c) => calls.push(["disable", c]),
    colorMask: () => {},
    clearColor: () => {},
    clearStencil: () => {},
    clear: () => {},
    blendFuncSeparate: () => {},
    stencilMask: () => {},
    stencilFunc: (...a) => calls.push(["stencilFunc", ...a]),
    stencilOp: (...a) => calls.push(["stencilOp", ...a]),
    uniform1i: (loc, v) => calls.push(["uniform1i", loc.name, v]),
    uniform1fv: () => {},
    uniform2f: (loc, x, y) => calls.push(["uniform2f", loc.name, x, y]),
    uniform4f: (loc, x, y, z, w) => calls.push(["uniform4f", loc.name, x, y, z, w]),
    uniform4fv: () => {},
    drawArraysInstanced: () => calls.push(["drawArraysInstanced"]),
  };
  return { gl, calls };
}

function makeMockCtx2d(measureCalls = { count: 0 }) {
  const ops = [];
  const ctx = {
    font: "",
    fillStyle: "",
    strokeStyle: "",
    lineWidth: 1,
    globalAlpha: 1,
    shadowColor: "",
    shadowBlur: 0,
    textBaseline: "",
    ops,
    save: () => ops.push(["save"]),
    restore: () => ops.push(["restore"]),
    beginPath: () => ops.push(["beginPath"]),
    closePath: () => ops.push(["closePath"]),
    rect: (...a) => ops.push(["rect", ...a]),
    moveTo: (...a) => ops.push(["moveTo", ...a]),
    lineTo: (...a) => ops.push(["lineTo", ...a]),
    arcTo: (...a) => ops.push(["arcTo", ...a]),
    clip: () => ops.push(["clip"]),
    fill: () => ops.push(["fill"]),
    stroke: () => ops.push(["stroke"]),
    fillRect: (...a) => ops.push(["fillRect", ...a]),
    clearRect: (...a) => ops.push(["clearRect", ...a]),
    setLineDash: (d) => ops.push(["setLineDash", d]),
    setTransform: (...a) => ops.push(["setTransform", ...a]),
    drawImage: (...a) => ops.push(["drawImage", a.length, ctx.globalAlpha]),
    fillText: (...a) => ops.push(["fillText", ...a]),
    createLinearGradient: () => {
      const stops = [];
      ops.push(["linearGradient", stops]);
      return { addColorStop: (p, c) => stops.push([p, c]) };
    },
    measureText: (txt) => {
      measureCalls.count += 1;
      return { width: txt.length * 8, actualBoundingBoxAscent: 12, actualBoundingBoxDescent: 4 };
    },
  };
  return ctx;
}

function makeFakeWx(ctx2d, offscreenCtx = ctx2d) {
  const handlers = new Map();
  return {
    handlers,
    onTouchStart: (fn) => handlers.set("TouchStart", fn),
    onTouchMove: (fn) => handlers.set("TouchMove", fn),
    onTouchEnd: (fn) => handlers.set("TouchEnd", fn),
    onTouchCancel: (fn) => handlers.set("TouchCancel", fn),
    onKeyboardInput: (fn) => handlers.set("KeyboardInput", fn),
    onKeyboardConfirm: (fn) => handlers.set("KeyboardConfirm", fn),
    onKeyboardComplete: (fn) => handlers.set("KeyboardComplete", fn),
    offTouchStart: () => handlers.delete("TouchStart"),
    offTouchMove: () => handlers.delete("TouchMove"),
    offTouchEnd: () => handlers.delete("TouchEnd"),
    offTouchCancel: () => handlers.delete("TouchCancel"),
    offKeyboardInput: () => handlers.delete("KeyboardInput"),
    offKeyboardConfirm: () => handlers.delete("KeyboardConfirm"),
    offKeyboardComplete: () => handlers.delete("KeyboardComplete"),
    createOffscreenCanvas: () => ({ width: 64, height: 64, getContext: () => offscreenCtx }),
    request: ({ fail }) => fail?.({ errMsg: "network timeout" }),
  };
}

console.log("@dong/minigame unit tests:");

await test("validateStaticWasmPath accepts local .wasm/.wasm.br and rejects remote/traversal paths", () => {
  assert.equal(validateStaticWasmPath("wasm/dong.wasm.br"), "wasm/dong.wasm.br");
  assert.throws(() => validateStaticWasmPath("https://evil.example/a.wasm"));
  assert.throws(() => validateStaticWasmPath("../dong.wasm"));
});

await test("multiplyMatrix2d & transformRectAabb compute exact nested affine transforms", () => {
  assert.deepEqual(multiplyMatrix2d(IDENTITY_MATRIX, IDENTITY_MATRIX), [1, 0, 0, 1, 0, 0]);
  const m = multiplyMatrix2d([1, 0, 0, 1, 10, 20], [0, 1, -1, 0, 0, 0]);
  assert.deepEqual(transformRectAabb([0, 0, 30, 10], m), [0, 20, 10, 30]);
});

await test("diffCumulativeInput computes minimal Unicode codepoint diffs without duplication", () => {
  assert.deepEqual(diffCumulativeInput("", "a"), { deleteCount: 0, insertText: "a" });
  assert.deepEqual(diffCumulativeInput("a", "ab"), { deleteCount: 0, insertText: "b" });
  assert.deepEqual(diffCumulativeInput("ab", "abc"), { deleteCount: 0, insertText: "c" });
  assert.deepEqual(diffCumulativeInput("nih", "你"), { deleteCount: 3, insertText: "你" });
  assert.deepEqual(diffCumulativeInput("a😀b", "a🎉b"), { deleteCount: 2, insertText: "🎉b" });
});

await test("WebGL2 renderer handles LAYER_PUSH transform stack, FBO group opacity, stencil rounded clip, and repeating gradients", async () => {
  const cmds = [
    { type: DONG_DRAW_CMD.LAYER_PUSH, flags: DONG_DRAW_FLAG.HAS_TRANSFORM, opacity: 1, transform: [1, 0, 0, 1, 12, 18] },
    { type: DONG_DRAW_CMD.LAYER_PUSH, flags: DONG_DRAW_FLAG.HAS_TRANSFORM, opacity: 0.6, transform: [2, 0, 0, 2, 3, 4] },
    { type: DONG_DRAW_CMD.CLIP_PUSH, rect: [0, 0, 50, 30], radii: [6, 3, 9, 2] },
    { type: DONG_DRAW_CMD.LINEAR_GRADIENT, flags: DONG_DRAW_FLAG.REPEATING, rect: [0, 0, 50, 30], radii: [6, 3, 9, 2], stopOffset: 0, stopCount: 2 },
    { type: DONG_DRAW_CMD.CLIP_POP },
    { type: DONG_DRAW_CMD.LAYER_POP },
    { type: DONG_DRAW_CMD.LAYER_POP },
  ];
  const stops = [{ pos: 0, color: [1, 0, 0, 1] }, { pos: 0.25, color: [0, 1, 0, 1] }];
  const { exports, events } = makeFakeWasm(cmds, stops);
  const { gl, calls } = makeMockGl();
  const wx = makeFakeWx(makeMockCtx2d());
  const app = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports }) }, wx },
    canvas: { width: 375, height: 667, getContext: (k) => (k === "webgl2" ? gl : null) },
    width: 375,
    height: 667,
  });

  const { stats } = app.tickAndRender(24.5);
  assert.equal(stats.layerCount, 2);
  assert.equal(stats.gradientDraws, 1);
  assert.equal(calls.filter((c) => c[0] === "createFramebuffer").length, 1);
  assert.ok(calls.some((c) => c[0] === "uniform4f" && c[1] === "T0" && c[2] === 2 && c[5] === 2));
  assert.ok(calls.some((c) => c[0] === "uniform2f" && c[1] === "T1" && c[2] === 15 && c[3] === 22));
  assert.ok(calls.some((c) => c[0] === "uniform1i" && c[1] === "R" && c[2] === 1));
  assert.deepEqual(events[0], ["tick_dt", 24.5]);
  app.destroy();
});

await test("wx.onKeyboardInput cumulative string diffs cleanly without producing 'aababc'", async () => {
  const { exports, events } = makeFakeWasm();
  const wx = makeFakeWx(makeMockCtx2d());
  const app = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports }) }, wx },
    canvas: { width: 375, height: 667, getContext: () => null },
  });

  let buffer = "";
  const applyToSim = () => {
    buffer = "";
    for (const ev of events) {
      if (ev[0] === "text") buffer += ev[1];
      else if (ev[0] === "key" && ev[1] === DONG_KEY.BACKSPACE && ev[2] === 1) {
        const cps = Array.from(buffer);
        cps.pop();
        buffer = cps.join("");
      }
    }
  };

  wx.handlers.get("KeyboardInput")({ value: "a" });
  wx.handlers.get("KeyboardInput")({ value: "ab" });
  wx.handlers.get("KeyboardInput")({ value: "abc" });
  applyToSim();
  assert.equal(buffer, "abc");

  wx.handlers.get("KeyboardInput")({ value: "a你" });
  applyToSim();
  assert.equal(buffer, "a你");

  wx.handlers.get("KeyboardConfirm")({ value: "a你" });
  applyToSim();
  assert.equal(buffer, "a你");
  assert.ok(events.some((e) => e[0] === "key" && e[1] === DONG_KEY.ENTER));

  wx.handlers.get("TouchStart")({ changedTouches: [{ clientX: 20, clientY: 30 }] });
  wx.handlers.get("TouchEnd")({ changedTouches: [{ clientX: 20, clientY: 30 }] });
  assert.ok(events.some((e) => e[0] === "btn" && e[1] === 0 && e[2] === 1));
  assert.ok(events.some((e) => e[0] === "btn" && e[1] === 0 && e[2] === 0));
  assert.ok(!events.some((e) => e[0] === "btn" && e[1] === 1));
  app.destroy();
});

await test("Canvas2D fallback renders rects, rounded borders, repeating gradients, and offscreen opacity layers", async () => {
  const cmds = [
    { type: DONG_DRAW_CMD.RECT, rect: [0, 0, 100, 40], color: [0.1, 0.2, 0.3, 1] },
    { type: DONG_DRAW_CMD.LAYER_PUSH, flags: DONG_DRAW_FLAG.HAS_TRANSFORM, opacity: 0.5, transform: [1, 0, 0, 1, 8, 12] },
    { type: DONG_DRAW_CMD.ROUNDED_RECT, flags: DONG_DRAW_FLAG.BORDER_DASHED, rect: [0, 0, 60, 30], radii: [8, 4, 2, 6], strokeWidth: 2, color: [1, 1, 1, 1] },
    { type: DONG_DRAW_CMD.LINEAR_GRADIENT, flags: DONG_DRAW_FLAG.REPEATING, rect: [0, 0, 60, 30], radii: [8, 4, 2, 6], stopOffset: 0, stopCount: 2 },
    { type: DONG_DRAW_CMD.LAYER_POP },
  ];
  const stops = [{ pos: 0, color: [1, 0, 0, 1] }, { pos: 0.25, color: [0, 0, 1, 1] }];
  const { exports } = makeFakeWasm(cmds, stops);
  const mainCtx = makeMockCtx2d();
  const offCtx = makeMockCtx2d();
  const wx = makeFakeWx(mainCtx, offCtx);
  const app = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports }) }, wx },
    canvas: { width: 320, height: 240, getContext: (k) => (k === "2d" ? mainCtx : null) },
    width: 320,
    height: 240,
  });

  const { stats } = app.tickAndRender(16);
  assert.equal(stats.backend, "canvas2d");
  assert.equal(stats.layerCount, 1);
  assert.equal(stats.gradientDraws, 1);
  assert.ok(offCtx.ops.some((op) => op[0] === "setTransform" && op[5] === 8 && op[6] === 12));
  assert.ok(offCtx.ops.some((op) => op[0] === "setLineDash" && op[1].length === 2));
  assert.ok(offCtx.ops.some((op) => op[0] === "linearGradient" && op[1].length > 2));
  assert.ok(mainCtx.ops.some((op) => op[0] === "drawImage" && op[2] === 0.5));
  app.destroy();
});

await test("text_measure LRU cache hits, invalidates on registerFont, clipboard works, and fetch propagates error", async () => {
  const measureCalls = { count: 0 };
  const ctx = makeMockCtx2d(measureCalls);
  const wx = makeFakeWx(ctx);
  const { exports, fetchResults } = makeFakeWasm();
  const host = createMinigameHostImports({ env: { wx }, runtimeApi: wx });
  host.attachMemory(exports.memory);
  host._[16](exports, 1, null);

  const enc = new TextEncoder();
  const write = (ptr, str) => {
    const b = enc.encode(str);
    new Uint8Array(exports.memory.buffer).set(b, ptr);
    return b.length;
  };
  const tl = write(100, "Hello");
  const fl = write(200, "sans-serif");
  assert.equal(host.imports.dong_host.text_measure(100, tl, 200, fl, 400, 0, 16, 320), 1);
  assert.equal(host.imports.dong_host.text_measure(100, tl, 200, fl, 400, 0, 16, 320), 1);
  assert.equal(measureCalls.count, 1);
  assert.equal(host.fontStats.measureCacheMisses, 1);
  assert.equal(host.fontStats.measureCacheHits, 1);

  host.clearMeasureCache();
  assert.equal(host.imports.dong_host.text_measure(100, tl, 200, fl, 400, 0, 16, 320), 1);
  assert.equal(measureCalls.count, 2);

  const cl = write(400, "clip-data");
  assert.equal(host.imports.dong_host.clipboard_set_text(400, cl), 1);
  assert.equal(host.imports.dong_host.clipboard_has_text(), 1);
  assert.equal(host.imports.dong_host.clipboard_get_text(500, 504), 1);

  const ul = write(600, "https://cdn.example/missing");
  host.imports.dong_host.fetch_async(0, 77, 600, ul);
  await host.flushPending();
  assert.equal(fetchResults.length, 1);
  assert.equal(fetchResults[0].status, 0);
  assert.match(fetchResults[0].err, /network timeout/);
});

await test("Canvas2D fallback distinguishes DONG_GLYPH_V2_HOST_CODEPOINT (flags & 2) from HarfBuzz glyph indices (flags == 0) and tints monochrome glyphs", async () => {
  const cmds = [{
    type: DONG_DRAW_CMD.TEXT,
    rect: [0, 0, 100, 24],
    color: [17 / 255, 34 / 255, 51 / 255, 1],
    glyphOffset: 0,
    glyphCount: 2,
    textFontSize: 16,
    textBaselineX: 4,
    textBaselineY: 20,
  }];
  const { mem, exports } = makeFakeWasm(cmds);
  const glyphPtr = 4096;
  const dv = new DataView(mem.buffer);
  // Glyph 0: HarfBuzz index 36 (flags=0; must NOT call fillText('$'))
  dv.setUint32(glyphPtr + 0, 36, true);
  dv.setFloat32(glyphPtr + 4, 0, true);
  dv.setFloat32(glyphPtr + 8, 0, true);
  dv.setUint32(glyphPtr + 12, 1, true);
  dv.setUint32(glyphPtr + 16, 1000, true);
  dv.setUint32(glyphPtr + 20, 0, true);
  // Glyph 1: host codepoint 'A' (65, flags=2 = DONG_GLYPH_V2_HOST_CODEPOINT)
  dv.setUint32(glyphPtr + 24, 65, true);
  dv.setFloat32(glyphPtr + 28, 12, true);
  dv.setFloat32(glyphPtr + 32, 0, true);
  dv.setUint32(glyphPtr + 36, 2, true);
  dv.setUint32(glyphPtr + 40, 0, true);
  dv.setUint32(glyphPtr + 44, 2, true);
  const origGetDl = exports.dong_web_get_drawlist;
  exports.dong_web_get_drawlist = (eng, ptr) => {
    origGetDl(eng, ptr);
    const d = new DataView(mem.buffer);
    d.setUint32(ptr + 8, glyphPtr, true);
    d.setUint32(ptr + 12, 2, true);
    return 0;
  };
  let rasterCalls = 0;
  exports.dong_web_rasterize_glyph = (_eng, _fid, gid, _px, outPx, _cap, outInfo) => {
    rasterCalls += 1;
    assert.equal(gid, 36);
    new Uint8Array(mem.buffer)[outPx] = 180;
    const d = new DataView(mem.buffer);
    d.setUint32(outInfo + 0, 1, true);
    d.setUint32(outInfo + 4, 1, true);
    d.setInt32(outInfo + 8, 0, true);
    d.setInt32(outInfo + 12, 10, true);
    d.setUint32(outInfo + 20, 0, true);
    d.setUint32(outInfo + 24, 1, true);
    d.setUint32(outInfo + 28, 16, true);
    return 1;
  };
  const putPixels = [];
  const offCtx = makeMockCtx2d();
  offCtx.createImageData = (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) });
  offCtx.putImageData = (img) => putPixels.push(Array.from(img.data));
  const mainCtx = makeMockCtx2d();
  const wx = makeFakeWx(mainCtx, offCtx);
  const app = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports }) }, wx },
    canvas: { width: 200, height: 100, getContext: (k) => (k === "2d" ? mainCtx : null) },
    width: 200,
    height: 100,
  });
  const { stats } = app.tickAndRender(16);
  assert.equal(stats.textGlyphs, 2);
  assert.equal(rasterCalls, 1, "non-host HarfBuzz glyph index must rasterize via dong_web_rasterize_glyph");
  assert.deepEqual(putPixels[0], [17, 34, 51, 180], "monochrome glyph bitmap must be tinted with cmd.color");
  assert.ok(!mainCtx.ops.some((op) => op[0] === "fillText" && op[1] === "$"), "must never treat glyph index 36 as '$'");
  assert.ok(mainCtx.ops.some((op) => op[0] === "fillText" && op[1] === "A"), "HOST_CODEPOINT flag must draw 'A' via fillText");
  app.destroy();
});

await test("rastG resize, Canvas2D glyph loop, and WebGL2 image UV survive Wasm memory.grow()", async () => {
  // 1) Canvas2D multi-glyph loop where glyph 0 triggers rastG buffer grow + mem.grow(1).
  const textCmds = [{
    type: DONG_DRAW_CMD.TEXT,
    rect: [0, 0, 100, 24],
    color: [0.2, 0.4, 0.6, 1],
    glyphOffset: 0,
    glyphCount: 2,
    textFontSize: 16,
    textBaselineX: 0,
    textBaselineY: 16,
  }];
  const c2 = makeFakeWasm(textCmds);
  const gPtr = 4096;
  const cdv = new DataView(c2.mem.buffer);
  cdv.setUint32(gPtr + 0, 12, true);
  cdv.setUint32(gPtr + 12, 1, true);
  cdv.setUint32(gPtr + 16, 1000, true);
  cdv.setUint32(gPtr + 20, 0, true);
  cdv.setUint32(gPtr + 24, 66, true); // 'B'
  cdv.setFloat32(gPtr + 28, 10, true);
  cdv.setUint32(gPtr + 36, 2, true);
  cdv.setUint32(gPtr + 44, 2, true);
  const origC2Dl = c2.exports.dong_web_get_drawlist;
  c2.exports.dong_web_get_drawlist = (eng, ptr) => {
    origC2Dl(eng, ptr);
    const d = new DataView(c2.mem.buffer);
    d.setUint32(ptr + 8, gPtr, true);
    d.setUint32(ptr + 12, 2, true);
    return 0;
  };
  const origC2Alloc = c2.exports.dong_web_alloc;
  let grewOnRaster = false;
  c2.exports.dong_web_alloc = (sz) => {
    if (sz >= 40000) {
      grewOnRaster = true;
      c2.mem.grow(1);
    }
    return origC2Alloc(sz);
  };
  let rasterAttempts = 0;
  c2.exports.dong_web_rasterize_glyph = (_eng, _fid, _gid, _px, outPx, outCap, outInfo) => {
    rasterAttempts += 1;
    const d = new DataView(c2.mem.buffer);
    if (outCap < 40000) {
      d.setUint32(outInfo + 24, 40000, true);
      return 0;
    }
    new Uint8Array(c2.mem.buffer)[outPx] = 200;
    d.setUint32(outInfo + 0, 1, true);
    d.setUint32(outInfo + 4, 1, true);
    d.setInt32(outInfo + 8, 0, true);
    d.setInt32(outInfo + 12, 10, true);
    d.setUint32(outInfo + 20, 0, true);
    d.setUint32(outInfo + 24, 40000, true);
    d.setUint32(outInfo + 28, 16, true);
    return 1;
  };
  const offCtx = makeMockCtx2d();
  offCtx.createImageData = (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) });
  offCtx.putImageData = () => {};
  const mainCtx = makeMockCtx2d();
  const c2App = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports: c2.exports }) }, wx: makeFakeWx(mainCtx, offCtx) },
    canvas: { width: 200, height: 100, getContext: (k) => (k === "2d" ? mainCtx : null) },
    width: 200,
    height: 100,
  });
  const c2Stats = c2App.tickAndRender(16).stats;
  assert.equal(grewOnRaster, true);
  assert.equal(rasterAttempts, 2);
  assert.equal(c2Stats.textGlyphs, 2);
  assert.ok(mainCtx.ops.some((op) => op[0] === "fillText" && op[1] === "B"), "glyph 1 must survive mem.grow() during glyph 0");
  c2App.destroy();

  // 2) WebGL2 image UV copy survives mem.grow(1) inside loadImg's al0(24).
  const imgCmds = [{
    type: DONG_DRAW_CMD.IMAGE,
    rect: [10, 20, 40, 30],
    color: [1, 1, 1, 1],
    opacity: 1,
    imageId: 7,
    uv: [0.25, 0.5, 0.75, 1],
  }];
  const wgl = makeFakeWasm(imgCmds);
  const pxPtr = 8192;
  new Uint8Array(wgl.mem.buffer).set([255, 0, 0, 255], pxPtr);
  const origWglAlloc = wgl.exports.dong_web_alloc;
  let grewOnTexInfo = false;
  wgl.exports.dong_web_alloc = (sz) => {
    if (sz === 24) {
      grewOnTexInfo = true;
      wgl.mem.grow(1);
    }
    return origWglAlloc(sz);
  };
  wgl.exports.dong_web_get_texture_info = (_eng, id, outPtr) => {
    if (id !== 7) return 0;
    const d = new DataView(wgl.mem.buffer);
    d.setUint32(outPtr + 0, id, true);
    d.setUint32(outPtr + 4, 1, true);
    d.setUint32(outPtr + 8, 1, true);
    d.setUint32(outPtr + 12, 0, true);
    d.setUint32(outPtr + 16, pxPtr, true);
    d.setUint32(outPtr + 20, 4, true);
    return 1;
  };
  const { gl, calls } = makeMockGl();
  let uploadedUv = null;
  const origBufSubData = gl.bufferSubData.bind(gl);
  gl.bufferSubData = (target, offset, data) => {
    if (data instanceof Float32Array && data.length >= 20 && data[0] === 10 && data[1] === 20) {
      uploadedUv = [data[8], data[9], data[10], data[11]];
    }
    return origBufSubData(target, offset, data);
  };
  const wglApp = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports: wgl.exports }) }, wx: makeFakeWx(makeMockCtx2d()) },
    canvas: { width: 200, height: 100, getContext: (k) => (k === "webgl2" ? gl : null) },
    width: 200,
    height: 100,
  });
  wglApp.tickAndRender(16);
  assert.equal(grewOnTexInfo, true);
  assert.ok(calls.some((c) => c[0] === "drawArraysInstanced"), "image quad must draw even after mem.grow(1) inside loadImg");
  assert.deepEqual(uploadedUv, [0.25, 0.5, 0.75, 1]);
  wglApp.destroy();
});

await test("ABI v3 NINE_SLICE, VIDEO_FRAME, BACKDROP_FILTER, and dashed/dotted borders work in WebGL2 and Canvas2D", async () => {
  const cmds = [
    {
      type: DONG_DRAW_CMD.NINE_SLICE,
      imageId: 9,
      rect: [10, 20, 100, 80],
      uv: [0, 0, 1, 1],
      nineSliceUv: [0.25, 0.25, 0.25, 0.25],
      nineSliceBorder: [10, 10, 10, 10],
      color: [1, 1, 1, 1],
      opacity: 1,
    },
    { type: DONG_DRAW_CMD.VIDEO_FRAME, videoId: 4, rect: [0, 100, 120, 60], opacity: 1 },
    { type: DONG_DRAW_CMD.VIDEO_FRAME, videoId: 77, rect: [130, 100, 120, 60], opacity: 0.8 },
    {
      type: DONG_DRAW_CMD.BACKDROP_FILTER,
      flags: DONG_DRAW_FLAG.COLOR_MATRIX,
      rect: [10, 10, 80, 40],
      radii: [6, 6, 6, 6],
      filterBlur: 10,
      filterOpacity: 0.9,
      filterColorMtx: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.9],
    },
    { type: DONG_DRAW_CMD.ROUNDED_RECT, flags: DONG_DRAW_FLAG.BORDER_DASHED, rect: [0, 0, 60, 30], radii: [4, 4, 4, 4], strokeWidth: 2, color: [1, 0, 0, 1] },
    { type: DONG_DRAW_CMD.ROUNDED_RECT, flags: DONG_DRAW_FLAG.BORDER_DOTTED, rect: [70, 0, 60, 30], radii: [4, 4, 4, 4], strokeWidth: 2, color: [0, 1, 0, 1] },
  ];
  const wgl = makeFakeWasm(cmds);
  const pxPtr = 8192;
  new Uint8Array(wgl.mem.buffer).set([255, 255, 255, 255], pxPtr);
  wgl.exports.dong_web_get_texture_info = (_eng, id, outPtr) => {
    if (id !== 9) return 0;
    const d = new DataView(wgl.mem.buffer);
    d.setUint32(outPtr + 0, id, true);
    d.setUint32(outPtr + 4, 1, true);
    d.setUint32(outPtr + 8, 1, true);
    d.setUint32(outPtr + 12, 0, true);
    d.setUint32(outPtr + 16, pxPtr, true);
    d.setUint32(outPtr + 20, 4, true);
    return 1;
  };
  const { gl, calls } = makeMockGl();
  const batches = [];
  const uploads = [];
  gl.bufferSubData = (_t, _o, data) => {
    const copy = new Float32Array(data);
    batches.push(copy);
    calls.push(["bufferSubData", copy]);
  };
  gl.texImage2D = (...a) => uploads.push(a);
  const wx = makeFakeWx(makeMockCtx2d());
  const wglApp = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports: wgl.exports }) }, wx },
    canvas: { width: 320, height: 240, getContext: (k) => (k === "webgl2" ? gl : null) },
    width: 320,
    height: 240,
  });
  const fakeVideo = { readyState: 4, videoWidth: 160, videoHeight: 90, currentTime: 2.0 };
  wglApp.registerVideoSource(4, fakeVideo);
  const wStats = wglApp.tickAndRender(16).stats;
  assert.equal(wStats.nineSlices, 1);
  assert.equal(wStats.videoFrames, 2);
  assert.equal(wStats.backdropFilters, 1);
  assert.ok(batches.some((b) => b.length === 9 * 20), "WebGL2 NINE_SLICE must emit 9 quads");
  assert.equal(uploads.filter((a) => a[a.length - 1] === fakeVideo).length, 1);
  const createdTex = calls.filter((c) => c[0] === "createTexture").map((c) => c[1]);
  const whiteTex = createdTex[0];
  const copyIdx = calls.findIndex((c) => c[0] === "copyTexSubImage2D");
  assert.ok(copyIdx > 0, "BACKDROP_FILTER must call copyTexSubImage2D");
  const copyCall = calls[copyIdx];
  assert.deepEqual(copyCall.slice(3), [0, 180, 0, 180, 100, 60], "BACKDROP_FILTER capture box must be padded by blur margin");
  let copyBindTex = null;
  for (let i = copyIdx - 1; i >= 0; i--) {
    if (calls[i][0] === "bindTexture") { copyBindTex = calls[i][1]; break; }
  }
  assert.ok(copyBindTex, "bindTexture before copyTexSubImage2D must bind a non-null FBO texture");
  assert.notEqual(copyBindTex, whiteTex, "bindTexture before copyTexSubImage2D must not bind the 1x1 white fallback texture");
  const mode11BufIdx = calls.findIndex((c) => c[0] === "bufferSubData" && c[1].length >= 20 && c[1][12] === 11);
  assert.ok(mode11BufIdx > 0, "BACKDROP_FILTER must upload mode-11 quad");
  let mode11DrawIdx = -1;
  for (let i = mode11BufIdx + 1; i < calls.length; i++) {
    if (calls[i][0] === "drawArraysInstanced") { mode11DrawIdx = i; break; }
  }
  assert.ok(mode11DrawIdx > mode11BufIdx, "BACKDROP_FILTER must issue mode-11 drawArraysInstanced");
  let mode11BindTex = null;
  for (let i = mode11DrawIdx - 1; i >= 0; i--) {
    if (calls[i][0] === "bindTexture") { mode11BindTex = calls[i][1]; break; }
  }
  assert.ok(mode11BindTex, "bindTexture before mode-11 drawArraysInstanced must be non-null");
  assert.notEqual(mode11BindTex, whiteTex, "bindTexture before mode-11 drawArraysInstanced must not bind the 1x1 white fallback texture");
  assert.equal(mode11BindTex, copyBindTex, "mode-11 draw must sample the captured FBO texture");
  const mode11Batch = calls[mode11BufIdx][1];
  assert.equal(mode11Batch[8], Math.fround(10 / 320));
  assert.equal(mode11Batch[9], Math.fround(230 / 240));
  assert.equal(mode11Batch[10], Math.fround(90 / 320));
  assert.equal(mode11Batch[11], Math.fround(190 / 240));
  const p1Vals = batches.flatMap((b) => {
    const out = [];
    for (let i = 0; i < b.length; i += 20) if (b[i + 12] === 1 && b[i + 14] > 0) out.push(b[i + 13]);
    return out;
  });
  assert.ok(p1Vals.includes(1), "dashed borderStyle must equal 1");
  assert.ok(p1Vals.includes(2), "dotted borderStyle must equal 2");
  wglApp.destroy();

  // Canvas2D fallback verification
  const c2Wasm = makeFakeWasm(cmds);
  c2Wasm.exports.dong_web_get_texture_info = (_eng, id, outPtr) => {
    if (id !== 9) return 0;
    const d = new DataView(c2Wasm.mem.buffer);
    d.setUint32(outPtr + 0, id, true);
    d.setUint32(outPtr + 4, 100, true);
    d.setUint32(outPtr + 8, 100, true);
    const sp = 12288;
    new Uint8Array(c2Wasm.mem.buffer).set(new TextEncoder().encode("frame.png\0"), sp);
    d.setUint32(outPtr + 12, sp, true);
    d.setUint32(outPtr + 16, 0, true);
    d.setUint32(outPtr + 20, 0, true);
    return 1;
  };
  const c2DrawArgs = [];
  const mainCtx = makeMockCtx2d();
  mainCtx.drawImage = (...a) => c2DrawArgs.push(a);
  const c2Wx = makeFakeWx(mainCtx);
  c2Wx.createImage = () => ({ width: 100, height: 100, set src(_v) { this.width = 100; this.height = 100; this.onload?.(); } });
  const c2App = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports: c2Wasm.exports }) }, wx: c2Wx },
    canvas: { width: 320, height: 240, getContext: (k) => (k === "2d" ? mainCtx : null) },
    width: 320,
    height: 240,
  });
  c2App.registerVideoSource(4, fakeVideo);
  c2App.tickAndRender(16);
  const c2Stats = c2App.tickAndRender(16).stats;
  assert.equal(c2Stats.nineSlices, 1);
  assert.equal(c2Stats.videoFrames, 2);
  assert.equal(c2Stats.backdropFilters, 1);
  assert.equal(c2DrawArgs.filter((a) => a[0] === fakeVideo).length, 2);
  assert.ok(c2DrawArgs.length >= 11, "9-slice (9 draws) + video (2 draws across 2 frames) must execute");
  c2App.destroy();
});

await test("WebGL2 & Canvas2D preserve IMAGE/NINE_SLICE non-squared alpha, color.a === 0, TEXTURE_PREMUL blend switch, premul rounded BACKDROP_FILTER, and transformed Canvas2D backdrop crop", async () => {
  const cmds = [
    { type: DONG_DRAW_CMD.IMAGE, imageId: 3, rect: [0, 0, 20, 20], color: [1, 1, 1, 1], opacity: 0.5 },
    { type: DONG_DRAW_CMD.IMAGE, imageId: 3, rect: [30, 0, 20, 20], color: [1, 1, 1, 0], opacity: 1.0 },
    { type: DONG_DRAW_CMD.IMAGE, flags: DONG_DRAW_FLAG.TEXTURE_PREMUL, imageId: 3, rect: [60, 0, 20, 20], color: [1, 0.5, 0.25, 1], opacity: 0.5 },
    {
      type: DONG_DRAW_CMD.NINE_SLICE,
      flags: DONG_DRAW_FLAG.TEXTURE_PREMUL,
      imageId: 3,
      rect: [0, 40, 60, 60],
      uv: [0, 0, 1, 1],
      nineSliceUv: [0.25, 0.25, 0.25, 0.25],
      nineSliceBorder: [10, 10, 10, 10],
      color: [1, 1, 1, 0],
      opacity: 1.0,
    },
  ];
  const wgl = makeFakeWasm(cmds);
  const pxPtr = 8192;
  new Uint8Array(wgl.mem.buffer).set([255, 255, 255, 255], pxPtr);
  wgl.exports.dong_web_get_texture_info = (_eng, id, outPtr) => {
    if (id !== 3) return 0;
    const d = new DataView(wgl.mem.buffer);
    d.setUint32(outPtr + 0, id, true);
    d.setUint32(outPtr + 4, 1, true);
    d.setUint32(outPtr + 8, 1, true);
    d.setUint32(outPtr + 12, 0, true);
    d.setUint32(outPtr + 16, pxPtr, true);
    d.setUint32(outPtr + 20, 4, true);
    return 1;
  };
  const { gl } = makeMockGl();
  const shaderSources = [];
  const blendCalls = [];
  const batches = [];
  gl.shaderSource = (_s, src) => shaderSources.push(src);
  gl.blendFuncSeparate = (...a) => blendCalls.push(a);
  gl.bufferSubData = (_t, _o, data) => batches.push(new Float32Array(data));

  const wglApp = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports: wgl.exports }) }, wx: makeFakeWx(makeMockCtx2d()) },
    canvas: { width: 200, height: 200, getContext: (k) => (k === "webgl2" ? gl : null) },
    width: 200,
    height: 200,
  });
  const fsSrc = shaderSources.find((s) => s.includes("m>10.5"));
  assert.ok(fsSrc, "minigame fragment shader must contain backdrop branch");
  assert.ok(fsSrc.includes("o*=(mr>.25?aa(sd(p,h,rd)):1.)*G.z"), "minigame BACKDROP_FILTER must multiply full RGBA under premultiplied blend");
  assert.ok(fsSrc.includes("0.,o.a)") && !fsSrc.includes("max(o.a,1.)"), "minigame BACKDROP_FILTER must clamp RGB to o.a");
  assert.ok(fsSrc.includes("w.y>.5?o.rgb*e:o.rgb"), "minigame MODE_IMAGE must premultiply RGB by rounded AA mask when TEXTURE_PREMUL is active");

  blendCalls.length = 0;
  batches.length = 0;
  wglApp.tickAndRender(16);
  const quads = batches.flatMap((b) => {
    const out = [];
    for (let i = 0; i < b.length; i += 20) out.push(Array.from(b.subarray(i, i + 20)));
    return out;
  });
  const straightHalf = quads.find((q) => q[0] === 0 && q[1] === 0);
  const straightZero = quads.find((q) => q[0] === 30 && q[1] === 0);
  const premulHalf = quads.find((q) => q[0] === 60 && q[1] === 0);
  const nsZero = quads.find((q) => q[0] === 0 && q[1] === 40);
  assert.ok(straightHalf && Math.abs(straightHalf[7] - 0.5) < 1e-5 && straightHalf[13] === 0);
  assert.ok(straightZero && straightZero[7] === 0, "minigame WebGL2 IMAGE color.a===0 must render at alpha 0");
  assert.ok(premulHalf && Math.abs(premulHalf[4] - 0.5) < 1e-5 && Math.abs(premulHalf[5] - 0.25) < 1e-5 && Math.abs(premulHalf[7] - 0.5) < 1e-5 && premulHalf[13] === 1);
  assert.ok(nsZero && nsZero[7] === 0 && nsZero[16] === 0 && nsZero[17] === 0 && nsZero[18] === 0 && nsZero[19] === 0);
  assert.ok(blendCalls.some((c) => c[0] === 1 && c[1] === 771), "minigame WebGL2 TEXTURE_PREMUL must switch blend to ONE, ONE_MINUS_SRC_ALPHA");
  assert.ok(blendCalls.some((c) => c[0] === 770 && c[1] === 771), "minigame WebGL2 TEXTURE_PREMUL must restore blend to SRC_ALPHA, ONE_MINUS_SRC_ALPHA");
  wglApp.destroy();

  // Canvas2D checks: IMAGE/NINE_SLICE alpha + transformed BACKDROP_FILTER crop
  const c2Cmds = [
    { type: DONG_DRAW_CMD.IMAGE, imageId: 3, rect: [0, 0, 20, 20], color: [1, 1, 1, 1], opacity: 0.5 },
    { type: DONG_DRAW_CMD.IMAGE, imageId: 3, rect: [30, 0, 20, 20], color: [1, 1, 1, 0], opacity: 1.0 },
    {
      type: DONG_DRAW_CMD.NINE_SLICE,
      imageId: 3,
      rect: [0, 30, 40, 40],
      uv: [0, 0, 1, 1],
      nineSliceUv: [0.25, 0.25, 0.25, 0.25],
      nineSliceBorder: [10, 10, 10, 10],
      color: [1, 1, 1, 0],
      opacity: 1.0,
    },
    { type: DONG_DRAW_CMD.LAYER_PUSH, flags: DONG_DRAW_FLAG.HAS_TRANSFORM, opacity: 1.0, transform: [1, 0, 0, 1, 30, 40] },
    { type: DONG_DRAW_CMD.BACKDROP_FILTER, rect: [10, 20, 80, 50], radii: [0, 0, 0, 0], filterBlur: 8, filterOpacity: 1 },
    { type: DONG_DRAW_CMD.LAYER_POP },
  ];
  const c2Wasm = makeFakeWasm(c2Cmds);
  c2Wasm.exports.dong_web_get_texture_info = (_eng, id, outPtr) => {
    if (id !== 3) return 0;
    const d = new DataView(c2Wasm.mem.buffer);
    d.setUint32(outPtr + 0, id, true);
    d.setUint32(outPtr + 4, 40, true);
    d.setUint32(outPtr + 8, 40, true);
    const sp = 12288;
    new Uint8Array(c2Wasm.mem.buffer).set(new TextEncoder().encode("t.png\0"), sp);
    d.setUint32(outPtr + 12, sp, true);
    d.setUint32(outPtr + 16, 0, true);
    d.setUint32(outPtr + 20, 0, true);
    return 1;
  };
  const c2Ctx = makeMockCtx2d();
  c2Ctx.filter = "none";
  c2Ctx.canvas = { width: 640, height: 480 };
  const alphaStack = [];
  const c2Draws = [];
  c2Ctx.save = () => alphaStack.push(c2Ctx.globalAlpha);
  c2Ctx.restore = () => { if (alphaStack.length) c2Ctx.globalAlpha = alphaStack.pop(); };
  c2Ctx.drawImage = (...a) => c2Draws.push({ args: a, alpha: c2Ctx.globalAlpha });
  const c2Wx = makeFakeWx(c2Ctx);
  c2Wx.createImage = () => ({ width: 40, height: 40, set src(_v) { this.width = 40; this.height = 40; this.onload?.(); } });
  const c2App = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    env: { WXWebAssembly: { instantiate: async () => ({ exports: c2Wasm.exports }) }, wx: c2Wx },
    canvas: { width: 320, height: 240, getContext: (k) => (k === "2d" ? c2Ctx : null) },
    width: 320,
    height: 240,
    dpr: 2,
  });
  c2App.tickAndRender(16);
  c2Draws.length = 0;
  c2App.tickAndRender(16);
  assert.equal(c2Draws[0].alpha, 0.5, "minigame Canvas2D IMAGE opacity=0.5 must render at 0.5");
  assert.equal(c2Draws[1].alpha, 0, "minigame Canvas2D IMAGE color.a===0 must render at 0");
  assert.equal(c2Draws[2].alpha, 0, "minigame Canvas2D NINE_SLICE color.a===0 must render at 0");
  const bdDraw = c2Draws.find((d) => d.args[0] === c2Ctx.canvas);
  assert.ok(bdDraw, "minigame Canvas2D BACKDROP_FILTER must draw from x.canvas");
  assert.deepEqual(bdDraw.args.slice(1), [80, 120, 160, 100, 10, 20, 80, 50], "minigame Canvas2D BACKDROP_FILTER must crop transformed AABB * dpr");
  c2App.destroy();
});

await test("bundle size gate (brotli < 18,500 bytes, raw < 35,500 bytes)", () => {
  const buf = fs.readFileSync(BUNDLE_PATH);
  const brotli = zlib.brotliCompressSync(buf).length;
  console.log(`    bundle size: raw=${buf.byteLength} B, brotli=${brotli} B`);
  assert.ok(brotli < 18500, `Bundle brotli size ${brotli} B exceeds 18,500 B`);
  assert.ok(buf.byteLength < 35500, `Bundle raw size ${buf.byteLength} B exceeds 35,500 B (brotli=${brotli} B)`);
});

console.log(`All ${passed} @dong/minigame tests passed.`);
