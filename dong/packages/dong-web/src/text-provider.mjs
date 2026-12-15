// SPDX-License-Identifier: MIT
/**
 * Three-Tier Web Font Provider for Dong:
 *  - Tier 1 (Wasm memory/custom `@font-face` TTF): handled inside FreeType (`mem://...`).
 *  - Tier 2 (0-KB Default): Probes browser/OS system font coverage per `(family, unicode_block)`
 *    using a 12x12 OffscreenCanvas/Canvas2D pixel signature vs `\uFFFF` tofu, measures via
 *    Canvas2D `measureText`, and rasterizes `host://<family>:<weight>:<italic>` glyphs at DPR
 *    supersampling directly for the shared WebGL2 glyph atlas.
 *  - Tier 3 (Fallback): On Canvas2D unavailability or tofu detection (missing glyph block),
 *    keeps Wasm's embedded ASCII fallback live on frame 0 while asynchronously fetching
 *    `cdnFallbackFontUrl`, caching bytes in IndexedDB (with Cache API / memory fallback),
 *    and invoking `onFontLoaded` -> `dong_font_register_memory` + relayout.
 */

const PROBE_SIZE = 12;
const DEFAULT_DB_NAME = "dong-web-font-cache";
const DEFAULT_STORE_NAME = "fonts";
const MAX_MEASURE_CACHE = 4096;

function isAlwaysBlankWhitespace(cp) {
  return cp === 0x20 || cp === 0x09 || cp === 0x0a || cp === 0x0d || cp === 0xa0 || cp === 0x3000;
}

/**
 * Parses virtual host font spec `"host://<family>:<weight>:<italic>"`.
 * @param {string} fontPath
 * @returns {{ family: string, weight: number, italic: boolean } | null}
 */
export function parseHostFontSpec(fontPath) {
  if (typeof fontPath !== "string" || !fontPath.startsWith("host://")) return null;
  const rest = fontPath.slice(7);
  const lastColon = rest.lastIndexOf(":");
  if (lastColon === -1) return { family: rest || "sans-serif", weight: 400, italic: false };
  const prevColon = rest.lastIndexOf(":", lastColon - 1);
  if (prevColon === -1) {
    return { family: rest.slice(0, lastColon) || "sans-serif", weight: Number(rest.slice(lastColon + 1)) || 400, italic: false };
  }
  const family = rest.slice(0, prevColon) || "sans-serif";
  const weight = Number(rest.slice(prevColon + 1, lastColon)) || 400;
  const italic = Number(rest.slice(lastColon + 1)) !== 0;
  return { family, weight, italic };
}

function buildCssFont(family, weight, italic, sizePx) {
  const safeFamily = (family && family.trim()) ? family.trim() : "sans-serif";
  const w = Number.isFinite(weight) && weight > 0 ? Math.round(weight) : 400;
  const style = italic ? "italic " : "";
  return `${style}${w} ${sizePx}px ${safeFamily}`;
}

function defaultCreateCanvas(env, w, h) {
  if (typeof env.OffscreenCanvas === "function") {
    return new env.OffscreenCanvas(w, h);
  }
  if (env.document && typeof env.document.createElement === "function") {
    const c = env.document.createElement("canvas");
    c.width = w;
    c.height = h;
    return c;
  }
  return null;
}

/**
 * Computes a compact pixel signature & alpha sum from a 12x12 RGBA `ImageData`.
 * @param {Uint8ClampedArray | Uint8Array} data
 * @returns {{ alphaSum: number, bytes: Uint8Array }}
 */
function extractAlphaSignature(data) {
  const count = Math.floor(data.length / 4);
  const bytes = new Uint8Array(count);
  let alphaSum = 0;
  for (let i = 0; i < count; i += 1) {
    const a = data[i * 4 + 3];
    bytes[i] = a;
    alphaSum += a;
  }
  return { alphaSum, bytes };
}

function bytesEqual(a, b) {
  if (!a || !b || a.byteLength !== b.byteLength) return false;
  for (let i = 0; i < a.byteLength; i += 1) {
    if (a[i] !== b[i]) return false;
  }
  return true;
}

/**
 * Lightweight IndexedDB -> Cache API -> memory cache for CDN fallback TTF/OTF/WOFF bytes.
 */
