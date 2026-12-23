// SPDX-License-Identifier: MIT
/**
 * Shared deterministic test fixtures for `@dong/web` and `@dong/minigame` test suites:
 * - Mock WebGL2RenderingContext with full call & GL-state tracking (for overlayMode verification)
 * - Mock Canvas2D context with realistic glyph/tofu pixel patterns (for Tier 2 CJK & tofu probing)
 * - Mock Dong Wasm reactor module matching `dong/src/web/dong_web_exports_v2.cpp` & `include/dong_drawlist_v2.h`
 */

export const MOCK_DRAWLIST_LAYOUT_42 = [
  3,   // [0] abiVersion (DONG_DRAWLIST_V2_ABI_VERSION)
  32,  // [1] sizeof(DongDrawListV2)
  288, // [2] sizeof(DongDrawCmdV2)
  0,   // [3] offsetof(type)
  4,   // [4] offsetof(flags)
  8,   // [5] offsetof(rect)
  24,  // [6] offsetof(color)
  40,  // [7] offsetof(radii)
  56,  // [8] offsetof(stroke_width)
  60,  // [9] offsetof(blur)
  64,  // [10] offsetof(spread)
  68,  // [11] offsetof(opacity)
  72,  // [12] offsetof(image_id)
  76,  // [13] offsetof(uv)
  92,  // [14] offsetof(glyph_offset)
  96,  // [15] offsetof(glyph_count)
  100, // [16] offsetof(gradient_angle)
  104, // [17] offsetof(grad_cx)
  108, // [18] offsetof(grad_cy)
  112, // [19] offsetof(grad_rx)
  116, // [20] offsetof(grad_ry)
  120, // [21] offsetof(stop_offset)
  124, // [22] offsetof(stop_count)
  128, // [23] offsetof(host_view_id)
  132, // [24] offsetof(text_font_size)
  136, // [25] offsetof(text_baseline_x)
  140, // [26] offsetof(text_baseline_y)
  144, // [27] offsetof(transform)
  24,  // [28] sizeof(DongDrawGlyphV2)
  20,  // [29] sizeof(DongDrawGradientStopV2)
  24,  // [30] sizeof(DongDrawTextureInfoV2)
  32,  // [31] sizeof(DongGlyphBitmapInfoV2)
  0,   // [32] offsetof(DongDrawGlyphV2, glyph_id)
  4,   // [33] offsetof(DongDrawGlyphV2, pen_x)
  12,  // [34] offsetof(DongDrawGlyphV2, font_id)
  20,  // [35] offsetof(DongDrawGlyphV2, flags)
  168, // [36] offsetof(DongDrawCmdV2, nine_slice_uv)
  184, // [37] offsetof(DongDrawCmdV2, nine_slice_border)
  200, // [38] offsetof(DongDrawCmdV2, filter_blur)
  204, // [39] offsetof(DongDrawCmdV2, filter_opacity)
  208, // [40] offsetof(DongDrawCmdV2, filter_color_mtx)
  272, // [41] offsetof(DongDrawCmdV2, video_id)
];

/**
 * Creates a deterministic mock WebGL2RenderingContext that tracks GL state and every draw/upload call.
 */
