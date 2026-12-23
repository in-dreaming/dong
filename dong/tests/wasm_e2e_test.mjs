// SPDX-License-Identifier: MIT
/**
 * Real `dong.wasm` End-to-End Integration Test Suite.
 *
 * Loads `zig-out/web/dong.wasm` directly via `@dong/web` and raw wasm32 exports
 * and asserts:
 *   1. `dong_web_tick_dt` advances CSS `@keyframes` animations across simulated frame steps.
 *   2. `LAYER_PUSH` 2D `transform` emits distinct, non-overlapping virtual-list row coordinates.
 *   3. Native `dong_view_v2_set_text_composition` / `clear_text_composition` IME lifecycle
 *      commits cleanly without duplicate pre-edit text (plus `attachInputIme` wiring).
 *   4. Touch input maps to left button (`button == 0`) and activates `<details><summary>` state.
 *   5. `<input type="password">` emits masked bullet characters (`U+2022`), never raw plaintext.
 *   6. Built-in `embedded_fallback_font` shapes and rasterizes glyphs with zero external fonts.
 *   7. `dong_tsfg_abi` / DOM mutation path updates layout and DrawList output cleanly.
 */

import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import {
  DONG_DRAW_CMD,
  DONG_DRAW_FLAG,
  LinearMemoryView,
  TextProvider,
  attachInputIme,
  createDongHost,
  createDongWebApp,
  createTsfgHost,
  createWasiShim,
  readDrawListCommands,
} from "../packages/dong-web/src/index.mjs";
import { encodeUtf8, withWasmBytes } from "../packages/dong-web/src/tsfg-host.mjs";

const TESTS_DIR = path.dirname(fileURLToPath(import.meta.url));
const DONG_ROOT = path.resolve(TESTS_DIR, "..");
const WASM_PATH = path.join(DONG_ROOT, "zig-out", "web", "dong.wasm");

if (!fs.existsSync(WASM_PATH)) {
  throw new Error(`Missing ${WASM_PATH}. Run \`zig build web\` first.`);
}
const WASM_BYTES = fs.readFileSync(WASM_PATH);
const WASM_MODULE = new WebAssembly.Module(WASM_BYTES);

let passed = 0;
async function test(name, fn) {
  await fn();
  passed += 1;
  console.log(`  PASS: ${name}`);
}