class FontByteCache {
  /**
   * @param {object} [options]
   * @param {any} [options.indexedDB]
   * @param {any} [options.caches]
   * @param {string} [options.dbName]
   */
  constructor(options = {}) {
    this._memory = new Map();
    this._idb = options.indexedDB !== undefined ? options.indexedDB : (typeof indexedDB !== "undefined" ? indexedDB : null);
    this._caches = options.caches !== undefined ? options.caches : (typeof caches !== "undefined" ? caches : null);
    this._dbName = options.dbName || DEFAULT_DB_NAME;
    this._dbPromise = null;
  }

  _openDb() {
    if (!this._idb || typeof this._idb.open !== "function") return Promise.resolve(null);
    if (this._dbPromise) return this._dbPromise;
    this._dbPromise = new Promise((resolve) => {
      try {
        const req = this._idb.open(this._dbName, 1);
        req.onupgradeneeded = () => {
          const db = req.result;
          if (!db.objectStoreNames?.contains?.(DEFAULT_STORE_NAME)) {
            db.createObjectStore(DEFAULT_STORE_NAME);
          }
        };
        req.onsuccess = () => resolve(req.result);
        req.onerror = () => resolve(null);
      } catch {
        resolve(null);
      }
    });
    return this._dbPromise;
  }

  /** @param {string} key @returns {Promise<Uint8Array | null>} */
  async get(key) {
    if (this._memory.has(key)) return this._memory.get(key);
    const db = await this._openDb();
    if (db) {
      const fromIdb = await new Promise((resolve) => {
        try {
          const tx = db.transaction(DEFAULT_STORE_NAME, "readonly");
          const store = tx.objectStore(DEFAULT_STORE_NAME);
          const req = store.get(key);
          req.onsuccess = () => {
            const val = req.result;
            if (val instanceof Uint8Array) resolve(val);
            else if (val instanceof ArrayBuffer) resolve(new Uint8Array(val));
            else if (ArrayBuffer.isView(val)) resolve(new Uint8Array(val.buffer, val.byteOffset, val.byteLength));
            else resolve(null);
          };
          req.onerror = () => resolve(null);
        } catch {
          resolve(null);
        }
      });
      if (fromIdb) {
        this._memory.set(key, fromIdb);
        return fromIdb;
      }
    }
    if (this._caches && typeof this._caches.open === "function") {
      try {
        const cache = await this._caches.open(this._dbName);
        const resp = await cache.match(key);
        if (resp) {
          const buf = new Uint8Array(await resp.arrayBuffer());
          this._memory.set(key, buf);
          return buf;
        }
      } catch {
        // Ignore Cache API failures in restricted contexts.
      }
    }
    return null;
  }

  /** @param {string} key @param {Uint8Array} bytes */
  async put(key, bytes) {
    this._memory.set(key, bytes);
    const db = await this._openDb();
    if (db) {
      await new Promise((resolve) => {
        try {
          const tx = db.transaction(DEFAULT_STORE_NAME, "readwrite");
          const store = tx.objectStore(DEFAULT_STORE_NAME);
          const req = store.put(bytes, key);
          req.onsuccess = () => resolve();
          req.onerror = () => resolve();
        } catch {
          resolve();
        }
      });
    }
    if (this._caches && typeof this._caches.open === "function" && typeof Response !== "undefined") {
      try {
        const cache = await this._caches.open(this._dbName);
        await cache.put(key, new Response(bytes));
      } catch {
        // Ignore Cache API put errors.
      }
    }
  }
}

export class TextProvider {
  /**
   * @param {object} [options]
   * @param {Record<string, any>} [options.env]
   * @param {(w: number, h: number) => any} [options.createCanvas]
   * @param {string | ((family: string, src?: string) => string | null) | null} [options.cdnFallbackFontUrl]
   * @param {typeof fetch | null} [options.fetch]
   * @param {any} [options.indexedDB]
   * @param {any} [options.caches]
   * @param {((info: { family: string, weight: number, italic: boolean, url: string, bytes: Uint8Array }) => void) | null} [options.onFontLoaded]
   * @param {number} [options.dpr]
   */
  constructor(options = {}) {
    this._env = options.env || globalThis;
    this._createCanvas = options.createCanvas || ((w, h) => defaultCreateCanvas(this._env, w, h));
    this._cdnFallbackFontUrl = options.cdnFallbackFontUrl ?? null;
    this._fetch = options.fetch !== undefined ? options.fetch : (typeof this._env.fetch === "function" ? this._env.fetch.bind(this._env) : null);
    this._onFontLoaded = options.onFontLoaded || null;
    this._dpr = Math.max(1, Number(options.dpr) || 1);
    this._cache = new FontByteCache({
      indexedDB: options.indexedDB !== undefined ? options.indexedDB : this._env.indexedDB,
      caches: options.caches !== undefined ? options.caches : this._env.caches,
    });

    /** @type {any} */
    this._probeCanvas = null;
    /** @type {any} */
    this._probeCtx = null;
    /** @type {any} */
    this._rasterCanvas = null;
    /** @type {any} */
    this._rasterCtx = null;

    this._tofuSignatures = new Map();
    this._blockCoverage = new Map();
    this._measureCache = new Map();
    this._pendingLoads = new Map();
    this._loadedUrls = new Set();
    this.stats = {
      probeHits: 0,
      probeMisses: 0,
      tofuDetections: 0,
      cdnFetchCount: 0,
      cacheHits: 0,
      glyphsRasterized: 0,
    };
  }

