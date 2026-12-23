// SPDX-License-Identifier: MIT
/**
 * Automated unit test suite for `@dong/web`.
 * Covers: 2D affine transform stack & AABB math, WebGL2 renderer uniforms/FBO/stencil/repeating,
 * Canvas2D fallback renderer, touch button 0, IME composition non-duplication, clipboard bridge,
 * fetch error propagation, and `dong_web_tick_dt` elapsed-time forwarding.
 */

import assert from "node:assert/strict";
import {
  Canvas2DDrawListRenderer,
  DONG_DRAW_CMD,
  DONG_DRAW_FLAG,
  DONG_KEY,
  EXPECTED_DRAWLIST_LAYOUT,
  IDENTITY_TRANSFORM,
  LinearMemoryView,
  WebGL2DrawListRenderer,
  attachInputIme,
  createDongHost,
  createDongWebApp,
  multiplyTransform2d,
  transformRectAabb,
} from "../src/index.mjs";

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
  dv.setFloat32(base + 8, r[0], true);
  dv.setFloat32(base + 12, r[1], true);
  dv.setFloat32(base + 16, r[2], true);
  dv.setFloat32(base + 20, r[3], true);
  const c = spec.color || [1, 0, 0, 1];
  dv.setFloat32(base + 24, c[0], true);
  dv.setFloat32(base + 28, c[1], true);
  dv.setFloat32(base + 32, c[2], true);
  dv.setFloat32(base + 36, c[3], true);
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
  dv.setUint32(base + 276, spec.videoFormat || 0, true);
  dv.setUint32(base + 280, spec.videoColorSpace || 0, true);
  dv.setUint32(base + 284, spec.videoColorRange || 0, true);
}

function buildDrawListMemory(cmds, stops = []) {
  const mem = new WebAssembly.Memory({ initial: 2 });
  const mv = new LinearMemoryView(mem);
  let cursor = 1024;
  const alloc = (sz) => {
    const p = cursor;
    cursor += (sz + 15) & ~15;
    return p;
  };
  const cmdPtr = alloc(Math.max(1, cmds.length) * EXPECTED_DRAWLIST_LAYOUT.cmdSize);
  const stopPtr = alloc(Math.max(1, stops.length) * EXPECTED_DRAWLIST_LAYOUT.stopSize);
  const dv = mv.dv();
  cmds.forEach((cmd, idx) => writeCmd(dv, cmdPtr + idx * EXPECTED_DRAWLIST_LAYOUT.cmdSize, cmd));
  stops.forEach((st, idx) => {
    const p = stopPtr + idx * EXPECTED_DRAWLIST_LAYOUT.stopSize;
    dv.setFloat32(p + 0, st.pos, true);
    dv.setFloat32(p + 4, st.color[0], true);
    dv.setFloat32(p + 8, st.color[1], true);
    dv.setFloat32(p + 12, st.color[2], true);
    dv.setFloat32(p + 16, st.color[3], true);
  });
  const exports = {
    memory: mem,
    dong_web_alloc: alloc,
    dong_web_free: () => {},
    dong_web_get_drawlist(_ptr, outListPtr) {
      const d = mv.dv();
      d.setUint32(outListPtr + 0, cmdPtr, true);
      d.setUint32(outListPtr + 4, cmds.length, true);
      d.setUint32(outListPtr + 8, 0, true);
      d.setUint32(outListPtr + 12, 0, true);
      d.setUint32(outListPtr + 16, stopPtr, true);
      d.setUint32(outListPtr + 20, stops.length, true);
      return 0;
    },
  };
  return { exports, mv };
}

