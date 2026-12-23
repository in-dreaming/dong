// SPDX-License-Identifier: MIT
/**
 * Canvas2D DrawList v2 fallback renderer used when WebGL2 is unavailable.
 *
 * Implements per-corner rounded rects, dashed/dotted borders, outer & inset shadows,
 * linear/radial/conic gradients (including repeating), image UV cropping & rounded clip,
 * glyph bitmap rendering, affine 2D transform stack (`LAYER_PUSH`), and offscreen canvas
 * group opacity compositing.
 */

import {
  DONG_DRAW_CMD,
  DONG_DRAW_FLAG,
  EXPECTED_DRAWLIST_LAYOUT,
  readDrawListCommands,
} from "./dong-host.mjs";
import {
  IDENTITY_TRANSFORM,
  computeNineSliceQuads,
  multiplyTransform2d,
} from "./webgl2-renderer.mjs";

const MAX_GRADIENT_STOPS = 16;

function colorToCss(c, alphaMul = 1) {
  const r = Math.max(0, Math.min(255, Math.round(c.r * 255)));
  const g = Math.max(0, Math.min(255, Math.round(c.g * 255)));
  const b = Math.max(0, Math.min(255, Math.round(c.b * 255)));
  const a = Math.max(0, Math.min(1, c.a * alphaMul));
  return `rgba(${r},${g},${b},${a})`;
}

function traceRoundedRect(ctx, x, y, w, h, radii) {
  const r0 = Math.max(0, radii?.[0] || 0);
  const r1 = Math.max(0, radii?.[1] || 0);
  const r2 = Math.max(0, radii?.[2] || 0);
  const r3 = Math.max(0, radii?.[3] || 0);
  const maxR = Math.min(w * 0.5, h * 0.5);
  const tl = Math.min(r0, maxR);
  const tr = Math.min(r1, maxR);
  const br = Math.min(r2, maxR);
  const bl = Math.min(r3, maxR);

  ctx.beginPath();
  if (tl <= 0.25 && tr <= 0.25 && br <= 0.25 && bl <= 0.25) {
    ctx.rect(x, y, w, h);
    return;
  }
  ctx.moveTo(x + tl, y);
  ctx.lineTo(x + w - tr, y);
  if (tr > 0) ctx.arcTo(x + w, y, x + w, y + tr, tr);
  ctx.lineTo(x + w, y + h - br);
  if (br > 0) ctx.arcTo(x + w, y + h, x + w - br, y + h, br);
  ctx.lineTo(x + bl, y + h);
  if (bl > 0) ctx.arcTo(x, y + h, x, y + h - bl, bl);
  ctx.lineTo(x, y + tl);
  if (tl > 0) ctx.arcTo(x, y, x + tl, y, tl);
  ctx.closePath();
}

function expandGradientStops(rawStops, repeating) {
  if (rawStops.length === 0) return [];
  if (!repeating || rawStops.length < 2) {
    return rawStops.map((s) => ({
      pos: Math.max(0, Math.min(1, s.pos)),
      color: s.color,
    }));
  }
  const start = rawStops[0].pos;
  const end = rawStops[rawStops.length - 1].pos;
  const span = Math.max(1e-4, end - start);
  const firstTile = Math.floor((0 - start) / span);
  const lastTile = Math.ceil((1 - start) / span);
  const maxTiles = 64;
  const clampedLast = Math.min(lastTile, firstTile + maxTiles);
  const out = [];
  for (let tile = firstTile; tile <= clampedLast; tile += 1) {
    const base = start + tile * span;
    for (let i = 0; i < rawStops.length; i += 1) {
      const p = base + (rawStops[i].pos - start);
      if (p >= -0.001 && p <= 1.001) {
        out.push({ pos: Math.max(0, Math.min(1, p)), color: rawStops[i].color });
      }
    }
  }
  if (out.length === 0) {
    return [{ pos: 0, color: rawStops[0].color }, { pos: 1, color: rawStops[rawStops.length - 1].color }];
  }
  return out;
}

function createScratchCanvas(env, width, height) {
  if (typeof env?.OffscreenCanvas === "function") {
    return new env.OffscreenCanvas(width, height);
  }
  if (env?.document && typeof env.document.createElement === "function") {
    const c = env.document.createElement("canvas");
    c.width = width;
    c.height = height;
    return c;
  }
  return null;
}

export class Canvas2DDrawListRenderer {
  /**
   * @param {CanvasRenderingContext2D | OffscreenCanvasRenderingContext2D} ctx
   * @param {object} [options]
   */
  constructor(ctx, options = {}) {
    if (!ctx) throw new Error("Canvas2DDrawListRenderer requires a 2D rendering context");
    this.ctx = ctx;
    this.env = options.env || globalThis;
    this.overlayMode = options.overlayMode === true;
    this.clearColor = options.clearColor !== undefined ? options.clearColor : (this.overlayMode ? null : [0, 0, 0, 0]);
    this.dpr = Math.max(1, Number(options.dpr) || 1);
    this.textProvider = options.textProvider || null;
    this._readVfsFile = options.readVfsFile || null;
    this._fetch = options.fetch !== undefined ? options.fetch : (typeof fetch === "function" ? fetch : null);
    this._createImageBitmap = options.createImageBitmap !== undefined
      ? options.createImageBitmap
      : (typeof this.env?.createImageBitmap === "function" ? this.env.createImageBitmap : null);
    this.onHostView = options.onHostView || null;
    this.onAssetLoaded = options.onAssetLoaded || null;
    this.layout = options.layout || EXPECTED_DRAWLIST_LAYOUT;

    this._fontPathCache = new Map();
    this._glyphCache = new Map();
    this._imageCache = new Map();
    this._videoCache = new Map();
    this._layerPool = [];
    this._rasterScratchCap = 65536;
    this._rasterScratchPtr = 0;
    this._rasterInfoPtr = 0;
    this._texInfoPtr = 0;
    this._docGen = 0;
    this._disposed = false;

    this.lastFrameStats = {
      backend: "canvas2d",
      commandCount: 0,
      drawCalls: 0,
      instancedQuads: 0,
      gradientDraws: 0,
      textGlyphs: 0,
      clipDepthMax: 0,
      stencilClips: 0,
      layerCount: 0,
      hostViews: 0,
      atlasUploads: 0,
      nineSlices: 0,
      videoFrames: 0,
      backdropFilters: 0,
      dashedBorders: 0,
      overlayStateRestored: false,
    };
  }