  /** @param {((info: { family: string, weight: number, italic: boolean, url: string, bytes: Uint8Array }) => void) | null} cb */
  setOnFontLoaded(cb) {
    this._onFontLoaded = cb;
  }

  /** @param {number} dpr */
  setDpr(dpr) {
    this._dpr = Math.max(1, Number(dpr) || 1);
  }

  _ensureProbeCtx() {
    if (this._probeCtx) return this._probeCtx;
    const canvas = this._createCanvas(PROBE_SIZE, PROBE_SIZE);
    if (!canvas || typeof canvas.getContext !== "function") return null;
    const ctx = canvas.getContext("2d", { willReadFrequently: true });
    if (!ctx) return null;
    this._probeCanvas = canvas;
    this._probeCtx = ctx;
    return ctx;
  }

  _ensureRasterCtx(width, height) {
    if (!this._rasterCanvas) {
      const canvas = this._createCanvas(Math.max(64, width), Math.max(64, height));
      if (!canvas || typeof canvas.getContext !== "function") return null;
      const ctx = canvas.getContext("2d", { willReadFrequently: true });
      if (!ctx) return null;
      this._rasterCanvas = canvas;
      this._rasterCtx = ctx;
    }
    if (this._rasterCanvas.width < width) this._rasterCanvas.width = width;
    if (this._rasterCanvas.height < height) this._rasterCanvas.height = height;
    return this._rasterCtx;
  }

  _renderProbeSignature(ctx, family, ch) {
    ctx.clearRect(0, 0, PROBE_SIZE, PROBE_SIZE);
    ctx.font = buildCssFont(family, 400, false, 10);
    ctx.fillStyle = "#ffffff";
    ctx.textBaseline = "alphabetic";
    ctx.textAlign = "left";
    ctx.fillText(ch, 1, 10);
    const img = ctx.getImageData(0, 0, PROBE_SIZE, PROBE_SIZE);
    return extractAlphaSignature(img.data);
  }

  _getTofuSignature(ctx, family) {
    if (this._tofuSignatures.has(family)) return this._tofuSignatures.get(family);
    const sig = this._renderProbeSignature(ctx, family, "\uFFFF");
    this._tofuSignatures.set(family, sig);
    return sig;
  }

  /**
   * Probes whether the host OS/browser system font covers `codepoint` for `family`.
   * Results are cached per `(family, unicode_block)`. On tofu miss or missing Canvas2D,
   * automatically triggers Tier-3 async CDN fallback font download + IndexedDB caching.
   *
   * @param {number} codepoint
   * @param {string} [family]
   * @returns {boolean}
   */
  canHandleCodepoint(codepoint, family = "sans-serif") {
    const cp = codepoint >>> 0;
    const fam = (family && family.trim()) ? family.trim() : "sans-serif";
    const ctx = this._ensureProbeCtx();
    if (!ctx || typeof ctx.getImageData !== "function") {
      this._triggerCdnFallback(fam, "");
      return false;
    }
    if (isAlwaysBlankWhitespace(cp)) return true;

    const blockKey = `${fam}|${cp >>> 8}`;
    if (this._blockCoverage.has(blockKey)) {
      this.stats.probeHits += 1;
      return this._blockCoverage.get(blockKey);
    }

    this.stats.probeMisses += 1;
    let ch;
    try {
      ch = String.fromCodePoint(cp);
    } catch {
      return false;
    }
    const tofuSig = this._getTofuSignature(ctx, fam);
    const glyphSig = this._renderProbeSignature(ctx, fam, ch);

    const isTofu =
      glyphSig.alphaSum === 0 ||
      (tofuSig.alphaSum > 0 && bytesEqual(glyphSig.bytes, tofuSig.bytes));

    const covered = !isTofu;
    this._blockCoverage.set(blockKey, covered);
    if (!covered) {
      this.stats.tofuDetections += 1;
      this._triggerCdnFallback(fam, "");
    }
    return covered;
  }