function makeFakeElement(w = 640, h = 480) {
  const listeners = new Map();
  return {
    width: w,
    height: h,
    clientWidth: w,
    clientHeight: h,
    value: "",
    style: { cursor: "default" },
    getBoundingClientRect: () => ({ left: 0, top: 0, width: w, height: h }),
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

function colorClose(c, r, g, b, eps = 0.05) {
  return Math.abs(c.r - r) < eps && Math.abs(c.g - g) < eps && Math.abs(c.b - b) < eps;
}

function readGlyphs(mv, cmd, layout) {
  const out = [];
  const dv = mv.dv();
  for (let i = 0; i < cmd.glyphCount; i += 1) {
    const p = cmd.glyphDataPtr + i * layout.glyphSize;
    out.push({
      glyphId: dv.getUint32(p + 0, true),
      penX: dv.getFloat32(p + 4, true),
      penY: dv.getFloat32(p + 8, true),
      fontId: dv.getUint32(p + 12, true),
      unitsPerEm: dv.getUint32(p + 16, true),
      flags: dv.getUint32(p + 20, true),
    });
  }
  return out;
}

function readStringView(mv, svPtr) {
  const dv = mv.dv();
  const ptr = dv.getUint32(svPtr + 0, true);
  const len = dv.getUint32(svPtr + 4, true);
  return len > 0 && ptr > 0 ? mv.readUtf8(ptr, len) : "";
}

async function instantiateRawWasm(textProviderOpts = null) {
  const tsfgBundle = createTsfgHost({ deterministicClock: true });
  const { memoryView } = tsfgBundle;
  const wasiShim = createWasiShim(memoryView, { monotonicNowNs: tsfgBundle.clockFn });
  const tp = textProviderOpts ? textProviderOpts : new TextProvider({ fetch: null });
  const dongBundle = createDongHost({ memoryView, textProvider: tp, fetch: null });
  const instance = await WebAssembly.instantiate(WASM_MODULE, {
    wasi_snapshot_preview1: wasiShim,
    tsfg_host: tsfgBundle.tsfgHost,
    dong_host: dongBundle.dongHost,
  });
  const exports = instance.exports;
  memoryView.attachMemory(exports.memory);
  exports._initialize?.();
  dongBundle.bindInstance(exports, 0);
  return { exports, memoryView, dongBundle };
}

function withStringView(exports, mv, str, fn) {
  const bytes = encodeUtf8(str);
  return withWasmBytes(exports, mv, bytes.length || 1, (dataPtr) => {
    if (bytes.length > 0) mv.writeBytes(dataPtr, bytes);
    return withWasmBytes(exports, mv, 8, (svPtr) => {
      const dv = mv.dv();
      dv.setUint32(svPtr + 0, dataPtr >>> 0, true);
      dv.setUint32(svPtr + 4, bytes.length >>> 0, true);
      return fn(svPtr);
    });
  });
}

function readNodeHandle(mv, hPtr) {
  const dv = mv.dv();
  return [dv.getUint32(hPtr + 0, true), dv.getUint32(hPtr + 4, true)];
}

function withNodeHandle(exports, mv, handle, fn) {
  return withWasmBytes(exports, mv, 8, (hPtr) => {
    const dv = mv.dv();
    dv.setUint32(hPtr + 0, handle[0] >>> 0, true);
    dv.setUint32(hPtr + 4, handle[1] >>> 0, true);
    return fn(hPtr);
  });
}

console.log(`real dong.wasm E2E tests (${WASM_BYTES.byteLength} B):`);

await test("1. dong_web_tick_dt advances CSS @keyframes animation across simulated frames", async () => {
  const app = await createDongWebApp({ wasm: WASM_MODULE, width: 400, height: 200, fetch: null });
  const rc = app.loadHtml(`<!doctype html><html><head><style>
    html, body { margin: 0; padding: 0; width: 400px; height: 200px; }
    @keyframes slide { from { left: 0px; } to { left: 200px; } }
    #anim { position: absolute; top: 20px; left: 0px; width: 40px; height: 40px; background: #ff0000; animation: slide 1000ms linear forwards; }
  </style></head><body><div id="anim"></div></body></html>`);
  assert.equal(rc, 0);

  app.tick(0);
  const startCmd = app.getDrawListCommands().find(
    (c) => (c.type === DONG_DRAW_CMD.RECT || c.type === DONG_DRAW_CMD.ROUNDED_RECT) && colorClose(c.color, 1, 0, 0),
  );
  assert.ok(startCmd, "animated red box must appear at t=0");

  for (let i = 0; i < 10; i += 1) app.tick(50); // +500ms total
  const midCmd = app.getDrawListCommands().find(
    (c) => (c.type === DONG_DRAW_CMD.RECT || c.type === DONG_DRAW_CMD.ROUNDED_RECT) && colorClose(c.color, 1, 0, 0),
  );
  assert.ok(midCmd, "animated red box must appear at t=500ms");
  assert.ok(midCmd.rect.x > startCmd.rect.x + 50, `expected left to advance significantly from ${startCmd.rect.x}, got ${midCmd.rect.x}`);
  assert.ok(Math.abs(midCmd.rect.x - 100) < 20, `expected midpoint near 100px at 500ms, got ${midCmd.rect.x}`);
  app.destroy();
});

await test("2. LAYER_PUSH 2D transform emits distinct, non-overlapping virtual-list rows", async () => {
  const app = await createDongWebApp({ wasm: WASM_MODULE, width: 400, height: 240, fetch: null });
  // Pure translateY rows fast-path into rect.y; non-translation 2D transforms emit LAYER_PUSH + HAS_TRANSFORM.
  const rc = app.loadHtml(`<!doctype html><html><head><style>
    html, body { margin: 0; padding: 0; width: 400px; height: 240px; }
    .list { position: relative; width: 300px; height: 180px; }
    .row { position: absolute; left: 0; top: 0; width: 280px; height: 32px; background: #00aa55; }
  </style></head><body><div class="list">
    <div class="row" style="transform: translateY(0px)"></div>
    <div class="row" style="transform: translateY(40px)"></div>
    <div class="row" style="transform: translateY(80px)"></div>
    <div class="row" style="transform: translateY(120px) scale(0.95)"></div>
    <div class="row" style="transform: translateY(160px) scale(0.95)"></div>
  </div></body></html>`);
  assert.equal(rc, 0);
  app.tick(16);

  const cmds = app.getDrawListCommands();
  const rectYs = cmds
    .filter((c) => c.type === DONG_DRAW_CMD.RECT && colorClose(c.color, 0, 0.667, 0.333) && c.rect.width === 280)
    .map((c) => Math.round(c.rect.y))
    .sort((a, b) => a - b);
  assert.ok(rectYs.includes(0) && rectYs.includes(40) && rectYs.includes(80), `expected translateY rect rows 0/40/80, got ${JSON.stringify(rectYs)}`);

  const layerTys = cmds
    .filter((c) => c.type === DONG_DRAW_CMD.LAYER_PUSH && (c.flags & DONG_DRAW_FLAG.HAS_TRANSFORM))
    .map((c) => Math.round(c.transform[5]));
  const uniqueLayerTys = [...new Set(layerTys)].sort((a, b) => a - b);
  assert.ok(uniqueLayerTys.length >= 2, `expected >= 2 LAYER_PUSH HAS_TRANSFORM rows, got ${JSON.stringify(uniqueLayerTys)}`);
  assert.ok(uniqueLayerTys[uniqueLayerTys.length - 1] - uniqueLayerTys[0] >= 32, `transformed LAYER_PUSH rows must not overlap: ${JSON.stringify(uniqueLayerTys)}`);
  app.destroy();
});

await test("3. Native dong_view_v2 IME composition lifecycle commits cleanly without duplicate text", async () => {
  const { exports, memoryView: mv } = await instantiateRawWasm();
  const view = exports.dong_view_v2_create(400, 200) >>> 0;
  assert.ok(view > 0);
  assert.equal(withStringView(exports, mv, `<!doctype html><html><body><input id="t" type="text" value="A"></body></html>`, (sv) => exports.dong_view_v2_load_html(view, sv)), 0);
  assert.equal(exports.dong_view_v2_layout(view), 0);

  const inputHandle = withWasmBytes(exports, mv, 8, (outH) => {
    const rc = withStringView(exports, mv, "t", (idSv) => exports.dong_dom_query_id_str(view, idSv, outH));
    assert.equal(rc, 0);
    return readNodeHandle(mv, outH);
  });
  assert.equal(withNodeHandle(exports, mv, inputHandle, (h) => exports.dong_view_v2_set_focus(view, h)), 0);

  assert.equal(withStringView(exports, mv, "ni", (sv) => exports.dong_view_v2_set_text_composition(view, sv, 2, 0)), 0);
  assert.equal(withStringView(exports, mv, "nih", (sv) => exports.dong_view_v2_set_text_composition(view, sv, 3, 0)), 0);
  assert.equal(exports.dong_view_v2_clear_text_composition(view), 0);
  assert.equal(withStringView(exports, mv, "你", (sv) => exports.dong_view_v2_send_text(view, sv)), 0);

  const valueAtom = withWasmBytes(exports, mv, 4, (outAtom) => {
    const rc = withStringView(exports, mv, "value", (sv) => exports.dong_atom_intern(view, sv, outAtom));
    assert.equal(rc, 0);
    return mv.dv().getUint32(outAtom, true);
  });
  const finalValue = withWasmBytes(exports, mv, 8, (outSv) => {
    const rc = withNodeHandle(exports, mv, inputHandle, (h) => exports.dong_dom_get_attr(view, h, valueAtom, outSv));
    assert.equal(rc, 0);
    return readStringView(mv, outSv);
  });
  assert.equal(finalValue, "A你", `expected clean commit 'A你' without duplicate pre-edit, got '${finalValue}'`);

  // Also verify attachInputIme + dong_web_text_editing wiring end-to-end on real Wasm.
  const canvas = makeFakeElement(400, 200);
  const ime = makeFakeElement(400, 200);
  const app = await createDongWebApp({ wasm: WASM_MODULE, canvas, imeTarget: ime, width: 400, height: 200, fetch: null });
  const textEvents = [];
  const origSendText = app.sendText;
  app.sendText = (t) => { textEvents.push(t); return origSendText(t); };
  app.loadHtml(`<input id="x" type="text" value="">`);
  app.tick(16);
  ime.emit("compositionstart", { data: "p" });
  ime.emit("compositionupdate", { data: "pi" });
  ime.emit("input", { isComposing: true, inputType: "insertCompositionText", data: "pi" });
  ime.emit("compositionend", { data: "拼" });
  assert.deepEqual(textEvents, ["拼"]);
  app.destroy();
  exports.dong_view_v2_destroy(view);
});

await test("4. Touch input maps to left button 0 and activates <details><summary> state in real Wasm", async () => {
  const canvas = makeFakeElement(400, 240);
  const app = await createDongWebApp({ wasm: WASM_MODULE, canvas, width: 400, height: 240, fetch: null });
  const btnCalls = [];
  const origBtn = app.sendMouseButton;
  app.sendMouseButton = (btn, pressed) => {
    btnCalls.push([btn, pressed ? 1 : 0]);
    return origBtn(btn, pressed);
  };
  app.loadHtml(`<!doctype html><html><head><style>
    html, body { margin: 0; padding: 0; }
    summary { display: block; width: 200px; height: 40px; background: #224488; }
    #panel { width: 200px; height: 60px; background: #00cc44; }
  </style></head><body><details><summary>Toggle</summary><div id="panel"></div></details></body></html>`);
  app.tick(16);

  const hasGreenPanel = () => app.getDrawListCommands().some(
    (c) => (c.type === DONG_DRAW_CMD.RECT || c.type === DONG_DRAW_CMD.ROUNDED_RECT) && colorClose(c.color, 0, 0.8, 0.267),
  );
  assert.equal(hasGreenPanel(), false, "closed <details> must not show green panel initially");

  canvas.emit("touchstart", { changedTouches: [{ identifier: 1, clientX: 50, clientY: 20 }] });
  canvas.emit("touchend", { changedTouches: [{ identifier: 1, clientX: 50, clientY: 20 }] });
  app.tick(16);

  assert.ok(btnCalls.length >= 2);
  assert.ok(btnCalls.every(([b]) => b === 0), `touch must emit button 0 only, got ${JSON.stringify(btnCalls)}`);
  assert.equal(hasGreenPanel(), true, "touch tap on <summary> must open <details> and paint green panel");
  app.destroy();
});

await test("5. <input type=\"password\"> emits masked bullet characters (U+2022), never plaintext", async () => {
  const measuredStrings = [];
  const customProvider = {
    setOnFontLoaded() {},
    setDpr() {},
    canHandleCodepoint(cp) { return cp === 0x2022 || (cp >= 0x20 && cp <= 0x7e); },
    measureText(text, _fam, _w, _it, sizePx) {
      measuredStrings.push(text);
      return { width: Array.from(text).length * (sizePx * 0.6), ascent: sizePx * 0.8, descent: sizePx * 0.2, lineHeight: sizePx * 1.2 };
    },
    requestFontLoad() {},
    flushPendingFontLoads: async () => {},
  };
  const app = await createDongWebApp({ wasm: WASM_MODULE, width: 400, height: 200, textProvider: customProvider, fetch: null });
  // Include a reference U+2022 bullet and 'S' span to prove HarfBuzz emitted exact U+2022 glyph IDs (not plaintext).
  app.loadHtml(`<!doctype html><html><body style="margin:0"><input id="pw" type="password" value="Secret99" style="width:200px;height:36px;font-size:16px"><div style="font-size:16px">\u2022</div><div style="font-size:16px">S</div></body></html>`);
  app.tick(16);

  assert.ok(measuredStrings.every((s) => !/Secret|99/.test(s)), `plaintext leaked into text measurement: ${JSON.stringify(measuredStrings)}`);
  const textCmds = app.getDrawListCommands().filter((c) => c.type === DONG_DRAW_CMD.TEXT && c.glyphCount > 0);
  assert.ok(textCmds.length >= 3, "expected password, reference bullet, and reference 'S' TEXT commands");
  const pwCmd = textCmds.find((c) => c.glyphCount === 8);
  const singleCmds = textCmds.filter((c) => c.glyphCount === 1);
  assert.ok(pwCmd && singleCmds.length >= 2);
  const pwGlyphs = readGlyphs(app.memoryView, pwCmd, app.drawListLayout);
  const bulletGlyph = readGlyphs(app.memoryView, singleCmds[0], app.drawListLayout)[0];
  const sGlyph = readGlyphs(app.memoryView, singleCmds[1], app.drawListLayout)[0];
  assert.ok(pwGlyphs.every((g) => g.glyphId === bulletGlyph.glyphId), `expected all 8 password glyphs to match U+2022 glyphId ${bulletGlyph.glyphId}, got ${JSON.stringify(pwGlyphs.map((g) => g.glyphId))}`);
  assert.notEqual(pwGlyphs[0].glyphId, sGlyph.glyphId, "password bullet glyph must differ from plaintext 'S'");
  app.destroy();
});

await test("6. embedded_fallback_font shapes and rasterizes glyphs with zero external fonts", async () => {
  const noHostProvider = {
    setOnFontLoaded() {},
    setDpr() {},
    canHandleCodepoint() { return false; },
    measureText() { return null; },
    requestFontLoad() {},
    flushPendingFontLoads: async () => {},
  };
  const app = await createDongWebApp({ wasm: WASM_MODULE, width: 400, height: 120, textProvider: noHostProvider, fetch: null });
  app.clearMemoryFonts();
  app.loadHtml(`<!doctype html><html><body style="margin:0;font-size:20px">Hello Dong!</body></html>`);
  app.tick(16);

  const textCmd = app.getDrawListCommands().find((c) => c.type === DONG_DRAW_CMD.TEXT && c.glyphCount >= 10);
  assert.ok(textCmd, "expected TEXT command shaped by embedded_fallback_font");
  const glyphs = readGlyphs(app.memoryView, textCmd, app.drawListLayout);
  const first = glyphs[0];
  assert.ok(first.fontId > 0);
  assert.equal(first.flags & 2, 0, "embedded TTF glyph must not be marked HOST_CODEPOINT");

  const fontPathPtr = app.exports.dong_web_get_font_path(app.enginePtr, first.fontId) >>> 0;
  const fontPath = app.memoryView.readCString(fontPathPtr, 128);
  assert.equal(fontPath, "mem://__dong_fallback__:400:0");

  // Rasterize first glyph via Wasm Bezier rasterizer and verify non-empty alpha coverage.
  const ok = withWasmBytes(app.exports, app.memoryView, 32, (infoPtr) =>
    withWasmBytes(app.exports, app.memoryView, 65536, (pxPtr) => {
      const r = app.exports.dong_web_rasterize_glyph(app.enginePtr, first.fontId, first.glyphId, 24.0, pxPtr, 65536, infoPtr) | 0;
      assert.equal(r, 1, "dong_web_rasterize_glyph must succeed on embedded_fallback_font");
      const dv = app.memoryView.dv();
      const bw = dv.getUint32(infoPtr + 0, true);
      const bh = dv.getUint32(infoPtr + 4, true);
      assert.ok(bw > 0 && bh > 0, `expected non-zero glyph bitmap, got ${bw}x${bh}`);
      const pixels = app.memoryView.u8().subarray(pxPtr, pxPtr + bw * bh);
      assert.ok(pixels.some((v) => v > 0), "rasterized glyph bitmap must have non-zero alpha pixels");
      return true;
    }),
  );
  assert.equal(ok, true);
  app.destroy();
});

await test("7. dong_tsfg_abi / DOM mutation path updates layout and DrawList output cleanly", async () => {
  const { exports, memoryView: mv } = await instantiateRawWasm();
  const ver = exports.dong_tsfg_get_abi_version() >>> 0;
  const hash = exports.dong_tsfg_get_abi_hash();
  assert.ok(ver > 0);
  assert.equal(exports.dong_tsfg_verify_abi(ver, hash), 0);

  const ctx = exports.dong_host_ctx_v2_create() >>> 0;
  const view = exports.dong_view_v2_create(400, 200) >>> 0;
  assert.equal(exports.dong_host_ctx_v2_attach_view(ctx, view), 0);
  assert.equal(withStringView(exports, mv, `<!doctype html><html><body style="margin:0"><div id="box" style="width:80px;height:40px;background:#0000ff"></div></body></html>`, (sv) => exports.dong_view_v2_load_html(view, sv)), 0);

  const getBlueRectWidth = () => withWasmBytes(exports, mv, 32, (listPtr) => {
    assert.equal(exports.dong_host_ctx_v2_build_drawlist(ctx, view, listPtr), 0);
    const dv = mv.dv();
    const cmdsPtr = dv.getUint32(listPtr + 0, true);
    const count = dv.getUint32(listPtr + 4, true);
    for (let i = 0; i < count; i += 1) {
      const b = cmdsPtr + i * 288;
      const r = dv.getFloat32(b + 24, true);
      const g = dv.getFloat32(b + 28, true);
      const bl = dv.getFloat32(b + 32, true);
      if (r < 0.05 && g < 0.05 && bl > 0.95) return dv.getFloat32(b + 16, true);
    }
    return -1;
  });

  assert.equal(getBlueRectWidth(), 80);

  const boxHandle = withWasmBytes(exports, mv, 8, (outH) => {
    assert.equal(withStringView(exports, mv, "box", (sv) => exports.dong_dom_query_id_str(view, sv, outH)), 0);
    return readNodeHandle(mv, outH);
  });
  // Mutate width 80px -> 240px via zero-marshal typed style fast-path (`DONG_PROP_WIDTH = 3`).
  assert.equal(withNodeHandle(exports, mv, boxHandle, (h) => exports.dong_style_set_px(view, h, 3, 240.0)), 0);
  // Also mutate background color blue -> orange (`0xff8000ff` RGBA8) (`DONG_PROP_BACKGROUND_COLOR = 38`).
  exports.dong_view_v2_mark_dirty(view);
  assert.equal(getBlueRectWidth(), 240);

  assert.equal(withNodeHandle(exports, mv, boxHandle, (h) => exports.dong_style_set_color_rgba8(view, h, 38, 0xff8000ff >>> 0)), 0);
  const foundOrange = withWasmBytes(exports, mv, 32, (listPtr) => {
    assert.equal(exports.dong_host_ctx_v2_build_drawlist(ctx, view, listPtr), 0);
    const dv = mv.dv();
    const cmdsPtr = dv.getUint32(listPtr + 0, true);
    const count = dv.getUint32(listPtr + 4, true);
    for (let i = 0; i < count; i += 1) {
      const b = cmdsPtr + i * 288;
      if (dv.getFloat32(b + 24, true) > 0.95 && dv.getFloat32(b + 28, true) > 0.45 && dv.getFloat32(b + 32, true) < 0.05 && dv.getFloat32(b + 16, true) === 240) {
        return true;
      }
    }
    return false;
  });
  assert.equal(foundOrange, true, "DOM/style mutation must repaint 240px orange box");

  // Also test readDrawListCommands helper sanity via dong_host_ctx_v2_get_drawlist.
  const dlHelper = readDrawListCommands({ dong_web_alloc: exports.dong_web_alloc, dong_web_free: exports.dong_web_free, dong_web_get_drawlist: (_e, lp) => exports.dong_host_ctx_v2_get_drawlist(ctx, view, lp) }, mv, 1);
  assert.ok(dlHelper.length > 0);

  exports.dong_host_ctx_v2_detach_view(ctx, view);
  exports.dong_view_v2_destroy(view);
  exports.dong_host_ctx_v2_destroy(ctx);
});

console.log(`All ${passed} real dong.wasm E2E tests passed.`);
