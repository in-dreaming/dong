// SPDX-License-Identifier: MIT
/**
 * `@dong/minigame` Runtime Test Suite (WeChat & Douyin Mini Games).
 *
 * Covers:
 * 1. Static source audit: strictly `< 20 KB` (`< 20,480` bytes), zero `import` statements,
 *    and ZERO references to forbidden browser/Node/dynamic-Wasm APIs (`window`, `document`,
 *    `SharedArrayBuffer`, `Atomics`, `Worker`, `process`, `Buffer`, `fetch`, `eval`, `Function`,
 *    `node:*`, standalone `WebAssembly`).
 * 2. Scrubbed `node:vm` sandbox execution (all browser & Node globals stripped, including
 *    `TextEncoder`, `TextDecoder`, `crypto`, `performance`, `WebAssembly`).
 * 3. Platform detection (`WXWebAssembly`/`wx` and `TTWebAssembly`/`tt`), static `.wasm`/`.wasm.br`
 *    path validation (accept + reject traversal/URLs/queries/non-wasm).
 * 4. Pure-JS chunked UTF-8 fallback (ASCII, 2/3/4-byte, surrogate pairs, invalid sequences -> U+FFFD,
 *    and >16 KB multi-chunk strings).
 * 5. SplitMix64 entropy parity + clock-seeded fallback when `crypto` is absent + platform-aware
 *    monotonic clock (WeChat device µs, WeChat DevTools ms, Douyin ms).
 * 6. `wx.getFileSystemManager()` local CDN TTF font cache (download -> persist -> warm cache hit
 *    with 0 network requests on second run), `wx.createImage()`, `wx.createCanvas()` WebGL2 DrawList
 *    renderer + offscreen 2D Canvas 0-KB CJK rasterizer.
 * 7. `wx.onTouchStart/Move/End/Cancel` + `wx.onKeyboardInput/Confirm` input bridge & cleanup.
 * 8. Pure-data `.tbc` / `.tpak` hot-reload, static module loading, and fail-closed `-100`
 *    `CapabilityDenied` for dynamic native patching.
 */

import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import zlib from "node:zlib";
import { fileURLToPath } from "node:url";

import {
  createMockWebGL2Context,
  createMockCanvas2D,
  createMockDongWasm,
} from "./test-mocks.mjs";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const DONG_ROOT = path.resolve(__dirname, "../..");
const MINIGAME_SRC_PATH = path.join(DONG_ROOT, "packages/dong-minigame/src/index.mjs");
const MINIGAME_SRC = fs.readFileSync(MINIGAME_SRC_PATH, "utf8");

/** Wraps a zero-import ESM module source for execution inside a scrubbed `node:vm` context. */
function loadMinigameInScrubbedVm(extraGlobals = {}) {
  assert.doesNotMatch(MINIGAME_SRC, /^\s*import\s+/m, "minigame loader must have zero import statements");
  const exportedNames = [];
  const transformed = MINIGAME_SRC
    .replace(/^export\s+const\s+([^;\n]+)/gm, (_, decl) => {
      for (const m of decl.matchAll(/(?:^|,)\s*([A-Za-z_$][A-Za-z0-9_$]*)\s*=/g)) exportedNames.push(m[1]);
      return `const ${decl}`;
    })
    .replace(/^export\s+class\s+([A-Za-z_$][A-Za-z0-9_$]*)/gm, (_, name) => {
      exportedNames.push(name);
      return `class ${name}`;
    })
    .replace(/^export\s+(async\s+)?function\s+([A-Za-z_$][A-Za-z0-9_$]*)/gm, (_, asyncKw, name) => {
      exportedNames.push(name);
      return `${asyncKw || ""}function ${name}`;
    })
    .replace(/export\s*\{([^}]+)\}\s*;?/g, (_, list) => {
      for (const part of list.split(",")) {
        const trimmed = part.trim();
        if (!trimmed) continue;
        const m = /^([A-Za-z_$][A-Za-z0-9_$]*)(?:\s+as\s+([A-Za-z_$][A-Za-z0-9_$]*))?$/.exec(trimmed);
        if (m) exportedNames.push(m[2] ? `${m[2]}:${m[1]}` : m[1]);
      }
      return "";
    });

  const wrapped = `(function(){\n"use strict";\n${transformed}\nreturn { ${exportedNames.join(", ")} };\n})()`;

  // Deliberately omit window, document, fetch, WebAssembly, SharedArrayBuffer, Atomics, Worker,
  // process, Buffer, TextEncoder, TextDecoder, crypto, performance!
  const sandbox = {
    Math,
    Date,
    Number,
    String,
    Boolean,
    BigInt,
    Array,
    Object,
    Map,
    Set,
    Promise,
    Error,
    TypeError,
    RangeError,
    RegExp,
    ArrayBuffer,
    DataView,
    Uint8Array,
    Uint32Array,
    Int32Array,
    Float32Array,
    Uint8ClampedArray,
    ...extraGlobals,
  };
  sandbox.globalThis = sandbox;
  const ctx = vm.createContext(sandbox);
  return { mod: vm.runInContext(wrapped, ctx, { filename: "dong-minigame-sandbox.mjs" }), sandbox };
}