  /**
   * Measures text using Canvas2D (`[width, ascent, descent, lineHeight]`).
   * Returns `null` when Canvas2D is unavailable so Wasm falls back to FreeType.
   *
   * @param {string} text
   * @param {string} family
   * @param {number} weight
   * @param {boolean} italic
   * @param {number} fontSizePx
   * @returns {{ width: number, ascent: number, descent: number, lineHeight: number } | null}
   */
  measureText(text, family, weight, italic, fontSizePx) {
    const ctx = this._ensureProbeCtx();
    if (!ctx || typeof ctx.measureText !== "function") return null;
    const size = Math.max(1, Number(fontSizePx) || 16);
    const fontStr = buildCssFont(family, weight, italic, size);
    const cacheKey = text.length <= 8 ? `${fontStr}\0${text}` : null;
    if (cacheKey && this._measureCache.has(cacheKey)) {
      return this._measureCache.get(cacheKey);
    }

    ctx.font = fontStr;
    const m = ctx.measureText(text);
    const width = Number.isFinite(m.width) ? m.width : 0;
    const ascent = Number.isFinite(m.fontBoundingBoxAscent) && m.fontBoundingBoxAscent > 0
      ? m.fontBoundingBoxAscent
      : (Number.isFinite(m.actualBoundingBoxAscent) && m.actualBoundingBoxAscent > 0
        ? m.actualBoundingBoxAscent
        : size * 0.8);
    const descent = Number.isFinite(m.fontBoundingBoxDescent) && m.fontBoundingBoxDescent > 0
      ? m.fontBoundingBoxDescent
      : (Number.isFinite(m.actualBoundingBoxDescent) && m.actualBoundingBoxDescent > 0
        ? m.actualBoundingBoxDescent
        : size * 0.2);
    const lineHeight = Math.max(size * 1.2, ascent + descent);
    const result = { width, ascent, descent, lineHeight };

    if (cacheKey) {
      if (this._measureCache.size >= MAX_MEASURE_CACHE) this._measureCache.clear();
      this._measureCache.set(cacheKey, result);
    }
    return result;
  }

  /**
   * Rasterizes a single `host://<family>:<weight>:<italic>` codepoint into an RGBA8 bitmap
   * supersampled by `dpr` for upload into the shared WebGL2 dynamic glyph atlas.
   *
   * @param {string} fontPath
   * @param {number} codepoint
   * @param {number} fontSizePx
   * @param {number} [dpr]
   * @returns {{ width: number, height: number, bearingX: number, bearingY: number, advanceX: number, dpr: number, isRgba: boolean, pixels: Uint8Array } | null}
   */
  rasterizeHostGlyph(fontPath, codepoint, fontSizePx, dpr = this._dpr) {
    const spec = parseHostFontSpec(fontPath);
    if (!spec) return null;
    const cp = codepoint >>> 0;
    if (isAlwaysBlankWhitespace(cp)) return null;
    let ch;
    try {
      ch = String.fromCodePoint(cp);
    } catch {
      return null;
    }

    const scale = Math.max(1, Number(dpr) || 1);
    const size = Math.max(1, Number(fontSizePx) || 16);
    const scaledSize = Math.max(1, Math.round(size * scale));
    const pad = Math.max(2, Math.ceil(2 * scale));

    const ctx = this._ensureRasterCtx(Math.ceil(scaledSize * 2.5) + pad * 2, Math.ceil(scaledSize * 2.2) + pad * 2);
    if (!ctx || typeof ctx.measureText !== "function" || typeof ctx.getImageData !== "function") {
      return null;
    }

    ctx.font = buildCssFont(spec.family, spec.weight, spec.italic, scaledSize);
    const m = ctx.measureText(ch);
    const advanceScaled = Number.isFinite(m.width) ? m.width : scaledSize;
    const left = Math.ceil(Number.isFinite(m.actualBoundingBoxLeft) ? Math.max(0, m.actualBoundingBoxLeft) : 0);
    const right = Math.ceil(Number.isFinite(m.actualBoundingBoxRight) && m.actualBoundingBoxRight > 0 ? m.actualBoundingBoxRight : advanceScaled);
    const asc = Math.ceil(Number.isFinite(m.actualBoundingBoxAscent) && m.actualBoundingBoxAscent > 0 ? m.actualBoundingBoxAscent : scaledSize * 0.85);
    const desc = Math.ceil(Number.isFinite(m.actualBoundingBoxDescent) && m.actualBoundingBoxDescent > 0 ? m.actualBoundingBoxDescent : scaledSize * 0.25);

    const w = Math.max(1, left + right + pad * 2);
    const h = Math.max(1, asc + desc + pad * 2);
    this._ensureRasterCtx(w, h);

    ctx.clearRect(0, 0, w, h);
    ctx.font = buildCssFont(spec.family, spec.weight, spec.italic, scaledSize);
    ctx.fillStyle = "#ffffff";
    ctx.textBaseline = "alphabetic";
    ctx.textAlign = "left";
    const drawX = left + pad;
    const drawY = asc + pad;
    ctx.fillText(ch, drawX, drawY);

    const img = ctx.getImageData(0, 0, w, h);
    const pixels = new Uint8Array(img.data.buffer, img.data.byteOffset, img.data.byteLength).slice();

    // Detect whether glyph carries non-white color channels (e.g. color emoji).
    let isColorEmoji = false;
    for (let i = 0; i < pixels.length; i += 4) {
      if (pixels[i + 3] > 16) {
        if (Math.abs(pixels[i] - pixels[i + 1]) > 12 || Math.abs(pixels[i] - pixels[i + 2]) > 12) {
          isColorEmoji = true;
          break;
        }
      }
    }

    this.stats.glyphsRasterized += 1;
    return {
      width: w,
      height: h,
      bearingX: -drawX,
      bearingY: drawY,
      advanceX: advanceScaled / scale,
      dpr: scale,
      isRgba: isColorEmoji,
      pixels,
    };
  }