export function createMockWebGL2Context(initialState = {}) {
  let nextId = 1;
  const calls = [];
  const state = {
    program: initialState.program ?? { id: "host-prog" },
    vao: initialState.vao ?? { id: "host-vao" },
    arrayBuffer: initialState.arrayBuffer ?? { id: "host-vbo" },
    activeTexture: initialState.activeTexture ?? 33985, // TEXTURE1
    texture2D: initialState.texture2D ?? { id: "host-tex" },
    framebuffer: initialState.framebuffer ?? { id: "host-fbo" },
    renderbuffer: initialState.renderbuffer ?? { id: "host-rbo" },
    viewport: new Int32Array(initialState.viewport ?? [10, 20, 800, 600]),
    scissorBox: new Int32Array(initialState.scissorBox ?? [1, 2, 300, 200]),
    colorClearValue: new Float32Array(initialState.colorClearValue ?? [0.1, 0.2, 0.3, 1.0]),
    stencilClearValue: initialState.stencilClearValue ?? 0,
    scissorTest: initialState.scissorTest ?? true,
    blend: initialState.blend ?? false,
    depthTest: initialState.depthTest ?? true,
    cullFace: initialState.cullFace ?? true,
    stencilTest: initialState.stencilTest ?? false,
    blendSrcRgb: initialState.blendSrcRgb ?? 1,
    blendDstRgb: initialState.blendDstRgb ?? 0,
    blendSrcAlpha: initialState.blendSrcAlpha ?? 1,
    blendDstAlpha: initialState.blendDstAlpha ?? 0,
    blendEqRgb: initialState.blendEqRgb ?? 32774,
    blendEqAlpha: initialState.blendEqAlpha ?? 32774,
    unpackAlignment: initialState.unpackAlignment ?? 4,
    unpackFlipY: initialState.unpackFlipY ?? false,
    unpackPremul: initialState.unpackPremul ?? false,
    colorMask: initialState.colorMask ? [...initialState.colorMask] : [true, true, true, true],
    stencilMask: initialState.stencilMask ?? 0xff,
    stencilFunc: initialState.stencilFunc ?? 519,
    stencilRef: initialState.stencilRef ?? 0,
    stencilValueMask: initialState.stencilValueMask ?? 0xff,
    stencilFail: initialState.stencilFail ?? 7680,
    stencilPassDepthFail: initialState.stencilPassDepthFail ?? 7680,
    stencilPassDepthPass: initialState.stencilPassDepthPass ?? 7680,
  };

  const gl = {
    // WebGL2 enum constants
    VERTEX_SHADER: 35633,
    FRAGMENT_SHADER: 35632,
    COMPILE_STATUS: 35713,
    LINK_STATUS: 35714,
    ARRAY_BUFFER: 34962,
    STATIC_DRAW: 35044,
    DYNAMIC_DRAW: 35048,
    FLOAT: 5126,
    TRIANGLE_STRIP: 5,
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
    UNPACK_FLIP_Y_WEBGL: 37440,
    UNPACK_PREMULTIPLY_ALPHA_WEBGL: 37441,
    FRAMEBUFFER: 36160,
    COLOR_ATTACHMENT0: 36064,
    RENDERBUFFER: 36161,
    RENDERBUFFER_BINDING: 36007,
    DEPTH24_STENCIL8: 35056,
    DEPTH_STENCIL_ATTACHMENT: 33306,
    BLEND: 3042,
    SRC_ALPHA: 770,
    ONE_MINUS_SRC_ALPHA: 771,
    ONE: 1,
    FUNC_ADD: 32774,
    DEPTH_TEST: 2929,
    CULL_FACE: 2884,
    SCISSOR_TEST: 3089,
    STENCIL_TEST: 2960,
    EQUAL: 514,
    ALWAYS: 519,
    KEEP: 7680,
    INCR: 7682,
    DECR: 7683,
    STENCIL_BUFFER_BIT: 1024,
    COLOR_BUFFER_BIT: 16384,
    COLOR_CLEAR_VALUE: 3106,
    COLOR_WRITEMASK: 3107,
    STENCIL_CLEAR_VALUE: 2961,
    STENCIL_FUNC: 2962,
    STENCIL_VALUE_MASK: 2963,
    STENCIL_FAIL: 2964,
    STENCIL_PASS_DEPTH_FAIL: 2965,
    STENCIL_PASS_DEPTH_PASS: 2966,
    STENCIL_REF: 2967,
    STENCIL_WRITEMASK: 2968,
    CURRENT_PROGRAM: 35725,
    VERTEX_ARRAY_BINDING: 34229,
    ARRAY_BUFFER_BINDING: 34964,
    ACTIVE_TEXTURE: 34016,
    TEXTURE_BINDING_2D: 32873,
    FRAMEBUFFER_BINDING: 36006,
    VIEWPORT: 2978,
    SCISSOR_BOX: 3088,
    BLEND_SRC_RGB: 32969,
    BLEND_DST_RGB: 32968,
    BLEND_SRC_ALPHA: 32971,
    BLEND_DST_ALPHA: 32970,
    BLEND_EQUATION_RGB: 32777,
    BLEND_EQUATION_ALPHA: 34877,

    _calls: calls,
    _state: state,
    _uploadedInstances: [],
    _uploadPixelStoreSnapshots: [],
    _counts: {
      drawArraysInstanced: 0,
      drawArrays: 0,
      texSubImage2D: 0,
      texImage2D: 0,
      createFramebuffer: 0,
      deleteFramebuffer: 0,
      deleteTexture: 0,
      deleteRenderbuffer: 0,
      stencilOp: 0,
      scissor: 0,
      blockedStencilClear: 0,
    },

    createShader(type) { return { kind: "shader", id: nextId++, type, src: "", compiled: false, log: "" }; },
    shaderSource(sh, src) { sh.src = String(src || ""); calls.push(["shaderSource", sh.type, sh.src.length]); },
    compileShader(sh) {
      const src = sh.src || "";
      // Enforce GLSL ES 3.00 header and reject multi-variable layout(location=...) declarations!
      if (!src.startsWith("#version 300 es")) {
        sh.compiled = false;
        sh.log = "ERROR: missing #version 300 es header";
      } else if (/\blayout\s*\([^)]*\blocation\b[^)]*\)\s*(?:in|out)\s+[A-Za-z_]\w*\s+[A-Za-z_]\w*\s*,/.test(src)) {
        sh.compiled = false;
        sh.log = "ERROR: 'location' : location must only be specified for a single input or output variable";
      } else {
        sh.compiled = true;
        sh.log = "";
      }
    },
    getShaderParameter(sh, p) { return p === 35713 ? Boolean(sh?.compiled) : 0; },
    getShaderInfoLog(sh) { return sh?.log || ""; },
    deleteShader(sh) { calls.push(["deleteShader", sh?.id]); },

    createProgram() { return { kind: "program", id: nextId++, shaders: [], boundAttribs: new Map(), linked: false, log: "" }; },
    attachShader(pr, sh) { pr.shaders.push(sh); calls.push(["attachShader", pr.id, sh.type]); },
    bindAttribLocation(pr, idx, name) { pr.boundAttribs.set(name, idx | 0); calls.push(["bindAttribLocation", pr.id, idx | 0, name]); },
    linkProgram(pr) {
      const bad = pr.shaders.find((s) => !s.compiled);
      if (pr.shaders.length < 2 || bad) {
        pr.linked = false;
        pr.log = bad?.log || "ERROR: incomplete shader stages";
      } else {
        pr.linked = true;
        pr.log = "";
      }
    },
    getProgramParameter(pr, p) { return p === 35714 ? Boolean(pr?.linked) : 0; },
    getProgramInfoLog(pr) { return pr?.log || ""; },
    deleteProgram(pr) { calls.push(["deleteProgram", pr?.id]); },
    useProgram(pr) { state.program = pr; calls.push(["useProgram", pr?.id ?? null]); },
    getUniformLocation(pr, name) { return { progId: pr.id, name }; },
    uniform1i(loc, v) { calls.push(["uniform1i", loc?.name, v]); },
    uniform1f(loc, v) { calls.push(["uniform1f", loc?.name, v]); },
    uniform2f(loc, x, y) { calls.push(["uniform2f", loc?.name, x, y]); },
    uniform4f(loc, a, b, c, d) { calls.push(["uniform4f", loc?.name, a, b, c, d]); },
    uniform1fv(loc, arr) { calls.push(["uniform1fv", loc?.name, arr.length]); },
    uniform4fv(loc, arr) { calls.push(["uniform4fv", loc?.name, arr.length]); },

    createBuffer() { return { kind: "buffer", id: nextId++ }; },
    bindBuffer(target, buf) { if (target === 34962) state.arrayBuffer = buf; },
    bufferData(target, dataOrSize, usage) { calls.push(["bufferData", target, typeof dataOrSize === "number" ? dataOrSize : dataOrSize.byteLength, usage]); },
    bufferSubData(target, offset, data) {
      if (data instanceof Float32Array) gl._uploadedInstances.push(Float32Array.from(data));
      calls.push(["bufferSubData", target, offset, data.byteLength]);
    },
    deleteBuffer(b) { calls.push(["deleteBuffer", b?.id]); },

    createVertexArray() { return { kind: "vao", id: nextId++ }; },
    bindVertexArray(vao) { state.vao = vao; },
    deleteVertexArray(vao) { calls.push(["deleteVertexArray", vao?.id]); },
    enableVertexAttribArray() {},
    vertexAttribPointer() {},
    vertexAttribDivisor() {},

    createTexture() { return { kind: "texture", id: nextId++ }; },
    activeTexture(u) { state.activeTexture = u; },
    bindTexture(target, t) { if (target === 3553) state.texture2D = t; },
    texParameteri() {},
    pixelStorei(p, v) {
      if (p === 3317) state.unpackAlignment = v;
      else if (p === 37440) state.unpackFlipY = !!v;
      else if (p === 37441) state.unpackPremul = !!v;
    },
    texImage2D(...args) {
      gl._counts.texImage2D += 1;
      gl._uploadPixelStoreSnapshots.push({ op: "texImage2D", flipY: state.unpackFlipY, premul: state.unpackPremul, align: state.unpackAlignment });
      calls.push(["texImage2D", ...args.slice(0, 6)]);
    },
    texSubImage2D(target, level, x, y, w, h, fmt, type, pixels) {
      gl._counts.texSubImage2D += 1;
      gl._uploadPixelStoreSnapshots.push({ op: "texSubImage2D", flipY: state.unpackFlipY, premul: state.unpackPremul, align: state.unpackAlignment });
      calls.push(["texSubImage2D", x, y, w, h, pixels?.byteLength ?? 0]);
    },
    deleteTexture(t) { if (t) gl._counts.deleteTexture += 1; calls.push(["deleteTexture", t?.id]); },

    createFramebuffer() { gl._counts.createFramebuffer += 1; return { kind: "fbo", id: nextId++ }; },
    bindFramebuffer(target, fbo) { if (target === 36160) state.framebuffer = fbo; },
    framebufferTexture2D(target, att, textarget, tex) { calls.push(["framebufferTexture2D", att, tex?.id]); },
    deleteFramebuffer(fbo) { if (fbo) gl._counts.deleteFramebuffer += 1; calls.push(["deleteFramebuffer", fbo?.id]); },

    createRenderbuffer() { return { kind: "rbo", id: nextId++ }; },
    bindRenderbuffer(target, rbo) { if (target === 36161) state.renderbuffer = rbo; },
    renderbufferStorage() {},
    framebufferRenderbuffer() {},
    deleteRenderbuffer(r) { if (r) gl._counts.deleteRenderbuffer += 1; calls.push(["deleteRenderbuffer", r?.id]); },

    viewport(x, y, w, h) { state.viewport = new Int32Array([x, y, w, h]); },
    scissor(x, y, w, h) { gl._counts.scissor += 1; state.scissorBox = new Int32Array([x, y, w, h]); calls.push(["scissor", x, y, w, h]); },
    enable(cap) {
      if (cap === 3089) state.scissorTest = true;
      else if (cap === 3042) state.blend = true;
      else if (cap === 2929) state.depthTest = true;
      else if (cap === 2884) state.cullFace = true;
      else if (cap === 2960) state.stencilTest = true;
    },
    disable(cap) {
      if (cap === 3089) state.scissorTest = false;
      else if (cap === 3042) state.blend = false;
      else if (cap === 2929) state.depthTest = false;
      else if (cap === 2884) state.cullFace = false;
      else if (cap === 2960) state.stencilTest = false;
    },
    isEnabled(cap) {
      if (cap === 3089) return state.scissorTest;
      if (cap === 3042) return state.blend;
      if (cap === 2929) return state.depthTest;
      if (cap === 2884) return state.cullFace;
      if (cap === 2960) return state.stencilTest;
      return false;
    },
    blendFuncSeparate(sr, dr, sa, da) {
      state.blendSrcRgb = sr; state.blendDstRgb = dr; state.blendSrcAlpha = sa; state.blendDstAlpha = da;
      calls.push(["blendFuncSeparate", sr, dr, sa, da]);
    },
    blendEquationSeparate(rgb, alpha) {
      state.blendEqRgb = rgb; state.blendEqAlpha = alpha;
    },
    colorMask(r, g, b, a) { state.colorMask = [!!r, !!g, !!b, !!a]; },
    stencilMask(m) { state.stencilMask = m & 0xff; calls.push(["stencilMask", state.stencilMask]); },
    stencilFunc(fn, ref, mask) {
      state.stencilFunc = fn;
      state.stencilRef = ref;
      state.stencilValueMask = mask;
      calls.push(["stencilFunc", fn, ref, mask]);
    },
    stencilOp(sfail, dpfail, dppass) {
      state.stencilFail = sfail;
      state.stencilPassDepthFail = dpfail;
      state.stencilPassDepthPass = dppass;
      gl._counts.stencilOp += 1;
      calls.push(["stencilOp", sfail, dpfail, dppass]);
    },
    clearStencil(v) { state.stencilClearValue = v | 0; calls.push(["clearStencil", v]); },
    clearColor(r, g, b, a) { state.colorClearValue = new Float32Array([r, g, b, a]); calls.push(["clearColor", r, g, b, a]); },
    clear(mask) {
      const stencilCleared = (mask & 1024) !== 0 && (state.stencilMask & 0xff) !== 0;
      if ((mask & 1024) !== 0 && (state.stencilMask & 0xff) === 0) {
        gl._counts.blockedStencilClear += 1;
      }
      calls.push(["clear", mask, { stencilMask: state.stencilMask, stencilCleared }]);
    },
    drawArrays(mode, first, count) { gl._counts.drawArrays += 1; calls.push(["drawArrays", mode, first, count]); },
    drawArraysInstanced(mode, first, count, primCount) {
      gl._counts.drawArraysInstanced += 1;
      calls.push(["drawArraysInstanced", mode, count, primCount]);
    },

    getParameter(p) {
      switch (p) {
        case 35725: return state.program;
        case 34229: return state.vao;
        case 34964: return state.arrayBuffer;
        case 34016: return state.activeTexture;
        case 32873: return state.texture2D;
        case 36006: return state.framebuffer;
        case 36007: return state.renderbuffer;
        case 2978: return new Int32Array(state.viewport);
        case 3088: return new Int32Array(state.scissorBox);
        case 3106: return new Float32Array(state.colorClearValue);
        case 3107: return [...state.colorMask];
        case 2961: return state.stencilClearValue;
        case 2962: return state.stencilFunc;
        case 2963: return state.stencilValueMask;
        case 2964: return state.stencilFail;
        case 2965: return state.stencilPassDepthFail;
        case 2966: return state.stencilPassDepthPass;
        case 2967: return state.stencilRef;
        case 2968: return state.stencilMask;
        case 32969: return state.blendSrcRgb;
        case 32968: return state.blendDstRgb;
        case 32971: return state.blendSrcAlpha;
        case 32970: return state.blendDstAlpha;
        case 32777: return state.blendEqRgb;
        case 34877: return state.blendEqAlpha;
        case 3317: return state.unpackAlignment;
        case 37440: return state.unpackFlipY;
        case 37441: return state.unpackPremul;
        default: return 0;
      }
    },
  };
  return gl;
}

