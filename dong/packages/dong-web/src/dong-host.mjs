// SPDX-License-Identifier: MIT
/**
 * `dong_host` Wasm import bridge, DrawList binary layout validation,
 * in-memory Virtual File System, async fetch bridge, and font registration glue.
 */

import {
  LinearMemoryView,
  allocWasmMemory,
  encodeUtf8,
  toUint8Array,
  withWasmBytes,
  withWasmCString,
} from "./tsfg-host.mjs";
import { TextProvider, extractPrimaryFontFamily } from "./text-provider.mjs";

export const DONG_WEB_ABI_VERSION = 2;
export const DONG_DRAWLIST_ABI_VERSION = 3;

export const DONG_DRAW_CMD = Object.freeze({
  RECT: 0,
  ROUNDED_RECT: 1,
  IMAGE: 2,
  TEXT: 3,
  SHADOW: 4,
  LINEAR_GRADIENT: 5,
  GRADIENT: 5,
  RADIAL_GRADIENT: 6,
  CONIC_GRADIENT: 7,
  NINE_SLICE: 8,
  CLIP_PUSH: 10,
  CLIP_POP: 11,
  LAYER_PUSH: 12,
  LAYER_POP: 13,
  HOST_VIEW: 20,
  VIDEO_FRAME: 21,
  BACKDROP_FILTER: 22,
});

export const DONG_DRAW_FLAG = Object.freeze({
  NONE: 0,
  INSET_SHADOW: 1 << 0,
  BORDER_DASHED: 1 << 1,
  BORDER_DOTTED: 1 << 2,
  HAS_TRANSFORM: 1 << 3,
  REPEATING: 1 << 4,
  ELLIPTICAL_RADII: 1 << 5,
  HAS_FILTER: 1 << 6,
  COLOR_MATRIX: 1 << 7,
  TEXTURE_PREMUL: 1 << 8,
  ADDITIVE: 1 << 9,
  PIXELATED: 1 << 10,
});

/**
 * Expected wasm32 binary layout matching `include/dong_drawlist_v2.h` & `dong_web_exports_v2.cpp`.
 */
export const EXPECTED_DRAWLIST_LAYOUT = Object.freeze({
  abiVersion: DONG_DRAWLIST_ABI_VERSION,
  listSize: 32,
  cmdSize: 288,
  cmdType: 0,
  cmdFlags: 4,
  cmdRect: 8,
  cmdColor: 24,
  cmdRadii: 40,
  cmdStrokeWidth: 56,
  cmdBlur: 60,
  cmdSpread: 64,
  cmdOpacity: 68,
  cmdImageId: 72,
  cmdUv: 76,
  cmdGlyphOffset: 92,
  cmdGlyphCount: 96,
  cmdGradientAngle: 100,
  cmdGradCx: 104,
  cmdGradCy: 108,
  cmdGradRx: 112,
  cmdGradRy: 116,
  cmdStopOffset: 120,
  cmdStopCount: 124,
  cmdHostViewId: 128,
  cmdTextFontSize: 132,
  cmdTextBaselineX: 136,
  cmdTextBaselineY: 140,
  cmdTransform: 144,
  glyphSize: 24,
  stopSize: 20,
  texInfoSize: 24,
  glyphBitmapInfoSize: 32,
  glyphIdOffset: 0,
  glyphPenXOffset: 4,
  glyphFontIdOffset: 12,
  glyphFlagsOffset: 20,
  cmdNineSliceUv: 168,
  cmdNineSliceBorder: 184,
  cmdFilterBlur: 200,
  cmdFilterOpacity: 204,
  cmdFilterColorMtx: 208,
  cmdVideoId: 272,
  cmdVideoFormat: 276,
  cmdVideoColorSpace: 280,
  cmdVideoColorRange: 284,
});