function createMockGl() {
  const calls = [];
  const uniformValues = new Map();
  let nextId = 1;
  const gl = {
    VERTEX_SHADER: 35633,
    FRAGMENT_SHADER: 35632,
    COMPILE_STATUS: 35713,
    LINK_STATUS: 35714,
    ARRAY_BUFFER: 34962,
    STATIC_DRAW: 35044,
    DYNAMIC_DRAW: 35048,
    FLOAT: 5126,
    TEXTURE_2D: 3553,
    TEXTURE0: 33984,
    RGBA: 6408,
    UNSIGNED_BYTE: 5121,
    NEAREST: 9728,
    LINEAR: 9729,
    CLAMP_TO_EDGE: 33071,
    TEXTURE_MIN_FILTER: 10241,
    TEXTURE_MAG_FILTER: 10240,
    TEXTURE_WRAP_S: 10242,
    TEXTURE_WRAP_T: 10243,
    UNPACK_ALIGNMENT: 3317,
    FRAMEBUFFER: 36160,
    RENDERBUFFER: 36161,
    DEPTH24_STENCIL8: 35056,
    COLOR_ATTACHMENT0: 36064,
    DEPTH_STENCIL_ATTACHMENT: 33306,
    COLOR_BUFFER_BIT: 16384,
    STENCIL_BUFFER_BIT: 1024,
    DEPTH_TEST: 2929,
    CULL_FACE: 2884,
    SCISSOR_TEST: 3089,
    STENCIL_TEST: 2960,
    BLEND: 3042,
    FUNC_ADD: 32774,
    SRC_ALPHA: 770,
    ONE_MINUS_SRC_ALPHA: 771,
    ONE: 1,
    TRIANGLE_STRIP: 5,
    EQUAL: 514,
    KEEP: 7680,
    INCR: 7682,
    DECR: 7683,
    createShader: () => ({ id: nextId++ }),
    shaderSource: () => {},
    compileShader: () => {},
    getShaderParameter: () => true,
    getShaderInfoLog: () => "",
    deleteShader: () => {},
    createProgram: () => ({ id: nextId++ }),
    attachShader: () => {},
    linkProgram: () => {},
    getProgramParameter: () => true,
    getProgramInfoLog: () => "",
    deleteProgram: () => {},
    getUniformLocation: (_p, name) => ({ name }),
    createBuffer: () => ({ id: nextId++ }),
    bindBuffer: () => {},
    bufferData: () => {},
    bufferSubData: () => {},
    deleteBuffer: () => {},
    createVertexArray: () => ({ id: nextId++ }),
    bindVertexArray: () => {},
    deleteVertexArray: () => {},
    enableVertexAttribArray: () => {},
    vertexAttribPointer: () => {},
    vertexAttribDivisor: () => {},
    createTexture: () => ({ id: nextId++ }),
    bindTexture: () => {},
    texImage2D: () => {},
    texSubImage2D: () => {},
    copyTexSubImage2D: (...a) => calls.push({ op: "copyTexSubImage2D", a }),
    texParameteri: () => {},
    deleteTexture: () => {},
    createFramebuffer: () => {
      const fb = { id: nextId++ };
      calls.push({ op: "createFramebuffer", fb });
      return fb;
    },
    bindFramebuffer: (_t, fb) => calls.push({ op: "bindFramebuffer", fb }),
    deleteFramebuffer: () => {},
    createRenderbuffer: () => ({ id: nextId++ }),
    bindRenderbuffer: () => {},
    renderbufferStorage: () => {},
    framebufferTexture2D: () => {},
    framebufferRenderbuffer: () => {},
    deleteRenderbuffer: () => {},
    pixelStorei: () => {},
    activeTexture: () => {},
    useProgram: () => {},
    viewport: () => {},
    scissor: (...a) => calls.push({ op: "scissor", a }),
    enable: (c) => calls.push({ op: "enable", c }),
    disable: (c) => calls.push({ op: "disable", c }),
    colorMask: () => {},
    clearColor: () => {},
    clearStencil: () => {},
    clear: () => {},
    blendEquationSeparate: () => {},
    blendFuncSeparate: () => {},
    stencilMask: () => {},
    stencilFunc: (...a) => calls.push({ op: "stencilFunc", a }),
    stencilOp: (...a) => calls.push({ op: "stencilOp", a }),
    uniform1i: (loc, v) => {
      uniformValues.set(loc.name, v);
      calls.push({ op: "uniform1i", name: loc.name, v });
    },
    uniform1f: (loc, v) => uniformValues.set(loc.name, v),
    uniform1fv: () => {},
    uniform2f: (loc, x, y) => {
      uniformValues.set(loc.name, [x, y]);
      calls.push({ op: "uniform2f", name: loc.name, v: [x, y] });
    },
    uniform4f: (loc, x, y, z, w) => {
      uniformValues.set(loc.name, [x, y, z, w]);
      calls.push({ op: "uniform4f", name: loc.name, v: [x, y, z, w] });
    },
    uniform4fv: () => {},
    drawArrays: () => calls.push({ op: "drawArrays" }),
    drawArraysInstanced: (_m, _f, _c, n) => calls.push({ op: "drawArraysInstanced", n }),
  };
  return { gl, calls, uniformValues };
}

function createMockCtx2d() {
  const ops = [];
  const gradientStub = () => {
    const stops = [];
    return {
      stops,
      addColorStop: (pos, color) => stops.push({ pos, color }),
    };
  };
  const ctx = {
    fillStyle: "",
    strokeStyle: "",
    lineWidth: 1,
    globalAlpha: 1,
    shadowColor: "",
    shadowBlur: 0,
    font: "",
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
    fill: () => ops.push(["fill", ctx.fillStyle]),
    stroke: () => ops.push(["stroke", ctx.strokeStyle, ctx.lineWidth]),
    fillRect: (...a) => ops.push(["fillRect", ...a]),
    clearRect: (...a) => ops.push(["clearRect", ...a]),
    setLineDash: (d) => ops.push(["setLineDash", d]),
    setTransform: (...a) => ops.push(["setTransform", ...a]),
    translate: (...a) => ops.push(["translate", ...a]),
    scale: (...a) => ops.push(["scale", ...a]),
    drawImage: (...a) => ops.push(["drawImage", a.length, ctx.globalAlpha]),
    fillText: (...a) => ops.push(["fillText", ...a]),
    createLinearGradient: (...a) => {
      const g = gradientStub();
      ops.push(["createLinearGradient", ...a, g.stops]);
      return g;
    },
    createRadialGradient: (...a) => {
      const g = gradientStub();
      ops.push(["createRadialGradient", ...a, g.stops]);
      return g;
    },
    createConicGradient: (...a) => {
      const g = gradientStub();
      ops.push(["createConicGradient", ...a, g.stops]);
      return g;
    },
  };
  return ctx;
}

function makeFakeElement() {
  const listeners = new Map();
  return {
    width: 400,
    height: 300,
    value: "",
    style: { cursor: "default" },
    getBoundingClientRect: () => ({ left: 0, top: 0, width: 400, height: 300 }),
    addEventListener(name, fn) {
      if (!listeners.has(name)) listeners.set(name, []);
      listeners.get(name).push(fn);
    },
    removeEventListener(name, fn) {
      const arr = listeners.get(name);
      if (arr) listeners.set(name, arr.filter((f) => f !== fn));
    },
    emit(name, evt) {
      for (const fn of listeners.get(name) || []) fn(evt);
    },
    focus() {},
  };
}