/**
 * Creates a deterministic mock 2D canvas whose `fillText` paints distinct pixel patterns for
 * supported codepoints and a canonical tofu box for unsupported codepoints (matching `\uFFFF`).
 */
export function createMockCanvas2D(options = {}) {
  const isSupported = options.isSupported ?? ((cp) => (
    (cp >= 0x20 && cp <= 0x7e) || (cp >= 0x4e00 && cp <= 0x9fff)
  ));
  const isColorEmoji = options.isColorEmoji ?? (() => false);
  const blankNonchar = options.blankNonchar ?? false;
  let width = 64;
  let height = 64;
  let pixels = new Uint8ClampedArray(width * height * 4);
  let currentFont = "400 16px sans-serif";
  const stats = { fillTextCalls: 0, getImageDataCalls: 0, measureTextCalls: 0 };

  function resize(w, h) {
    width = Math.max(1, w | 0);
    height = Math.max(1, h | 0);
    pixels = new Uint8ClampedArray(width * height * 4);
  }

  const ctx = {
    get font() { return currentFont; },
    set font(v) { currentFont = String(v); },
    fillStyle: "#ffffff",
    textBaseline: "alphabetic",
    clearRect() { pixels.fill(0); },
    measureText(text) {
      stats.measureTextCalls += 1;
      const m = /(\d+(?:\.\d+)?)px/.exec(currentFont);
      const px = m ? Number(m[1]) : 16;
      const str = String(text || "");
      let w = 0;
      for (const ch of str) {
        const cp = ch.codePointAt(0) || 0;
        w += cp > 0x2e80 ? px : px * 0.6;
      }
      const base = {
        width: w,
        actualBoundingBoxLeft: 0,
        actualBoundingBoxRight: w,
        actualBoundingBoxAscent: px * 0.8,
        actualBoundingBoxDescent: px * 0.2,
        fontBoundingBoxAscent: px * 0.85,
        fontBoundingBoxDescent: px * 0.25,
      };
      return options.measureOverride ? { ...base, ...options.measureOverride(str, px, currentFont) } : base;
    },
    fillText(text, x, y) {
      stats.fillTextCalls += 1;
      const str = String(text || "");
      const cp = str.codePointAt(0) ?? 0x0378;
      // Simulate real CoreText/DirectWrite/Pango where noncharacter U+FFFF renders blank
      // while unassigned BMP codepoint U+0378 renders the canonical .notdef tofu rectangle.
      if (blankNonchar && cp === 0xffff) return;
      const supported = cp !== 0x0378 && cp !== 0xffff && isSupported(cp, currentFont);
      const setPx = (px, py, r = 255, g = 255, b = 255, alpha = 255) => {
        if (px < 0 || py < 0 || px >= width || py >= height) return;
        const idx = (py * width + px) * 4;
        pixels[idx] = r;
        pixels[idx + 1] = g;
        pixels[idx + 2] = b;
        pixels[idx + 3] = alpha;
      };
      if (!supported) {
        // Canonical tofu rectangle
        for (let py = 2; py <= 6; py += 1) {
          for (let px = 2; px <= 6; px += 1) {
            if (py === 2 || py === 6 || px === 2 || px === 6) setPx(px, py, 255, 255, 255, 220);
          }
        }
      } else if (isColorEmoji(cp, currentFont)) {
        const ox = Math.max(0, Math.min(width - 4, Math.floor(x)));
        const oy = Math.max(2, Math.min(height - 2, Math.floor(y)));
        setPx(ox, oy - 2, 255, 180, 20, 255);
        setPx(ox + 1, oy - 1, 240, 80, 30, 255);
      } else {
        const ox = Math.max(0, Math.min(width - 4, Math.floor(x)));
        const oy = Math.max(2, Math.min(height - 2, Math.floor(y)));
        setPx(ox, oy - 2, 255, 255, 255, 255);
        setPx(ox + 1, oy - 1, 255, 255, 255, 255);
        setPx(ox + 2, oy - 2, 255, 255, 255, 255);
        setPx(ox + (cp % 3), Math.max(0, oy - 3), 255, 255, 255, 240);
      }
    },
    getImageData(sx, sy, sw, sh) {
      stats.getImageDataCalls += 1;
      const out = new Uint8ClampedArray(sw * sh * 4);
      for (let row = 0; row < sh; row += 1) {
        const srcY = sy + row;
        if (srcY < 0 || srcY >= height) continue;
        for (let col = 0; col < sw; col += 1) {
          const srcX = sx + col;
          if (srcX < 0 || srcX >= width) continue;
          const s = (srcY * width + srcX) * 4;
          const d = (row * sw + col) * 4;
          out[d] = pixels[s];
          out[d + 1] = pixels[s + 1];
          out[d + 2] = pixels[s + 2];
          out[d + 3] = pixels[s + 3];
        }
      }
      return { width: sw, height: sh, data: out };
    },
  };

  const canvas = {
    get width() { return width; },
    set width(v) { resize(v, height); },
    get height() { return height; },
    set height(v) { resize(width, v); },
    getContext(kind) {
      if (kind === "2d") return ctx;
      if (kind === "webgl2") return options.gl || null;
      return null;
    },
    _ctx: ctx,
    _stats: stats,
  };
  return canvas;
}