const LAYOUT_FIELD_KEYS = [
  "abiVersion",
  "listSize",
  "cmdSize",
  "cmdType",
  "cmdFlags",
  "cmdRect",
  "cmdColor",
  "cmdRadii",
  "cmdStrokeWidth",
  "cmdBlur",
  "cmdSpread",
  "cmdOpacity",
  "cmdImageId",
  "cmdUv",
  "cmdGlyphOffset",
  "cmdGlyphCount",
  "cmdGradientAngle",
  "cmdGradCx",
  "cmdGradCy",
  "cmdGradRx",
  "cmdGradRy",
  "cmdStopOffset",
  "cmdStopCount",
  "cmdHostViewId",
  "cmdTextFontSize",
  "cmdTextBaselineX",
  "cmdTextBaselineY",
  "cmdTransform",
  "glyphSize",
  "stopSize",
  "texInfoSize",
  "glyphBitmapInfoSize",
  "glyphIdOffset",
  "glyphPenXOffset",
  "glyphFontIdOffset",
  "glyphFlagsOffset",
  "cmdNineSliceUv",
  "cmdNineSliceBorder",
  "cmdFilterBlur",
  "cmdFilterOpacity",
  "cmdFilterColorMtx",
  "cmdVideoId",
];

/**
 * Normalizes virtual FS paths so `"./a/b"`, `"/a/b"`, and `"a\\b"` map cleanly.
 * @param {string} rawPath
 * @returns {string}
 */
export function normalizeVfsPath(rawPath) {
  let p = String(rawPath || "").trim().replace(/\\/g, "/");
  while (p.startsWith("./")) p = p.slice(2);
  while (p.startsWith("/")) p = p.slice(1);
  return p;
}

/**
 * Calls `dong_web_drawlist_layout_info(out_u32_ptr, 32)` and asserts zero binary layout drift
 * between Wasm C structs and JS DataView offsets.
 *
 * @param {Record<string, any>} exports
 * @param {LinearMemoryView} memoryView
 * @returns {Readonly<typeof EXPECTED_DRAWLIST_LAYOUT>}
 */
export function validateDrawListLayout(exports, memoryView) {
  if (typeof exports.dong_web_drawlist_layout_info !== "function") {
    throw new Error("Wasm module is missing required export dong_web_drawlist_layout_info");
  }
  const cap = LAYOUT_FIELD_KEYS.length;
  return withWasmBytes(exports, memoryView, cap * 4, (ptr) => {
    const reportedCount = exports.dong_web_drawlist_layout_info(ptr, cap) >>> 0;
    if (reportedCount < 24) {
      throw new Error(`dong_web_drawlist_layout_info returned too few fields: ${reportedCount} < 24`);
    }
    const dv = memoryView.dv();
    const checkCount = Math.min(reportedCount, cap);
    /** @type {Record<string, number>} */
    const actual = { ...EXPECTED_DRAWLIST_LAYOUT };
    const mismatches = [];
    for (let i = 0; i < checkCount; i += 1) {
      const key = LAYOUT_FIELD_KEYS[i];
      const val = dv.getUint32(ptr + i * 4, true);
      actual[key] = val;
      if (val !== EXPECTED_DRAWLIST_LAYOUT[key]) {
        mismatches.push(`${key}: expected ${EXPECTED_DRAWLIST_LAYOUT[key]}, got ${val}`);
      }
    }
    if (mismatches.length > 0) {
      throw new Error(`Dong DrawList binary ABI layout mismatch:\n  ${mismatches.join("\n  ")}`);
    }
    return Object.freeze(/** @type {typeof EXPECTED_DRAWLIST_LAYOUT} */ (actual));
  });
}

/**
 * Decodes all `dong_draw_cmd_t` entries for the current frame from Wasm linear memory.
 * @param {Record<string, any>} exports
 * @param {LinearMemoryView} memoryView
 * @param {number} enginePtr
 * @param {Readonly<typeof EXPECTED_DRAWLIST_LAYOUT>} [layout]
 */