console.log("@dong/web unit tests:");

await test("multiplyTransform2d composes translate, scale, and 90-degree rotation", () => {
  assert.deepEqual(multiplyTransform2d(IDENTITY_TRANSFORM, IDENTITY_TRANSFORM), [1, 0, 0, 1, 0, 0]);
  const translate = [1, 0, 0, 1, 100, 50];
  const rot90 = [0, 1, -1, 0, 0, 0];
  const combined = multiplyTransform2d(translate, rot90);
  // rotate (10, 0) -> (0, 10), then translate -> (100, 60)
  const px = combined[0] * 10 + combined[2] * 0 + combined[4];
  const py = combined[1] * 10 + combined[3] * 0 + combined[5];
  assert.equal(px, 100);
  assert.equal(py, 60);

  const aabb = transformRectAabb({ x: 0, y: 0, width: 20, height: 10 }, combined);
  assert.deepEqual(aabb, { x: 90, y: 50, width: 10, height: 20 });
});

await test("WebGL2 renderer applies LAYER_PUSH 2D transform stack without FBO for opaque layers, allocates FBO only for opacity < 1, handles stencil & repeating gradients", () => {
  const { gl, calls } = createMockGl();
  const renderer = new WebGL2DrawListRenderer(gl, { clearColor: [0, 0, 0, 1] });
  const stops = [
    { pos: 0, color: [1, 0, 0, 1] },
    { pos: 0.25, color: [0, 0, 1, 1] },
  ];
  const cmds = [
    { type: DONG_DRAW_CMD.LAYER_PUSH, flags: DONG_DRAW_FLAG.HAS_TRANSFORM, opacity: 1.0, transform: [1, 0, 0, 1, 20, 30] },
    { type: DONG_DRAW_CMD.LAYER_PUSH, flags: DONG_DRAW_FLAG.HAS_TRANSFORM, opacity: 0.5, transform: [2, 0, 0, 2, 5, 10] },
    { type: DONG_DRAW_CMD.CLIP_PUSH, rect: [0, 0, 40, 20], radii: [8, 4, 2, 6] },
    { type: DONG_DRAW_CMD.LINEAR_GRADIENT, flags: DONG_DRAW_FLAG.REPEATING, rect: [0, 0, 40, 20], radii: [8, 4, 2, 6], stopOffset: 0, stopCount: 2 },
    { type: DONG_DRAW_CMD.CLIP_POP },
    { type: DONG_DRAW_CMD.LAYER_POP },
    { type: DONG_DRAW_CMD.LAYER_POP },
  ];
  const { exports, mv } = buildDrawListMemory(cmds, stops);
  const stats = renderer.render(exports, mv, 1, 400, 300, 1);

  assert.equal(stats.layerCount, 2);
  assert.equal(stats.stencilClips, 1);
  assert.equal(stats.gradientDraws, 1);
  assert.equal(calls.filter((c) => c.op === "createFramebuffer").length, 1);
  const xform0Calls = calls.filter((c) => c.op === "uniform4f" && c.name === "u_xform0");
  const xform1Calls = calls.filter((c) => c.op === "uniform2f" && c.name === "u_xform1");
  assert.ok(xform0Calls.some((c) => c.v[0] === 2 && c.v[3] === 2), "nested scale matrix must be applied");
  assert.ok(xform1Calls.some((c) => c.v[0] === 25 && c.v[1] === 40), "nested translation must equal (20+5, 30+10)");
  assert.ok(calls.some((c) => c.op === "uniform1i" && c.name === "u_repeating" && c.v === 1), "repeating gradient uniform must be 1");
});

await test("attachInputIme sends left button 0 on touchstart/touchend (never middle button 1)", () => {
  const canvas = makeFakeElement();
  const events = [];
  attachInputIme({
    canvas,
    target: {
      width: 400,
      height: 300,
      sendMouseMove: (x, y) => events.push(["move", x, y]),
      sendMouseButton: (btn, pressed) => events.push(["btn", btn, pressed]),
      sendMouseWheel: () => {},
      sendKey: () => {},
      sendText: () => {},
      sendTextEditing: () => {},
    },
  });
  canvas.emit("touchstart", { changedTouches: [{ identifier: 7, clientX: 50, clientY: 60 }] });
  canvas.emit("touchend", { changedTouches: [{ identifier: 7, clientX: 52, clientY: 61 }] });
  assert.deepEqual(events, [
    ["move", 50, 60],
    ["btn", 0, true],
    ["move", 52, 61],
    ["btn", 0, false],
  ]);
});

await test("attachInputIme IME composition avoids duplicate sendText during pre-edit and commits once on compositionend", () => {
  const canvas = makeFakeElement();
  const ime = makeFakeElement();
  const log = [];
  attachInputIme({
    canvas,
    imeTarget: ime,
    target: {
      sendMouseMove: () => {},
      sendMouseButton: () => {},
      sendMouseWheel: () => {},
      sendKey: (k, p) => log.push(["key", k, p]),
      sendText: (t) => log.push(["text", t]),
      sendTextEditing: (t, cur, sel) => log.push(["edit", t, cur, sel]),
    },
  });
  ime.emit("compositionstart", { data: "n" });
  ime.emit("compositionupdate", { data: "ni" });
  ime.emit("compositionupdate", { data: "nih" });
  ime.emit("input", { isComposing: true, inputType: "insertCompositionText", data: "nih" });
  ime.emit("compositionend", { data: "你" });

  assert.deepEqual(log, [
    ["edit", "n", 1, 0],
    ["edit", "ni", 2, 0],
    ["edit", "nih", 3, 0],
    ["edit", "", 0, 0],
    ["text", "你"],
  ]);
});

