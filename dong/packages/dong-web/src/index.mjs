// SPDX-License-Identifier: MIT
/**
 * `@dong/web` — Top-level Browser WebGL2 & Wasm Host API (`createDongWebApp`).
 */

import {
  DONG_DRAW_CMD,
  DONG_DRAW_FLAG,
  DONG_DRAWLIST_ABI_VERSION,
  DONG_WEB_ABI_VERSION,
  EXPECTED_DRAWLIST_LAYOUT,
  createDongHost,
  readDrawListCommands,
  validateDrawListLayout,
} from "./dong-host.mjs";
import { connectDongHotReload } from "./hot-reload-ws.mjs";
import { DONG_KEY, attachInputIme, mapDomKeyToDong, mapDomMouseButtonToDong, normalizeWheelDelta } from "./input-ime.mjs";
import { TextProvider, extractPrimaryFontFamily, parseHostFontSpec } from "./text-provider.mjs";
import {
  LinearMemoryView,
  TSFG_CAPABILITY_DENIED,
  TSFG_TRAP_NAMES,
  TSFG_WEB_ABI_VERSION,
  createTsfgHost,
  encodeUtf8,
  toUint8Array,
  withWasmBytes,
} from "./tsfg-host.mjs";
import { WasiExitError, createWasiShim } from "./wasi-shim.mjs";
import {
  IDENTITY_TRANSFORM,
  ShelfAtlas,
  WebGL2DrawListRenderer,
  computeNineSliceQuads,
  multiplyTransform2d,
  transformRectAabb,
} from "./webgl2-renderer.mjs";
import { Canvas2DDrawListRenderer } from "./canvas2d-renderer.mjs";

export {
  Canvas2DDrawListRenderer,
  DONG_DRAW_CMD,
  DONG_DRAW_FLAG,
  DONG_DRAWLIST_ABI_VERSION,
  DONG_KEY,
  DONG_WEB_ABI_VERSION,
  EXPECTED_DRAWLIST_LAYOUT,
  IDENTITY_TRANSFORM,
  LinearMemoryView,
  ShelfAtlas,
  TSFG_CAPABILITY_DENIED,
  TSFG_TRAP_NAMES,
  TSFG_WEB_ABI_VERSION,
  TextProvider,
  WasiExitError,
  WebGL2DrawListRenderer,
  attachInputIme,
  computeNineSliceQuads,
  connectDongHotReload,
  createDongHost,
  createTsfgHost,
  createWasiShim,
  extractPrimaryFontFamily,
  mapDomKeyToDong,
  mapDomMouseButtonToDong,
  multiplyTransform2d,
  normalizeWheelDelta,
  parseHostFontSpec,
  readDrawListCommands,
  transformRectAabb,
  validateDrawListLayout,
};