export function readDrawListCommands(exports, memoryView, enginePtr, layout = EXPECTED_DRAWLIST_LAYOUT) {
  if (!enginePtr || typeof exports.dong_web_get_drawlist !== "function") return [];
  return withWasmBytes(exports, memoryView, layout.listSize, (listPtr) => {
    const rc = exports.dong_web_get_drawlist(enginePtr >>> 0, listPtr) | 0;
    if (rc !== 0) return [];
    const dv = memoryView.dv();
    const cmdsPtr = dv.getUint32(listPtr + 0, true);
    const count = dv.getUint32(listPtr + 4, true);
    const glyphsPtr = dv.getUint32(listPtr + 8, true);
    const stopsPtr = dv.getUint32(listPtr + 16, true);
    if (!cmdsPtr || count === 0) return [];
    const out = new Array(count);
    for (let i = 0; i < count; i += 1) {
      const base = cmdsPtr + i * layout.cmdSize;
      const type = dv.getUint32(base + layout.cmdType, true);
      const flags = dv.getUint32(base + layout.cmdFlags, true);
      const rect = {
        x: dv.getFloat32(base + layout.cmdRect + 0, true),
        y: dv.getFloat32(base + layout.cmdRect + 4, true),
        width: dv.getFloat32(base + layout.cmdRect + 8, true),
        height: dv.getFloat32(base + layout.cmdRect + 12, true),
      };
      const color = {
        r: dv.getFloat32(base + layout.cmdColor + 0, true),
        g: dv.getFloat32(base + layout.cmdColor + 4, true),
        b: dv.getFloat32(base + layout.cmdColor + 8, true),
        a: dv.getFloat32(base + layout.cmdColor + 12, true),
      };
      const radii = [
        dv.getFloat32(base + layout.cmdRadii + 0, true),
        dv.getFloat32(base + layout.cmdRadii + 4, true),
        dv.getFloat32(base + layout.cmdRadii + 8, true),
        dv.getFloat32(base + layout.cmdRadii + 12, true),
      ];
      const glyphOffset = dv.getUint32(base + layout.cmdGlyphOffset, true);
      const glyphCount = dv.getUint32(base + layout.cmdGlyphCount, true);
      const stopOffset = dv.getUint32(base + layout.cmdStopOffset, true);
      const stopCount = dv.getUint32(base + layout.cmdStopCount, true);
      out[i] = {
        type,
        flags,
        rect,
        color,
        radii,
        radius: Math.max(radii[0], radii[1], radii[2], radii[3]),
        strokeWidth: dv.getFloat32(base + layout.cmdStrokeWidth, true),
        blur: dv.getFloat32(base + layout.cmdBlur, true),
        spread: dv.getFloat32(base + layout.cmdSpread, true),
        opacity: dv.getFloat32(base + layout.cmdOpacity, true),
        imageId: dv.getUint32(base + layout.cmdImageId, true),
        uv: [
          dv.getFloat32(base + layout.cmdUv + 0, true),
          dv.getFloat32(base + layout.cmdUv + 4, true),
          dv.getFloat32(base + layout.cmdUv + 8, true),
          dv.getFloat32(base + layout.cmdUv + 12, true),
        ],
        glyphOffset,
        glyphCount,
        glyphDataPtr: glyphsPtr ? (glyphsPtr + glyphOffset * layout.glyphSize) >>> 0 : 0,
        gradientAngle: dv.getFloat32(base + layout.cmdGradientAngle, true),
        gradCx: dv.getFloat32(base + layout.cmdGradCx, true),
        gradCy: dv.getFloat32(base + layout.cmdGradCy, true),
        gradRx: dv.getFloat32(base + layout.cmdGradRx, true),
        gradRy: dv.getFloat32(base + layout.cmdGradRy, true),
        stopOffset,
        stopCount,
        stopDataPtr: stopsPtr ? (stopsPtr + stopOffset * layout.stopSize) >>> 0 : 0,
        hostViewId: dv.getUint32(base + layout.cmdHostViewId, true),
        textFontSize: dv.getFloat32(base + layout.cmdTextFontSize, true),
        textBaselineX: dv.getFloat32(base + layout.cmdTextBaselineX, true),
        textBaselineY: dv.getFloat32(base + layout.cmdTextBaselineY, true),
        transform: [
          dv.getFloat32(base + layout.cmdTransform + 0, true),
          dv.getFloat32(base + layout.cmdTransform + 4, true),
          dv.getFloat32(base + layout.cmdTransform + 8, true),
          dv.getFloat32(base + layout.cmdTransform + 12, true),
          dv.getFloat32(base + layout.cmdTransform + 16, true),
          dv.getFloat32(base + layout.cmdTransform + 20, true),
        ],
        nineSliceUv: [
          dv.getFloat32(base + layout.cmdNineSliceUv + 0, true),
          dv.getFloat32(base + layout.cmdNineSliceUv + 4, true),
          dv.getFloat32(base + layout.cmdNineSliceUv + 8, true),
          dv.getFloat32(base + layout.cmdNineSliceUv + 12, true),
        ],
        nineSliceBorder: [
          dv.getFloat32(base + layout.cmdNineSliceBorder + 0, true),
          dv.getFloat32(base + layout.cmdNineSliceBorder + 4, true),
          dv.getFloat32(base + layout.cmdNineSliceBorder + 8, true),
          dv.getFloat32(base + layout.cmdNineSliceBorder + 12, true),
        ],
        filterBlur: dv.getFloat32(base + layout.cmdFilterBlur, true),
        filterOpacity: dv.getFloat32(base + layout.cmdFilterOpacity, true),
        filterColorMtx: [
          dv.getFloat32(base + layout.cmdFilterColorMtx + 0, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 4, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 8, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 12, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 16, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 20, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 24, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 28, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 32, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 36, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 40, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 44, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 48, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 52, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 56, true),
          dv.getFloat32(base + layout.cmdFilterColorMtx + 60, true),
        ],
        videoId: dv.getUint32(base + layout.cmdVideoId, true),
        videoFormat: dv.getUint32(base + layout.cmdVideoFormat, true),
        videoColorSpace: dv.getUint32(base + layout.cmdVideoColorSpace, true),
        videoColorRange: dv.getUint32(base + layout.cmdVideoColorRange, true),
      };
    }
    return out;
  });
}