await test("dong-host clipboard bridge and fetch error propagation work end-to-end", async () => {
  const mem = new WebAssembly.Memory({ initial: 2 });
  const mv = new LinearMemoryView(mem);
  let cursor = 512;
  const fetchResults = [];
  const exports = {
    memory: mem,
    dong_web_alloc: (sz) => {
      const p = cursor;
      cursor += (sz + 15) & ~15;
      return p;
    },
    dong_web_free: () => {},
    dong_web_complete_fetch(_eng, reqId, status, bodyPtr, bodyLen, errPtr, errLen) {
      fetchResults.push({
        reqId,
        status,
        body: bodyLen ? mv.readUtf8(bodyPtr, bodyLen) : "",
        err: errLen ? mv.readUtf8(errPtr, errLen) : "",
      });
    },
  };
  const bundle = createDongHost({
    memoryView: mv,
    fetch: async () => {
      throw new Error("connection refused");
    },
  });
  bundle.bindInstance(exports, 1);

  const text = "hello 你好";
  const bytes = new TextEncoder().encode(text);
  mv.writeBytes(64, bytes);
  assert.equal(bundle.dongHost.clipboard_set_text(64, bytes.length), 1);
  assert.equal(bundle.dongHost.clipboard_has_text(), 1);
  assert.equal(bundle.dongHost.clipboard_get_text(128, 132), 1);
  const outPtr = mv.dv().getUint32(128, true);
  const outLen = mv.dv().getUint32(132, true);
  assert.equal(mv.readUtf8(outPtr, outLen), text);
  assert.equal(mv.u8()[outPtr + outLen], 0);

  const url = new TextEncoder().encode("https://example.invalid/fail");
  mv.writeBytes(200, url);
  bundle.dongHost.fetch_async(0, 42, 200, url.length);
  await bundle.flushPendingFetches();
  assert.equal(fetchResults.length, 1);
  assert.equal(fetchResults[0].reqId, 42);
  assert.equal(fetchResults[0].status, 0);
  assert.match(fetchResults[0].err, /connection refused/);
});

await test("Canvas2DDrawListRenderer renders rects, rounded borders, repeating gradients, transforms, and offscreen opacity layers", () => {
  const mainCtx = createMockCtx2d();
  const offscreenCtx = createMockCtx2d();
  const env = {
    OffscreenCanvas: class {
      constructor(w, h) {
        this.width = w;
        this.height = h;
      }
      getContext() {
        return offscreenCtx;
      }
    },
  };
  const renderer = new Canvas2DDrawListRenderer(mainCtx, { env, clearColor: [0, 0, 0, 0] });
  const stops = [
    { pos: 0, color: [1, 0, 0, 1] },
    { pos: 0.2, color: [0, 1, 0, 1] },
  ];
  const cmds = [
    { type: DONG_DRAW_CMD.RECT, rect: [0, 0, 100, 50], color: [0.2, 0.3, 0.4, 1] },
    { type: DONG_DRAW_CMD.LAYER_PUSH, flags: DONG_DRAW_FLAG.HAS_TRANSFORM, opacity: 0.5, transform: [1, 0, 0, 1, 10, 20] },
    { type: DONG_DRAW_CMD.ROUNDED_RECT, flags: DONG_DRAW_FLAG.BORDER_DASHED, rect: [0, 0, 80, 40], radii: [10, 6, 4, 2], strokeWidth: 2, color: [1, 1, 1, 1] },
    { type: DONG_DRAW_CMD.LINEAR_GRADIENT, flags: DONG_DRAW_FLAG.REPEATING, rect: [0, 0, 80, 40], radii: [10, 6, 4, 2], stopOffset: 0, stopCount: 2 },
    { type: DONG_DRAW_CMD.LAYER_POP },
    { type: DONG_DRAW_CMD.HOST_VIEW, rect: [5, 5, 20, 20], hostViewId: 9, opacity: 1 },
  ];
  const { exports, mv } = buildDrawListMemory(cmds, stops);
  const stats = renderer.render(exports, mv, 1, 320, 200, 1);

  assert.equal(stats.backend, "canvas2d");
  assert.equal(stats.layerCount, 1);
  assert.equal(stats.gradientDraws, 1);
  assert.equal(stats.hostViews, 1);
  assert.ok(mainCtx.ops.some((op) => op[0] === "fillRect" && op[1] === 0 && op[3] === 100));
  assert.ok(offscreenCtx.ops.some((op) => op[0] === "setTransform" && op[5] === 10 && op[6] === 20));
  assert.ok(offscreenCtx.ops.some((op) => op[0] === "setLineDash" && op[1].length === 2));
  const gradOp = offscreenCtx.ops.find((op) => op[0] === "createLinearGradient");
  assert.ok(gradOp && gradOp[5].length > 2, "repeating gradient must expand stops across [0, 1]");
  assert.ok(mainCtx.ops.some((op) => op[0] === "drawImage" && op[2] === 0.5), "group opacity layer must composite offscreen canvas");
});