  _applyTransform(ctx, m) {
    if (typeof ctx.setTransform === "function") {
      ctx.setTransform(
        m[0] * this.dpr,
        m[1] * this.dpr,
        m[2] * this.dpr,
        m[3] * this.dpr,
        m[4] * this.dpr,
        m[5] * this.dpr,
      );
    }
  }

  _acquireLayerCanvas(w, h) {
    for (const entry of this._layerPool) {
      if (!entry.inUse && entry.canvas.width === w && entry.canvas.height === h) {
        entry.inUse = true;
        entry.ctx.setTransform?.(1, 0, 0, 1, 0, 0);
        entry.ctx.clearRect(0, 0, w, h);
        return entry;
      }
    }
    const canvas = createScratchCanvas(this.env, w, h);
    const ctx = canvas?.getContext?.("2d") || null;
    if (!canvas || !ctx) return null;
    const entry = { canvas, ctx, inUse: true };
    this._layerPool.push(entry);
    return entry;
  }

  _ensureScratchBuffers(exports) {
    if (!this._rasterInfoPtr && typeof exports.dong_web_alloc === "function") {
      this._rasterInfoPtr = exports.dong_web_alloc(this.layout.glyphBitmapInfoSize) >>> 0;
      this._texInfoPtr = exports.dong_web_alloc(this.layout.texInfoSize) >>> 0;
      this._rasterScratchPtr = exports.dong_web_alloc(this._rasterScratchCap) >>> 0;
    }
  }

  _resolveFontPath(exports, memoryView, enginePtr, fontId) {
    if (!fontId) return "";
    if (this._fontPathCache.has(fontId)) return this._fontPathCache.get(fontId);
    const fn = exports.dong_web_get_font_path;
    if (typeof fn !== "function") return "";
    const ptr = fn(enginePtr >>> 0, fontId >>> 0) >>> 0;
    const pathStr = ptr ? memoryView.readCString(ptr, 512) : "";
    if (pathStr) this._fontPathCache.set(fontId, pathStr);
    return pathStr;
  }

  _makeBitmapCanvas(width, height, rgbaPixels) {
    const c = createScratchCanvas(this.env, width, height);
    const cx = c?.getContext?.("2d");
    if (!c || !cx || typeof cx.createImageData !== "function") return null;
    const imgData = cx.createImageData(width, height);
    imgData.data.set(rgbaPixels);
    cx.putImageData(imgData, 0, 0);
    return c;
  }

  _resolveImage(exports, memoryView, enginePtr, imageId) {
    if (!imageId) return null;
    const existing = this._imageCache.get(imageId);
    if (existing) return existing.source;

    let sourcePath = "";
    let rgbaPtr = 0;
    let rgbaLen = 0;
    let iw = 0;
    let ih = 0;
    if (typeof exports.dong_web_get_texture_info === "function") {
      this._ensureScratchBuffers(exports);
      if (this._texInfoPtr) {
        const ok = exports.dong_web_get_texture_info(enginePtr >>> 0, imageId >>> 0, this._texInfoPtr) | 0;
        if (ok) {
          const dv = memoryView.dv();
          iw = dv.getUint32(this._texInfoPtr + 4, true);
          ih = dv.getUint32(this._texInfoPtr + 8, true);
          const pathPtr = dv.getUint32(this._texInfoPtr + 12, true);
          rgbaPtr = dv.getUint32(this._texInfoPtr + 16, true);
          rgbaLen = dv.getUint32(this._texInfoPtr + 20, true);
          if (pathPtr) sourcePath = memoryView.readCString(pathPtr, 1024);
        }
      }
    }

    if (rgbaPtr && rgbaLen >= iw * ih * 4 && iw > 0 && ih > 0) {
      const pixels = memoryView.u8().subarray(rgbaPtr, rgbaPtr + iw * ih * 4);
      const canvas = this._makeBitmapCanvas(iw, ih, pixels);
      const rec = { sourcePath, source: canvas, width: iw, height: ih, loading: false };
      this._imageCache.set(imageId, rec);
      return canvas;
    }

    const rec = { sourcePath, source: null, width: iw, height: ih, loading: true };
    this._imageCache.set(imageId, rec);
    if (!sourcePath || !this._createImageBitmap) {
      rec.loading = false;
      return null;
    }
    this._loadImageAsync(exports, enginePtr, imageId, rec, this._docGen);
    return null;
  }