/**
 * Creates the `dong_host` Wasm import namespace + Virtual File System + Three-Tier Font glue.
 *
 * @param {object} options
 * @param {LinearMemoryView} options.memoryView
 * @param {TextProvider} [options.textProvider]
 * @param {Record<string, any>} [options.env]
 * @param {typeof fetch | null} [options.fetch]
 * @param {Record<string, Uint8Array | ArrayBuffer | string>} [options.files]
 * @param {(level: number, message: string) => void} [options.onLog]
 * @param {(name: string, payload: string) => void} [options.onHostEvent]
 * @param {() => void} [options.onRelayoutNeeded]
 */
export function createDongHost(options) {
  const { memoryView } = options;
  const env = options.env || globalThis;
  const fetchFn = options.fetch !== undefined ? options.fetch : (typeof env.fetch === "function" ? env.fetch.bind(env) : null);
  const textProvider = options.textProvider || new TextProvider({ env, fetch: fetchFn });

  /** @type {Map<string, Uint8Array>} */
  const vfs = new Map();
  /** @type {Array<{ level: number, message: string }>} */
  const logs = [];
  /** @type {Array<{ name: string, payload: string }>} */
  const hostEvents = [];
  /** @type {Set<Promise<void>>} */
  const pendingFetches = new Set();

  /** @type {Record<string, any> | null} */
  let wasmExports = null;
  let enginePtr = 0;

  function mountFile(filePath, data) {
    const key = normalizeVfsPath(filePath);
    if (!key) return;
    vfs.set(key, toUint8Array(data));
  }

  function unmountFile(filePath) {
    vfs.delete(normalizeVfsPath(filePath));
  }

  function hasFile(filePath) {
    return vfs.has(normalizeVfsPath(filePath));
  }

  function readFile(filePath) {
    return vfs.get(normalizeVfsPath(filePath)) || null;
  }

  if (options.files && typeof options.files === "object") {
    for (const [k, v] of Object.entries(options.files)) {
      mountFile(k, v);
    }
  }

  /**
   * Registers an in-memory TTF/OTF font into Wasm FreeType via `dong_web_register_memory_font`
   * (or `dong_font_register_memory`) and triggers command invalidation / relayout.
   */
  function registerFontMemory(family, bytes, opts = {}) {
    if (!wasmExports) return -1;
    const raw = toUint8Array(bytes);
    if (raw.byteLength === 0) return -1;
    const cleanFamily = extractPrimaryFontFamily(family);
    const weight = opts.weight ?? 400;
    const italic = opts.italic ? 1 : 0;
    let rc = -1;
    if (typeof wasmExports.dong_web_register_memory_font === "function") {
      rc = withWasmBytes(wasmExports, memoryView, encodeUtf8(cleanFamily), (famPtr, famLen) =>
        withWasmBytes(wasmExports, memoryView, raw, (dataPtr, dataLen) =>
          wasmExports.dong_web_register_memory_font(famPtr, famLen, weight | 0, italic | 0, dataPtr, dataLen) | 0,
        ),
      );
    } else if (typeof wasmExports.dong_font_register_memory === "function") {
      rc = withWasmCString(wasmExports, memoryView, cleanFamily, (famPtr) =>
        withWasmBytes(wasmExports, memoryView, raw, (dataPtr, dataLen) =>
          wasmExports.dong_font_register_memory(famPtr, weight | 0, italic | 0, dataPtr, dataLen) | 0,
        ),
      );
    }
    if (rc === 0) {
      if (enginePtr && typeof wasmExports.dong_web_invalidate_commands === "function") {
        wasmExports.dong_web_invalidate_commands(enginePtr >>> 0);
      }
      if (typeof options.onFontRegistered === "function") {
        options.onFontRegistered(cleanFamily, { weight: weight | 0, italic: italic !== 0 });
      }
      if (typeof options.onRelayoutNeeded === "function") {
        options.onRelayoutNeeded();
      }
    }
    return rc;
  }

  textProvider.setOnFontLoaded(({ family, weight, italic, bytes }) => {
    if (!wasmExports || !enginePtr) return -1;
    return registerFontMemory(family, bytes, { weight, italic });
  });

  let clipboardText = "";
  const clipboardBridge = options.clipboard || null;

  function setClipboardText(text) {
    const str = String(text ?? "");
    clipboardText = str;
    if (clipboardBridge && typeof clipboardBridge.setText === "function") {
      clipboardBridge.setText(str);
    } else if (typeof env.navigator?.clipboard?.writeText === "function") {
      try {
        const res = env.navigator.clipboard.writeText(str);
        if (res && typeof res.catch === "function") res.catch(() => {});
      } catch {}
    }
    return true;
  }

  function getClipboardText() {
    if (clipboardBridge && typeof clipboardBridge.getText === "function") {
      const val = clipboardBridge.getText();
      return typeof val === "string" ? val : "";
    }
    return clipboardText;
  }

  function completeFetch(reqId, status, bodyBytes, errMsg = "") {
    if (!wasmExports || !enginePtr || typeof wasmExports.dong_web_complete_fetch !== "function") {
      return;
    }
    const raw = bodyBytes ? toUint8Array(bodyBytes) : new Uint8Array(0);
    const errBytes = errMsg ? encodeUtf8(String(errMsg)) : new Uint8Array(0);
    const callComplete = (bodyPtr, bodyLen, errPtr, errLen) => {
      wasmExports.dong_web_complete_fetch(
        enginePtr >>> 0,
        reqId >>> 0,
        status | 0,
        bodyPtr,
        bodyLen,
        errPtr,
        errLen,
      );
    };
    const withErr = (bodyPtr, bodyLen) => {
      if (errBytes.byteLength === 0) {
        callComplete(bodyPtr, bodyLen, 0, 0);
      } else {
        withWasmBytes(wasmExports, memoryView, errBytes, (errPtr, errLen) => {
          callComplete(bodyPtr, bodyLen, errPtr, errLen);
        });
      }
    };
    if (raw.byteLength === 0) {
      withErr(0, 0);
      return;
    }
    withWasmBytes(wasmExports, memoryView, raw, (bodyPtr, bodyLen) => {
      withErr(bodyPtr, bodyLen);
    });
  }

  function clearMemoryFonts() {
    if (wasmExports && typeof wasmExports.dong_web_clear_memory_fonts === "function") {
      wasmExports.dong_web_clear_memory_fonts();
    }
  }

  const dongHost = {
    log(level, ptr, len) {
      const msg = memoryView.readUtf8(ptr >>> 0, len >>> 0);
      logs.push({ level: level | 0, message: msg });
      if (logs.length > 1024) logs.shift();
      if (typeof options.onLog === "function") {
        options.onLog(level | 0, msg);
      }
    },

    fs_exists(pathPtr, pathLen) {
      const filePath = memoryView.readUtf8(pathPtr >>> 0, pathLen >>> 0);
      return hasFile(filePath) ? 1 : 0;
    },

    fs_read_all(pathPtr, pathLen, outPtrPtr, outLenPtr) {
      if (!wasmExports) return 2;
      const filePath = memoryView.readUtf8(pathPtr >>> 0, pathLen >>> 0);
      const bytes = readFile(filePath);
      if (!bytes) {
        const dv = memoryView.dv();
        dv.setUint32(outPtrPtr >>> 0, 0, true);
        dv.setUint32(outLenPtr >>> 0, 0, true);
        return 1; // DONG_FS_ERR_NOT_FOUND
      }
      let dstPtr = 0;
      if (bytes.byteLength > 0) {
        const alloc = allocWasmMemory(wasmExports, bytes.byteLength, 1);
        dstPtr = alloc.ptr;
        // Write AFTER alloc in case alloc triggered memory.grow.
        memoryView.writeBytes(dstPtr, bytes);
      }
      const dv = memoryView.dv();
      dv.setUint32(outPtrPtr >>> 0, dstPtr >>> 0, true);
      dv.setUint32(outLenPtr >>> 0, bytes.byteLength >>> 0, true);
      return 0; // DONG_FS_OK
    },

    fetch_async(_viewId, reqId, urlPtr, urlLen) {
      const url = memoryView.readUtf8(urlPtr >>> 0, urlLen >>> 0);
      const id = reqId >>> 0;

      // Serve mounted VFS files asynchronously on microtask so local assets work offline.
      const vfsData = readFile(url);
      if (vfsData) {
        const p = Promise.resolve().then(() => {
          completeFetch(id, 200, vfsData);
        }).finally(() => pendingFetches.delete(p));
        pendingFetches.add(p);
        return 0;
      }

      if (!fetchFn) {
        const p = Promise.resolve().then(() => {
          completeFetch(id, 0, null, "fetch unavailable");
        }).finally(() => pendingFetches.delete(p));
        pendingFetches.add(p);
        return 0;
      }

      const p = Promise.resolve()
        .then(() => fetchFn(url))
        .then(async (resp) => {
          if (!resp) {
            completeFetch(id, 0, null, "empty response");
            return;
          }
          const ab = await resp.arrayBuffer();
          const status = resp.status ?? (resp.ok ? 200 : 500);
          const err = status === 0 ? (resp.statusText || "network error") : "";
          completeFetch(id, status, new Uint8Array(ab), err);
        })
        .catch((err) => {
          completeFetch(id, 0, null, err?.message || String(err || "fetch failed"));
        })
        .finally(() => pendingFetches.delete(p));
      pendingFetches.add(p);
      return 0;
    },

    host_event(namePtr, nameLen, payloadPtr, payloadLen) {
      const name = memoryView.readUtf8(namePtr >>> 0, nameLen >>> 0);
      const payload = memoryView.readUtf8(payloadPtr >>> 0, payloadLen >>> 0);
      hostEvents.push({ name, payload });
      if (hostEvents.length > 512) hostEvents.shift();
      if (typeof options.onHostEvent === "function") {
        options.onHostEvent(name, payload);
      }
    },

    can_handle_codepoint(cp, famPtr, famLen) {
      const family = memoryView.readUtf8(famPtr >>> 0, famLen >>> 0);
      return textProvider.canHandleCodepoint(cp >>> 0, family) ? 1 : 0;
    },

    text_measure(txtPtr, txtLen, famPtr, famLen, weight, italic, sizePx, outMetricsPtr) {
      const text = memoryView.readUtf8(txtPtr >>> 0, txtLen >>> 0);
      const family = memoryView.readUtf8(famPtr >>> 0, famLen >>> 0);
      const metrics = textProvider.measureText(text, family, weight | 0, (italic | 0) !== 0, sizePx);
      if (!metrics) return 0;
      const dv = memoryView.dv();
      const base = outMetricsPtr >>> 0;
      dv.setFloat32(base + 0, metrics.width, true);
      dv.setFloat32(base + 4, metrics.ascent, true);
      dv.setFloat32(base + 8, metrics.descent, true);
      dv.setFloat32(base + 12, metrics.lineHeight, true);
      return 1;
    },

    request_font_load(famPtr, famLen, weight, italic, srcPtr, srcLen) {
      const family = extractPrimaryFontFamily(memoryView.readUtf8(famPtr >>> 0, famLen >>> 0));
      const w = (weight | 0) > 0 ? (weight | 0) : 400;
      const it = (italic | 0) !== 0;
      const src = memoryView.readUtf8(srcPtr >>> 0, srcLen >>> 0);
      // Check VFS first for local @font-face files before network CDN.
      const localBytes = src ? readFile(src) : null;
      if (localBytes && localBytes.byteLength > 0) {
        registerFontMemory(family, localBytes, { weight: w, italic: it });
        return;
      }
      textProvider.requestFontLoad(family, src, w, it);
    },

    clipboard_get_text(outPtrPtr, outLenPtr) {
      if (!wasmExports) return 0;
      const text = getClipboardText();
      const dv0 = memoryView.dv();
      if (!text) {
        dv0.setUint32(outPtrPtr >>> 0, 0, true);
        dv0.setUint32(outLenPtr >>> 0, 0, true);
        return 0;
      }
      const bytes = encodeUtf8(text);
      const alloc = allocWasmMemory(wasmExports, bytes.byteLength + 1, 1);
      const dstPtr = alloc.ptr;
      // Write AFTER alloc in case alloc triggered memory.grow.
      if (bytes.byteLength > 0) {
        memoryView.writeBytes(dstPtr, bytes);
      }
      memoryView.u8()[dstPtr + bytes.byteLength] = 0;
      const dv = memoryView.dv();
      dv.setUint32(outPtrPtr >>> 0, dstPtr >>> 0, true);
      dv.setUint32(outLenPtr >>> 0, bytes.byteLength >>> 0, true);
      return 1;
    },

    clipboard_set_text(textPtr, textLen) {
      const text = memoryView.readUtf8(textPtr >>> 0, textLen >>> 0);
      return setClipboardText(text) ? 1 : 0;
    },

    clipboard_has_text() {
      if (clipboardBridge && typeof clipboardBridge.hasText === "function") {
        return clipboardBridge.hasText() ? 1 : 0;
      }
      return getClipboardText().length > 0 ? 1 : 0;
    },
  };

  return {
    dongHost,
    imports: { dong_host: dongHost },
    textProvider,
    logs,
    hostEvents,
    mountFile,
    unmountFile,
    hasFile,
    readFile,
    registerFontMemory,
    clearMemoryFonts,
    setClipboardText,
    getClipboardText,
    bindInstance(exports, engPtr = 0) {
      wasmExports = exports;
      if (engPtr) enginePtr = engPtr >>> 0;
    },
    setEnginePtr(ptr) {
      enginePtr = ptr >>> 0;
    },
    async flushPendingFetches() {
      if (pendingFetches.size > 0) {
        await Promise.allSettled(Array.from(pendingFetches));
      }
      await textProvider.flushPendingFontLoads();
    },
  };
}