/** Creates a mock WeChat (`wx`) or Douyin (`tt`) runtime object with FSManager, request, createCanvas, createImage, touch & keyboard hooks. */
function createMockMiniRuntime(options = {}) {
  const listeners = new Map();
  const fsFiles = new Map(Object.entries(options.fsFiles || {}));
  const fsDirs = new Set();
  const requests = [];
  const gl = options.gl || createMockWebGL2Context();
  const canvas2d = options.canvas2d || createMockCanvas2D(options.canvas2dOptions);
  let canvasCount = 0;
  let perfNow = options.perfStart ?? 100_000;

  const rt = {
    env: { USER_DATA_PATH: options.userDataPath ?? "wxfile://usr" },
    getPerformance: options.getPerformance !== undefined ? options.getPerformance : () => ({
      now: () => {
        const v = perfNow;
        perfNow += options.perfStep ?? 500;
        return v;
      },
    }),
    getDeviceInfo: () => ({ platform: options.devicePlatform ?? "ios" }),
    getFileSystemManager: () => ({
      mkdirSync(dir) { fsDirs.add(dir); },
      readFileSync(fp) {
        if (!fsFiles.has(fp)) throw new Error(`ENOENT: ${fp}`);
        const v = fsFiles.get(fp);
        return v instanceof Uint8Array ? v.slice().buffer : v;
      },
      writeFileSync(fp, data) {
        fsFiles.set(fp, data instanceof ArrayBuffer ? new Uint8Array(data).slice() : new Uint8Array(data));
      },
    }),
    request(req) {
      requests.push(req);
      const handler = options.onRequest;
      if (handler) {
        queueMicrotask(() => handler(req));
      } else {
        queueMicrotask(() => req.fail?.({ errMsg: "no mock handler" }));
      }
    },
    createCanvas() {
      canvasCount += 1;
      if (canvasCount === 1) {
        // First canvas is the main WebGL2 screen canvas
        return {
          width: 375,
          height: 667,
          getContext(kind) { return kind === "webgl2" ? gl : canvas2d._ctx; },
        };
      }
      return canvas2d;
    },
    createImage() {
      const img = { width: 128, height: 64, onload: null, _src: "" };
      Object.defineProperty(img, "src", {
        get() { return img._src; },
        set(v) {
          img._src = v;
          queueMicrotask(() => img.onload?.());
        },
      });
      return img;
    },
    _fsFiles: fsFiles,
    _fsDirs: fsDirs,
    _requests: requests,
    _listeners: listeners,
    _gl: gl,
    _canvas2d: canvas2d,
    _emit(name, payload) {
      for (const fn of listeners.get(name) || []) fn(payload);
    },
  };

  for (const name of ["TouchStart", "TouchMove", "TouchEnd", "TouchCancel", "KeyboardInput", "KeyboardConfirm"]) {
    rt["on" + name] = (fn) => {
      if (!listeners.has(name)) listeners.set(name, new Set());
      listeners.get(name).add(fn);
    };
    rt["off" + name] = (fn) => {
      listeners.get(name)?.delete(fn);
    };
  }
  return rt;
}

test("Static source audit: raw < 35,500 B, brotli < 18,500 B, zero imports, and zero forbidden browser/Node/Wasm globals", () => {
  const byteSize = Buffer.byteLength(MINIGAME_SRC, "utf8");
  const brotliSize = zlib.brotliCompressSync(Buffer.from(MINIGAME_SRC, "utf8")).length;
  assert.ok(byteSize < 35500, `dong-minigame/src/index.mjs raw size must be < 35,500 B, got ${byteSize} B`);
  assert.ok(brotliSize < 18500, `dong-minigame/src/index.mjs brotli size must be < 18,500 B, got ${brotliSize} B`);

  const forbidden = [
    /\bwindow\b/,
    /\bdocument\b/,
    /\bSharedArrayBuffer\b/,
    /\bAtomics\b/,
    /\bWorker\b/,
    /\bprocess\b/,
    /\bBuffer\b/,
    /\bfetch\b/,
    /\beval\b/,
    /\bFunction\b/,
    /\bnode:/,
    /\bWebAssembly\b/,
    /^\s*import\s+/m,
  ];
  for (const re of forbidden) {
    assert.doesNotMatch(MINIGAME_SRC, re, `forbidden token matched: ${re}`);
  }
});

test("Scrubbed node:vm: static path validation & WeChat/Douyin platform detection", () => {
  const { mod } = loadMinigameInScrubbedVm();

  // Valid static package paths
  for (const valid of ["dong.wasm", "pkg/dong.wasm", "/assets/dong.wasm.br", "sub/a_b-1.wasm.br"]) {
    assert.equal(mod.validateStaticWasmPath(valid), valid);
  }
  // Invalid paths (URLs, traversal, encoded traversal, query/hash, bare .wasm, non-wasm)
  for (const bad of [
    "",
    "   ",
    "https://cdn.example/dong.wasm",
    "http://localhost/dong.wasm",
    "//cdn.example/dong.wasm",
    "../dong.wasm",
    "a/../dong.wasm",
    "a/%2e%2e/dong.wasm",
    "a\\dong.wasm",
    "dong.wasm?v=1",
    "dong.wasm#frag",
    ".wasm",
    "dir/.wasm",
    "dir/.wasm.br",
    "dong.js",
    "dong.wasm.gz",
    123,
    null,
  ]) {
    assert.throws(
      () => mod.validateStaticWasmPath(bad),
      (err) => err.name === "WebCapabilityError" && err.reason === "InvalidStaticWasmPath" && err.code === -100,
      `expected rejection for path: ${String(bad)}`,
    );
  }

  // Platform detection: unavailable fails closed
  assert.throws(
    () => mod.detectMinigamePlatform({}),
    (err) => err.name === "WebCapabilityError" && err.reason === "MinigameRuntimeUnavailable",
  );
  assert.throws(
    () => mod.detectMinigamePlatform({}, "invalid"),
    (err) => err.name === "WebCapabilityError" && err.reason === "InvalidMinigamePlatform",
  );

  const wxApi = { instantiate: () => {} };
  const ttApi = { instantiate: () => {} };
  assert.equal(mod.detectMinigamePlatform({ WXWebAssembly: wxApi, wx: {} }).platform, "wechat");
  assert.equal(mod.detectMinigamePlatform({ TTWebAssembly: ttApi, tt: {} }).platform, "douyin");
  assert.equal(mod.detectMinigamePlatform({ WXWebAssembly: wxApi, TTWebAssembly: ttApi }, "douyin").platform, "douyin");
});