await test("createDongWebApp forwards dtMs to dong_web_tick_dt and falls back to Canvas2D when WebGL2 is unavailable", async () => {
  const mem = new WebAssembly.Memory({ initial: 2 });
  const dtCalls = [];
  const exports = {
    memory: mem,
    dong_web_abi_version: () => 2,
    dong_web_drawlist_layout_info(ptr) {
      const dv = new DataView(mem.buffer);
      const vals = [
        3, 32, 288, 0, 4, 8, 24, 40, 56, 60, 64, 68, 72, 76, 92, 96,
        100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
        24, 20, 24, 32, 0, 4, 12, 20,
        168, 184, 200, 204, 208, 272,
      ];
      vals.forEach((v, i) => dv.setUint32(ptr + i * 4, v, true));
      return vals.length;
    },
    dong_web_alloc: () => 1024,
    dong_web_free: () => {},
    dong_web_create: () => 1,
    dong_web_destroy: () => {},
    dong_web_tick_dt: (_eng, dt) => {
      dtCalls.push(dt);
      return 0;
    },
    dong_web_get_drawlist: () => 1,
  };
  const ctx2d = createMockCtx2d();
  const canvas = {
    width: 300,
    height: 200,
    getContext: (kind) => (kind === "2d" ? ctx2d : null),
  };
  const app = await createDongWebApp({
    wasm: { exports },
    canvas,
    bindInput: false,
  });
  assert.ok(app.renderer instanceof Canvas2DDrawListRenderer);
  app.tick(33.3);
  app.tickAndRender(250); // clamped to 100
  assert.deepEqual(dtCalls, [33.3, 100]);
  app.destroy();
});

await test("Canvas2DDrawListRenderer tints monochrome rasterized glyphs and draws host:// glyphs directly with cmd.color", () => {
  const putPixels = [];
  const glyphCanvas = { width: 0, height: 0, getContext: () => ({
    createImageData: (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) }),
    putImageData: (img) => putPixels.push(Array.from(img.data)),
  }) };
  const mainCtx = createMockCtx2d();
  const env = { OffscreenCanvas: class { constructor(w, h) { glyphCanvas.width = w; glyphCanvas.height = h; return glyphCanvas; } } };
  const mem = new WebAssembly.Memory({ initial: 2 });
  const mv = new LinearMemoryView(mem);
  const cmdPtr = 1024;
  const glyphPtr = 2048;
  const fontPathPtr = 3072;
  const scratchAlloc = (() => { let cur = 4096; return (sz) => { const p = cur; cur += (sz + 15) & ~15; return p; }; })();
  const dv = mv.dv();
  // Glyph 0: HarfBuzz index 36 (flags=0, non-host)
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

  const enc = new TextEncoder();
  const fp1 = enc.encode("embedded://fallback\0");
  const fp2 = enc.encode("host://Inter:700:1\0");
  mv.writeBytes(fontPathPtr, fp1);
  mv.writeBytes(fontPathPtr + 64, fp2);

  writeCmd(dv, cmdPtr, {
    type: DONG_DRAW_CMD.TEXT,
    rect: [10, 20, 100, 20],
    color: [17 / 255, 34 / 255, 51 / 255, 1],
    glyphOffset: 0,
    glyphCount: 2,
    textFontSize: 16,
    textBaselineX: 10,
    textBaselineY: 36,
  });

  const exports = {
    memory: mem,
    dong_web_alloc: scratchAlloc,
    dong_web_free: () => {},
    dong_web_get_font_path: (_eng, fid) => (fid === 1 ? fontPathPtr : fontPathPtr + 64),
    dong_web_rasterize_glyph(_eng, _fid, _gid, _px, outPx, _cap, outInfo) {
      mv.u8()[outPx] = 200; // 1x1 alpha8 pixel
      const idv = mv.dv();
      idv.setUint32(outInfo + 0, 1, true);
      idv.setUint32(outInfo + 4, 1, true);
      idv.setInt32(outInfo + 8, 0, true);
      idv.setInt32(outInfo + 12, 10, true);
      idv.setUint32(outInfo + 20, 0, true); // alpha8 (!isRgba)
      idv.setUint32(outInfo + 24, 1, true);
      idv.setUint32(outInfo + 28, 16, true);
      return 1;
    },
    dong_web_get_drawlist(_eng, outListPtr) {
      const d = mv.dv();
      d.setUint32(outListPtr + 0, cmdPtr, true);
      d.setUint32(outListPtr + 4, 1, true);
      d.setUint32(outListPtr + 8, glyphPtr, true);
      d.setUint32(outListPtr + 12, 2, true);
      d.setUint32(outListPtr + 16, 0, true);
      d.setUint32(outListPtr + 20, 0, true);
      return 0;
    },
  };
  const renderer = new Canvas2DDrawListRenderer(mainCtx, { env, clearColor: [0, 0, 0, 0] });
  const stats = renderer.render(exports, mv, 1, 200, 100, 1);
  assert.equal(stats.textGlyphs, 2);
  assert.deepEqual(putPixels[0], [17, 34, 51, 200], "monochrome glyph bitmap must be tinted with cmd.color RGB, not pure white");
  assert.ok(mainCtx.ops.some((op) => op[0] === "fillText" && op[1] === "A"), "host:// glyph must draw codepoint 'A' via fillText");
  assert.equal(mainCtx.fillStyle, "rgba(17,34,51,1)");
  assert.equal(mainCtx.font, "italic 700 16px Inter");
});