async function instantiateWasm(wasmSource, importObject, fetchFn) {
  if (wasmSource instanceof WebAssembly.Instance || (wasmSource && typeof wasmSource === "object" && typeof wasmSource.exports === "object" && wasmSource.exports?.memory)) {
    return wasmSource;
  }
  if (typeof wasmSource === "function") {
    const res = await wasmSource(importObject);
    return res?.instance || res;
  }
  if (wasmSource instanceof WebAssembly.Module) {
    return WebAssembly.instantiate(wasmSource, importObject);
  }
  if (typeof wasmSource === "string") {
    if (!fetchFn) throw new Error("fetch unavailable to load Wasm URL");
    const resp = await fetchFn(wasmSource);
    if (!resp.ok) throw new Error(`Failed to fetch Wasm (${resp.status}): ${wasmSource}`);
    if (typeof WebAssembly.instantiateStreaming === "function" && resp.headers?.get?.("content-type")?.includes("application/wasm")) {
      const fallbackClone = typeof resp.clone === "function" ? resp.clone() : null;
      try {
        const res = await WebAssembly.instantiateStreaming(resp, importObject);
        return res.instance;
      } catch (err) {
        if (!fallbackClone) throw err;
        const bytes = new Uint8Array(await fallbackClone.arrayBuffer());
        const res = await WebAssembly.instantiate(bytes, importObject);
        return res.instance;
      }
    }
    const bytes = new Uint8Array(await resp.arrayBuffer());
    const res = await WebAssembly.instantiate(bytes, importObject);
    return res.instance;
  }
  if (typeof Response !== "undefined" && wasmSource instanceof Response) {
    const contentType = wasmSource.headers?.get?.("content-type") || "";
    if (typeof WebAssembly.instantiateStreaming === "function" && (!contentType || contentType.includes("application/wasm"))) {
      const fallbackClone = typeof wasmSource.clone === "function" ? wasmSource.clone() : null;
      try {
        const res = await WebAssembly.instantiateStreaming(wasmSource, importObject);
        return res.instance;
      } catch (err) {
        if (!fallbackClone) throw err;
        const bytes = new Uint8Array(await fallbackClone.arrayBuffer());
        const res = await WebAssembly.instantiate(bytes, importObject);
        return res.instance;
      }
    }
    const bytes = new Uint8Array(await wasmSource.arrayBuffer());
    const res = await WebAssembly.instantiate(bytes, importObject);
    return res.instance;
  }
  const bytes = toUint8Array(wasmSource);
  const res = await WebAssembly.instantiate(bytes, importObject);
  return res.instance;
}

/**
 * Instantiates a Dong Wasm reactor module and binds WASI, `tsfg_host`, `dong_host`,
 * three-tier `TextProvider`, optional `WebGL2DrawListRenderer`, input/IME, and dev hot-reload.
 *
 * @param {object} options
 * @param {Uint8Array | ArrayBuffer | WebAssembly.Module | WebAssembly.Instance | Response | string} options.wasm
 * @param {WebAssembly.Memory | null} [options.memory]
 * @param {HTMLCanvasElement | OffscreenCanvas | null} [options.canvas]
 * @param {WebGL2RenderingContext | null} [options.gl]
 * @param {number} [options.width]
 * @param {number} [options.height]
 * @param {number} [options.dpr]
 * @param {boolean} [options.overlayMode]
 * @param {[number, number, number, number] | null} [options.clearColor]
 * @param {boolean} [options.bindInput]
 * @param {any} [options.imeTarget]
 * @param {string | ((family: string, src?: string) => string | null) | null} [options.cdnFallbackFontUrl]
 * @param {number} [options.fetchTimeoutMs]
 * @param {Record<string, Uint8Array | ArrayBuffer | string>} [options.files]
 * @param {number} [options.heapBytes]
 * @param {number} [options.arenaBytes]
 * @param {string} [options.hotReloadUrl]
 * @param {Record<string, any>} [options.env]
 * @param {typeof fetch | null} [options.fetch]
 * @param {bigint | number} [options.entropySeed]
 * @param {boolean | { startNs?: bigint | number, stepNs?: bigint | number }} [options.deterministicClock]
 * @param {(level: number, message: string) => void} [options.onLog]
 * @param {(name: string, payload: string) => void} [options.onHostEvent]
 * @param {(info: any) => void} [options.onHostView]
 * @param {(trap: any) => void} [options.onTrap]
 * @param {() => void} [options.onNeedsRender]
 */