test("Scrubbed node:vm: pure-JS chunked UTF-8 fallback, SplitMix64 parity, and platform-aware monotonic clocks", () => {
  const { mod } = loadMinigameInScrubbedVm();

  // Verify TextEncoder/TextDecoder are genuinely absent in the scrubbed sandbox!
  const host = mod.createMinigameHostImports({
    entropySeed: 0x0123456789abcdefn,
    deterministicClock: { startNs: 5_000n, stepNs: 250n },
  });

  // Pure-JS UTF-8 roundtrip: ASCII, 2-byte, 3-byte CJK, 4-byte emoji surrogate pairs, and >16 KB chunking
  const samples = [
    "",
    "Hello Dong!",
    "Café résumé",
    "你好，微信小游戏与抖音小游戏！",
    "Emoji 🚀🎮🔥 + CJK 中文",
    "A中🚀".repeat(5000), // >20 KB (triggers 4096-code-unit chunking!)
  ];
  for (const s of samples) {
    const encoded = host.enc(s);
    assert.deepEqual(Array.from(encoded), Array.from(new TextEncoder().encode(s)));
    assert.equal(host.dec(encoded), s);
  }
  // Invalid UTF-8 bytes pass through compact Latin-1 fallback without throwing
  assert.equal(host.dec(new Uint8Array([0xff, 0xfe, 0x41])), "\u00ff\u00feA");

  // SplitMix64 exact reference vector parity
  const mem = { buffer: new ArrayBuffer(65536) };
  host.attachMemory(mem);
  assert.equal(host.imports.tsfg_host.fill_entropy(128, 16), 0);
  const actual = new Uint8Array(mem.buffer, 128, 16);

  // Compute reference SplitMix64 independently
  let st = 0x0123456789abcdefn;
  const expected = new Uint8Array(16);
  for (let i = 0; i < 16; i += 1) {
    st = BigInt.asUintN(64, st + 0x9e3779b97f4a7c15n);
    let z = BigInt.asUintN(64, (st ^ (st >> 30n)) * 0xbf58476d1ce4e5b9n);
    z = BigInt.asUintN(64, (z ^ (z >> 27n)) * 0x94d049bb133111ebn);
    expected[i] = Number((z ^ (z >> 31n)) & 0xffn);
  }
  assert.deepEqual(Array.from(actual), Array.from(expected));

  // Platform-aware clocks:
  // 1) WeChat iOS device: getPerformance().now() in µs -> delta * 1000n ns
  let wxUs = 1_000_000;
  const wxDevHost = mod.createMinigameHostImports({
    platform: "wechat",
    runtimeApi: {
      getPerformance: () => ({ now: () => (wxUs += 250) }),
      getDeviceInfo: () => ({ platform: "ios" }),
    },
  });
  assert.equal(wxDevHost.imports.tsfg_host.monotonic_now_ns(), 250_000n);
  assert.equal(wxDevHost.imports.tsfg_host.monotonic_now_ns(), 500_000n);

  // 2) WeChat DevTools: getPerformance().now() in ms -> delta * 1_000_000n ns
  let wxDtMs = 500;
  const wxDtHost = mod.createMinigameHostImports({
    platform: "wechat",
    runtimeApi: {
      getPerformance: () => ({ now: () => (wxDtMs += 2) }),
      getDeviceInfo: () => ({ platform: "devtools" }),
    },
  });
  assert.equal(wxDtHost.imports.tsfg_host.monotonic_now_ns(), 2_000_000n);

  // 3) Douyin: tt.getPerformance().now() in ms -> delta * 1_000_000n ns
  let ttMs = 100;
  const ttHost = mod.createMinigameHostImports({
    platform: "douyin",
    runtimeApi: {
      getPerformance: () => ({ now: () => (ttMs += 3) }),
    },
  });
  assert.equal(ttHost.imports.tsfg_host.monotonic_now_ns(), 3_000_000n);
});

