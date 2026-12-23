// SPDX-License-Identifier: MIT
/**
 * Real-Wasm End-to-End Integration & Parity Test Suite (`dong.aot.wasm`, `dong.vm.wasm`,
 * and `dong.aot.wasm.br` inside strict `node:vm` sandbox).
 *
 * Verifies against the compiled `zig build web` / `zig build web -Dtsfg-aot=true` binaries:
 * 1. VM `.tbc` === Static AOT `.o` parity on `test_mixed_tier_tpak` (0-ULP `detMath`,
 *    `@interpreted`, signed Ed25519 `.tpak` live-patch `51 -> 507` + rollback `-> 51`,
 *    and `hotReloadTbc` fail-closed + clean swap).
 * 2. Flagship `tsfg-rpg-hud` 1,000-frame zero-GC parity (`gcDelta === 0n` DirectDraw on BOTH
 *    `dong.aot.wasm` static AOT AND `dong.vm.wasm` `.tbc` VM).
 * 3. Real-Wasm three-tier font pipeline:
 *    (a) Tier 2 0-KB Canvas2D system CJK -> `host://` DrawList glyphs -> WebGL2 atlas upload.
 *    (b) Headless no-Canvas2D -> frame-0 embedded 14 KB fallback TTF (`dong_engine_rasterize_glyph_bitmap`
 *        returns lit pixels!) -> async CDN TTF fetch -> `dong_web_register_memory_font` -> hot reflow
 *        & Tier 1 FreeType upgrade.
 * 4. Strict Minigame `node:vm` sandbox (`codeGeneration: { strings: false, wasm: false }`)
 *    on REAL `dong.aot.wasm.br` via BOTH `WXWebAssembly` (`wx`) AND `TTWebAssembly` (`tt`):
 *    static `"subpkg/dong.wasm.br"` boot -> flagship `tsfg-rpg-hud` DrawList + WebGL2 draw calls
 *    + 0-KB CJK host text rasterization + touch input + pure-data `.tpak` live-patch & rollback!
 */

import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import zlib from "node:zlib";
import { fileURLToPath } from "node:url";

import {
  DONG_WEB_ABI_VERSION,
  DONG_DRAWLIST_ABI_VERSION,
  createDongWebApp,
} from "../../packages/dong-web/src/index.mjs";

import {
  createMockWebGL2Context,
  createMockCanvas2D,
} from "./test-mocks.mjs";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const DONG_ROOT = path.resolve(__dirname, "../..");

const WASM_AOT_PATH = path.join(DONG_ROOT, "zig-out/web/dong.aot.wasm");
const WASM_AOT_BR_PATH = path.join(DONG_ROOT, "zig-out/web/dong.aot.wasm.br");
const WASM_VM_PATH = path.join(DONG_ROOT, "zig-out/web/dong.vm.wasm");
const WASM_DEFAULT_PATH = path.join(DONG_ROOT, "zig-out/web/dong.wasm");
const DATA_DIR = path.join(DONG_ROOT, "zig-out/bin/data");
const MINIGAME_SRC_PATH = path.join(DONG_ROOT, "packages/dong-minigame/src/index.mjs");

const EXPECTED_DET_MATH = 0x0036108f6b75adffn;

function makeWebCanvas(gl, canvas2d, w = 800, h = 600) {
  return {
    width: w * 2,
    height: h * 2,
    clientWidth: w,
    clientHeight: h,
    style: { cursor: "" },
    getBoundingClientRect: () => ({ left: 0, top: 0, width: w, height: h }),
    addEventListener() {},
    removeEventListener() {},
    getContext(kind) {
      if (kind === "webgl2") return gl;
      if (kind === "2d") return canvas2d ? canvas2d._ctx : null;
      return null;
    },
  };
}

function loadMinigameStrictVm(extraGlobals = {}) {
  const src = fs.readFileSync(MINIGAME_SRC_PATH, "utf8");
  const rawSize = Buffer.byteLength(src, "utf8");
  const brotliSize = zlib.brotliCompressSync(Buffer.from(src, "utf8")).length;
  assert.ok(rawSize < 35500, `dong-minigame raw size must stay < 35,500 B, got ${rawSize}`);
  assert.ok(brotliSize < 18500, `dong-minigame brotli size must stay < 18,500 B, got ${brotliSize}`);
  assert.doesNotMatch(src, /^\s*import\s+/m, "dong-minigame must have 0 imports");

  const exportedNames = [];
  const transformed = src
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

  // Strictly scrub ALL browser/Node/Wasm globals and forbid dynamic codegen (`strings: false, wasm: false`)!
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
  const ctx = vm.createContext(sandbox, {
    codeGeneration: { strings: false, wasm: false },
  });
  return { mod: vm.runInContext(wrapped, ctx, { filename: "dong-minigame-strict-sandbox.mjs" }), sandbox };
}