export async function createDongWebApp(options) {
  if (!options || !options.wasm) {
    throw new Error("createDongWebApp requires options.wasm");
  }
  const env = options.env || globalThis;
  const fetchFn = options.fetch !== undefined ? options.fetch : (typeof env.fetch === "function" ? env.fetch.bind(env) : null);
  let dpr = Math.max(1, Number(options.dpr ?? env.devicePixelRatio) || 1);
  let width = Math.max(1, Math.round(Number(options.width ?? options.canvas?.clientWidth ?? options.canvas?.width) || 960));
  let height = Math.max(1, Math.round(Number(options.height ?? options.canvas?.clientHeight ?? options.canvas?.height) || 540));

  if (options.canvas && !options.overlayMode) {
    const targetW = Math.round(width * dpr);
    const targetH = Math.round(height * dpr);
    if (options.canvas.width !== targetW) options.canvas.width = targetW;
    if (options.canvas.height !== targetH) options.canvas.height = targetH;
  }

  const tsfgBundle = createTsfgHost({
    env,
    memory: options.memory || null,
    deterministicClock: options.deterministicClock,
    entropySeed: options.entropySeed,
    onLog: options.onLog,
    onTrap: options.onTrap,
  });
  const { memoryView } = tsfgBundle;

  const wasiShim = createWasiShim(memoryView, {
    env,
    monotonicNowNs: tsfgBundle.clockFn,
    onStdout: (s) => options.onLog?.(1, s),
    onStderr: (s) => options.onLog?.(3, s),
  });

  const textProvider = options.textProvider || new TextProvider({
    env,
    dpr,
    fetch: fetchFn,
    fetchTimeoutMs: options.fetchTimeoutMs,
    cdnFallbackFontUrl: options.cdnFallbackFontUrl ?? null,
  });

  let dirty = true;
  /** @type {WebGL2DrawListRenderer | Canvas2DDrawListRenderer | null} */
  let renderer = null;
  const dongBundle = createDongHost({
    memoryView,
    textProvider,
    env,
    fetch: fetchFn,
    files: options.files,
    clipboard: options.clipboard,
    onLog: options.onLog,
    onHostEvent: options.onHostEvent,
    onFontRegistered: () => {
      renderer?.invalidateFontCaches();
    },
    onRelayoutNeeded: () => {
      dirty = true;
      options.onNeedsRender?.();
    },
  });

  const importObject = {
    wasi_snapshot_preview1: wasiShim,
    tsfg_host: tsfgBundle.tsfgHost,
    dong_host: dongBundle.dongHost,
    ...(options.memory ? { env: { memory: options.memory } } : {}),
  };

  const instance = await instantiateWasm(options.wasm, importObject, fetchFn);
  const exports = /** @type {Record<string, any>} */ (instance.exports);
  const wasmMemory = exports.memory || options.memory;
  if (!wasmMemory) {
    throw new Error("Dong Wasm module does not export linear memory");
  }
  memoryView.attachMemory(wasmMemory);

  if (typeof exports._initialize === "function") {
    exports._initialize();
  }

  const abiVersion = typeof exports.dong_web_abi_version === "function"
    ? (exports.dong_web_abi_version() >>> 0)
    : DONG_WEB_ABI_VERSION;
  if (abiVersion !== DONG_WEB_ABI_VERSION) {
    throw new Error(`Dong Web ABI version mismatch: expected ${DONG_WEB_ABI_VERSION}, got ${abiVersion}`);
  }

  const drawListLayout = validateDrawListLayout(exports, memoryView);
  dongBundle.bindInstance(exports, 0);

  if (
    (options.heapBytes !== undefined || options.arenaBytes !== undefined) &&
    typeof exports.dong_web_set_script_quota === "function"
  ) {
    exports.dong_web_set_script_quota(
      (options.heapBytes ?? 8 * 1024 * 1024) >>> 0,
      (options.arenaBytes ?? 512 * 1024) >>> 0,
    );
  }

  const enginePtr = exports.dong_web_create(width >>> 0, height >>> 0) >>> 0;
  if (!enginePtr) {
    throw new Error("dong_web_create returned null");
  }
  dongBundle.setEnginePtr(enginePtr);

  let gl = options.gl || null;
  if (!gl && options.canvas && typeof options.canvas.getContext === "function") {
    gl = options.canvas.getContext("webgl2", {
      alpha: true,
      antialias: true,
      stencil: true,
      premultipliedAlpha: true,
      preserveDrawingBuffer: false,
    });
  }

  const rendererOpts = {
    overlayMode: options.overlayMode === true,
    clearColor: options.clearColor,
    dpr,
    env,
    createImageBitmap: options.createImageBitmap,
    textProvider,
    readVfsFile: (p) => dongBundle.readFile(p),
    fetch: fetchFn,
    onHostView: options.onHostView || null,
    onAssetLoaded: () => {
      dirty = true;
      options.onNeedsRender?.();
    },
    layout: drawListLayout,
  };

  if (gl) {
    renderer = new WebGL2DrawListRenderer(gl, rendererOpts);
  } else if (options.canvas && typeof options.canvas.getContext === "function") {
    const ctx2d = options.ctx2d || options.canvas.getContext("2d");
    renderer = ctx2d ? new Canvas2DDrawListRenderer(ctx2d, rendererOpts) : null;
  } else if (options.ctx2d) {
    renderer = new Canvas2DDrawListRenderer(options.ctx2d, rendererOpts);
  } else {
    renderer = null;
  }

  let destroyed = false;
  let hotReloadClient = null;
  const checkAlive = () => {
    if (destroyed) throw new Error("DongWebApp has been destroyed");
  };

  const app = {
    abiVersion,
    drawListLayout,
    enginePtr,
    exports,
    memoryView,
    textProvider,
    renderer,
    get width() { return width; },
    get height() { return height; },
    get dpr() { return dpr; },
    get dirty() { return dirty; },

    mountFile(filePath, data) {
      checkAlive();
      dongBundle.mountFile(filePath, data);
    },

    unmountFile(filePath) {
      checkAlive();
      dongBundle.unmountFile(filePath);
    },

    loadHtml(html) {
      checkAlive();
      dirty = true;
      renderer?.resetDocumentCaches();
      return withWasmBytes(exports, memoryView, encodeUtf8(String(html)), (ptr, len) =>
        exports.dong_web_load_html(enginePtr, ptr, len) | 0,
      );
    },

    registerFont(family, bytes, fontOpts = {}) {
      checkAlive();
      dirty = true;
      return dongBundle.registerFontMemory(family, bytes, fontOpts);
    },

    registerVideoSource(videoId, source, meta) {
      checkAlive();
      dirty = true;
      renderer?.registerVideoSource?.(videoId, source, meta);
    },

    unregisterVideoSource(videoId) {
      checkAlive();
      dirty = true;
      renderer?.unregisterVideoSource?.(videoId);
    },

    clearMemoryFonts() {
      checkAlive();
      dongBundle.clearMemoryFonts();
    },

    setClipboardText(text) {
      checkAlive();
      return dongBundle.setClipboardText(text);
    },

    getClipboardText() {
      checkAlive();
      return dongBundle.getClipboardText();
    },

    loadTbc(moduleName, bytes) {
      checkAlive();
      const raw = toUint8Array(bytes);
      return withWasmBytes(exports, memoryView, encodeUtf8(moduleName), (namePtr, nameLen) =>
        withWasmBytes(exports, memoryView, raw, (dataPtr, dataLen) =>
          exports.dong_web_load_tbc(enginePtr, namePtr, nameLen, dataPtr, dataLen) | 0,
        ),
      );
    },

    hotReloadTbc(moduleName, bytes) {
      checkAlive();
      dirty = true;
      const raw = toUint8Array(bytes);
      return withWasmBytes(exports, memoryView, encodeUtf8(moduleName), (namePtr, nameLen) =>
        withWasmBytes(exports, memoryView, raw, (dataPtr, dataLen) =>
          exports.dong_web_hot_reload_tbc(enginePtr, namePtr, nameLen, dataPtr, dataLen) | 0,
        ),
      );
    },

    loadStaticModule(slug) {
      checkAlive();
      return withWasmBytes(exports, memoryView, encodeUtf8(slug), (slugPtr, slugLen) =>
        exports.dong_web_load_static_module(enginePtr, slugPtr, slugLen) | 0,
      );
    },

    callTsfg(exportName, args = []) {
      checkAlive();
      tsfgBundle.clearLastTrap();
      const seq = tsfgBundle.trapSeq;
      return withWasmBytes(exports, memoryView, encodeUtf8(exportName), (namePtr, nameLen) =>
        withWasmBytes(exports, memoryView, 8, (outPtr) => {
          let status;
          if (args.length > 0 && typeof exports.dong_web_call_tsfg_i32 === "function") {
            const a0 = (args[0] ?? 0) | 0;
            const a1 = (args[1] ?? 0) | 0;
            status = exports.dong_web_call_tsfg_i32(enginePtr, namePtr, nameLen, args.length >>> 0, a0, a1, outPtr) | 0;
          } else {
            status = exports.dong_web_call_tsfg(enginePtr, namePtr, nameLen, outPtr) | 0;
          }
          const value = memoryView.dv().getBigInt64(outPtr, true);
          return {
            status,
            value,
            trap: status !== 0 && tsfgBundle.trapSeq !== seq ? tsfgBundle.lastTrap : null,
          };
        }),
      );
    },

    setTpakPublicKey(pubkey32) {
      checkAlive();
      if (!pubkey32) {
        return exports.dong_web_set_tpak_pubkey(enginePtr, 0) | 0;
      }
      const raw = toUint8Array(pubkey32);
      if (raw.byteLength !== 32) {
        throw new RangeError(`Ed25519 public key must be 32 bytes, got ${raw.byteLength}`);
      }
      return withWasmBytes(exports, memoryView, raw, (ptr) =>
        exports.dong_web_set_tpak_pubkey(enginePtr, ptr) | 0,
      );
    },

    mountTpak(bytes) {
      checkAlive();
      dirty = true;
      const raw = toUint8Array(bytes);
      return withWasmBytes(exports, memoryView, raw, (dataPtr, dataLen) =>
        withWasmBytes(exports, memoryView, 8, (epochPtr) => {
          const status = exports.dong_web_mount_tpak(enginePtr, dataPtr, dataLen, epochPtr) | 0;
          const epoch = memoryView.dv().getBigUint64(epochPtr, true);
          return { status, epoch };
        }),
      );
    },

    rollbackTpak() {
      checkAlive();
      dirty = true;
      return withWasmBytes(exports, memoryView, 8, (epochPtr) => {
        const status = exports.dong_web_rollback_tpak(enginePtr, epochPtr) | 0;
        const epoch = memoryView.dv().getBigUint64(epochPtr, true);
        return { status, epoch };
      });
    },

    commitPendingHotReload() {
      checkAlive();
      if (typeof exports.dong_web_commit_pending_hot_reload !== "function") return 0;
      return exports.dong_web_commit_pending_hot_reload(enginePtr) | 0;
    },

    getGcAllocCount() {
      checkAlive();
      return typeof exports.dong_web_get_gc_alloc_count === "function"
        ? BigInt(exports.dong_web_get_gc_alloc_count(enginePtr))
        : 0n;
    },

    getLastTrap() {
      checkAlive();
      const code = typeof exports.dong_web_get_last_trap === "function"
        ? (exports.dong_web_get_last_trap(enginePtr) | 0)
        : 0;
      return {
        code,
        name: TSFG_TRAP_NAMES[code] || "unknown-trap",
        hostTrap: tsfgBundle.lastTrap,
      };
    },

    getDrawListCommands() {
      checkAlive();
      return readDrawListCommands(exports, memoryView, enginePtr, drawListLayout);
    },

    tick(dtMs = 16.6667) {
      checkAlive();
      const clampedDt = Number.isFinite(dtMs) ? Math.max(0, Math.min(100, dtMs)) : 16.6667;
      const rc = (typeof exports.dong_web_tick_dt === "function"
        ? exports.dong_web_tick_dt(enginePtr, clampedDt)
        : exports.dong_web_tick(enginePtr)) | 0;
      if (hotReloadClient?.hasPendingCommit) {
        hotReloadClient.flushFrameEndCommit();
      }
      return rc;
    },

    render() {
      checkAlive();
      if (!renderer) return null;
      dirty = false;
      return renderer.render(exports, memoryView, enginePtr, width, height, dpr);
    },

    tickAndRender(dtMs = 16.6667) {
      checkAlive();
      const clampedDt = Number.isFinite(dtMs) ? Math.max(0, Math.min(100, dtMs)) : 16.6667;
      const rc = (typeof exports.dong_web_tick_dt === "function"
        ? exports.dong_web_tick_dt(enginePtr, clampedDt)
        : exports.dong_web_tick(enginePtr)) | 0;
      const stats = renderer ? renderer.render(exports, memoryView, enginePtr, width, height, dpr) : null;
      dirty = false;
      if (hotReloadClient?.hasPendingCommit) {
        hotReloadClient.flushFrameEndCommit();
      } else if (typeof exports.dong_web_commit_pending_hot_reload === "function") {
        exports.dong_web_commit_pending_hot_reload(enginePtr);
      }
      return { status: rc, stats };
    },

    resize(nextW, nextH, nextDpr = dpr) {
      checkAlive();
      width = Math.max(1, Math.round(Number(nextW) || 1));
      height = Math.max(1, Math.round(Number(nextH) || 1));
      dpr = Math.max(1, Number(nextDpr) || 1);
      textProvider.setDpr(dpr);
      if (options.canvas && !options.overlayMode) {
        options.canvas.width = Math.round(width * dpr);
        options.canvas.height = Math.round(height * dpr);
      }
      dirty = true;
      return exports.dong_web_resize(enginePtr, width >>> 0, height >>> 0) | 0;
    },

    sendMouseMove(x, y) {
      checkAlive();
      return exports.dong_web_mouse_move?.(enginePtr, x | 0, y | 0) | 0;
    },

    sendMouseButton(btn, pressed) {
      checkAlive();
      return exports.dong_web_mouse_button?.(enginePtr, btn | 0, pressed ? 1 : 0) | 0;
    },

    sendMouseWheel(dx, dy) {
      checkAlive();
      return exports.dong_web_mouse_wheel?.(enginePtr, Number(dx) || 0, Number(dy) || 0) | 0;
    },

    sendKey(keyCode, pressed) {
      checkAlive();
      return exports.dong_web_key?.(enginePtr, keyCode >>> 0, pressed ? 1 : 0) | 0;
    },

    sendText(text) {
      checkAlive();
      return withWasmBytes(exports, memoryView, encodeUtf8(String(text)), (ptr, len) =>
        exports.dong_web_text?.(enginePtr, ptr, len) | 0,
      );
    },

    sendTextEditing(text, cursor = 0, selLen = 0) {
      checkAlive();
      return withWasmBytes(exports, memoryView, encodeUtf8(String(text)), (ptr, len) =>
        exports.dong_web_text_editing?.(enginePtr, ptr, len, cursor | 0, selLen | 0) | 0,
      );
    },

    getCursor(x, y) {
      checkAlive();
      if (typeof exports.dong_web_get_cursor !== "function") return "default";
      const ptr = exports.dong_web_get_cursor(enginePtr, x | 0, y | 0) >>> 0;
      return ptr ? memoryView.readCString(ptr, 64) : "default";
    },

    flushPendingAsync() {
      return dongBundle.flushPendingFetches();
    },

    destroy() {
      if (destroyed) return;
      destroyed = true;
      inputBinding?.detach();
      hotReloadClient?.close();
      dongBundle.setEnginePtr(0);
      textProvider.setOnFontLoaded(null);
      renderer?.destroy(exports);
      exports.dong_web_destroy?.(enginePtr);
    },
  };

  let inputBinding = null;
  if (options.canvas && options.bindInput !== false) {
    inputBinding = attachInputIme({
      canvas: options.canvas,
      imeTarget: options.imeTarget,
      target: app,
    });
  }

  if (options.hotReloadUrl) {
    hotReloadClient = connectDongHotReload({
      url: options.hotReloadUrl,
      app,
      WebSocketImpl: options.WebSocketImpl,
    });
  }

  return app;
}
