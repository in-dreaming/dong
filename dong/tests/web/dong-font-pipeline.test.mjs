// SPDX-License-Identifier: MIT
/**
 * Three-Tier Font Pipeline & CJK Degradation Test Suite (`@dong/web` + `@dong/minigame`).
 *
 * Covers:
 * - Tier 1: Zero-latency embedded/memory TTF (`dong_web_register_memory_font`) + VFS `@font-face`
 *   loading + FreeType glyph rasterization (alpha8, RGBA8 color emoji, large-glyph scratch resize)
 * - Tier 2: 0-KB Host System CJK via Canvas2D (`can_handle_codepoint` 12x12 tofu detection,
 *   256-codepoint block caching, whitespace bypass, `text_measure`, `rasterizeHostGlyph` HiDPI)
 * - Tier 3: Automatic CDN TTF fallback on tofu miss (deduplicated per family/URL, registered back
 *   into Wasm via `dong_web_register_memory_font` with relayout notification)
 * - Graceful headless degradation when Canvas2D is unavailable
 */

import test from "node:test";
import assert from "node:assert/strict";

import {
  TextProvider,
  createDongHost,
  createTsfgHost,
  WebGL2DrawListRenderer,
  DONG_DRAW_CMD,
} from "../../packages/dong-web/src/index.mjs";

import {
  createMockCanvas2D,
  createMockDongWasm,
  createMockWebGL2Context,
} from "./test-mocks.mjs";

test("Tier 2 Canvas2D tofu probe: supports CJK, caches 256-codepoint blocks, bypasses whitespace, and detects tofu misses", () => {
  const canvas2d = createMockCanvas2D({
    isSupported: (cp) => (cp >= 0x20 && cp <= 0x7e) || (cp >= 0x4e00 && cp <= 0x4eff),
  });
  const env = {
    OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
  };
  const tp = new TextProvider({ env, dpr: 2 });

  // Whitespace short-circuits without touching Canvas2D
  for (const ws of [0x20, 0x09, 0x0a, 0x0d, 0xa0, 0x3000]) {
    assert.equal(tp.canHandleCodepoint(ws, "sans-serif"), true);
  }
  assert.equal(canvas2d._stats.getImageDataCalls, 0);

  // First CJK probe in block U+4E00..U+4EFF renders tofu baseline + target glyph (2 getImageData calls)
  assert.equal(tp.canHandleCodepoint(0x4e2d, "PingFang SC"), true);
  const probesAfterFirst = canvas2d._stats.getImageDataCalls;
  assert.equal(probesAfterFirst, 2);

  // 20 more codepoints in the SAME 256-codepoint block hit cache with ZERO extra Canvas2D reads!
  for (let cp = 0x4e01; cp <= 0x4e14; cp += 1) {
    assert.equal(tp.canHandleCodepoint(cp, "PingFang SC"), true);
  }
  assert.equal(canvas2d._stats.getImageDataCalls, probesAfterFirst);
  assert.equal(tp.stats.probeHits, 20);
  assert.equal(tp.stats.tofuDetections, 0);

  // Unsupported script (e.g. Arabic U+0627) renders identical to tofu baseline -> returns false!
  assert.equal(tp.canHandleCodepoint(0x0627, "PingFang SC"), false);
  assert.equal(tp.stats.tofuDetections, 1);

  // Subsequent probe in same unsupported block returns cached false without extra tofu miss
  assert.equal(tp.canHandleCodepoint(0x0628, "PingFang SC"), false);
  assert.equal(tp.stats.probeHits, 21);
});