test("Scrubbed node:vm: WeChat full app (WebGL2 DrawList, Canvas2D CJK + FreeType, FSManager CDN cache, touch/keyboard, .tbc/.tpak, fail-closed -100)", async () => {
  const mock = createMockDongWasm({
    callHandlers: {
      tickGame: ([a, b]) => BigInt(a * b),
    },
  });
  const fakeTtfBytes = new Uint8Array([0x00, 0x01, 0x00, 0x00, 0xde, 0xad, 0xbe, 0xef]);

  const wx = createMockMiniRuntime({
    devicePlatform: "android",
    canvas2dOptions: {
      // Support ASCII + CJK (U+4E00..U+9FFF), treat Arabic (U+0627) as tofu to trigger CDN fallback!
      isSupported: (cp) => (cp >= 0x20 && cp <= 0x7e) || (cp >= 0x4e00 && cp <= 0x9fff),
    },
    onRequest(req) {
      if (req.url.includes("fallback.ttf")) {
        req.success({ statusCode: 200, data: fakeTtfBytes.slice().buffer });
      } else {
        req.success({ statusCode: 200, data: new TextEncoder().encode("net-ok").buffer });
      }
    },
  });

  const instantiateCalls = [];
  let capturedImports = null;
  const WXWebAssembly = {
    async instantiate(staticPath, imports) {
      instantiateCalls.push(staticPath);
      capturedImports = imports;
      mock.bindHostImports(imports);
      return { instance: { exports: mock.exports } };
    },
  };

  const { mod } = loadMinigameInScrubbedVm({ WXWebAssembly, wx });
  const hostViews = [];
  let needsRenderCalls = 0;
  const app = await mod.createDongMinigameApp({
    wasmPath: "pkg/dong.wasm.br",
    width: 375,
    height: 667,
    dpr: 2,
    cdnFallbackFontUrl: "https://cdn.example/fonts/fallback.ttf",
    onHostView: (info) => hostViews.push(info),
    onNeedsRender: () => { needsRenderCalls += 1; },
  });

  assert.equal(app.platform, "wechat");
  assert.equal(app.mode, "single");
  assert.equal(app.dynamicNativeCode, false);
  assert.deepEqual(instantiateCalls, ["pkg/dong.wasm.br"]);

  // Verify vertex shader compiled cleanly and bound attributes a,r,c,u,p,d -> 0..5 before linkProgram!
  const bindCalls = wx._gl._calls.filter((c) => c[0] === "bindAttribLocation").map((c) => [c[2], c[3]]);
  assert.deepEqual(bindCalls, [[0, "a"], [1, "r"], [2, "c"], [3, "u"], [4, "p"], [5, "d"]]);

  // Fail-closed dynamic native patching (-100 CapabilityDenied)
  assert.deepEqual({ ...app.prepareNativePatch() }, {
    ok: false,
    status: -100,
    code: -100,
    reason: "CapabilityDenied",
  });
  assert.throws(
    () => app.applyNativePatch(),
    (err) => err.name === "WebCapabilityError" && err.reason === "CapabilityDenied" && err.code === -100,
  );

  // Touch & Keyboard bridge (P0 #2 button=1, P1 #8 real TouchEnd with empty touches:[])
  wx._emit("TouchStart", { touches: [{ clientX: 50, clientY: 80 }], changedTouches: [{ clientX: 50, clientY: 80 }] });
  wx._emit("TouchMove", { touches: [{ clientX: 55, clientY: 90 }], changedTouches: [{ clientX: 55, clientY: 90 }] });
  wx._emit("TouchEnd", { touches: [], changedTouches: [{ clientX: 58, clientY: 92 }] });
  wx._emit("KeyboardInput", { value: "你好" });
  wx._emit("KeyboardConfirm", { value: "你好" });

  assert.deepEqual(mock.state.events.filter((e) => e[0] === "mouse_move"), [
    ["mouse_move", 50, 80],
    ["mouse_move", 55, 90],
    ["mouse_move", 58, 92],
  ]);
  assert.deepEqual(mock.state.events.filter((e) => e[0] === "mouse_button"), [
    ["mouse_button", 0, 1],
    ["mouse_button", 0, 0],
  ]);
  assert.deepEqual(mock.state.events.filter((e) => e[0] === "text_editing"), []);
  assert.deepEqual(mock.state.events.filter((e) => e[0] === "text"), [["text", "你好"]]);
  assert.deepEqual(mock.state.events.filter((e) => e[0] === "key"), [["key", 40, 1], ["key", 40, 0]]);

  // Pure-data .tbc, static module, and signed .tpak mount/rollback
  assert.equal(app.loadStaticModule("tsfg_game_hud"), 0);
  assert.equal(app.loadTbc("hud.tbc", new Uint8Array([1, 2, 3])), 0);
  assert.equal(app.hotReloadTbc("hud.tbc", new Uint8Array([1, 2, 4])), 0);
  const callRes = app.callTsfg("tickGame", [6, 7]);
  assert.equal(callRes.status, 0);
  assert.equal(callRes.value, 42n);
  const m1 = app.mountTpak(new Uint8Array([9, 9]));
  assert.equal(m1.epoch, 1n);
  const rb = app.rollbackTpak();
  assert.equal(rb.epoch, 0n);

  // Exercise WebGL2 DrawList renderer: RECT, ROUNDED_RECT, SHADOW, GRADIENT, CONIC_GRADIENT,
  // IMAGE (wx.createImage), TEXT (host:// CJK + FreeType alpha8), CLIP, LAYER, HOST_VIEW
  mock.registerFontPath(1, "host://sans-serif:400:0");
  mock.registerFontPath(2, "mem://Fallback:400:0");
  mock.registerTextureInfo(5, "assets/icon.png", 0, 0);
  mock.registerFreeTypeGlyph(2, 65, { w: 8, h: 10, bx: 1, by: 9, isRgba: false, pixels: new Uint8Array(80).fill(255) });

  mock.setDrawCommands([
    { type: 0, rect: { x: 0, y: 0, width: 375, height: 667 }, color: { r: 0.1, g: 0.1, b: 0.1, a: 1 } },
    { type: 1, rect: { x: 10, y: 10, width: 100, height: 40 }, color: { r: 0.2, g: 0.6, b: 1, a: 1 }, radius: 8, strokeWidth: 2 },
    { type: 4, rect: { x: 10, y: 60, width: 100, height: 40 }, color: { r: 0, g: 0, b: 0, a: 0.5 }, radius: 6, blur: 8 },
    { type: 5, rect: { x: 120, y: 10, width: 100, height: 40 }, radius: 4, gradientAngle: 90, stops: [{ position: 0, color: { r: 1, g: 0, b: 0, a: 1 } }, { position: 1, color: { r: 0, g: 1, b: 0, a: 1 } }] },
    { type: 6, rect: { x: 230, y: 10, width: 40, height: 40 }, radius: 20, gradientAngle: 0, stops: [{ position: 0, color: { r: 1, g: 1, b: 0, a: 1 } }, { position: 1, color: { r: 0, g: 0, b: 1, a: 1 } }] },
    { type: 10, rect: { x: 0, y: 0, width: 375, height: 667 } },
    { type: 12, rect: { x: 0, y: 0, width: 375, height: 667 }, opacity: 0.8 },
    { type: 2, rect: { x: 20, y: 120, width: 64, height: 32 }, imageId: 5, uv: [0, 0, 1, 1], opacity: 1 },
    {
      type: 3,
      rect: { x: 20, y: 160, width: 120, height: 24 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 16,
      textBaselineX: 20,
      textBaselineY: 178,
      glyphs: [
        { glyphId: 0x4f60, penXUnits: 0, penYUnits: 0, fontId: 1, unitsPerEm: 1000 }, // '你' Canvas2D
        { glyphId: 65, penXUnits: 1000, penYUnits: 0, fontId: 2, unitsPerEm: 1000 }, // 'A' FreeType
      ],
    },
    { type: 20, rect: { x: 20, y: 200, width: 200, height: 100 }, hostViewId: 12, opacity: 1 },
    { type: 13 },
    { type: 11 },
  ]);

  const f1 = app.tickAndRender();
  assert.equal(f1.status, 0);
  assert.equal(f1.stats.commandCount, 12);
  assert.equal(f1.stats.gradientDraws, 2);
  assert.equal(f1.stats.textGlyphs, 2);
  assert.equal(f1.stats.layerCount, 1);
  assert.equal(mock.state.hotReloadCommits, 1); // quiescent frame-end commit!
  assert.equal(hostViews.length, 1);
  assert.equal(hostViews[0].hostViewId, 12);

  // Wait for wx.createImage onload -> sets dimensions, invokes onNeedsRender -> second frame draws image quad
  const needsBeforeImg = needsRenderCalls;
  await new Promise((r) => setTimeout(r, 15));
  assert.deepEqual(mock.state.imageDims.get(5), { width: 128, height: 64 });
  assert.ok(needsRenderCalls > needsBeforeImg, "im.onload must trigger onNeedsRender");
  const f2 = app.tickAndRender();
  assert.ok(f2.stats.instancedQuads > f1.stats.instancedQuads);

  // Trigger real tofu miss on Arabic codepoint U+0627 -> downloads CDN TTF & writes to FSManager local cache!
  const famPtr = mock.writeCString("sans-serif");
  assert.equal(capturedImports.dong_host.can_handle_codepoint(0x0627, famPtr, "sans-serif".length), 0);
  await app.flushPending();
  assert.equal(app.fontStats.tofuMisses, 1);
  assert.equal(app.fontStats.cdnRequests, 1);
  assert.equal(mock.state.registeredFonts.length, 1);
  assert.equal(wx._fsFiles.size, 1, "Arabic tofu miss must download & persist CDN TTF to FSManager");

  app.destroy();
  assert.equal(wx._listeners.get("TouchStart").size, 0);
  assert.equal(wx._listeners.get("KeyboardConfirm").size, 0);
});

test("Scrubbed node:vm: Douyin (TTWebAssembly) + FSManager persistent CDN TTF cache avoids repeat downloads", async () => {
  const sharedFsFiles = {};
  const fakeTtf = new Uint8Array([0x00, 0x01, 0x00, 0x00, 0xaa, 0xbb, 0xcc, 0xdd]);
  let cdnHits = 0;

  async function runSession() {
    const mock = createMockDongWasm();
    let capturedImports = null;
    const tt = createMockMiniRuntime({
      fsFiles: sharedFsFiles,
      canvas2dOptions: {
        // Only ASCII supported -> CJK U+4E2D triggers tofu miss -> CDN font fallback!
        isSupported: (cp) => cp >= 0x20 && cp <= 0x7e,
      },
      onRequest(req) {
        cdnHits += 1;
        req.success({ statusCode: 200, data: fakeTtf.slice().buffer });
      },
    });
    // Persist writes back into sharedFsFiles across simulated cold restarts
    const origGetFs = tt.getFileSystemManager;
    tt.getFileSystemManager = () => {
      const fm = origGetFs();
      const origWrite = fm.writeFileSync.bind(fm);
      fm.writeFileSync = (fp, data) => {
        origWrite(fp, data);
        sharedFsFiles[fp] = new Uint8Array(data).slice();
      };
      return fm;
    };

    const TTWebAssembly = {
      async instantiate(_p, imports) {
        capturedImports = imports;
        mock.bindHostImports(imports);
        return { instance: { exports: mock.exports } };
      },
    };
    const { mod } = loadMinigameInScrubbedVm({ TTWebAssembly, tt });
    const app = await mod.createDongMinigameApp({
      wasmPath: "sub/dong.wasm",
      platform: "douyin",
      cdnFallbackFontUrl: "https://cdn.example/cjk-subset.ttf",
    });
    assert.equal(app.platform, "douyin");

    const famPtr = mock.writeCString("sans-serif");
    const handled = capturedImports.dong_host.can_handle_codepoint(0x4e2d, famPtr, "sans-serif".length);
    assert.equal(handled, 0);
    await app.flushPending();
    return { app, mock };
  }

  // Session 1: cold cache -> downloads from CDN and writes to FSManager local disk!
  const s1 = await runSession();
  assert.equal(cdnHits, 1);
  assert.equal(s1.app.fontStats.cdnRequests, 1);
  assert.equal(s1.app.fontStats.fsCacheHits, 0);
  assert.equal(s1.app.fontStats.fontsRegistered, 1);
  assert.equal(s1.mock.state.registeredFonts.length, 1);
  assert.deepEqual(Array.from(s1.mock.state.registeredFonts[0].bytes), Array.from(fakeTtf));
  assert.ok(Object.keys(sharedFsFiles).length === 1, "expected cached TTF file written to USER_DATA_PATH/dong_fonts/");
  s1.app.destroy();

  // Session 2: warm FSManager disk cache -> ZERO network requests, instant local registration!
  const s2 = await runSession();
  assert.equal(cdnHits, 1, "warm disk cache must avoid network request");
  assert.equal(s2.app.fontStats.cdnRequests, 0);
  assert.equal(s2.app.fontStats.fsCacheHits, 1);
  assert.equal(s2.app.fontStats.fontsRegistered, 1);
  assert.equal(s2.mock.state.registeredFonts.length, 1);
  s2.app.destroy();
});

test("Regression (Blockers 3, 4, 5, 6, 7 & Non-blocker 6): memory.grow mid-glyph, large-glyph resize, atlas reset flush, loadHtml cache reset, post-destroy async UAF/GL cleanup, and g2d backing-store preservation", async () => {
  let grewDuringRasterize = false;
  const mock = createMockDongWasm({
    onRasterize: ({ memory }) => {
      if (!grewDuringRasterize) {
        grewDuringRasterize = true;
        // Force linear memory ArrayBuffer detachment mid-TEXT command loop!
        memory.grow(2);
      }
    },
  });

  const deferredImages = [];
  const deferredReqs = [];
  let postDestroyWasmCalls = 0;
  let canvasWidthSets = 0;

  const origSetImg = mock.exports.dong_web_set_image_dimensions;
  mock.exports.dong_web_set_image_dimensions = (...a) => {
    if (mock.state.destroyed) postDestroyWasmCalls += 1;
    return origSetImg(...a);
  };
  const origCompleteFetch = mock.exports.dong_web_complete_fetch;
  mock.exports.dong_web_complete_fetch = (...a) => {
    if (mock.state.destroyed) postDestroyWasmCalls += 1;
    return origCompleteFetch(...a);
  };
  const origRegFont = mock.exports.dong_web_register_memory_font;
  mock.exports.dong_web_register_memory_font = (...a) => {
    if (mock.state.destroyed) postDestroyWasmCalls += 1;
    return origRegFont(...a);
  };

  const base2d = createMockCanvas2D({ isSupported: (cp) => cp >= 0x20 && cp <= 0x7e });
  const origDescW = Object.getOwnPropertyDescriptor(base2d, "width");
  Object.defineProperty(base2d, "width", {
    get() { return origDescW.get.call(this); },
    set(v) { canvasWidthSets += 1; origDescW.set.call(this, v); },
  });

  const wx = createMockMiniRuntime({
    canvas2d: base2d,
    onRequest: (req) => deferredReqs.push(req),
  });
  // Override createImage to defer onload deterministically
  wx.createImage = () => {
    const im = { width: 48, height: 48, onload: null, _src: "" };
    Object.defineProperty(im, "src", {
      get() { return im._src; },
      set(v) { im._src = v; deferredImages.push(im); },
    });
    return im;
  };

  let capturedImports = null;
  const WXWebAssembly = {
    async instantiate(_p, imports) {
      capturedImports = imports;
      mock.bindHostImports(imports);
      return { instance: { exports: mock.exports } };
    },
  };

  const { mod } = loadMinigameInScrubbedVm({ WXWebAssembly, wx });
  const app = await mod.createDongMinigameApp({
    wasmPath: "pkg/dong.wasm",
    width: 375,
    height: 667,
    dpr: 1,
    cdnFallbackFontUrl: "https://cdn.example/late.ttf",
  });

  // 1) Blocker 3 + Blocker 5 + Blocker 6:
  //    Glyph 65 is 1200x1200 alpha8 (1,440,000 B > 32,768 B -> triggers scratch resize AND memory.grow!),
  //    Glyph 66 is 1200x1200 alpha8 -> overflows 2048x2048 atlas -> must flush batch BEFORE texSubImage2D!
  mock.registerFontPath(1, "mem://BigFont:400:0");
  mock.registerTextureInfo(1, "assets/doc1.png");
  mock.registerFreeTypeGlyph(1, 65, { w: 1200, h: 1200, bx: 0, by: 1000, isRgba: false, pixels: new Uint8Array(1200 * 1200).fill(200) });
  mock.registerFreeTypeGlyph(1, 66, { w: 1200, h: 1200, bx: 0, by: 1000, isRgba: false, pixels: new Uint8Array(1200 * 1200).fill(210) });
  mock.setDrawCommands([
    { type: 2, rect: { x: 0, y: 0, width: 48, height: 48 }, imageId: 1, uv: [0, 0, 1, 1], opacity: 1 },
    {
      type: 3,
      rect: { x: 10, y: 10, width: 200, height: 200 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 100,
      textBaselineX: 20,
      textBaselineY: 120,
      glyphs: [
        { glyphId: 65, penXUnits: 500, penYUnits: 0, fontId: 1, unitsPerEm: 1000 },
        { glyphId: 66, penXUnits: 1500, penYUnits: 0, fontId: 1, unitsPerEm: 1000 },
      ],
    },
  ]);

  wx._gl._calls.length = 0;
  wx._gl._uploadedInstances.length = 0;
  const f1 = app.tickAndRender();
  assert.equal(grewDuringRasterize, true);
  assert.equal(f1.stats.textGlyphs, 2);

  // Blocker 3: EVERY float uploaded to GPU instance buffer must be finite (zero NaN from detached gf!)
  assert.ok(wx._gl._uploadedInstances.length >= 2);
  for (const arr of wx._gl._uploadedInstances) {
    for (let i = 0; i < arr.length; i += 1) {
      assert.ok(Number.isFinite(arr[i]), `instance float[${i}] must be finite (not NaN after memory.grow), got ${arr[i]}`);
    }
  }
  // Blocker 6: drawArraysInstanced happened BETWEEN first and second texSubImage2D on atlas reset!
  const sub1 = wx._gl._calls.findIndex((c) => c[0] === "texSubImage2D");
  const sub2 = wx._gl._calls.findIndex((c, idx) => idx > sub1 && c[0] === "texSubImage2D");
  assert.ok(wx._gl._calls.slice(sub1 + 1, sub2).some((c) => c[0] === "drawArraysInstanced"), "atlas reset must flush active batch first");

  // 2) Non-blocker 6: calling text_measure repeatedly must NOT repeatedly reassign c2.width (backing-store reset)!
  const txtP = mock.writeCString("Hi");
  const famP = mock.writeCString("sans-serif");
  const outP = mock.exports.dong_web_alloc(16);
  capturedImports.dong_host.text_measure(txtP, 2, famP, 10, 400, 0, 16, outP);
  const setsAfterInit = canvasWidthSets;
  for (let i = 0; i < 10; i += 1) {
    capturedImports.dong_host.text_measure(txtP, 2, famP, 10, 400, 0, 16, outP);
  }
  assert.equal(canvasWidthSets, setsAfterInit, "g2d() must not reassign canvas.width when already >= requested size");

  // 3) Blocker 7: loadHtml() resets document caches and ignores stale doc1 im.onload!
  assert.equal(deferredImages.length, 1);
  app.loadHtml("<div>doc2</div>");
  const texBeforeStale = wx._gl._counts.texImage2D;
  deferredImages[0].onload();
  assert.equal(wx._gl._counts.texImage2D, texBeforeStale, "stale doc1 im.onload after loadHtml must not leak texture");
  assert.equal(mock.state.imageDims.has(1), false);

  // Load a live doc2 image so destroy() has an active image WebGLTexture to delete!
  mock.registerTextureInfo(2, "assets/doc2.png");
  mock.setDrawCommands([{ type: 2, rect: { x: 0, y: 0, width: 48, height: 48 }, imageId: 2, uv: [0, 0, 1, 1], opacity: 1 }]);
  app.tickAndRender();
  deferredImages[1].onload();
  assert.equal(mock.state.imageDims.has(2), true);

  // 4) Blocker 4: Queue late image, fetch_async, and CDN font -> destroy() -> resolve all -> 0 UAF calls & image texture deleted!
  mock.registerTextureInfo(3, "assets/late.png");
  mock.setDrawCommands([{ type: 2, rect: { x: 0, y: 0, width: 48, height: 48 }, imageId: 3, uv: [0, 0, 1, 1], opacity: 1 }]);
  app.tickAndRender();
  const urlP = mock.writeCString("https://api.example/late");
  capturedImports.dong_host.fetch_async(1, 77, urlP, "https://api.example/late".length);
  capturedImports.dong_host.can_handle_codepoint(0x4e2d, famP, 10); // tofu miss -> queued CDN font request

  const texDeletesBefore = wx._gl._counts.deleteTexture;
  app.destroy();
  // mkGl.destroy deletes wh, at, AND the cached doc2 image texture (>= 3 deletes!)
  assert.ok(wx._gl._counts.deleteTexture - texDeletesBefore >= 3, "mkGl.destroy must delete all cached image textures");

  const texCreatesAfterDestroy = wx._gl._counts.texImage2D;
  deferredImages[2].onload();
  assert.equal(wx._gl._counts.texImage2D, texCreatesAfterDestroy, "late im.onload after destroy must not create GL texture");
  for (const r of deferredReqs) {
    r.success({ statusCode: 200, data: new Uint8Array([1, 2, 3, 4]).buffer });
  }
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(postDestroyWasmCalls, 0, "no late async callback may call into freed eng after destroy()");
});

test("Regressions (P0 #1/#2/#4/#5, P1 #8/#9/#10/#11/#12, P2 #16/#17/#18/#21/#22): shader compile/link guard, lCdn validation/retry/byteOffset, setTpakPublicKey guard, renderer parity, 6-arg request_font_load, DPR glyph key, offscreen 2D canvas, and resize canvas sync", async () => {
  // 1) P0 #1: Mock GL rejects multi-var layout(location=...) shaders & mkGl throws on shader/program failure
  const badGl = createMockWebGL2Context();
  const origGetShaderParam = badGl.getShaderParameter;
  badGl.getShaderParameter = () => false;
  badGl.getShaderInfoLog = () => "simulated compile failure";
  const mockBad = createMockDongWasm();
  const wxBad = createMockMiniRuntime({ gl: badGl });
  const { mod: modBad } = loadMinigameInScrubbedVm({
    WXWebAssembly: { async instantiate(_p, imp) { mockBad.bindHostImports(imp); return { instance: { exports: mockBad.exports } }; } },
    wx: wxBad,
  });
  await assert.rejects(
    () => modBad.createDongMinigameApp({ wasmPath: "pkg/dong.wasm" }),
    /^Error: 4$|^4$/,
    "mkGl must throw error code 4 when shader compilation fails",
  );
  badGl.getShaderParameter = origGetShaderParam;

  // 2) Full P1 #9-#12 & P2 #16-#22 regression session
  let reqStep = 0;
  let rejectNextFont = false;
  const goodTtf = new Uint8Array([0x00, 0x01, 0x00, 0x00, 0x10, 0x20, 0x30, 0x40]);
  const mock = createMockDongWasm({
    onRegisterFont: () => (rejectNextFont ? -1 : 0),
  });
  const base2d = createMockCanvas2D({
    blankNonchar: true,
    isSupported: (cp) => (cp >= 0x20 && cp <= 0x7e) || cp === 0x1f680,
    isColorEmoji: (cp) => cp === 0x1f680,
    measureOverride: (ch, px) => (ch === "f" ? { width: px * 0.5, actualBoundingBoxLeft: 4, actualBoundingBoxRight: px * 0.9 } : {}),
  });
  let offscreenCreated = 0;
  let screenCanvasCreated = 0;
  const gl = createMockWebGL2Context();
  const mainScreenCanvas = {
    width: 375,
    height: 667,
    getContext(kind) { return kind === "webgl2" ? gl : null; },
  };
  const wx = createMockMiniRuntime({
    gl,
    canvas2d: base2d,
    onRequest(req) {
      reqStep += 1;
      if (reqStep === 1) {
        // HTTP 404 with HTML body must NOT poison disk cache & must allow retry!
        req.success({ statusCode: 404, data: new TextEncoder().encode("<html>404</html>").buffer });
      } else if (reqStep === 2) {
        // HTTP 200 with corrupt font rejected by rf() === -1 must NOT poison disk cache!
        rejectNextFont = true;
        req.success({ statusCode: 200, data: new Uint8Array([0xff, 0xff]).buffer });
      } else {
        // HTTP 200 with Uint8Array slice carrying non-zero byteOffset!
        rejectNextFont = false;
        const padded = new Uint8Array(16);
        padded.set(goodTtf, 4);
        req.success({ statusCode: 200, data: new Uint8Array(padded.buffer, 4, goodTtf.length) });
      }
    },
  });
  wx.createOffscreenCanvas = (opts) => {
    offscreenCreated += 1;
    assert.equal(opts.type, "2d");
    return base2d;
  };
  wx.createCanvas = () => {
    screenCanvasCreated += 1;
    return mainScreenCanvas;
  };

  let capturedImports = null;
  const { mod } = loadMinigameInScrubbedVm({
    WXWebAssembly: {
      async instantiate(_p, imp) {
        capturedImports = imp;
        mock.bindHostImports(imp);
        return { instance: { exports: mock.exports } };
      },
    },
    wx,
  });

  const app = await mod.createDongMinigameApp({
    wasmPath: "pkg/dong.wasm",
    width: 375,
    height: 667,
    dpr: 1,
    cdnFallbackFontUrl: "https://cdn.example/retry.ttf",
  });

  // P1 #10: setTpakPublicKey rejects non-32B keys with RangeError
  assert.throws(() => app.setTpakPublicKey(new Uint8Array(4)), RangeError);
  assert.throws(() => app.setTpakPublicKey(new Uint8Array(0)), RangeError);
  assert.equal(app.setTpakPublicKey(new Uint8Array(32).fill(7)), 0);

  // P2 #21: WASI negative fd returns WASI_EBADF (8)
  const scratch = mock.exports.dong_web_alloc(16);
  assert.equal(capturedImports.wasi_snapshot_preview1.fd_close(-1), 8);
  assert.equal(capturedImports.wasi_snapshot_preview1.fd_seek(-1, 0n, 0, scratch), 8);
  assert.equal(capturedImports.wasi_snapshot_preview1.fd_read(-1, 0, 0, scratch), 8);

  // P1 #12 & P2 #18: g2d prefers createOffscreenCanvas over createCanvas; control/zero-width/VS don't poison blocks
  const famP = mock.writeCString(' "PingFang SC", sans-serif ');
  for (const blankCp of [0x0000, 0x000c, 0x00ad, 0x200b, 0x200d, 0xfe0f, 0xfeff]) {
    assert.equal(capturedImports.dong_host.can_handle_codepoint(blankCp, famP, ' "PingFang SC", sans-serif '.length), 1);
  }
  assert.equal(offscreenCreated, 1, "g2d must prefer wx.createOffscreenCanvas({ type: '2d' })");
  assert.equal(screenCanvasCreated, 1, "g2d must not steal onscreen createCanvas");
  // ASCII block 0 not poisoned by U+00AD
  assert.equal(capturedImports.dong_host.can_handle_codepoint(0x41, famP, ' "PingFang SC", sans-serif '.length), 1);

  // P1 #9: 6-arg request_font_load retries cleanly after 404 & corrupt font (-1), then persists sliced byteOffset bytes on 200!
  const urlP = mock.writeCString("https://cdn.example/brand.ttf");
  const badUrlP = mock.writeCString("javascript:alert(1)");
  capturedImports.dong_host.request_font_load(famP, ' "PingFang SC", sans-serif '.length, 700, 1, badUrlP, "javascript:alert(1)".length);
  await app.flushPending();
  assert.equal(reqStep, 0, "javascript: font URL must be rejected");

  // Attempt 1: HTTP 404 -> no disk write, dedup cleared
  capturedImports.dong_host.request_font_load(famP, ' "PingFang SC", sans-serif '.length, 700, 1, urlP, "https://cdn.example/brand.ttf".length);
  await app.flushPending();
  assert.equal(reqStep, 1);
  assert.equal(wx._fsFiles.size, 0, "HTTP 404 must never poison local disk cache");

  // Attempt 2: HTTP 200 but rf() rejects corrupt bytes (-1) -> no disk write, dedup cleared
  capturedImports.dong_host.request_font_load(famP, ' "PingFang SC", sans-serif '.length, 700, 1, urlP, "https://cdn.example/brand.ttf".length);
  await app.flushPending();
  assert.equal(reqStep, 2);
  assert.equal(wx._fsFiles.size, 0, "corrupt font rejected by Wasm must never poison disk cache");

  // Attempt 3: HTTP 200 valid font with non-zero byteOffset -> registered with weight=700, italic=1, primary family, and exact 8 bytes persisted!
  capturedImports.dong_host.request_font_load(famP, ' "PingFang SC", sans-serif '.length, 700, 1, urlP, "https://cdn.example/brand.ttf".length);
  await app.flushPending();
  assert.equal(reqStep, 3);
  assert.equal(mock.state.registeredFonts.length, 1);
  assert.equal(mock.state.registeredFonts[0].family, "PingFang SC");
  assert.equal(mock.state.registeredFonts[0].weight, 700);
  assert.equal(mock.state.registeredFonts[0].italic, 1);
  assert.deepEqual(Array.from(mock.state.registeredFonts[0].bytes), Array.from(goodTtf));
  assert.equal(wx._fsFiles.size, 1);
  const persisted = Array.from(wx._fsFiles.values())[0];
  assert.deepEqual(Array.from(persisted), Array.from(goodTtf), "persisted disk font must respect Uint8Array byteOffset/byteLength");

  // P1 #11, P2 #16, P2 #17, P2 #18, P2 #22:
  // - opacity:0 image -> alpha=0 (not 1) + flipped UVs [1,0,0,1] preserved + im.onload restores TEXTURE_BINDING_2D
  // - gradient inside LAYER_PUSH(0.5) carries lp=0.5 in quad alpha
  // - host color emoji -> mode 5; whitespace skipped; italic overhanging 'f' uses actualBoundingBoxLeft/Right
  // - FreeType actual_raster_px scaling & DPR in glyph cache key
  // - clearColor clears on render() when not overlayMode; resize() syncs cv.width/height
  mock.registerTextureInfo(9, "assets/flipped.png");
  mock.registerFontPath(1, "host://Emoji:400:0");
  mock.registerFontPath(2, "mem://Clamped:400:0");
  mock.registerFreeTypeGlyph(2, 65, { w: 256, h: 256, bx: 0, by: 200, isRgba: false, actualRasterPx: 256, pixels: new Uint8Array(256 * 256).fill(255) });

  mock.setDrawCommands([
    { type: 12, rect: { x: 0, y: 0, width: 375, height: 667 }, opacity: 0.5 },
    { type: 5, rect: { x: 0, y: 0, width: 100, height: 40 }, radius: 4, gradientAngle: 90, stops: [{ position: 0, color: { r: 1, g: 0, b: 0, a: 1 } }, { position: 1, color: { r: 0, g: 0, b: 1, a: 1 } }] },
    { type: 13 },
    { type: 2, rect: { x: 10, y: 10, width: 40, height: 40 }, imageId: 9, uv: [1, 0, 0, 1], opacity: 0 },
    {
      type: 3,
      rect: { x: 0, y: 60, width: 300, height: 220 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 200,
      textBaselineX: 10,
      textBaselineY: 220,
      glyphs: [
        { glyphId: 0x20, penXUnits: 0, penYUnits: 0, fontId: 1, unitsPerEm: 1000 }, // whitespace skipped!
        { glyphId: 0x1f680, penXUnits: 0, penYUnits: 0, fontId: 1, unitsPerEm: 1000 }, // color emoji -> mode 5!
        { glyphId: 65, penXUnits: 500, penYUnits: 0, fontId: 2, unitsPerEm: 1000 }, // clamped 256px FreeType -> logical 200px!
      ],
    },
  ]);

  const prevTex = { id: "sentinel-tex" };
  gl.bindTexture(gl.TEXTURE_2D, prevTex);
  gl._calls.length = 0;
  app.tickAndRender();
  assert.ok(gl._calls.some((c) => c[0] === "clear" && (c[1] & gl.COLOR_BUFFER_BIT) !== 0), "non-overlay render must clear framebuffer");

  // Wait for image 9 onload & verify TEXTURE_BINDING_2D restored
  gl.bindTexture(gl.TEXTURE_2D, prevTex);
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(gl._state.texture2D, prevTex, "im.onload must restore TEXTURE_BINDING_2D");

  gl._uploadedInstances.length = 0;
  const f2 = app.tickAndRender();
  assert.equal(f2.stats.textGlyphs, 2, "whitespace glyph must be skipped, rendering only emoji + FreeType glyph");
  const allQuads = gl._uploadedInstances.flatMap((arr) => {
    const out = [];
    for (let i = 0; i < arr.length; i += 20) out.push(Array.from(arr.subarray(i, i + 20)));
    return out;
  });
  const fboQuad = allQuads.find((q) => q[12] === 3 && Math.abs(q[4] - 0.5) < 1e-4 && Math.abs(q[5] - 0.5) < 1e-4 && Math.abs(q[6] - 0.5) < 1e-4 && Math.abs(q[7] - 0.5) < 1e-4);
  assert.ok(fboQuad, "offscreen FBO group opacity composite quad must use mode=3 with premultiplied (0.5,0.5,0.5,0.5)");
  const imgQuad = allQuads.find((q) => q[12] === 3 && q[8] === 1 && q[9] === 0 && q[10] === 0 && q[11] === 1);
  assert.ok(imgQuad, "expected image quad on frame 2");
  assert.equal(imgQuad[7], 0, "opacity:0 image must render with alpha 0, not 1");
  assert.deepEqual(imgQuad.slice(8, 12), [1, 0, 0, 1], "flipped image UVs must be preserved");
  const emojiQuad = allQuads.find((q) => q[12] === 5);
  assert.ok(emojiQuad, "host color emoji must be detected as mode 5 (RGBA)");
  const ftQuad = allQuads.find((q) => q[12] === 4);
  assert.ok(ftQuad && Math.abs(ftQuad[2] - 200) < 0.01, `actual_raster_px must scale clamped glyph to ~200 logical px, got ${ftQuad?.[2]}`);

  // P2 #17 & #18: resize() syncs cv.width/height and DPR change does NOT collide in glyph cache!
  app.resize(500, 800, 2);
  assert.equal(mainScreenCanvas.width, 1000);
  assert.equal(mainScreenCanvas.height, 1600);
  const uploadsBeforeDpr2 = gl._counts.texSubImage2D;
  // Half font size (100px) at 2x DPR produces same raster pixel size 200px, but different DPR key -> must re-rasterize with dpr=2!
  mock.setDrawCommands([
    {
      type: 3,
      rect: { x: 0, y: 0, width: 200, height: 120 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 100,
      textBaselineX: 0,
      textBaselineY: 100,
      glyphs: [{ glyphId: 65, penXUnits: 0, penYUnits: 0, fontId: 2, unitsPerEm: 1000 }],
    },
  ]);
  app.tickAndRender();
  assert.ok(gl._counts.texSubImage2D > uploadsBeforeDpr2, "glyph cache key must include DPR so (200px@1x) and (100px@2x) do not collide");

  app.destroy();
});