  async _loadImageAsync(exports, enginePtr, imageId, record, docGen) {
    try {
      let blob = null;
      const vfsBytes = this._readVfsFile ? this._readVfsFile(record.sourcePath) : null;
      if (vfsBytes && typeof Blob !== "undefined") {
        blob = new Blob([vfsBytes]);
      } else if (this._fetch) {
        const resp = await this._fetch(record.sourcePath);
        if (resp && resp.ok) blob = await resp.blob();
      }
      if (!blob) {
        record.loading = false;
        return;
      }
      const bitmap = await this._createImageBitmap(blob);
      if (this._disposed || docGen !== this._docGen) {
        bitmap.close?.();
        return;
      }
      record.source = bitmap;
      record.width = bitmap.width;
      record.height = bitmap.height;
      record.loading = false;
      exports.dong_web_set_image_dimensions?.(enginePtr >>> 0, imageId >>> 0, bitmap.width >>> 0, bitmap.height >>> 0);
      this.onAssetLoaded?.();
    } catch {
      record.loading = false;
    }
  }

  _drawGradient(ctx, memoryView, cmd, kind) {
    const { rect, radii, gradientAngle, stopCount, stopDataPtr } = cmd;
    if (rect.width <= 0 || rect.height <= 0) return;
    if (!stopDataPtr || stopCount === 0) {
      traceRoundedRect(ctx, rect.x, rect.y, rect.width, rect.height, radii);
      ctx.fillStyle = colorToCss(cmd.color);
      ctx.fill();
      this.lastFrameStats.drawCalls += 1;
      return;
    }
    const dv = memoryView.dv();
    const count = Math.min(stopCount, MAX_GRADIENT_STOPS);
    const stopSize = this.layout.stopSize;
    const rawStops = [];
    for (let i = 0; i < count; i += 1) {
      const sp = stopDataPtr + i * stopSize;
      rawStops.push({
        pos: dv.getFloat32(sp, true),
        color: {
          r: dv.getFloat32(sp + 4, true),
          g: dv.getFloat32(sp + 8, true),
          b: dv.getFloat32(sp + 12, true),
          a: dv.getFloat32(sp + 16, true),
        },
      });
    }
    const repeating = (cmd.flags & DONG_DRAW_FLAG.REPEATING) !== 0;
    const stops = expandGradientStops(rawStops, repeating);
    const cx = rect.x + rect.width * 0.5;
    const cy = rect.y + rect.height * 0.5;

    ctx.save();
    traceRoundedRect(ctx, rect.x, rect.y, rect.width, rect.height, radii);
    ctx.clip();

    if (kind === 0 && typeof ctx.createLinearGradient === "function") {
      const rad = (gradientAngle * Math.PI) / 180;
      const dx = Math.sin(rad);
      const dy = -Math.cos(rad);
      const halfProj = 0.5 * (Math.abs(dx) * rect.width + Math.abs(dy) * rect.height);
      const g = ctx.createLinearGradient(
        cx - dx * halfProj,
        cy - dy * halfProj,
        cx + dx * halfProj,
        cy + dy * halfProj,
      );
      for (const s of stops) g.addColorStop(s.pos, colorToCss(s.color));
      ctx.fillStyle = g;
      ctx.fillRect(rect.x, rect.y, rect.width, rect.height);
    } else if (kind === 1 && typeof ctx.createRadialGradient === "function") {
      const gcx = rect.x + (cmd.gradCx ?? 0.5) * rect.width;
      const gcy = rect.y + (cmd.gradCy ?? 0.5) * rect.height;
      const rx = Math.max(1e-3, (cmd.gradRx ?? 0.5) * rect.width);
      const ry = Math.max(1e-3, (cmd.gradRy ?? 0.5) * rect.height);
      ctx.translate(gcx, gcy);
      ctx.scale(1, ry / rx);
      const g = ctx.createRadialGradient(0, 0, 0, 0, 0, rx);
      for (const s of stops) g.addColorStop(s.pos, colorToCss(s.color));
      ctx.fillStyle = g;
      ctx.fillRect(
        rect.x - gcx,
        (rect.y - gcy) * (rx / ry),
        rect.width,
        rect.height * (rx / ry),
      );
    } else if (kind === 2 && typeof ctx.createConicGradient === "function") {
      const gcx = rect.x + (cmd.gradCx ?? 0.5) * rect.width;
      const gcy = rect.y + (cmd.gradCy ?? 0.5) * rect.height;
      const startRad = ((gradientAngle - 90) * Math.PI) / 180;
      const g = ctx.createConicGradient(startRad, gcx, gcy);
      for (const s of stops) g.addColorStop(s.pos, colorToCss(s.color));
      ctx.fillStyle = g;
      ctx.fillRect(rect.x, rect.y, rect.width, rect.height);
    } else {
      ctx.fillStyle = colorToCss(stops[0]?.color || cmd.color);
      ctx.fillRect(rect.x, rect.y, rect.width, rect.height);
    }

    ctx.restore();
    this.lastFrameStats.drawCalls += 1;
    this.lastFrameStats.gradientDraws += 1;
  }