test("Tier 2 text_measure & rasterizeHostGlyph: parses host://family:weight:italic and scales by DPR", () => {
  const canvas2d = createMockCanvas2D();
  const env = {
    OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
  };
  const tp = new TextProvider({ env, dpr: 2 });

  const metrics = tp.measureText("你好A", "PingFang SC", 700, true, 20);
  assert.ok(metrics);
  // 2 CJK chars (20px each) + 1 ASCII char (12px) = 52px
  assert.equal(metrics.width, 52);
  assert.ok(metrics.ascent > 0);
  assert.ok(metrics.descent > 0);
  assert.ok(metrics.lineHeight >= 20 * 1.2 - 1e-4);

  const bmp = tp.rasterizeHostGlyph("host://PingFang SC:700:1", 0x4e2d, 20, 2);
  assert.ok(bmp);
  assert.equal(bmp.dpr, 2);
  // White monochrome glyph is detected as alpha-mask (isRgba === false) so CSS color tints it!
  assert.equal(bmp.isRgba, false);
  assert.ok(bmp.width >= 40);
  assert.ok(bmp.height >= 40);
  assert.equal(bmp.pixels.byteLength, bmp.width * bmp.height * 4);
  assert.ok(bmp.pixels.some((b) => b > 0), "expected non-empty rasterized glyph pixels");
});

test("Tier 1 -> Tier 2 -> Tier 3 degradation: tofu miss triggers deduplicated CDN TTF load, memory registration, and relayout", async () => {
  const mock = createMockDongWasm();
  const { memoryView } = createTsfgHost();
  memoryView.attachMemory(mock.memory);

  const canvas2d = createMockCanvas2D({
    // Simulate system lacking CJK fonts completely -> forces Tier 3 CDN TTF fallback!
    isSupported: (cp) => cp >= 0x20 && cp <= 0x7e,
  });
  const env = {
    OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
  };

  const fakeCjkTtf = new Uint8Array([0x00, 0x01, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44]);
  const localCustomTtf = new Uint8Array([0x4f, 0x54, 0x54, 0x4f, 0x55, 0x66, 0x77, 0x88]);
  let fetchCount = 0;
  let relayouts = 0;

  const fetchMock = async (url) => {
    fetchCount += 1;
    return {
      ok: true,
      status: 200,
      async arrayBuffer() { return fakeCjkTtf.slice().buffer; },
    };
  };

  const textProvider = new TextProvider({
    env,
    dpr: 1,
    fetch: fetchMock,
    cdnFallbackFontUrl: (family) => `https://cdn.example/fonts/${encodeURIComponent(family)}-cjk.ttf`,
  });

  const dongBundle = createDongHost({
    memoryView,
    textProvider,
    env,
    fetch: fetchMock,
    files: { "fonts/brand.otf": localCustomTtf },
    onRelayoutNeeded: () => { relayouts += 1; },
  });
  dongBundle.bindInstance(mock.exports, 0x1000);

  // 1) Tier 1 VFS @font-face font load registers synchronously from mounted files (0 network calls!)
  // Uses frozen 6-arg ABI: (famPtr, famLen, weight, italic, srcPtr, srcLen)
  const fBrand = mock.writeCString("BrandFont");
  const sBrand = mock.writeCString("fonts/brand.otf");
  dongBundle.dongHost.request_font_load(fBrand, "BrandFont".length, 700, 1, sBrand, "fonts/brand.otf".length);
  assert.equal(fetchCount, 0);
  assert.equal(mock.state.registeredFonts.length, 1);
  assert.equal(mock.state.registeredFonts[0].family, "BrandFont");
  assert.equal(mock.state.registeredFonts[0].weight, 700);
  assert.equal(mock.state.registeredFonts[0].italic, 1);
  assert.deepEqual(Array.from(mock.state.registeredFonts[0].bytes), Array.from(localCustomTtf));
  assert.equal(relayouts, 1);

  // 2) Tier 2 tofu misses across TWO different CJK blocks trigger CDN fallback ONCE (deduplicated!)
  const fSans = mock.writeCString("sans-serif");
  assert.equal(dongBundle.dongHost.can_handle_codepoint(0x4e2d, fSans, "sans-serif".length), 0); // U+4E2D
  assert.equal(dongBundle.dongHost.can_handle_codepoint(0x5000, fSans, "sans-serif".length), 0); // U+5000 (different block!)
  await textProvider.flushPendingFontLoads();
  await dongBundle.flushPendingFetches();

  assert.equal(fetchCount, 1, "CDN fallback font fetch must be deduplicated for same family/URL");
  assert.equal(mock.state.registeredFonts.length, 2);
  assert.equal(mock.state.registeredFonts[1].family, "sans-serif");
  assert.deepEqual(Array.from(mock.state.registeredFonts[1].bytes), Array.from(fakeCjkTtf));
  assert.equal(relayouts, 2);
});