await test("WebGL2 renderer handles ABI v3 NINE_SLICE, VIDEO_FRAME (registered & placeholder), BACKDROP_FILTER, and dashed/dotted borders", () => {
  const { gl, calls } = createMockGl();
  const uploadedBatches = [];
  const texUploads = [];
  gl.bufferSubData = (_t, _o, data) => {
    uploadedBatches.push(new Float32Array(data));
  };
  gl.texImage2D = (...a) => texUploads.push(a);
  const renderer = new WebGL2DrawListRenderer(gl, { clearColor: [0, 0, 0, 1] });
  const fakeTex = { id: 999 };
  renderer.registerImageTexture(7, fakeTex, 100, 100);
  const fakeVideo = { readyState: 4, videoWidth: 320, videoHeight: 180, currentTime: 1.5 };
  renderer.registerVideoSource(3, fakeVideo);

  const cmds = [
    {
      type: DONG_DRAW_CMD.NINE_SLICE,
      imageId: 7,
      rect: [10, 20, 100, 80],
      uv: [0, 0, 1, 1],
      nineSliceUv: [0.25, 0.25, 0.25, 0.25],
      nineSliceBorder: [10, 10, 10, 10],
      color: [1, 1, 1, 1],
      opacity: 1,
    },
    { type: DONG_DRAW_CMD.VIDEO_FRAME, videoId: 3, rect: [10, 110, 160, 90], opacity: 1 },
    { type: DONG_DRAW_CMD.VIDEO_FRAME, videoId: 99, rect: [180, 110, 160, 90], opacity: 0.8 },
    {
      type: DONG_DRAW_CMD.BACKDROP_FILTER,
      flags: DONG_DRAW_FLAG.COLOR_MATRIX,
      rect: [20, 30, 120, 60],
      radii: [8, 8, 8, 8],
      filterBlur: 12,
      filterOpacity: 0.9,
      filterColorMtx: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.9],
    },
    { type: DONG_DRAW_CMD.ROUNDED_RECT, flags: DONG_DRAW_FLAG.BORDER_DASHED, rect: [0, 0, 80, 40], radii: [4, 4, 4, 4], strokeWidth: 2, color: [1, 0, 0, 1] },
    { type: DONG_DRAW_CMD.ROUNDED_RECT, flags: DONG_DRAW_FLAG.BORDER_DOTTED, rect: [90, 0, 80, 40], radii: [4, 4, 4, 4], strokeWidth: 3, color: [0, 1, 0, 1] },
  ];
  const { exports, mv } = buildDrawListMemory(cmds);
  const stats = renderer.render(exports, mv, 1, 400, 300, 1);

  assert.equal(stats.nineSlices, 1);
  assert.equal(stats.videoFrames, 2);
  assert.equal(stats.backdropFilters, 1);
  assert.equal(stats.dashedBorders, 2);

  // 9-slice must emit exactly 9 quads preserving unstretched 10x10 corners.
  const nsBatch = uploadedBatches.find((b) => b.length === 9 * 20);
  assert.ok(nsBatch, "NINE_SLICE must queue 9 instanced quads");
  assert.equal(nsBatch[0], 10);
  assert.equal(nsBatch[1], 20);
  assert.equal(nsBatch[2], 10);
  assert.equal(nsBatch[3], 10);
  assert.equal(nsBatch[10], 0.25);
  assert.equal(nsBatch[11], 0.25);

  // Live video source must upload via texImage2D on first render and skip when currentTime unchanged.
  const videoUploadCount1 = texUploads.filter((a) => a[a.length - 1] === fakeVideo).length;
  assert.equal(videoUploadCount1, 1);
  renderer.render(exports, mv, 1, 400, 300, 1);
  const videoUploadCount2 = texUploads.filter((a) => a[a.length - 1] === fakeVideo).length;
  assert.equal(videoUploadCount2, 1, "unchanged currentTime must skip redundant video upload");

  // Backdrop filter must capture a blur-padded region via copyTexSubImage2D and run 2-pass blur with color matrix.
  const copyCall = calls.find((c) => c.op === "copyTexSubImage2D");
  assert.ok(copyCall, "BACKDROP_FILTER must call copyTexSubImage2D");
  assert.deepEqual(copyCall.a.slice(2), [0, 189, 0, 189, 161, 102], "BACKDROP_FILTER capture box must be padded by ceil(sigma * 3.5)");
  assert.ok(calls.some((c) => c.op === "uniform1i" && c.name === "u_useColorMtx" && c.v === 1));
  assert.ok(calls.filter((c) => c.op === "createFramebuffer").length >= 2);

  // Dashed (borderStyle=1) and dotted (borderStyle=2) flags must populate a_params.w.
  const allParamsW = [];
  for (const b of uploadedBatches) {
    for (let i = 0; i < b.length; i += 20) {
      if (b[i + 12] === 1 && b[i + 14] > 0) allParamsW.push(b[i + 15]);
    }
  }
  assert.ok(allParamsW.includes(1), "dashed border must pass borderStyle=1");
  assert.ok(allParamsW.includes(2), "dotted border must pass borderStyle=2");
  renderer.destroy();
});