  _drawText(ctx, exports, memoryView, enginePtr, cmd) {
    if (!cmd.glyphDataPtr || cmd.glyphCount === 0) return;
    const hasMetrics = cmd.textFontSize > 0;
    const fontPx = Math.max(1, hasMetrics ? cmd.textFontSize : Math.max(8, cmd.rect.height * 0.85));
    const baseX = hasMetrics ? cmd.textBaselineX : cmd.rect.x;
    const baseY = hasMetrics ? cmd.textBaselineY : (cmd.rect.y + cmd.rect.height * 0.8);
    const glyphSize = this.layout.glyphSize;
    const fillCss = colorToCss(cmd.color);
    const cr8 = Math.max(0, Math.min(255, Math.round(cmd.color.r * 255)));
    const cg8 = Math.max(0, Math.min(255, Math.round(cmd.color.g * 255)));
    const cb8 = Math.max(0, Math.min(255, Math.round(cmd.color.b * 255)));

    for (let i = 0; i < cmd.glyphCount; i += 1) {
      const dv = memoryView.dv();
      const gp = cmd.glyphDataPtr + i * glyphSize;
      const glyphId = dv.getUint32(gp + 0, true);
      const penXUnits = dv.getFloat32(gp + 4, true);
      const penYUnits = dv.getFloat32(gp + 8, true);
      const fontId = dv.getUint32(gp + 12, true);
      const unitsPerEm = dv.getUint32(gp + 16, true);
      const glyphFlags = dv.getUint32(gp + 20, true);
      const scale = unitsPerEm > 0 ? fontPx / unitsPerEm : 1;
      const gx = baseX + penXUnits * scale;
      const gy = baseY + penYUnits * scale;

      const fontPath = this._resolveFontPath(exports, memoryView, enginePtr, fontId);
      // DONG_GLYPH_V2_HOST_CODEPOINT = 1u << 1 (2)
      const isHostCodepoint = (glyphFlags & 2) !== 0 || fontPath.startsWith("host://");
      if (isHostCodepoint && typeof ctx.fillText === "function" && glyphId > 0 && glyphId <= 0x10ffff) {
        const match = /^host:\/\/(.*):(\d+):(\d+)$/.exec(fontPath);
        const fam = (match ? match[1] : (fontPath.startsWith("host://") ? fontPath.slice(7) : "")).trim() || "sans-serif";
        const weight = match ? Number(match[2]) || 400 : 400;
        const italic = match && Number(match[3]) !== 0 ? "italic " : "";
        ctx.fillStyle = fillCss;
        ctx.font = `${italic}${weight} ${fontPx}px ${fam}`;
        ctx.textBaseline = "alphabetic";
        ctx.fillText(String.fromCodePoint(glyphId), gx, gy);
        this.lastFrameStats.textGlyphs += 1;
        continue;
      }

      const tintKey = (glyphFlags & 1) !== 0 ? "c" : `${cr8},${cg8},${cb8}`;
      const cacheKey = `${fontId}|${fontPath}|${glyphId}|${Math.round(fontPx * 2)}|${this.dpr}|${tintKey}`;
      let entry = this._glyphCache.get(cacheKey);
      if (entry === undefined) {
        entry = null;
        if (fontPath.startsWith("host://") && this.textProvider) {
          const bmp = this.textProvider.rasterizeHostGlyph(fontPath, glyphId, fontPx, this.dpr);
          if (bmp && bmp.width > 0 && bmp.height > 0) {
            let pixels = bmp.pixels;
            if (!bmp.isRgba) {
              pixels = new Uint8Array(bmp.width * bmp.height * 4);
              for (let p = 0; p < bmp.width * bmp.height; p += 1) {
                pixels[p * 4 + 0] = cr8;
                pixels[p * 4 + 1] = cg8;
                pixels[p * 4 + 2] = cb8;
                pixels[p * 4 + 3] = bmp.pixels[p * 4 + 3];
              }
            }
            entry = {
              canvas: this._makeBitmapCanvas(bmp.width, bmp.height, pixels),
              width: bmp.width / bmp.dpr,
              height: bmp.height / bmp.dpr,
              bearingX: bmp.bearingX / bmp.dpr,
              bearingY: bmp.bearingY / bmp.dpr,
              isRgba: bmp.isRgba,
            };
          }
        } else if (typeof exports.dong_web_rasterize_glyph === "function") {
          this._ensureScratchBuffers(exports);
          if (this._rasterInfoPtr && this._rasterScratchPtr) {
            const rasterPx = Math.max(1, fontPx * this.dpr);
            let rc = exports.dong_web_rasterize_glyph(
              enginePtr >>> 0, fontId >>> 0, glyphId >>> 0, rasterPx,
              this._rasterScratchPtr, this._rasterScratchCap, this._rasterInfoPtr,
            ) | 0;
            let idv = memoryView.dv();
            const required = idv.getUint32(this._rasterInfoPtr + 24, true);
            if (!rc && required > this._rasterScratchCap && typeof exports.dong_web_alloc === "function") {
              const nextCap = Math.max(required, this._rasterScratchCap * 2);
              const nextPtr = exports.dong_web_alloc(nextCap) >>> 0;
              if (nextPtr) {
                exports.dong_web_free?.(this._rasterScratchPtr);
                this._rasterScratchPtr = nextPtr;
                this._rasterScratchCap = nextCap;
                rc = exports.dong_web_rasterize_glyph(
                  enginePtr >>> 0, fontId >>> 0, glyphId >>> 0, rasterPx,
                  this._rasterScratchPtr, this._rasterScratchCap, this._rasterInfoPtr,
                ) | 0;
                idv = memoryView.dv();
              }
            }
            if (rc) {
              const bw = idv.getUint32(this._rasterInfoPtr + 0, true);
              const bh = idv.getUint32(this._rasterInfoPtr + 4, true);
              const bx = idv.getInt32(this._rasterInfoPtr + 8, true);
              const by = idv.getInt32(this._rasterInfoPtr + 12, true);
              const isRgba = idv.getUint32(this._rasterInfoPtr + 20, true) !== 0;
              const actualPx = idv.getUint32(this._rasterInfoPtr + 28, true);
              const gs = actualPx > 0 ? actualPx / fontPx : this.dpr;
              if (bw > 0 && bh > 0 && bw * bh * (isRgba ? 4 : 1) <= this._rasterScratchCap) {
                const u8 = memoryView.u8();
                let rgba;
                if (isRgba) {
                  rgba = u8.slice(this._rasterScratchPtr, this._rasterScratchPtr + bw * bh * 4);
                } else {
                  rgba = new Uint8Array(bw * bh * 4);
                  for (let p = 0; p < bw * bh; p += 1) {
                    rgba[p * 4 + 0] = cr8;
                    rgba[p * 4 + 1] = cg8;
                    rgba[p * 4 + 2] = cb8;
                    rgba[p * 4 + 3] = u8[this._rasterScratchPtr + p];
                  }
                }
                entry = {
                  canvas: this._makeBitmapCanvas(bw, bh, rgba),
                  width: bw / gs,
                  height: bh / gs,
                  bearingX: bx / gs,
                  bearingY: by / gs,
                  isRgba,
                };
              }
            }
          }
        }
        this._glyphCache.set(cacheKey, entry);
      }

      if (entry && entry.canvas && typeof ctx.drawImage === "function") {
        const prevAlpha = ctx.globalAlpha;
        if (cmd.color.a < 0.999) ctx.globalAlpha = prevAlpha * Math.max(0, cmd.color.a);
        ctx.drawImage(entry.canvas, gx + entry.bearingX, gy - entry.bearingY, entry.width, entry.height);
        if (cmd.color.a < 0.999) ctx.globalAlpha = prevAlpha;
        this.lastFrameStats.textGlyphs += 1;
      }
    }
    this.lastFrameStats.drawCalls += 1;
  }