/**
 * Builds a realistic mock Dong Wasm reactor `exports` object backed by a real `WebAssembly.Memory`
 * (or custom memory-like `{ buffer }` for scrubbed VMs without global `WebAssembly`), supporting
 * binary DrawList writing, FreeType glyph rasterization, fonts, images, VFS/fetch/text host calls,
 * and `.tbc`/`.tpak`/static module lifecycle.
 */
export function createMockDongWasm(options = {}) {
  let buffer = new ArrayBuffer(1024 * 1024); // 1 MiB linear memory
  const memory = {
    get buffer() { return buffer; },
    grow(pages) {
      const oldPages = buffer.byteLength >>> 16;
      const next = new ArrayBuffer(buffer.byteLength + pages * 65536);
      new Uint8Array(next).set(new Uint8Array(buffer));
      buffer = next;
      return oldPages;
    },
  };

  let bump = 4096;
  const alloc = (size) => {
    const n = Math.max(8, (size + 7) & ~7);
    if (bump + n > buffer.byteLength) memory.grow(Math.ceil((bump + n - buffer.byteLength) / 65536));
    const ptr = bump;
    bump += n;
    return ptr;
  };
  const free = () => {};

  const writeCString = (str) => {
    const bytes = new TextEncoder().encode(str);
    const p = alloc(bytes.length + 1);
    const u8 = new Uint8Array(buffer);
    u8.set(bytes, p);
    u8[p + bytes.length] = 0;
    return p;
  };
  const readStr = (p, n) => new TextDecoder().decode(new Uint8Array(buffer, p >>> 0, n >>> 0));

  const state = {
    initialized: false,
    quota: null,
    width: 0,
    height: 0,
    destroyed: false,
    html: "",
    staticModules: [],
    tbcModules: new Map(),
    tpakPubKey: null,
    tpakEpoch: 0n,
    tpakHistory: [],
    pendingHotReload: false,
    hotReloadCommits: 0,
    gcAllocCount: 42n,
    lastTrap: 0,
    registeredFonts: [],
    imageDims: new Map(),
    completedFetches: [],
    events: [],
    ticks: 0,
    cursor: "pointer",
    // DrawList configuration
    commandsPtr: 0,
    commandsCount: 0,
    glyphsPtr: 0,
    glyphsCount: 0,
    stopsPtr: 0,
    stopsCount: 0,
    fontPaths: new Map(), // fontId -> ptr
    textures: new Map(),  // imageId -> { width, height, sourcePathPtr }
    freetypeGlyphs: new Map(), // `${fontId}:${glyphId}` -> { w, h, bx, by, isRgba, pixels }
    layoutOverride: options.layoutOverride || null,
    abiVersion: options.abiVersion ?? 2,
    callHandlers: options.callHandlers || {},
  };

  let hostImports = null;

  /** Writes a list of high-level DrawList commands into Wasm linear memory using exact ABI v3 (`288 B`) offsets. */
  function setDrawCommands(cmds) {
    const count = cmds.length;
    const allGlyphs = [];
    const allStops = [];
    const glyphSpans = [];
    const stopSpans = [];
    for (let i = 0; i < count; i += 1) {
      const c = cmds[i];
      if (c.glyphs && c.glyphs.length > 0) {
        glyphSpans.push([allGlyphs.length, c.glyphs.length]);
        for (const g of c.glyphs) allGlyphs.push(g);
      } else {
        glyphSpans.push([0, 0]);
      }
      if (c.stops && c.stops.length > 0) {
        stopSpans.push([allStops.length, c.stops.length]);
        for (const s of c.stops) allStops.push(s);
      } else {
        stopSpans.push([0, 0]);
      }
    }

    const base = count > 0 ? alloc(count * 288) : 0;
    const gp = allGlyphs.length > 0 ? alloc(allGlyphs.length * 24) : 0;
    const sp = allStops.length > 0 ? alloc(allStops.length * 20) : 0;
    if (count > 0) new Uint8Array(buffer, base, count * 288).fill(0);
    const dv = new DataView(buffer);

    for (let j = 0; j < allGlyphs.length; j += 1) {
      const g = allGlyphs[j];
      const go = gp + j * 24;
      dv.setUint32(go + 0, g.glyphId >>> 0, true);
      dv.setFloat32(go + 4, g.penXUnits ?? g.penX ?? 0, true);
      dv.setFloat32(go + 8, g.penYUnits ?? g.penY ?? 0, true);
      dv.setUint32(go + 12, g.fontId >>> 0, true);
      dv.setUint32(go + 16, (g.unitsPerEm ?? 1000) >>> 0, true);
      dv.setUint32(go + 20, (g.flags ?? 0) >>> 0, true);
    }

    for (let j = 0; j < allStops.length; j += 1) {
      const s = allStops[j];
      const so = sp + j * 20;
      dv.setFloat32(so + 0, s.position, true);
      dv.setFloat32(so + 4, s.color.r, true);
      dv.setFloat32(so + 8, s.color.g, true);
      dv.setFloat32(so + 12, s.color.b, true);
      dv.setFloat32(so + 16, s.color.a, true);
    }

    const identityMtx = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
    for (let i = 0; i < count; i += 1) {
      const c = cmds[i];
      const o = base + i * 288;
      dv.setUint32(o + 0, c.type >>> 0, true);
      dv.setUint32(o + 4, (c.flags ?? 0) >>> 0, true);
      if (c.rect) {
        dv.setFloat32(o + 8, c.rect.x || 0, true);
        dv.setFloat32(o + 12, c.rect.y || 0, true);
        dv.setFloat32(o + 16, c.rect.width || 0, true);
        dv.setFloat32(o + 20, c.rect.height || 0, true);
      }
      const col = c.color ?? ((c.type === 2 || c.type === 8) ? { r: 1, g: 1, b: 1, a: 1 } : null);
      if (col) {
        dv.setFloat32(o + 24, col.r ?? 0, true);
        dv.setFloat32(o + 28, col.g ?? 0, true);
        dv.setFloat32(o + 32, col.b ?? 0, true);
        dv.setFloat32(o + 36, col.a ?? 1, true);
      }
      const radii = c.radii ?? [c.radius || 0, c.radius || 0, c.radius || 0, c.radius || 0];
      for (let k = 0; k < 4; k += 1) dv.setFloat32(o + 40 + k * 4, radii[k] || 0, true);
      dv.setFloat32(o + 56, c.strokeWidth || 0, true);
      dv.setFloat32(o + 60, c.blur || 0, true);
      dv.setFloat32(o + 64, c.spread || 0, true);
      dv.setFloat32(o + 68, c.opacity ?? 1, true);
      dv.setUint32(o + 72, c.imageId || 0, true);
      const uv = c.uv || [0, 0, 1, 1];
      for (let k = 0; k < 4; k += 1) dv.setFloat32(o + 76 + k * 4, uv[k], true);
      dv.setUint32(o + 92, glyphSpans[i][0], true);
      dv.setUint32(o + 96, glyphSpans[i][1], true);
      dv.setFloat32(o + 100, c.gradientAngle || 0, true);
      dv.setFloat32(o + 104, c.gradCx ?? 0.5, true);
      dv.setFloat32(o + 108, c.gradCy ?? 0.5, true);
      dv.setFloat32(o + 112, c.gradRx ?? 0.5, true);
      dv.setFloat32(o + 116, c.gradRy ?? 0.5, true);
      dv.setUint32(o + 120, stopSpans[i][0], true);
      dv.setUint32(o + 124, stopSpans[i][1], true);
      dv.setUint32(o + 128, c.hostViewId || 0, true);
      dv.setFloat32(o + 132, c.textFontSize || 0, true);
      dv.setFloat32(o + 136, c.textBaselineX || 0, true);
      dv.setFloat32(o + 140, c.textBaselineY || 0, true);
      const xf = c.transform || [1, 0, 0, 1, 0, 0];
      for (let k = 0; k < 6; k += 1) dv.setFloat32(o + 144 + k * 4, xf[k], true);
      const nsUv = c.nineSliceUv || [0, 0, 0, 0];
      for (let k = 0; k < 4; k += 1) dv.setFloat32(o + 168 + k * 4, nsUv[k], true);
      const nsBd = c.nineSliceBorder || [0, 0, 0, 0];
      for (let k = 0; k < 4; k += 1) dv.setFloat32(o + 184 + k * 4, nsBd[k], true);
      dv.setFloat32(o + 200, c.filterBlur || 0, true);
      dv.setFloat32(o + 204, c.filterOpacity ?? 1, true);
      const mtx = c.filterColorMtx || identityMtx;
      for (let k = 0; k < 16; k += 1) dv.setFloat32(o + 208 + k * 4, mtx[k], true);
      dv.setUint32(o + 272, c.videoId || 0, true);
      dv.setUint32(o + 276, c.videoFormat || 0, true);
      dv.setUint32(o + 280, c.videoColorSpace || 0, true);
      dv.setUint32(o + 284, c.videoColorRange || 0, true);
    }
    state.commandsPtr = base;
    state.commandsCount = count;
    state.glyphsPtr = gp;
    state.glyphsCount = allGlyphs.length;
    state.stopsPtr = sp;
    state.stopsCount = allStops.length;
  }

  function registerFontPath(fontId, path) {
    state.fontPaths.set(fontId >>> 0, writeCString(path));
  }

  function registerTextureInfo(imageId, sourcePath, width = 0, height = 0) {
    state.textures.set(imageId >>> 0, {
      width,
      height,
      sourcePathPtr: writeCString(sourcePath),
    });
  }

  function registerFreeTypeGlyph(fontId, glyphId, glyph) {
    state.freetypeGlyphs.set(`${fontId}:${glyphId}`, glyph);
  }

  let cursorPtr = 0;
  const exports = {
    memory,
    _initialize() { state.initialized = true; },
    dong_web_abi_version() { return state.abiVersion; },
    dong_web_alloc: alloc,
    dong_web_free: free,
    dong_web_drawlist_layout_info(outPtr, cap) {
      const table = state.layoutOverride || MOCK_DRAWLIST_LAYOUT_42;
      const n = Math.min(cap >>> 0, table.length);
      const dv = new DataView(buffer);
      for (let i = 0; i < n; i += 1) dv.setUint32((outPtr >>> 0) + i * 4, table[i], true);
      return table.length;
    },
    dong_web_set_script_quota(heapBytes, arenaBytes) { state.quota = { heapBytes: heapBytes >>> 0, arenaBytes: arenaBytes >>> 0 }; },
    dong_web_create(w, h) { state.width = w >>> 0; state.height = h >>> 0; return 0x1000; },
    dong_web_destroy() { state.destroyed = true; },
    dong_web_resize(eng, w, h) { state.width = w >>> 0; state.height = h >>> 0; state.events.push(["resize", w >>> 0, h >>> 0]); return 0; },
    dong_web_load_html(_eng, p, n) { state.html = readStr(p, n); return 0; },
    dong_web_tick() { state.ticks += 1; return 0; },
    dong_web_tick_dt(_eng, _dt) { state.ticks += 1; return 0; },
    dong_web_mouse_move(_eng, x, y) { state.events.push(["mouse_move", x | 0, y | 0]); },
    dong_web_mouse_button(_eng, b, pr) { state.events.push(["mouse_button", b | 0, pr | 0]); },
    dong_web_mouse_wheel(_eng, dx, dy) { state.events.push(["mouse_wheel", dx, dy]); },
    dong_web_key(_eng, k, pr) { state.events.push(["key", k >>> 0, pr | 0]); },
    dong_web_text(_eng, p, n) { state.events.push(["text", readStr(p, n)]); },
    dong_web_text_editing(_eng, p, n, cur, sel) { state.events.push(["text_editing", readStr(p, n), cur | 0, sel | 0]); },
    dong_web_get_cursor() {
      cursorPtr = writeCString(state.cursor);
      return cursorPtr;
    },
    dong_web_set_image_dimensions(_eng, id, w, h) {
      state.imageDims.set(id >>> 0, { width: w >>> 0, height: h >>> 0 });
      const info = state.textures.get(id >>> 0);
      if (info) { info.width = w >>> 0; info.height = h >>> 0; }
      return 0;
    },
    dong_web_complete_fetch(_eng, reqId, status, p, n) {
      const body = n > 0 ? new Uint8Array(buffer, p >>> 0, n >>> 0).slice() : new Uint8Array(0);
      state.completedFetches.push({ reqId: reqId >>> 0, status: status | 0, body });
      return 0;
    },
    dong_web_load_static_module(_eng, p, n) {
      state.staticModules.push(readStr(p, n));
      return 0;
    },
    dong_web_load_tbc(_eng, np, nn, dp, dn) {
      const name = readStr(np, nn);
      state.tbcModules.set(name, new Uint8Array(buffer, dp >>> 0, dn >>> 0).slice());
      return 0;
    },
    dong_web_hot_reload_tbc(_eng, np, nn, dp, dn) {
      const name = readStr(np, nn);
      state.tbcModules.set(name, new Uint8Array(buffer, dp >>> 0, dn >>> 0).slice());
      state.pendingHotReload = true;
      return 0;
    },
    dong_web_call_tsfg(_eng, np, nn, outI64) {
      const name = readStr(np, nn);
      const handler = state.callHandlers[name];
      if (handler) {
        const res = handler([], hostImports, memory);
        if (res && typeof res === "object") {
          new DataView(buffer).setBigInt64(outI64 >>> 0, BigInt(res.value ?? 0n), true);
          if (res.trapCode) {
            state.lastTrap = res.trapCode;
            const msgBytes = new TextEncoder().encode(res.trapMessage || "trap");
            const mp = alloc(msgBytes.length);
            new Uint8Array(buffer).set(msgBytes, mp);
            hostImports?.tsfg_host?.on_trap?.(res.trapCode, mp, msgBytes.length);
          }
          return res.status ?? 0;
        }
        new DataView(buffer).setBigInt64(outI64 >>> 0, BigInt(res ?? 0n), true);
        return 0;
      }
      new DataView(buffer).setBigInt64(outI64 >>> 0, 123n, true);
      return 0;
    },
    dong_web_call_tsfg_i32(_eng, np, nn, argc, a0, a1, outI64) {
      const name = readStr(np, nn);
      const args = argc === 1 ? [a0 | 0] : [a0 | 0, a1 | 0];
      const handler = state.callHandlers[name];
      if (handler) {
        const res = handler(args, hostImports, memory);
        new DataView(buffer).setBigInt64(outI64 >>> 0, BigInt(typeof res === "object" ? res.value ?? 0n : res ?? 0n), true);
        return typeof res === "object" ? (res.status ?? 0) : 0;
      }
      new DataView(buffer).setBigInt64(outI64 >>> 0, BigInt((a0 | 0) + (a1 | 0)), true);
      return 0;
    },
    dong_web_set_tpak_pubkey(_eng, p) {
      state.tpakPubKey = p ? new Uint8Array(buffer, p >>> 0, 32).slice() : null;
      return 0;
    },
    dong_web_mount_tpak(_eng, dp, dn, outEpoch) {
      state.tpakEpoch += 1n;
      state.tpakHistory.push(new Uint8Array(buffer, dp >>> 0, dn >>> 0).slice());
      new DataView(buffer).setBigUint64(outEpoch >>> 0, state.tpakEpoch, true);
      return 0;
    },
    dong_web_rollback_tpak(_eng, outEpoch) {
      if (state.tpakEpoch > 0n) state.tpakEpoch -= 1n;
      new DataView(buffer).setBigUint64(outEpoch >>> 0, state.tpakEpoch, true);
      return 0;
    },
    dong_web_commit_pending_hot_reload() {
      if (state.pendingHotReload) {
        state.pendingHotReload = false;
        state.hotReloadCommits += 1;
      }
      return 0;
    },
    dong_web_get_gc_alloc_count() { return state.gcAllocCount; },
    dong_web_get_last_trap() { return state.lastTrap; },
    dong_web_register_memory_font(fp, fn, w, it, dp, dn) {
      const family = readStr(fp, fn);
      const bytes = new Uint8Array(buffer, dp >>> 0, dn >>> 0).slice();
      if (typeof options.onRegisterFont === "function") {
        const rc = options.onRegisterFont({ family, weight: w | 0, italic: it | 0, bytes });
        if (rc !== 0) return rc | 0;
      }
      state.registeredFonts.push({ family, weight: w | 0, italic: it | 0, bytes });
      return 0;
    },
    dong_web_clear_memory_fonts() {
      state.registeredFonts.length = 0;
    },
    dong_web_invalidate_commands() {
      state.invalidations = (state.invalidations || 0) + 1;
    },
    dong_web_get_drawlist(_eng, outListPtr) {
      const dv = new DataView(buffer);
      const o = outListPtr >>> 0;
      dv.setUint32(o + 0, state.commandsPtr >>> 0, true);
      dv.setUint32(o + 4, state.commandsCount >>> 0, true);
      dv.setUint32(o + 8, state.glyphsPtr >>> 0, true);
      dv.setUint32(o + 12, state.glyphsCount >>> 0, true);
      dv.setUint32(o + 16, state.stopsPtr >>> 0, true);
      dv.setUint32(o + 20, state.stopsCount >>> 0, true);
      dv.setUint32(o + 24, state.width >>> 0, true);
      dv.setUint32(o + 28, state.height >>> 0, true);
      return 0;
    },
    dong_web_get_font_path(_eng, fontId) {
      return state.fontPaths.get(fontId >>> 0) || 0;
    },
    dong_web_get_texture_info(_eng, imageId, outInfoPtr) {
      const info = state.textures.get(imageId >>> 0);
      if (!info) return 0;
      const dv = new DataView(buffer);
      const o = outInfoPtr >>> 0;
      dv.setUint32(o + 0, imageId >>> 0, true);
      dv.setUint32(o + 4, info.width >>> 0, true);
      dv.setUint32(o + 8, info.height >>> 0, true);
      dv.setUint32(o + 12, info.sourcePathPtr >>> 0, true);
      dv.setUint32(o + 16, 0, true);
      dv.setUint32(o + 20, 0, true);
      return 1;
    },
    dong_web_rasterize_glyph(_eng, fontId, glyphId, _px, outBuf, outCap, outInfoPtr) {
      options.onRasterize?.({ fontId: fontId >>> 0, glyphId: glyphId >>> 0, outBuf: outBuf >>> 0, outCap: outCap >>> 0, memory });
      const g = state.freetypeGlyphs.get(`${fontId >>> 0}:${glyphId >>> 0}`);
      if (!g) return 0;
      const reqBytes = g.w * g.h * (g.isRgba ? 4 : 1);
      const dv = new DataView(buffer);
      const o = outInfoPtr >>> 0;
      dv.setUint32(o + 0, g.w >>> 0, true);
      dv.setUint32(o + 4, g.h >>> 0, true);
      dv.setInt32(o + 8, g.bx | 0, true);
      dv.setInt32(o + 12, g.by | 0, true);
      dv.setFloat32(o + 16, g.advanceX ?? g.w, true);
      dv.setUint32(o + 20, g.isRgba ? 1 : 0, true);
      dv.setUint32(o + 24, reqBytes >>> 0, true);
      dv.setUint32(o + 28, (g.actualRasterPx ?? 0) >>> 0, true);
      // Match real C++ (font_metrics.cpp:497-499):
      // outBuf == 0 is a size query returning 1; outBuf != 0 with outCap < reqBytes returns 0!
      if (!outBuf) return 1;
      if ((outCap >>> 0) < reqBytes) return 0;
      new Uint8Array(buffer).set(g.pixels.subarray(0, reqBytes), outBuf >>> 0);
      return 1;
    },
  };

  return {
    exports,
    memory,
    state,
    setDrawCommands,
    registerFontPath,
    registerTextureInfo,
    registerFreeTypeGlyph,
    bindHostImports(imp) { hostImports = imp; },
    writeCString,
  };
}