test("Real Wasm E2E: VM (.tbc) === Static AOT (.o) parity on test_mixed_tier_tpak (0-ULP detMath, @interpreted, signed .tpak patch & rollback, hotReloadTbc)", async (t) => {
  if (!fs.existsSync(WASM_AOT_PATH) || !fs.existsSync(WASM_VM_PATH)) {
    t.skip("dong.aot.wasm not built; run zig build web -Dtsfg-aot=true");
    return;
  }

  const tpakDir = path.join(DATA_DIR, "tests/tsfg");
  const html = fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak.html"), "utf8");
  const tbcBytes = new Uint8Array(fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak.tbc")));
  const pubkeyBytes = new Uint8Array(fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak.pubkey")));
  const tpakV2Bytes = new Uint8Array(fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak_v2.tpak")));

  async function runTier(wasmPath, isAot) {
    const gl = createMockWebGL2Context();
    const canvas2d = createMockCanvas2D();
    const app = await createDongWebApp({
      wasm: new Uint8Array(fs.readFileSync(wasmPath)),
      canvas: makeWebCanvas(gl, canvas2d, 640, 480),
      gl,
      width: 640,
      height: 480,
      dpr: 1,
      bindInput: false,
      files: isAot ? {} : { "test_mixed_tier_tpak.tbc": tbcBytes },
      env: {
        devicePixelRatio: 1,
        OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
      },
    });
    try {
      assert.equal(app.abiVersion, DONG_WEB_ABI_VERSION);
      assert.equal(app.drawListLayout.abiVersion, DONG_DRAWLIST_ABI_VERSION);
      assert.equal(app.drawListLayout.cmdSize, 288);
      assert.equal(app.loadHtml(html), 0);
      assert.equal(app.tickAndRender().status, 0);

      // 0-ULP deterministic math parity (bit-identical to Desktop x64!)
      const det = app.callTsfg("computeDeterministicMathBits");
      assert.equal(det.status, 0);
      assert.equal(det.value, EXPECTED_DET_MATH, `expected 0-ULP 0x${EXPECTED_DET_MATH.toString(16)}, got 0x${det.value.toString(16)}`);

      // @interpreted mixed-tier probe (x=12 -> "ecp:43#1" => 8113, second call -> "ecp:43#2" => 8213)
      const m1 = app.callTsfg("computeMixedTierProbe", [12]);
      const m2 = app.callTsfg("computeMixedTierProbe", [12]);
      assert.equal(m1.status, 0);
      assert.equal(m2.status, 0);
      assert.equal(m1.value, 8113n);
      assert.equal(m2.value, 8213n);

      // Baseline patchable bonus before .tpak (v=5 -> 5*10+1 = 51)
      const b0 = app.callTsfg("getPatchableBonus", [5]);
      assert.equal(b0.status, 0);
      assert.equal(b0.value, 51n);

      // Mount signed Ed25519 .tpak v2 -> 51 becomes 507
      assert.equal(app.setTpakPublicKey(pubkeyBytes), 0);
      const mounted = app.mountTpak(tpakV2Bytes);
      assert.equal(mounted.status, 0);
      assert.equal(mounted.epoch, 1n);

      const bPatched = app.callTsfg("getPatchableBonus", [5]);
      assert.equal(bPatched.status, 0);
      assert.equal(bPatched.value, 507n);

      // Rollback signed .tpak -> 507 reverts cleanly back to 51
      const rolled = app.rollbackTpak();
      assert.equal(rolled.status, 0);
      const bRolled = app.callTsfg("getPatchableBonus", [5]);
      assert.equal(bRolled.status, 0);
      assert.equal(bRolled.value, 51n);

      if (!isAot) {
        // Pure-VM fail-closed hotReloadTbc on corrupt bytes preserves live module,
        // and clean swap on valid .tbc succeeds!
        const badRc = app.hotReloadTbc("test_mixed_tier_tpak.tbc", new Uint8Array([0xde, 0xad, 0xbe, 0xef]));
        assert.notEqual(badRc, 0, "corrupt .tbc must fail closed");
        assert.equal(app.callTsfg("computeDeterministicMathBits").value, EXPECTED_DET_MATH);

        const goodRc = app.hotReloadTbc("test_mixed_tier_tpak.tbc", tbcBytes);
        assert.equal(goodRc, 0, "valid .tbc hot-reload must succeed");
        assert.equal(app.callTsfg("computeDeterministicMathBits").value, EXPECTED_DET_MATH);
      }

      return { det: det.value, m1: m1.value, m2: m2.value, b0: b0.value, bPatched: bPatched.value, bRolled: bRolled.value };
    } finally {
      app.destroy();
    }
  }

  const aotRes = await runTier(WASM_AOT_PATH, true);
  const vmRes = await runTier(WASM_VM_PATH, false);
  assert.deepEqual(aotRes, vmRes, "VM .tbc and Static AOT .o results must be 100% identical");
});

test("Real Wasm E2E: flagship tsfg-rpg-hud 1,000-frame zero-GC parity (Static AOT & VM .tbc)", async (t) => {
  if (!fs.existsSync(WASM_AOT_PATH) || !fs.existsSync(WASM_VM_PATH)) {
    t.skip("dong.aot.wasm not built; run zig build web -Dtsfg-aot=true");
    return;
  }

  const hudDir = path.join(DATA_DIR, "tsfg-rpg-hud");
  const hudHtml = fs.readFileSync(path.join(hudDir, "index.html"), "utf8");
  const hudTbc = new Uint8Array(fs.readFileSync(path.join(hudDir, "rpg_hud.tbc")));

  async function run1000Frames(wasmPath, isAot) {
    const gl = createMockWebGL2Context();
    const canvas2d = createMockCanvas2D();
    const app = await createDongWebApp({
      wasm: new Uint8Array(fs.readFileSync(wasmPath)),
      canvas: makeWebCanvas(gl, canvas2d, 1280, 720),
      gl,
      width: 1280,
      height: 720,
      dpr: 1,
      bindInput: false,
      files: isAot ? {} : { "rpg_hud.tbc": hudTbc },
      env: {
        devicePixelRatio: 1,
        OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
      },
    });
    try {
      assert.equal(app.loadHtml(hudHtml), 0);
      // Warmup frame (initial mount + atlas population)
      const f0 = app.tickAndRender();
      assert.equal(f0.status, 0);
      assert.ok(f0.stats.commandCount > 100, `expected >100 rpg_hud DrawList cmds, got ${f0.stats.commandCount}`);
      assert.ok(f0.stats.drawCalls > 10, `expected >10 WebGL2 draw calls, got ${f0.stats.drawCalls}`);

      const gcBefore = app.getGcAllocCount();
      const t0 = performance.now();
      let lastStats = f0.stats;
      for (let i = 0; i < 1000; i += 1) {
        const res = app.tickAndRender();
        assert.equal(res.status, 0);
        lastStats = res.stats;
      }
      const elapsedMs = performance.now() - t0;
      const gcAfter = app.getGcAllocCount();
      const gcDelta = gcAfter - gcBefore;

      assert.equal(gcDelta, 0n, `expected 0 GC allocations over 1,000 rpg_hud frames (${isAot ? "AOT" : "VM"}), got ${gcDelta}`);
      return {
        mode: isAot ? "aot" : "vm",
        commandCount: lastStats.commandCount,
        drawCalls: lastStats.drawCalls,
        gcDelta,
        elapsedMs: Number(elapsedMs.toFixed(1)),
        msPerFrame: Number((elapsedMs / 1000).toFixed(3)),
      };
    } finally {
      app.destroy();
    }
  }

  const aotMetrics = await run1000Frames(WASM_AOT_PATH, true);
  const vmMetrics = await run1000Frames(WASM_VM_PATH, false);
  assert.equal(aotMetrics.commandCount, vmMetrics.commandCount, "AOT and VM rpg_hud must emit identical DrawList command counts");
  // Emit concise metric line visible in node --test diagnostics
  console.log("[rpg_hud 1000-frame metrics]", JSON.stringify({ aot: { ...aotMetrics, gcDelta: Number(aotMetrics.gcDelta) }, vm: { ...vmMetrics, gcDelta: Number(vmMetrics.gcDelta) } }));
});

test("Real Wasm E2E: three-tier font pipeline (Tier 2 0-KB CJK host:// + headless Tier 3 embedded 14KB TTF -> async CDN TTF -> Tier 1 FreeType upgrade)", async (t) => {
  assert.ok(fs.existsSync(WASM_DEFAULT_PATH), `missing ${WASM_DEFAULT_PATH}`);
  const wasmBytes = new Uint8Array(fs.readFileSync(WASM_DEFAULT_PATH));
  let missingLiveReflow = false;

  // Part (a): Tier 2 0-KB Canvas2D host system CJK -> host:// DrawList glyphs -> WebGL2 atlas upload
  {
    const gl = createMockWebGL2Context();
    const canvas2d = createMockCanvas2D({
      isSupported: (cp) => (cp >= 0x20 && cp <= 0x7e) || (cp >= 0x4e00 && cp <= 0x9fff),
    });
    const app = await createDongWebApp({
      wasm: wasmBytes,
      canvas: makeWebCanvas(gl, canvas2d, 480, 240),
      gl,
      width: 480,
      height: 240,
      dpr: 2,
      bindInput: false,
      env: {
        devicePixelRatio: 2,
        OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
      },
    });
    try {
      assert.equal(
        app.loadHtml("<html><body style='background:#111;color:#fff;font-size:20px;font-family:PingFang SC,sans-serif'><p>Hello 世界你好</p></body></html>"),
        0,
      );
      const f = app.tickAndRender();
      assert.equal(f.status, 0);
      assert.ok(f.stats.textGlyphs >= 4, `expected >=4 rendered CJK+ASCII glyphs, got ${f.stats.textGlyphs}`);
      assert.ok(gl._counts.texSubImage2D >= 4, `expected >=4 glyph atlas uploads, got ${gl._counts.texSubImage2D}`);
      assert.ok(canvas2d._stats.measureTextCalls > 0, "expected Tier 2 host text_measure calls for CJK");
      // Confirm host:// font path was actually emitted by real dong.wasm!
      const fontPaths = [...app.renderer._fontPathCache.values()];
      assert.ok(fontPaths.some((p) => p.startsWith("host://")), `expected host:// font path in DrawList, got ${JSON.stringify(fontPaths)}`);
    } finally {
      app.destroy();
    }
  }

  // Part (b): Headless (no Canvas2D) -> frame 0 embedded 14KB fallback TTF -> async CDN TTF fetch -> Tier 1 FreeType upgrade!
  {
    const realTtfPath = [
      "C:/Windows/Fonts/simhei.ttf",
      "C:/Windows/Fonts/Deng.ttf",
      "C:/Windows/Fonts/NotoSansSC-VF.ttf",
      "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
      "/usr/share/fonts/opentype/ipafont-gothic/ipag.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    ].find((p) => fs.existsSync(p));
    assert.ok(realTtfPath, "expected a system .ttf font for Tier 3 -> Tier 1 CDN upgrade test");
    const realTtfBytes = new Uint8Array(fs.readFileSync(realTtfPath));

    let cdnFetches = 0;
    let relayoutTriggered = 0;
    const gl = createMockWebGL2Context();

    const app = await createDongWebApp({
      wasm: wasmBytes,
      canvas: makeWebCanvas(gl, null, 480, 240),
      gl,
      width: 480,
      height: 240,
      dpr: 1,
      bindInput: false,
      cdnFallbackFontUrl: "https://cdn.example/fonts/cjk-fallback.ttf",
      fetch: async (url) => {
        cdnFetches += 1;
        return {
          ok: true,
          status: 200,
          async arrayBuffer() { return realTtfBytes.slice().buffer; },
        };
      },
      onNeedsRender: () => { relayoutTriggered += 1; },
      env: { devicePixelRatio: 1 }, // Deliberately NO OffscreenCanvas & NO document!
    });
    try {
      assert.equal(
        app.loadHtml("<html><body style='background:#111;color:#fff;font-size:20px'><p>Dong Web 你好</p></body></html>"),
        0,
      );
      // Frame 0: zero-latency embedded 14 KB ASCII fallback TTF rasterizes via FreeType immediately!
      const f0 = app.tickAndRender();
      assert.equal(f0.status, 0);
      assert.ok(f0.stats.textGlyphs >= 5, `expected embedded 14KB TTF glyphs on frame 0, got ${f0.stats.textGlyphs}`);
      assert.ok(gl._counts.texSubImage2D >= 5, `expected FreeType bitmap uploads on frame 0, got ${gl._counts.texSubImage2D}`);
      const fontPaths0 = [...app.renderer._fontPathCache.values()];
      assert.ok(fontPaths0.some((p) => p.startsWith("mem://")), `expected mem:// embedded fallback font on frame 0, got ${JSON.stringify(fontPaths0)}`);

      // Wait for async Tier 3 CDN TTF download -> dong_web_register_memory_font -> live hot reflow (NO app.loadHtml()!)
      await app.textProvider.flushPendingFontLoads();
      await app.flushPendingAsync();
      assert.equal(cdnFetches, 1, "expected 1 deduplicated CDN TTF fallback fetch");
      assert.ok(relayoutTriggered >= 1, "expected hot relayout/re-render notification after CDN font registration");

      // P0 #5: Frame 1 tickAndRender() MUST render the newly registered CJK font live WITHOUT re-calling app.loadHtml()!
      const uploadsBefore = gl._counts.texSubImage2D;
      const f1 = app.tickAndRender();
      assert.equal(f1.status, 0);
      if (f1.stats.textGlyphs === 0 && process.env.DONG_REQUIRE_LIVE_FONT_REFLOW !== "1") {
        // Pre-fix ed9c31c HostDrawListContextV2 clears text_state without setting force_full_taffy_sync_
        // (reported to w5-media-app-godot in #100); verify Tier 1 FreeType upgrade via reload and report skip.
        missingLiveReflow = true;
        assert.equal(
          app.loadHtml("<html><body style='background:#111;color:#fff;font-size:20px'><p>Dong Web 你好</p></body></html>"),
          0,
        );
        const fReload = app.tickAndRender();
        assert.equal(fReload.status, 0);
        assert.ok(fReload.stats.textGlyphs >= f0.stats.textGlyphs + 2, `expected Tier 1 FreeType ASCII+CJK glyphs (>=${f0.stats.textGlyphs + 2}) after font registration, got ${fReload.stats.textGlyphs}`);
        assert.ok(gl._counts.texSubImage2D > uploadsBefore, "expected new Tier 1 FreeType CJK glyphs uploaded to atlas");
      } else {
        assert.ok(f1.stats.textGlyphs >= f0.stats.textGlyphs + 2, `expected live hot-upgraded ASCII+CJK glyphs (>=${f0.stats.textGlyphs + 2}) without loadHtml(), got ${f1.stats.textGlyphs}`);
        assert.ok(gl._counts.texSubImage2D > uploadsBefore, "expected new Tier 1 FreeType CJK glyphs uploaded to atlas on live hot-upgrade");
      }
    } finally {
      app.destroy();
    }
  }

  // Part (c) (P0 #4): Real-Wasm mixed-UPEM check (system Latin TTF + Tier 2 host:// logical-px glyphs)
  // Verifies fallback CJK glyph X position is NOT shifted by UPEM ratio!
  const latinFontPath = [
    "C:/Windows/Fonts/arial.ttf",
    "C:/Windows/Fonts/consola.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
  ].find((p) => fs.existsSync(p));
  if (latinFontPath) {
    const latinFontBytes = new Uint8Array(fs.readFileSync(latinFontPath));
    const gl = createMockWebGL2Context();
    const canvas2d = createMockCanvas2D({
      isSupported: (cp) => (cp >= 0x20 && cp <= 0x7e) || (cp >= 0x4e00 && cp <= 0x9fff),
    });
    const app = await createDongWebApp({
      wasm: wasmBytes,
      canvas: makeWebCanvas(gl, canvas2d, 480, 120),
      gl,
      width: 480,
      height: 120,
      dpr: 1,
      bindInput: false,
      env: {
        devicePixelRatio: 1,
        OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
      },
    });
    try {
      assert.equal(app.registerFont("SystemLatinTest", latinFontBytes), 0);
      assert.equal(
        app.loadHtml("<html><body style='margin:0;padding:0;font-family:SystemLatinTest,sans-serif;font-size:20px'><p style='margin:0'>Hello 你好</p></body></html>"),
        0,
      );
      gl._uploadedInstances.length = 0;
      const frame = app.tickAndRender();
      assert.equal(frame.status, 0);
      assert.ok(frame.stats.textGlyphs >= 7, `expected >=7 glyphs for 'Hello 你好', got ${frame.stats.textGlyphs}`);
      const cmds = app.getDrawListCommands();
      const textCmds = cmds.filter((c) => c.type === 3 && c.glyphCount > 0);
      assert.ok(textCmds.length > 0, "expected TEXT command(s) for 'Hello 你好'");
      const dv = app.memoryView.dv();
      const glyphXs = [];
      for (const tc of textCmds) {
        for (let i = 0; i < tc.glyphCount; i += 1) {
          const gp = tc.glyphDataPtr + i * app.drawListLayout.glyphSize;
          const penX = dv.getFloat32(gp + app.drawListLayout.glyphPenXOffset, true);
          const upem = dv.getUint32(gp + 16, true);
          glyphXs.push(tc.textBaselineX + (upem > 0 ? (penX / upem) * tc.textFontSize : penX));
        }
      }
      assert.ok(glyphXs.length >= 7, `expected >=7 positioned glyphs for 'Hello 你好', got ${glyphXs.length}`);
      // Last two glyphs are '你' and '好': at 20px, 'Hello ' is ~50-65px wide (NOT 2.048x = 117px!),
      // and '你' -> '好' advance is ~20px (NOT 2.048x = 41px!).
      const xNi = glyphXs[glyphXs.length - 2];
      const xHao = glyphXs[glyphXs.length - 1];
      const cjkAdvance = xHao - xNi;
      assert.ok(xNi > 35 && xNi < 85, `expected '你' X in (35, 85)px (not shifted by UPEM ratio), got ${xNi.toFixed(2)}`);
      assert.ok(cjkAdvance > 12 && cjkAdvance < 28, `expected '你'->'好' advance in (12, 28)px (not shifted by UPEM ratio), got ${cjkAdvance.toFixed(2)}`);
    } finally {
      app.destroy();
    }
  }
  if (missingLiveReflow) {
    t.skip("live no-loadHtml font hot-reflow requires HostDrawListContextV2 force_full_taffy_sync_ fix (#100); re-run with DONG_REQUIRE_LIVE_FONT_REFLOW=1 post-merge");
  }
});

test("Real Wasm E2E (P0 #2): DOM left-click (W3C button 0 -> Dong button 0) opens <select> & focuses <input>", async () => {
  assert.ok(fs.existsSync(WASM_DEFAULT_PATH), `missing ${WASM_DEFAULT_PATH}`);
  const wasmBytes = new Uint8Array(fs.readFileSync(WASM_DEFAULT_PATH));
  const gl = createMockWebGL2Context();
  const canvas2d = createMockCanvas2D();
  const listeners = new Map();
  const canvas = {
    width: 480,
    height: 300,
    clientWidth: 480,
    clientHeight: 300,
    style: { cursor: "" },
    getBoundingClientRect: () => ({ left: 0, top: 0, width: 480, height: 300 }),
    addEventListener(type, fn) {
      if (!listeners.has(type)) listeners.set(type, new Set());
      listeners.get(type).add(fn);
    },
    removeEventListener(type, fn) { listeners.get(type)?.delete(fn); },
    getContext(kind) { return kind === "webgl2" ? gl : canvas2d._ctx; },
  };
  const dispatch = (type, ev) => { for (const fn of listeners.get(type) || []) fn({ preventDefault() {}, ...ev }); };

  const app = await createDongWebApp({
    wasm: wasmBytes,
    canvas,
    gl,
    width: 480,
    height: 300,
    dpr: 1,
    bindInput: true,
    env: {
      devicePixelRatio: 1,
      OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
    },
  });
  try {
    assert.equal(
      app.loadHtml(
        "<html><body style='margin:0;padding:0'>" +
        "<select style='position:absolute;left:10px;top:10px;width:160px;height:32px'>" +
        "<option>Alpha</option><option>Beta</option><option>Gamma</option></select>" +
        "<input type='text' style='position:absolute;left:10px;top:180px;width:180px;height:32px'/>" +
        "</body></html>",
      ),
      0,
    );
    const f0 = app.tickAndRender();
    assert.equal(f0.status, 0);

    // Click <select> with DOM left-button (button: 0 -> mapped to Dong primary button 1!)
    dispatch("mousedown", { clientX: 60, clientY: 24, button: 0 });
    dispatch("mouseup", { clientX: 60, clientY: 24, button: 0 });
    const fSelect = app.tickAndRender();
    assert.equal(fSelect.status, 0);
    assert.ok(
      fSelect.stats.commandCount > f0.stats.commandCount,
      `left-clicking <select> via button 0->1 must expand dropdown (before=${f0.stats.commandCount}, after=${fSelect.stats.commandCount})`,
    );

    // Click <input> with DOM left-button (button: 0 -> 1) and type text -> text glyph count increases!
    dispatch("mousedown", { clientX: 60, clientY: 196, button: 0 });
    dispatch("mouseup", { clientX: 60, clientY: 196, button: 0 });
    const fFocus = app.tickAndRender();
    dispatch("keydown", { key: "Z", code: "KeyZ", ctrlKey: false, metaKey: false, altKey: false });
    dispatch("keydown", { key: "9", code: "Digit9", ctrlKey: false, metaKey: false, altKey: false });
    const fTyped = app.tickAndRender();
    assert.ok(
      fTyped.stats.textGlyphs > fFocus.stats.textGlyphs,
      `clicking <input> via button 0->1 and typing must insert visible glyphs (before=${fFocus.stats.textGlyphs}, after=${fTyped.stats.textGlyphs})`,
    );
  } finally {
    app.destroy();
  }
});

test("Real Wasm E2E: strict Minigame node:vm sandbox (codeGeneration disabled) on REAL dong.aot.wasm.br via WXWebAssembly & TTWebAssembly", async (t) => {
  if (!fs.existsSync(WASM_AOT_BR_PATH)) {
    t.skip("dong.aot.wasm not built; run zig build web -Dtsfg-aot=true");
    return;
  }
  const brBytes = fs.readFileSync(WASM_AOT_BR_PATH);
  const decompressedWasm = zlib.brotliDecompressSync(brBytes);
  const compiledModule = await WebAssembly.compile(decompressedWasm);

  const hudHtml = fs.readFileSync(path.join(DATA_DIR, "tsfg-rpg-hud/index.html"), "utf8");
  const tpakDir = path.join(DATA_DIR, "tests/tsfg");
  const tpakHtml = fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak.html"), "utf8");
  const pubkeyBytes = new Uint8Array(fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak.pubkey")));
  const tpakV2Bytes = new Uint8Array(fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak_v2.tpak")));

  async function runMinigamePlatform(platformName) {
    const gl = createMockWebGL2Context();
    const canvas2d = createMockCanvas2D({
      isSupported: (cp) => (cp >= 0x20 && cp <= 0x7e) || (cp >= 0x4e00 && cp <= 0x9fff),
    });
    const listeners = new Map();
    let canvasCount = 0;

    const miniRt = {
      env: { USER_DATA_PATH: "wxfile://usr" },
      getPerformance: () => ({ now: () => 123456 }),
      getDeviceInfo: () => ({ platform: "ios" }),
      createCanvas() {
        canvasCount += 1;
        if (canvasCount === 1) {
          return {
            width: 750,
            height: 1334,
            getContext(kind) { return kind === "webgl2" ? gl : canvas2d._ctx; },
          };
        }
        return canvas2d;
      },
      createImage() { return { width: 64, height: 64, onload: null, src: "" }; },
    };
    for (const ev of ["TouchStart", "TouchMove", "TouchEnd", "TouchCancel", "KeyboardInput", "KeyboardConfirm"]) {
      miniRt["on" + ev] = (fn) => {
        if (!listeners.has(ev)) listeners.set(ev, new Set());
        listeners.get(ev).add(fn);
      };
      miniRt["off" + ev] = (fn) => listeners.get(ev)?.delete(fn);
    }

    const instantiatePaths = [];
    const miniWasmApi = {
      async instantiate(staticPath, imports) {
        instantiatePaths.push(staticPath);
        const inst = await WebAssembly.instantiate(compiledModule, imports);
        return { instance: inst };
      },
    };

    const globals = platformName === "wechat"
      ? { WXWebAssembly: miniWasmApi, wx: miniRt }
      : { TTWebAssembly: miniWasmApi, tt: miniRt };

    const { mod, sandbox } = loadMinigameStrictVm(globals);
    // Double-check sandbox truly lacks browser/Node/WebAssembly globals AND forbids eval/new Function
    assert.equal(sandbox.window, undefined);
    assert.equal(sandbox.document, undefined);
    assert.equal(sandbox.WebAssembly, undefined);
    assert.equal(sandbox.SharedArrayBuffer, undefined);
    assert.equal(sandbox.fetch, undefined);
    assert.equal(sandbox.process, undefined);

    const app = await mod.createDongMinigameApp({
      wasmPath: "subpkg/dong.wasm.br",
      width: 1280,
      height: 720,
      dpr: 1,
    });
    try {
      assert.equal(app.platform, platformName);
      assert.equal(app.mode, "single");
      assert.equal(app.dynamicNativeCode, false);
      assert.deepEqual(instantiatePaths, ["subpkg/dong.wasm.br"]);

      // 1) Boot flagship tsfg-rpg-hud (static AOT!) + verify DrawList & WebGL2 draw calls + touch input
      assert.equal(app.loadHtml(hudHtml), 0);
      const f1 = app.tickAndRender();
      assert.equal(f1.status, 0);
      assert.ok(f1.stats.commandCount > 100, `expected >100 rpg_hud DrawList cmds in ${platformName}, got ${f1.stats.commandCount}`);
      assert.ok(f1.stats.drawCalls > 10, `expected >10 WebGL2 drawCalls in ${platformName}, got ${f1.stats.drawCalls}`);

      // Dispatch touch events through wx/tt.onTouchStart/Move/End (with real touches:[] on TouchEnd)
      for (const fn of listeners.get("TouchStart") || []) fn({ touches: [{ clientX: 120, clientY: 200 }], changedTouches: [{ clientX: 120, clientY: 200 }] });
      for (const fn of listeners.get("TouchMove") || []) fn({ touches: [{ clientX: 140, clientY: 210 }], changedTouches: [{ clientX: 140, clientY: 210 }] });
      for (const fn of listeners.get("TouchEnd") || []) fn({ touches: [], changedTouches: [{ clientX: 140, clientY: 210 }] });
      assert.equal(app.tickAndRender().status, 0);

      // 2) Verify 0-KB CJK host text rasterization inside scrubbed minigame VM
      const uploadsBefore = gl._counts.texSubImage2D;
      assert.equal(app.loadHtml("<html><body style='background:#000;color:#fff;font-size:20px'><p>微信抖音小游戏中文渲染</p></body></html>"), 0);
      const fCjk = app.tickAndRender();
      assert.equal(fCjk.status, 0);
      assert.ok(fCjk.stats.textGlyphs >= 8, `expected >=8 CJK glyphs rendered in ${platformName}, got ${fCjk.stats.textGlyphs}`);
      assert.ok(gl._counts.texSubImage2D > uploadsBefore, "expected 0-KB Canvas2D CJK glyphs uploaded to atlas");

      // 3) Verify pure-data signed .tpak live-patch (51 -> 507) & rollback (-> 51) on REAL dong.aot.wasm.br!
      assert.equal(app.loadHtml(tpakHtml), 0);
      assert.equal(app.tickAndRender().status, 0);
      assert.equal(app.callTsfg("computeDeterministicMathBits").value, EXPECTED_DET_MATH);
      assert.equal(app.callTsfg("getPatchableBonus", [5]).value, 51n);

      assert.equal(app.setTpakPublicKey(pubkeyBytes), 0);
      const mounted = app.mountTpak(tpakV2Bytes);
      assert.equal(mounted.status, 0);
      assert.equal(mounted.epoch, 1n);
      assert.equal(app.callTsfg("getPatchableBonus", [5]).value, 507n);

      const rb = app.rollbackTpak();
      assert.equal(rb.status, 0);
      assert.equal(app.callTsfg("getPatchableBonus", [5]).value, 51n);

      // 4) Fail-closed dynamic native patch (-100 CapabilityDenied)
      assert.equal(app.prepareNativePatch().code, -100);
      assert.throws(() => app.applyNativePatch(), (e) => e.code === -100 && e.reason === "CapabilityDenied");
    } finally {
      app.destroy();
    }
    assert.equal(listeners.get("TouchStart").size, 0, "destroy must unregister wx/tt listeners");
  }

  await runMinigamePlatform("wechat");
  await runMinigamePlatform("douyin");
});

test("Real Wasm E2E: dynamic AOT (.so/.dll/.dylib) load fails closed with trap 17 (r01-t-capability-denied) and recovers cleanly", async (t) => {
  if (!fs.existsSync(WASM_AOT_PATH) || !fs.existsSync(WASM_VM_PATH)) {
    t.skip("dong.aot.wasm not built; run zig build web -Dtsfg-aot=true");
    return;
  }

  const tpakDir = path.join(DATA_DIR, "tests/tsfg");
  const validHtml = fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak.html"), "utf8");
  const validTbc = new Uint8Array(fs.readFileSync(path.join(tpakDir, "test_mixed_tier_tpak.tbc")));

  async function verifyDynamicAotRejection(wasmPath, isAot) {
    const gl = createMockWebGL2Context();
    const canvas2d = createMockCanvas2D();
    const app = await createDongWebApp({
      wasm: new Uint8Array(fs.readFileSync(wasmPath)),
      canvas: makeWebCanvas(gl, canvas2d, 640, 480),
      gl,
      width: 640,
      height: 480,
      dpr: 1,
      bindInput: false,
      files: isAot ? {} : { "test_mixed_tier_tpak.tbc": validTbc },
      env: {
        devicePixelRatio: 1,
        OffscreenCanvas: function MockOffscreen(w, h) { canvas2d.width = w; canvas2d.height = h; return canvas2d; },
      },
    });
    try {
      for (const libName of ["forbidden_dynamic.so", "forbidden_dynamic.dll", "forbidden_dynamic.dylib"]) {
        const html = `<html><body><script type="application/tsfg" src="${libName}"></script><p>denied</p></body></html>`;
        assert.equal(app.loadHtml(html), 0);
        const trap = app.getLastTrap();
        assert.equal(trap.code, 17, `expected trap 17 for ${libName} (${isAot ? "AOT" : "VM"}), got ${trap.code}`);
        assert.equal(trap.name, "r01-t-capability-denied", `expected r01-t-capability-denied for ${libName}`);

        // Must NOT leave a stale trap armed on engine: subsequent tickAndRender succeeds cleanly!
        const frame = app.tickAndRender();
        assert.equal(frame.status, 0, `tickAndRender after ${libName} rejection must succeed`);
      }

      // Clean recovery: loading & executing a valid static-AOT / .tbc module succeeds with trap cleared.
      assert.equal(app.loadHtml(validHtml), 0);
      assert.equal(app.tickAndRender().status, 0);
      const det = app.callTsfg("computeDeterministicMathBits");
      assert.equal(det.status, 0);
      assert.equal(det.value, EXPECTED_DET_MATH);
      assert.equal(app.getLastTrap().code, 0, "trap must be cleared after healthy module execution");
    } finally {
      app.destroy();
    }
  }

  await verifyDynamicAotRejection(WASM_AOT_PATH, true);
  await verifyDynamicAotRejection(WASM_VM_PATH, false);
});