test("Headless / no-Canvas2D graceful degradation + FreeType dynamic scratch growth on large glyphs", () => {
  const mock = createMockDongWasm();
  const { memoryView } = createTsfgHost();
  memoryView.attachMemory(mock.memory);

  // Headless env with NO OffscreenCanvas and NO document.createElement("canvas")
  const tp = new TextProvider({ env: {} });
  assert.equal(tp.canHandleCodepoint(0x4e2d, "sans-serif"), false);
  assert.equal(tp.measureText("Hello", "sans-serif", 400, false, 16), null);
  assert.equal(tp.rasterizeHostGlyph("host://sans-serif:400:0", 0x4e2d, 16, 1), null);

  // FreeType Tier 1/Tier 3 rasterizer still works in WebGL2DrawListRenderer even with headless TextProvider!
  let rasterizeCalls = 0;
  const mockGrow = createMockDongWasm({
    onRasterize: () => { rasterizeCalls += 1; },
  });
  memoryView.attachMemory(mockGrow.memory);
  const gl = createMockWebGL2Context();
  const renderer = new WebGL2DrawListRenderer(gl, { textProvider: tp, env: {} });
  mockGrow.registerFontPath(1, "mem://__dong_fallback__:400:0");
  // 300x300 alpha8 glyph = 90,000 bytes (> default 65,536B scratch buffer -> first call returns 0,
  // renderer grows scratch buffer & retries!)
  mockGrow.registerFreeTypeGlyph(1, 72, {
    w: 300,
    h: 300,
    bx: 2,
    by: 260,
    isRgba: false,
    pixels: new Uint8Array(300 * 300).fill(180),
  });
  mockGrow.setDrawCommands([
    {
      type: DONG_DRAW_CMD.TEXT,
      rect: { x: 0, y: 0, width: 320, height: 320 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 220,
      textBaselineX: 10,
      textBaselineY: 270,
      glyphs: [{ glyphId: 72, penXUnits: 0, penYUnits: 0, fontId: 1, unitsPerEm: 1000 }],
    },
  ]);

  const stats = renderer.render(mockGrow.exports, memoryView, 0x1000, 400, 300, 1);
  assert.equal(rasterizeCalls, 2, "expected initial cap-miss (rc=0) + retry after scratch resize");
  assert.equal(stats.textGlyphs, 1);
  assert.equal(gl._counts.texSubImage2D, 1);
  const uploadCall = gl._calls.find((c) => c[0] === "texSubImage2D");
  assert.equal(uploadCall[3], 300);
  assert.equal(uploadCall[4], 300);
  assert.equal(uploadCall[5], 300 * 300 * 4);

  // OOM realloc guard: if dong_web_alloc returns 0 for a larger glyph (400x400 = 160,000B > 131,072B),
  // renderer must fail cleanly without calling out_buf=0 or reading linear address 0!
  mockGrow.registerFreeTypeGlyph(1, 73, {
    w: 400,
    h: 400,
    bx: 0,
    by: 360,
    isRgba: false,
    pixels: new Uint8Array(400 * 400).fill(200),
  });
  const origAlloc = mockGrow.exports.dong_web_alloc;
  mockGrow.exports.dong_web_alloc = (sz) => (sz > 100000 ? 0 : origAlloc(sz));
  mockGrow.setDrawCommands([
    {
      type: DONG_DRAW_CMD.TEXT,
      rect: { x: 0, y: 0, width: 420, height: 420 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 300,
      textBaselineX: 10,
      textBaselineY: 370,
      glyphs: [{ glyphId: 73, penXUnits: 0, penYUnits: 0, fontId: 1, unitsPerEm: 1000 }],
    },
  ]);
  const oomStats = renderer.render(mockGrow.exports, memoryView, 0x1000, 400, 300, 1);
  assert.equal(oomStats.textGlyphs, 0, "OOM scratch realloc must skip glyph safely without reading address 0");
  renderer.destroy(mockGrow.exports);
});

test("Regressions (P0 #5, P1 #12, P1 #15, P2 #16): blank codepoint block safety, U+0378 tofu, relative @font-face URL, primary family, IDB onblocked/onabort, fetch timeout, actual_raster_px, and font cache invalidation", async () => {
  // 1) P1 #12: control/format/zero-width/VS chars never poison Unicode blocks, and U+0378 detects tofu even when U+FFFF is blank
  const canvas2d = createMockCanvas2D({
    blankNonchar: true,
    isSupported: (cp) => (cp >= 0x20 && cp <= 0x7e) || (cp >= 0x4e00 && cp <= 0x9fff),
  });
  const env = {
    OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
  };
  const fetchedUrls = [];
  const tp = new TextProvider({
    env,
    dpr: 1,
    fetch: async (url) => {
      fetchedUrls.push(url);
      return { ok: true, status: 200, async arrayBuffer() { return new Uint8Array([0, 1, 0, 0]).buffer; } };
    },
    cdnFallbackFontUrl: (fam) => `https://cdn.example/${encodeURIComponent(fam)}.ttf`,
  });

  for (const blankCp of [0x0000, 0x000c, 0x0020, 0x007f, 0x00a0, 0x00ad, 0x200b, 0x200d, 0x202a, 0x2060, 0xfe0f, 0xfeff]) {
    assert.equal(tp.canHandleCodepoint(blankCp, "sans-serif"), true, `blank U+${blankCp.toString(16)} must not fail`);
  }
  assert.equal(canvas2d._stats.getImageDataCalls, 0, "blank/control/VS codepoints must short-circuit before Canvas2D");
  // Block 0 (ASCII) was NOT poisoned by U+00AD!
  assert.equal(tp.canHandleCodepoint(0x41, "sans-serif"), true);
  // Real tofu (Arabic U+0627) is detected via U+0378 baseline even though U+FFFF renders blank!
  assert.equal(tp.canHandleCodepoint(0x0627, ' "PingFang SC", sans-serif '), false);
  await tp.flushPendingFontLoads();
  assert.deepEqual(fetchedUrls, ["https://cdn.example/PingFang%20SC.ttf"], "comma-separated stack must pass clean primary family");

  // Relative @font-face URL accepted; javascript:/vbscript: rejected
  assert.equal(tp._resolveFontUrl("Brand", "fonts/sub/brand.ttf"), "fonts/sub/brand.ttf");
  assert.equal(tp._resolveFontUrl("Brand", "javascript:alert(1)"), null);
  assert.equal(tp._resolveFontUrl("Brand", "vbscript:msgbox(1)"), null);

  // 2) P1 #15: IDB onblocked & tx.onabort never hang, and AbortController fetch timeout aborts stalled fetch
  const blockedIdb = {
    open() {
      const req = {};
      queueMicrotask(() => req.onblocked?.());
      return req;
    },
  };
  let aborted = false;
  const stalledTp = new TextProvider({
    env: { AbortController },
    indexedDB: blockedIdb,
    fetchTimeoutMs: 30,
    fetch: (_url, init) => new Promise((_res, rej) => {
      init?.signal?.addEventListener("abort", () => { aborted = true; rej(new Error("aborted")); });
    }),
  });
  const timedOut = await stalledTp.requestFontLoad("SlowFont", "https://cdn.example/slow.ttf");
  assert.equal(timedOut, null);
  assert.equal(aborted, true, "stalled CDN fetch must be aborted via AbortController");

  const abortingIdb = {
    open() {
      const req = {};
      queueMicrotask(() => {
        req.result = {
          transaction() {
            const tx = {
              objectStore() {
                return {
                  get() { const r = {}; queueMicrotask(() => { r.result = null; r.onsuccess?.(); }); return r; },
                  put() { const r = {}; queueMicrotask(() => { tx.onabort?.(); }); return r; },
                };
              },
            };
            return tx;
          },
        };
        req.onsuccess?.();
      });
      return req;
    },
  };
  const abortTp = new TextProvider({
    env: {},
    indexedDB: abortingIdb,
    fetch: async () => ({ ok: true, status: 200, async arrayBuffer() { return new Uint8Array([0, 1, 0, 0]).buffer; } }),
  });
  const okAfterAbort = await abortTp.requestFontLoad("QuotaFont", "https://cdn.example/q.ttf");
  assert.ok(okAfterAbort && okAfterAbort.byteLength === 4, "IDB tx.onabort must resolve cleanly without hanging");

  // 3) P2 #16 & P0 #5: actual_raster_px scales clamped/fixed-strike glyphs & registerFontMemory invalidates renderer font cache
  const mock = createMockDongWasm();
  const { memoryView } = createTsfgHost();
  memoryView.attachMemory(mock.memory);
  const gl = createMockWebGL2Context();
  const renderer = new WebGL2DrawListRenderer(gl, { textProvider: tp, env: {} });
  let fontCacheInvalidated = 0;
  const host = createDongHost({
    memoryView,
    textProvider: tp,
    onFontRegistered: () => {
      fontCacheInvalidated += 1;
      renderer.invalidateFontCaches();
    },
  });
  host.bindInstance(mock.exports, 0x1000);

  mock.registerFontPath(1, "mem://Huge:400:0");
  mock.registerFontPath(2, "mem://StrikeEmoji:400:0");
  // Clamped large font: requested 200px @ dpr=2 (400px) -> FreeType clamps to actualRasterPx=256 (bitmap 256x256 -> logical 200x200!)
  mock.registerFreeTypeGlyph(1, 65, { w: 256, h: 256, bx: 0, by: 200, isRgba: false, actualRasterPx: 256, pixels: new Uint8Array(256 * 256).fill(255) });
  // Fixed-strike emoji: requested 20px @ dpr=1 -> FreeType selects 109px strike (bitmap 109x109 -> logical 20x20!)
  mock.registerFreeTypeGlyph(2, 128640, { w: 109, h: 109, bx: 0, by: 109, isRgba: true, actualRasterPx: 109, pixels: new Uint8Array(109 * 109 * 4).fill(255) });

  mock.setDrawCommands([
    {
      type: DONG_DRAW_CMD.TEXT,
      rect: { x: 0, y: 0, width: 300, height: 300 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 200,
      textBaselineX: 0,
      textBaselineY: 220,
      glyphs: [{ glyphId: 65, penXUnits: 0, penYUnits: 0, fontId: 1, unitsPerEm: 1000 }],
    },
    {
      type: DONG_DRAW_CMD.TEXT,
      rect: { x: 0, y: 0, width: 100, height: 100 },
      color: { r: 1, g: 1, b: 1, a: 1 },
      textFontSize: 20,
      textBaselineX: 0,
      textBaselineY: 30,
      glyphs: [{ glyphId: 128640, penXUnits: 0, penYUnits: 0, fontId: 2, unitsPerEm: 1000 }],
    },
  ]);

  gl._uploadedInstances.length = 0;
  renderer.render(mock.exports, memoryView, 0x1000, 400, 300, 2);
  const inst = gl._uploadedInstances[0];
  // Quad 0 (Huge clamped 256px for 200px @ dpr=2): logical w = 256 / (256/200) = 200 (NOT 256/2 = 128!)
  assert.ok(Math.abs(inst[2] - 200) < 0.01, `expected clamped glyph logical width ~200, got ${inst[2]}`);
  // Quad 1 (Fixed-strike 109px emoji for 20px @ dpr=2): logical w = 109 / (109/20) = 20 (NOT 109/2 = 54.5!)
  assert.ok(Math.abs(inst[16 + 2] - 20) < 0.01, `expected fixed-strike emoji logical width ~20, got ${inst[16 + 2]}`);

  assert.ok(renderer._fontPathCache.size > 0);
  const genBefore = renderer.atlas.generation;
  assert.equal(host.registerFontMemory('"Huge", sans-serif', new Uint8Array([0, 1, 0, 0])), 0);
  assert.equal(fontCacheInvalidated, 1);
  assert.equal(renderer._fontPathCache.size, 0, "registerFontMemory must invalidate renderer font path cache");
  assert.equal(renderer.atlas.generation, genBefore + 1, "registerFontMemory must invalidate glyph atlas");
  assert.equal(mock.state.registeredFonts.at(-1).family, "Huge");
  renderer.destroy(mock.exports);
});