await test("Canvas2DDrawListRenderer handles ABI v3 NINE_SLICE, VIDEO_FRAME (registered & placeholder), BACKDROP_FILTER, and dotted borders", () => {
  const mainCtx = createMockCtx2d();
  const drawCalls = [];
  mainCtx.drawImage = (...a) => drawCalls.push(a);
  const renderer = new Canvas2DDrawListRenderer(mainCtx, { clearColor: [0, 0, 0, 0] });
  const fakeImg = { width: 100, height: 100 };
  const fakeVideo = { readyState: 4, videoWidth: 200, videoHeight: 100 };
  renderer.registerImageTexture(5, fakeImg, 100, 100);
  renderer.registerVideoSource(2, fakeVideo);

  const cmds = [
    {
      type: DONG_DRAW_CMD.NINE_SLICE,
      imageId: 5,
      rect: [0, 0, 120, 90],
      uv: [0, 0, 1, 1],
      nineSliceUv: [0.2, 0.2, 0.2, 0.2],
      nineSliceBorder: [10, 10, 10, 10],
      color: [1, 1, 1, 1],
      opacity: 1,
    },
    { type: DONG_DRAW_CMD.VIDEO_FRAME, videoId: 2, rect: [10, 100, 160, 80], opacity: 0.9 },
    { type: DONG_DRAW_CMD.VIDEO_FRAME, videoId: 404, rect: [180, 100, 120, 80], opacity: 1 },
    { type: DONG_DRAW_CMD.BACKDROP_FILTER, rect: [20, 20, 80, 40], radii: [6, 6, 6, 6], filterBlur: 8, filterOpacity: 0.75 },
    { type: DONG_DRAW_CMD.ROUNDED_RECT, flags: DONG_DRAW_FLAG.BORDER_DOTTED, rect: [0, 200, 80, 30], radii: [4, 4, 4, 4], strokeWidth: 2, color: [0, 0, 1, 1] },
  ];
  const { exports, mv } = buildDrawListMemory(cmds);
  const stats = renderer.render(exports, mv, 1, 320, 240, 1);

  assert.equal(stats.nineSlices, 1);
  assert.equal(stats.videoFrames, 2);
  assert.equal(stats.backdropFilters, 1);
  assert.equal(stats.dashedBorders, 1);
  assert.equal(drawCalls.filter((a) => a[0] === fakeImg).length, 9);
  assert.equal(drawCalls.filter((a) => a[0] === fakeVideo).length, 1);
  assert.ok(mainCtx.ops.some((op) => op[0] === "fill" && typeof op[1] === "string" && op[1].includes("24,28,36")));
  assert.ok(mainCtx.ops.some((op) => op[0] === "fill" && typeof op[1] === "string" && op[1].includes("255,255,255")));
  assert.ok(mainCtx.ops.some((op) => op[0] === "setLineDash" && op[1].length === 2));
});