  invalidateFontCaches() {
    this._fontPathCache.clear();
    this._glyphCache.clear();
  }

  resetDocumentCaches() {
    this._docGen += 1;
    for (const entry of this._imageCache.values()) {
      entry.source?.close?.();
    }
    this._imageCache.clear();
    this._fontPathCache.clear();
    this._glyphCache.clear();
  }

  registerImageTexture(imageId, source, width = 1, height = 1) {
    this._imageCache.set(imageId >>> 0, { sourcePath: "", source, width, height, loading: false });
  }

  registerVideoSource(videoId, source) {
    this._videoCache.set(videoId >>> 0, source);
  }

  unregisterVideoSource(videoId) {
    this._videoCache.delete(videoId >>> 0);
  }

  render(exports, memoryView, enginePtr, width, height, dpr = this.dpr) {
    this.dpr = Math.max(1, Number(dpr) || 1);
    const vw = Math.max(1, Number(width) || 1);
    const vh = Math.max(1, Number(height) || 1);
    const pw = Math.max(1, Math.round(vw * this.dpr));
    const ph = Math.max(1, Math.round(vh * this.dpr));

    const stats = this.lastFrameStats;
    stats.backend = "canvas2d";
    stats.commandCount = 0;
    stats.drawCalls = 0;
    stats.instancedQuads = 0;
    stats.gradientDraws = 0;
    stats.textGlyphs = 0;
    stats.clipDepthMax = 0;
    stats.stencilClips = 0;
    stats.layerCount = 0;
    stats.hostViews = 0;
    stats.atlasUploads = 0;
    stats.nineSlices = 0;
    stats.videoFrames = 0;
    stats.backdropFilters = 0;
    stats.dashedBorders = 0;
    stats.overlayStateRestored = false;

    const cmds = readDrawListCommands(exports, memoryView, enginePtr, this.layout);
    stats.commandCount = cmds.length;

    let activeCtx = this.ctx;
    let currentTransform = IDENTITY_TRANSFORM;
    let clipDepth = 0;
    const layerStack = [];

    if (this.overlayMode) {
      activeCtx.save?.();
    } else {
      this._applyTransform(activeCtx, IDENTITY_TRANSFORM);
      activeCtx.clearRect?.(0, 0, vw, vh);
      if (this.clearColor && this.clearColor[3] > 0) {
        activeCtx.fillStyle = colorToCss({
          r: this.clearColor[0],
          g: this.clearColor[1],
          b: this.clearColor[2],
          a: this.clearColor[3],
        });
        activeCtx.fillRect?.(0, 0, vw, vh);
      }
    }
    this._applyTransform(activeCtx, currentTransform);

    const unwindClips = (targetCtx, count) => {
      for (let k = 0; k < count; k += 1) {
        targetCtx.restore?.();
      }
    };

    try {
      for (let i = 0; i < cmds.length; i += 1) {
        const cmd = cmds[i];
        switch (cmd.type) {
          case DONG_DRAW_CMD.RECT:
            activeCtx.fillStyle = colorToCss(cmd.color);
            activeCtx.fillRect?.(cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height);
            stats.drawCalls += 1;
            break;

          case DONG_DRAW_CMD.ROUNDED_RECT:
            traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
            if (cmd.strokeWidth > 0) {
              activeCtx.strokeStyle = colorToCss(cmd.color);
              activeCtx.lineWidth = cmd.strokeWidth;
              if (activeCtx.setLineDash) {
                if (cmd.flags & DONG_DRAW_FLAG.BORDER_DASHED) {
                  activeCtx.setLineDash([Math.max(4, cmd.strokeWidth * 3), Math.max(2, cmd.strokeWidth * 2)]);
                  stats.dashedBorders += 1;
                } else if (cmd.flags & DONG_DRAW_FLAG.BORDER_DOTTED) {
                  activeCtx.setLineDash([Math.max(1, cmd.strokeWidth), Math.max(2, cmd.strokeWidth * 1.5)]);
                  stats.dashedBorders += 1;
                } else {
                  activeCtx.setLineDash([]);
                }
              }
              activeCtx.stroke?.();
              activeCtx.setLineDash?.([]);
            } else {
              activeCtx.fillStyle = colorToCss(cmd.color);
              activeCtx.fill?.();
            }
            stats.drawCalls += 1;
            break;

          case DONG_DRAW_CMD.SHADOW: {
            const isInset = (cmd.flags & DONG_DRAW_FLAG.INSET_SHADOW) !== 0;
            activeCtx.save?.();
            if (isInset) {
              traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
              activeCtx.clip?.();
              activeCtx.strokeStyle = colorToCss(cmd.color);
              activeCtx.lineWidth = Math.max(1, cmd.blur + Math.max(0, cmd.spread));
              activeCtx.stroke?.();
            } else {
              activeCtx.shadowColor = colorToCss(cmd.color);
              activeCtx.shadowBlur = Math.max(0, cmd.blur);
              const pad = Math.max(0, cmd.spread);
              traceRoundedRect(
                activeCtx,
                cmd.rect.x - pad,
                cmd.rect.y - pad,
                cmd.rect.width + pad * 2,
                cmd.rect.height + pad * 2,
                cmd.radii,
              );
              activeCtx.fillStyle = colorToCss(cmd.color);
              activeCtx.fill?.();
            }
            activeCtx.restore?.();
            stats.drawCalls += 1;
            break;
          }

          case DONG_DRAW_CMD.NINE_SLICE: {
            const img = this._resolveImage(exports, memoryView, enginePtr, cmd.imageId);
            if (!img || typeof activeCtx.drawImage !== "function") break;
            const srcW = img.width || cmd.rect.width;
            const srcH = img.height || cmd.rect.height;
            const imgOp = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            const alpha = (cmd.color.a > 0 ? cmd.color.a : 1) * imgOp;
            const quads = computeNineSliceQuads(cmd.rect, cmd.uv, cmd.nineSliceUv, cmd.nineSliceBorder);
            activeCtx.save?.();
            activeCtx.globalAlpha *= alpha;
            if (Math.max(cmd.radii[0], cmd.radii[1], cmd.radii[2], cmd.radii[3]) > 0.25) {
              traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
              activeCtx.clip?.();
            }
            for (let q = 0; q < quads.length; q += 1) {
              const cell = quads[q];
              activeCtx.drawImage(
                img,
                cell.u0 * srcW,
                cell.v0 * srcH,
                Math.max(1e-3, (cell.u1 - cell.u0) * srcW),
                Math.max(1e-3, (cell.v1 - cell.v0) * srcH),
                cell.x,
                cell.y,
                cell.width,
                cell.height,
              );
            }
            activeCtx.restore?.();
            stats.drawCalls += quads.length;
            stats.nineSlices += 1;
            break;
          }

          case DONG_DRAW_CMD.VIDEO_FRAME: {
            const src = this._videoCache.get(cmd.videoId >>> 0);
            const imgOp = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            const srcW = src ? (src.videoWidth || src.width || 0) : 0;
            const srcH = src ? (src.videoHeight || src.height || 0) : 0;
            const ready = src && srcW > 0 && srcH > 0 && (typeof src.readyState !== "number" || src.readyState >= 2) && typeof activeCtx.drawImage === "function";
            activeCtx.save?.();
            traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
            if (ready) {
              activeCtx.globalAlpha *= imgOp;
              if (Math.max(cmd.radii[0], cmd.radii[1], cmd.radii[2], cmd.radii[3]) > 0.25) {
                activeCtx.clip?.();
              }
              const emptyUv = cmd.uv[0] === 0 && cmd.uv[1] === 0 && cmd.uv[2] === 0 && cmd.uv[3] === 0;
              const u0 = emptyUv ? 0 : cmd.uv[0];
              const v0 = emptyUv ? 0 : cmd.uv[1];
              const u1 = emptyUv ? 1 : cmd.uv[2];
              const v1 = emptyUv ? 1 : cmd.uv[3];
              activeCtx.drawImage(
                src,
                u0 * srcW,
                v0 * srcH,
                Math.max(1e-3, (u1 - u0) * srcW),
                Math.max(1e-3, (v1 - v0) * srcH),
                cmd.rect.x,
                cmd.rect.y,
                cmd.rect.width,
                cmd.rect.height,
              );
            } else {
              activeCtx.fillStyle = colorToCss({ r: 0.094, g: 0.11, b: 0.141, a: 0.85 }, imgOp);
              activeCtx.fill?.();
              activeCtx.strokeStyle = colorToCss({ r: 0.35, g: 0.4, b: 0.5, a: 0.6 }, imgOp);
              activeCtx.lineWidth = 1;
              activeCtx.stroke?.();
            }
            activeCtx.restore?.();
            stats.drawCalls += 1;
            stats.videoFrames += 1;
            break;
          }

          case DONG_DRAW_CMD.BACKDROP_FILTER: {
            const blur = Math.max(0, Number(cmd.filterBlur) || 0);
            const op = Number.isFinite(cmd.filterOpacity) ? Math.max(0, Math.min(1, cmd.filterOpacity)) : 1;
            activeCtx.save?.();
            traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
            activeCtx.clip?.();
            if (blur > 0.25 && activeCtx.filter !== undefined && activeCtx.canvas && typeof activeCtx.drawImage === "function") {
              activeCtx.filter = `blur(${blur}px)`;
              activeCtx.globalAlpha *= op;
              activeCtx.drawImage(
                activeCtx.canvas,
                cmd.rect.x * this.dpr,
                cmd.rect.y * this.dpr,
                cmd.rect.width * this.dpr,
                cmd.rect.height * this.dpr,
                cmd.rect.x,
                cmd.rect.y,
                cmd.rect.width,
                cmd.rect.height,
              );
              activeCtx.filter = "none";
            } else {
              activeCtx.fillStyle = colorToCss({ r: 1, g: 1, b: 1, a: 0.14 }, op);
              activeCtx.fill?.();
            }
            activeCtx.restore?.();
            stats.drawCalls += 1;
            stats.backdropFilters += 1;
            break;
          }

          case DONG_DRAW_CMD.LINEAR_GRADIENT:
            this._drawGradient(activeCtx, memoryView, cmd, 0);
            break;

          case DONG_DRAW_CMD.RADIAL_GRADIENT:
            this._drawGradient(activeCtx, memoryView, cmd, 1);
            break;

          case DONG_DRAW_CMD.CONIC_GRADIENT:
            this._drawGradient(activeCtx, memoryView, cmd, 2);
            break;

          case DONG_DRAW_CMD.IMAGE: {
            const img = this._resolveImage(exports, memoryView, enginePtr, cmd.imageId);
            if (!img || typeof activeCtx.drawImage !== "function") break;
            const srcW = img.width || cmd.rect.width;
            const srcH = img.height || cmd.rect.height;
            const emptyUv = cmd.uv[0] === 0 && cmd.uv[1] === 0 && cmd.uv[2] === 0 && cmd.uv[3] === 0;
            const u0 = emptyUv ? 0 : cmd.uv[0];
            const v0 = emptyUv ? 0 : cmd.uv[1];
            const u1 = emptyUv ? 1 : cmd.uv[2];
            const v1 = emptyUv ? 1 : cmd.uv[3];
            const imgOp = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            const alpha = (cmd.color.a > 0 ? cmd.color.a : 1) * imgOp;

            activeCtx.save?.();
            activeCtx.globalAlpha *= alpha;
            if (Math.max(cmd.radii[0], cmd.radii[1], cmd.radii[2], cmd.radii[3]) > 0.25) {
              traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
              activeCtx.clip?.();
            }
            activeCtx.drawImage(
              img,
              u0 * srcW,
              v0 * srcH,
              Math.max(1, (u1 - u0) * srcW),
              Math.max(1, (v1 - v0) * srcH),
              cmd.rect.x,
              cmd.rect.y,
              cmd.rect.width,
              cmd.rect.height,
            );
            activeCtx.restore?.();
            stats.drawCalls += 1;
            break;
          }

          case DONG_DRAW_CMD.NINE_SLICE: {
            const img = this._resolveImage(exports, memoryView, enginePtr, cmd.imageId);
            if (!img || typeof activeCtx.drawImage !== "function") break;
            const srcW = img.width || cmd.rect.width;
            const srcH = img.height || cmd.rect.height;
            const imgOp = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            const alpha = (cmd.color.a > 0 ? cmd.color.a : 1) * imgOp;
            const quads = computeNineSliceQuads(cmd.rect, cmd.uv, cmd.nineSliceUv, cmd.nineSliceBorder);
            activeCtx.save?.();
            activeCtx.globalAlpha *= alpha;
            if (Math.max(cmd.radii[0], cmd.radii[1], cmd.radii[2], cmd.radii[3]) > 0.25) {
              traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
              activeCtx.clip?.();
            }
            for (let q = 0; q < quads.length; q += 1) {
              const cell = quads[q];
              activeCtx.drawImage(
                img,
                cell.u0 * srcW,
                cell.v0 * srcH,
                Math.max(1e-3, (cell.u1 - cell.u0) * srcW),
                Math.max(1e-3, (cell.v1 - cell.v0) * srcH),
                cell.x,
                cell.y,
                cell.width,
                cell.height,
              );
            }
            activeCtx.restore?.();
            stats.drawCalls += quads.length;
            stats.nineSlices += 1;
            break;
          }

          case DONG_DRAW_CMD.VIDEO_FRAME: {
            const src = this._videoCache.get(cmd.videoId >>> 0);
            const imgOp = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            const srcW = src ? (src.videoWidth || src.width || 0) : 0;
            const srcH = src ? (src.videoHeight || src.height || 0) : 0;
            const ready = src && srcW > 0 && srcH > 0 && (typeof src.readyState !== "number" || src.readyState >= 2) && typeof activeCtx.drawImage === "function";
            activeCtx.save?.();
            traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
            if (ready) {
              activeCtx.globalAlpha *= imgOp;
              if (Math.max(cmd.radii[0], cmd.radii[1], cmd.radii[2], cmd.radii[3]) > 0.25) {
                activeCtx.clip?.();
              }
              const emptyUv = cmd.uv[0] === 0 && cmd.uv[1] === 0 && cmd.uv[2] === 0 && cmd.uv[3] === 0;
              const u0 = emptyUv ? 0 : cmd.uv[0];
              const v0 = emptyUv ? 0 : cmd.uv[1];
              const u1 = emptyUv ? 1 : cmd.uv[2];
              const v1 = emptyUv ? 1 : cmd.uv[3];
              activeCtx.drawImage(
                src,
                u0 * srcW,
                v0 * srcH,
                Math.max(1e-3, (u1 - u0) * srcW),
                Math.max(1e-3, (v1 - v0) * srcH),
                cmd.rect.x,
                cmd.rect.y,
                cmd.rect.width,
                cmd.rect.height,
              );
            } else {
              activeCtx.fillStyle = colorToCss({ r: 0.094, g: 0.11, b: 0.141, a: 0.85 }, imgOp);
              activeCtx.fill?.();
              activeCtx.strokeStyle = colorToCss({ r: 0.35, g: 0.4, b: 0.5, a: 0.6 }, imgOp);
              activeCtx.lineWidth = 1;
              activeCtx.stroke?.();
            }
            activeCtx.restore?.();
            stats.drawCalls += 1;
            stats.videoFrames += 1;
            break;
          }

          case DONG_DRAW_CMD.BACKDROP_FILTER: {
            const blur = Math.max(0, Number(cmd.filterBlur) || 0);
            const op = Number.isFinite(cmd.filterOpacity) ? Math.max(0, Math.min(1, cmd.filterOpacity)) : 1;
            activeCtx.save?.();
            traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
            activeCtx.clip?.();
            if (blur > 0.25 && activeCtx.filter !== undefined && activeCtx.canvas && typeof activeCtx.drawImage === "function") {
              activeCtx.filter = `blur(${blur}px)`;
              activeCtx.globalAlpha *= op;
              activeCtx.drawImage(
                activeCtx.canvas,
                cmd.rect.x * this.dpr,
                cmd.rect.y * this.dpr,
                cmd.rect.width * this.dpr,
                cmd.rect.height * this.dpr,
                cmd.rect.x,
                cmd.rect.y,
                cmd.rect.width,
                cmd.rect.height,
              );
              activeCtx.filter = "none";
            } else {
              activeCtx.fillStyle = colorToCss({ r: 1, g: 1, b: 1, a: 0.14 }, op);
              activeCtx.fill?.();
            }
            activeCtx.restore?.();
            stats.drawCalls += 1;
            stats.backdropFilters += 1;
            break;
          }

          case DONG_DRAW_CMD.TEXT:
            this._drawText(activeCtx, exports, memoryView, enginePtr, cmd);
            break;

          case DONG_DRAW_CMD.CLIP_PUSH:
            activeCtx.save?.();
            this._applyTransform(activeCtx, currentTransform);
            traceRoundedRect(activeCtx, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.radii);
            activeCtx.clip?.();
            clipDepth += 1;
            if (clipDepth > stats.clipDepthMax) stats.clipDepthMax = clipDepth;
            if (Math.max(cmd.radii[0], cmd.radii[1], cmd.radii[2], cmd.radii[3]) > 0.25) {
              stats.stencilClips += 1;
            }
            break;

          case DONG_DRAW_CMD.CLIP_POP:
            if (clipDepth > 0) {
              activeCtx.restore?.();
              clipDepth -= 1;
            }
            break;

          case DONG_DRAW_CMD.LAYER_PUSH: {
            const opacity = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            const localMat = (cmd.flags & DONG_DRAW_FLAG.HAS_TRANSFORM) && cmd.transform
              ? cmd.transform
              : IDENTITY_TRANSFORM;
            const nextTransform = multiplyTransform2d(currentTransform, localMat);
            const useOffscreen = opacity < 0.999;
            const layerEntry = useOffscreen ? this._acquireLayerCanvas(pw, ph) : null;
            layerStack.push({
              prevCtx: activeCtx,
              prevTransform: currentTransform,
              prevClipDepth: clipDepth,
              opacity,
              layerEntry,
            });
            currentTransform = nextTransform;
            if (layerEntry) {
              activeCtx = layerEntry.ctx;
              clipDepth = 0;
            }
            this._applyTransform(activeCtx, currentTransform);
            stats.layerCount += 1;
            break;
          }

          case DONG_DRAW_CMD.LAYER_POP: {
            if (layerStack.length === 0) break;
            const layer = layerStack.pop();
            if (layer.layerEntry) {
              unwindClips(activeCtx, clipDepth);
              activeCtx = layer.prevCtx;
              clipDepth = layer.prevClipDepth;
              activeCtx.save?.();
              this._applyTransform(activeCtx, IDENTITY_TRANSFORM);
              activeCtx.globalAlpha = layer.opacity;
              activeCtx.drawImage?.(layer.layerEntry.canvas, 0, 0, vw, vh);
              activeCtx.restore?.();
              layer.layerEntry.inUse = false;
            }
            currentTransform = layer.prevTransform;
            this._applyTransform(activeCtx, currentTransform);
            break;
          }

          case DONG_DRAW_CMD.HOST_VIEW:
            stats.hostViews += 1;
            this.onHostView?.({
              hostViewId: cmd.hostViewId,
              rect: cmd.rect,
              opacity: cmd.opacity,
              ctx: activeCtx,
              transform: [...currentTransform],
            });
            break;

          default:
            break;
        }
      }

      while (layerStack.length > 0) {
        const layer = layerStack.pop();
        if (layer.layerEntry) {
          unwindClips(activeCtx, clipDepth);
          activeCtx = layer.prevCtx;
          clipDepth = layer.prevClipDepth;
          activeCtx.save?.();
          this._applyTransform(activeCtx, IDENTITY_TRANSFORM);
          activeCtx.globalAlpha = layer.opacity;
          activeCtx.drawImage?.(layer.layerEntry.canvas, 0, 0, vw, vh);
          activeCtx.restore?.();
          layer.layerEntry.inUse = false;
        }
        currentTransform = layer.prevTransform;
      }
      unwindClips(activeCtx, clipDepth);
    } finally {
      if (this.overlayMode) {
        this.ctx.restore?.();
        stats.overlayStateRestored = true;
      }
    }

    return { ...stats };
  }

  destroy(exports = null) {
    if (this._disposed) return;
    this._disposed = true;
    for (const entry of this._imageCache.values()) {
      entry.source?.close?.();
    }
    this._imageCache.clear();
    this._glyphCache.clear();
    this._fontPathCache.clear();
    this._layerPool.length = 0;
    if (exports && typeof exports.dong_web_free === "function") {
      if (this._rasterScratchPtr) exports.dong_web_free(this._rasterScratchPtr);
      if (this._rasterInfoPtr) exports.dong_web_free(this._rasterInfoPtr);
      if (this._texInfoPtr) exports.dong_web_free(this._texInfoPtr);
    }
    this._rasterScratchPtr = 0;
    this._rasterInfoPtr = 0;
    this._texInfoPtr = 0;
  }
}