  _resolveFontUrl(family, src) {
    if (src && /^(?:https?:\/\/|\/|\.\/|data:)/i.test(src)) return src;
    if (typeof this._cdnFallbackFontUrl === "function") {
      return this._cdnFallbackFontUrl(family, src);
    }
    if (typeof this._cdnFallbackFontUrl === "string" && this._cdnFallbackFontUrl.length > 0) {
      return this._cdnFallbackFontUrl;
    }
    return null;
  }

  _triggerCdnFallback(family, src) {
    const url = this._resolveFontUrl(family, src);
    if (!url) return null;
    return this.requestFontLoad(family, url);
  }

  /**
   * Asynchronously fetches a font from IndexedDB/Cache API or network CDN,
   * caches the bytes, and notifies `onFontLoaded` to call `dong_font_register_memory`.
   *
   * @param {string} family
   * @param {string} src
   * @param {number} [weight]
   * @param {boolean} [italic]
   * @returns {Promise<Uint8Array | null>}
   */
  requestFontLoad(family, src, weight = 400, italic = false) {
    const url = this._resolveFontUrl(family, src);
    if (!url) return Promise.resolve(null);
    const key = `${family}|${weight}|${italic ? 1 : 0}|${url}`;
    if (this._loadedUrls.has(key)) return Promise.resolve(null);
    if (this._pendingLoads.has(key)) return this._pendingLoads.get(key);

    const task = (async () => {
      try {
        let bytes = await this._cache.get(url);
        if (bytes && bytes.byteLength > 0) {
          this.stats.cacheHits += 1;
        } else {
          if (!this._fetch) return null;
          this.stats.cdnFetchCount += 1;
          const resp = await this._fetch(url);
          if (!resp || !resp.ok) return null;
          const ab = await resp.arrayBuffer();
          bytes = new Uint8Array(ab);
          if (bytes.byteLength === 0) return null;
          await this._cache.put(url, bytes);
        }
        this._loadedUrls.add(key);
        if (typeof this._onFontLoaded === "function") {
          this._onFontLoaded({ family, weight, italic, url, bytes });
        }
        return bytes;
      } catch {
        return null;
      } finally {
        this._pendingLoads.delete(key);
      }
    })();

    this._pendingLoads.set(key, task);
    return task;
  }

  /** Waits for all in-flight CDN font fetches to settle (useful in tests). */
  async flushPendingFontLoads() {
    if (this._pendingLoads.size === 0) return;
    await Promise.allSettled(Array.from(this._pendingLoads.values()));
  }
}