await test("WebGL2 & Canvas2D preserve IMAGE/NINE_SLICE non-squared alpha, color.a === 0, TEXTURE_PREMUL blend switch, BACKDROP_FS clamp, and transformed Canvas2D backdrop crop", () => {
  // 1) WebGL2: shaders clamp to acc.a (never max(acc.a, 1.0)), IMAGE/NINE_SLICE alpha math, and TEXTURE_PREMUL blend switch.
  const { gl, calls } = createMockGl();
  const shaderSources = [];
  const blendCalls = [];
  const uploadedBatches = [];
  gl.shaderSource = (_s, src) => shaderSources.push(src);
  gl.blendFuncSeparate = (...a) => blendCalls.push(a);
  gl.bufferSubData = (_t, _o, data) => uploadedBatches.push(new Float32Array(data));
  const glRenderer = new WebGL2DrawListRenderer(gl, { clearColor: [0, 0, 0, 0] });
  const imgTex = { id: 77 };
  glRenderer.registerImageTexture(1, imgTex, 64, 64);

  const backdropFs = shaderSources.find((s) => s.includes("u_useColorMtx"));
  assert.ok(backdropFs && backdropFs.includes("clamp(rgb, 0.0, acc.a)"), "BACKDROP_FS must clamp RGB to acc.a");
  assert.ok(!backdropFs.includes("max(acc.a, 1.0)"), "BACKDROP_FS must not clamp RGB to max(acc.a, 1.0)");

  const glCmds = [
    { type: DONG_DRAW_CMD.IMAGE, imageId: 1, rect: [0, 0, 20, 20], color: [1, 1, 1, 1], opacity: 0.5 },
    { type: DONG_DRAW_CMD.IMAGE, imageId: 1, rect: [30, 0, 20, 20], color: [1, 1, 1, 0], opacity: 1.0 },
    { type: DONG_DRAW_CMD.IMAGE, flags: DONG_DRAW_FLAG.TEXTURE_PREMUL, imageId: 1, rect: [60, 0, 20, 20], color: [1, 0.5, 0.25, 1], opacity: 0.5 },
    {
      type: DONG_DRAW_CMD.NINE_SLICE,
      flags: DONG_DRAW_FLAG.TEXTURE_PREMUL,
      imageId: 1,
      rect: [0, 40, 60, 60],
      uv: [0, 0, 1, 1],
      nineSliceUv: [0.25, 0.25, 0.25, 0.25],
      nineSliceBorder: [10, 10, 10, 10],
      color: [1, 1, 1, 0],
      opacity: 1.0,
    },
  ];
  const wglMem = buildDrawListMemory(glCmds);
  blendCalls.length = 0;
  uploadedBatches.length = 0;
  glRenderer.render(wglMem.exports, wglMem.mv, 1, 200, 200, 1);

  const quads = uploadedBatches.flatMap((b) => {
    const out = [];
    for (let i = 0; i < b.length; i += 20) out.push(Array.from(b.subarray(i, i + 20)));
    return out;
  });
  const straightHalf = quads.find((q) => q[0] === 0 && q[1] === 0);
  const straightZero = quads.find((q) => q[0] === 30 && q[1] === 0);
  const premulHalf = quads.find((q) => q[0] === 60 && q[1] === 0);
  const nsZero = quads.find((q) => q[0] === 0 && q[1] === 40);
  assert.ok(straightHalf && Math.abs(straightHalf[7] - 0.5) < 1e-5 && straightHalf[13] === 0);
  assert.ok(straightZero && straightZero[7] === 0, "IMAGE with color.a === 0 must render at alpha 0");
  assert.ok(premulHalf && Math.abs(premulHalf[4] - 0.5) < 1e-5 && Math.abs(premulHalf[5] - 0.25) < 1e-5 && Math.abs(premulHalf[7] - 0.5) < 1e-5 && premulHalf[13] === 1);
  assert.ok(nsZero && nsZero[7] === 0 && nsZero[16] === 0 && nsZero[17] === 0 && nsZero[18] === 0 && nsZero[19] === 0, "premul NINE_SLICE must keep zero radii and honor color.a === 0");
  assert.ok(blendCalls.some((c) => c[0] === gl.ONE && c[1] === gl.ONE_MINUS_SRC_ALPHA), "TEXTURE_PREMUL must switch blend to ONE, ONE_MINUS_SRC_ALPHA");
  assert.ok(blendCalls.some((c) => c[0] === gl.SRC_ALPHA && c[1] === gl.ONE_MINUS_SRC_ALPHA), "TEXTURE_PREMUL must restore blend to SRC_ALPHA, ONE_MINUS_SRC_ALPHA");
  glRenderer.destroy();

  // 2) Canvas2D: IMAGE/NINE_SLICE alpha math (color.a === 0 -> 0) and transformed BACKDROP_FILTER source crop.
  const c2Ctx = createMockCtx2d();
  c2Ctx.filter = "none";
  c2Ctx.canvas = { width: 640, height: 480 };
  const c2Draws = [];
  c2Ctx.drawImage = (...a) => c2Draws.push({ args: a, alpha: c2Ctx.globalAlpha });
  const c2Renderer = new Canvas2DDrawListRenderer(c2Ctx, { clearColor: [0, 0, 0, 0] });
  const fakeImg = { width: 40, height: 40 };
  c2Renderer.registerImageTexture(2, fakeImg, 40, 40);
  const c2Cmds = [
    { type: DONG_DRAW_CMD.IMAGE, imageId: 2, rect: [0, 0, 20, 20], color: [1, 1, 1, 1], opacity: 0.5 },
    { type: DONG_DRAW_CMD.IMAGE, imageId: 2, rect: [30, 0, 20, 20], color: [1, 1, 1, 0], opacity: 1.0 },
    {
      type: DONG_DRAW_CMD.NINE_SLICE,
      imageId: 2,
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
  const c2Mem = buildDrawListMemory(c2Cmds);
  c2Renderer.render(c2Mem.exports, c2Mem.mv, 1, 320, 240, 2);

  // Mock save/restore does not revert globalAlpha, so verify each draw captures the right value when reset per command:
  const c2CheckCtx = createMockCtx2d();
  c2CheckCtx.filter = "none";
  c2CheckCtx.canvas = { width: 640, height: 480 };
  const alphaStack = [];
  const c2CheckDraws = [];
  c2CheckCtx.save = () => alphaStack.push(c2CheckCtx.globalAlpha);
  c2CheckCtx.restore = () => { if (alphaStack.length) c2CheckCtx.globalAlpha = alphaStack.pop(); };
  c2CheckCtx.drawImage = (...a) => c2CheckDraws.push({ args: a, alpha: c2CheckCtx.globalAlpha });
  const c2CheckRenderer = new Canvas2DDrawListRenderer(c2CheckCtx, { clearColor: [0, 0, 0, 0] });
  c2CheckRenderer.registerImageTexture(2, fakeImg, 40, 40);
  c2CheckRenderer.render(c2Mem.exports, c2Mem.mv, 1, 320, 240, 2);
  assert.equal(c2CheckDraws[0].alpha, 0.5, "Canvas2D IMAGE opacity=0.5 must render at 0.5");
  assert.equal(c2CheckDraws[1].alpha, 0, "Canvas2D IMAGE color.a===0 must render at 0");
  assert.equal(c2CheckDraws[2].alpha, 0, "Canvas2D NINE_SLICE color.a===0 must render at 0");
  const bdDraw = c2CheckDraws.find((d) => d.args[0] === c2CheckCtx.canvas);
  assert.ok(bdDraw, "Canvas2D BACKDROP_FILTER must draw from activeCtx.canvas");
  assert.deepEqual(bdDraw.args.slice(1), [80, 120, 160, 100, 10, 20, 80, 50], "Canvas2D BACKDROP_FILTER must crop transformed AABB * dpr");
  assert.ok(calls.length > 0);
});

console.log(`All ${passed} @dong/web tests passed.`);
