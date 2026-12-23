// SPDX-License-Identifier: MIT
/**
 * Zero-dependency WebGL2 `DongDrawList` Instanced Renderer.
 *
 * Renders all 11 2D `dong_draw_cmd_t` command types (`RECT`, `ROUNDED_RECT` filled & stroked,
 * `SHADOW` SDF blur, `GRADIENT` linear multi-stop, `CONIC_GRADIENT`, `IMAGE` with UV/tint &
 * async `createImageBitmap` cache, `TEXT` sharing a single 2048x2048 dynamic glyph atlas for
 * both Canvas2D host system glyphs and FreeType `dong_engine_rasterize_glyph_bitmap` glyphs,
 * `CLIP_PUSH`/`CLIP_POP` via `gl.scissor` + Stencil Buffer for rounded clips,
 * `LAYER_PUSH`/`LAYER_POP` via pooled offscreen FBOs, and `HOST_VIEW` callback).
 *
 * Supports standalone full-canvas mode AND external WebGL2 HUD overlay mode (`overlayMode: true`)
 * with complete GL state save/restore for compositing over Three.js / Babylon.js / Cocos.
 */

import {
  DONG_DRAW_CMD,
  DONG_DRAW_FLAG,
  EXPECTED_DRAWLIST_LAYOUT,
  readDrawListCommands,
} from "./dong-host.mjs";

const ATLAS_SIZE = 2048;
const MAX_BATCH_INSTANCES = 4096;
const INSTANCE_FLOATS = 20; // rect(4) + color(4) + uv(4) + params(4) + radii(4)
const INSTANCE_STRIDE = INSTANCE_FLOATS * 4;
const MAX_GRADIENT_STOPS = 16;

const MODE_RECT = 0;
const MODE_ROUNDED = 1;
const MODE_SHADOW = 2;
const MODE_IMAGE = 3;
const MODE_TEXT_ALPHA = 4;
const MODE_TEXT_COLOR = 5;
const MODE_STENCIL_MASK = 6;
const MODE_INSET_SHADOW = 7;

export const IDENTITY_TRANSFORM = Object.freeze([1, 0, 0, 1, 0, 0]);

/**
 * Computes up to 9 destination quads and source UV sub-rects for a `NINE_SLICE` draw command,
 * preserving unstretched corners while stretching edge and center cells.
 *
 * @param {{ x: number, y: number, width: number, height: number }} rect
 * @param {ArrayLike<number>} uv `[u0, v0, u1, v1]`
 * @param {ArrayLike<number>} sliceUv `[top, right, bottom, left]` fractions in `[0, 1]`
 * @param {ArrayLike<number>} borderPx `[top, right, bottom, left]` destination widths in px
 * @returns {Array<{ x: number, y: number, width: number, height: number, u0: number, v0: number, u1: number, v1: number }>}
 */
export function computeNineSliceQuads(rect, uv, sliceUv, borderPx) {
  const rw = rect.width;
  const rh = rect.height;
  if (rw <= 0 || rh <= 0) return [];
  const emptyUv = !uv || (uv[0] === 0 && uv[1] === 0 && uv[2] === 0 && uv[3] === 0);
  const u0 = emptyUv ? 0 : uv[0];
  const v0 = emptyUv ? 0 : uv[1];
  const u1 = emptyUv ? 1 : uv[2];
  const v1 = emptyUv ? 1 : uv[3];
  const du = u1 - u0;
  const dv = v1 - v0;

  let st = Math.max(0, Math.min(1, sliceUv?.[0] || 0));
  let sr = Math.max(0, Math.min(1, sliceUv?.[1] || 0));
  let sb = Math.max(0, Math.min(1, sliceUv?.[2] || 0));
  let sl = Math.max(0, Math.min(1, sliceUv?.[3] || 0));
  if (sl + sr > 1) {
    const inv = 1 / (sl + sr);
    sl *= inv;
    sr *= inv;
  }
  if (st + sb > 1) {
    const inv = 1 / (st + sb);
    st *= inv;
    sb *= inv;
  }

  let wt = Math.max(0, borderPx?.[0] || 0);
  let wr = Math.max(0, borderPx?.[1] || 0);
  let wb = Math.max(0, borderPx?.[2] || 0);
  let wl = Math.max(0, borderPx?.[3] || 0);
  if (wl + wr > rw) {
    const inv = rw / (wl + wr);
    wl *= inv;
    wr *= inv;
  }
  if (wt + wb > rh) {
    const inv = rh / (wt + wb);
    wt *= inv;
    wb *= inv;
  }

  const xs = [rect.x, rect.x + wl, rect.x + rw - wr, rect.x + rw];
  const ys = [rect.y, rect.y + wt, rect.y + rh - wb, rect.y + rh];
  const us = [u0, u0 + du * sl, u1 - du * sr, u1];
  const vs = [v0, v0 + dv * st, v1 - dv * sb, v1];
  const quads = [];
  for (let row = 0; row < 3; row += 1) {
    const qh = ys[row + 1] - ys[row];
    const svSpan = vs[row + 1] - vs[row];
    if (qh <= 1e-4 || svSpan <= 1e-6) continue;
    for (let col = 0; col < 3; col += 1) {
      const qw = xs[col + 1] - xs[col];
      const suSpan = us[col + 1] - us[col];
      if (qw <= 1e-4 || suSpan <= 1e-6) continue;
      quads.push({
        x: xs[col],
        y: ys[row],
        width: qw,
        height: qh,
        u0: us[col],
        v0: vs[row],
        u1: us[col + 1],
        v1: vs[row + 1],
      });
    }
  }
  return quads;
}

/**
 * Multiplies two 2D affine matrices `[a, b, c, d, tx, ty]` (`parent * local`).
 * Maps point `(x, y)` to `(a*x + c*y + tx, b*x + d*y + ty)`.
 * @param {ArrayLike<number>} parent
 * @param {ArrayLike<number>} local
 * @returns {[number, number, number, number, number, number]}
 */
export function multiplyTransform2d(parent, local) {
  const pa = parent[0], pb = parent[1], pc = parent[2], pd = parent[3], ptx = parent[4], pty = parent[5];
  const la = local[0], lb = local[1], lc = local[2], ld = local[3], ltx = local[4], lty = local[5];
  return [
    pa * la + pc * lb,
    pb * la + pd * lb,
    pa * lc + pc * ld,
    pb * lc + pd * ld,
    pa * ltx + pc * lty + ptx,
    pb * ltx + pd * lty + pty,
  ];
}

/**
 * Returns the axis-aligned bounding box of `rect` transformed by 2D affine matrix `m`.
 * @param {{ x: number, y: number, width: number, height: number }} rect
 * @param {ArrayLike<number>} m
 * @returns {{ x: number, y: number, width: number, height: number }}
 */
export function transformRectAabb(rect, m) {
  const x0 = rect.x;
  const y0 = rect.y;
  const x1 = rect.x + rect.width;
  const y1 = rect.y + rect.height;
  const a = m[0], b = m[1], c = m[2], d = m[3], tx = m[4], ty = m[5];
  const px0 = a * x0 + c * y0 + tx, py0 = b * x0 + d * y0 + ty;
  const px1 = a * x1 + c * y0 + tx, py1 = b * x1 + d * y0 + ty;
  const px2 = a * x0 + c * y1 + tx, py2 = b * x0 + d * y1 + ty;
  const px3 = a * x1 + c * y1 + tx, py3 = b * x1 + d * y1 + ty;
  const minX = Math.min(px0, px1, px2, px3);
  const maxX = Math.max(px0, px1, px2, px3);
  const minY = Math.min(py0, py1, py2, py3);
  const maxY = Math.max(py0, py1, py2, py3);
  return { x: minX, y: minY, width: Math.max(0, maxX - minX), height: Math.max(0, maxY - minY) };
}

const UBER_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec2 a_corner;
layout(location = 1) in vec4 a_rect;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec4 a_uv;
layout(location = 4) in vec4 a_params;
layout(location = 5) in vec4 a_radii;
uniform vec2 u_viewport;
uniform vec4 u_xform0;
uniform vec2 u_xform1;
out vec2 v_local;
out vec2 v_uv;
out vec4 v_rect;
out vec4 v_color;
out vec4 v_params;
out vec4 v_radii;
void main() {
  vec2 lp = a_rect.xy + a_corner * a_rect.zw;
  vec2 pos = vec2(
    u_xform0.x * lp.x + u_xform0.z * lp.y + u_xform1.x,
    u_xform0.y * lp.x + u_xform0.w * lp.y + u_xform1.y
  );
  vec2 ndc = vec2((pos.x / max(u_viewport.x, 1.0)) * 2.0 - 1.0,
                  1.0 - (pos.y / max(u_viewport.y, 1.0)) * 2.0);
  gl_Position = vec4(ndc, 0.0, 1.0);
  v_local = a_corner;
  v_uv = mix(a_uv.xy, a_uv.zw, a_corner);
  v_rect = a_rect;
  v_color = a_color;
  v_params = a_params;
  v_radii = a_radii;
}`;

const UBER_FS = `#version 300 es
precision highp float;
uniform sampler2D u_tex;
in vec2 v_local;
in vec2 v_uv;
in vec4 v_rect;
in vec4 v_color;
in vec4 v_params;
in vec4 v_radii;
out vec4 fragColor;
float roundedBoxSdf4(vec2 p, vec2 size, vec4 radii) {
  vec2 halfSize = max(size * 0.5, vec2(0.001));
  float r = (p.x > 0.0)
    ? ((p.y > 0.0) ? radii.z : radii.y)
    : ((p.y > 0.0) ? radii.w : radii.x);
  r = clamp(r, 0.0, min(halfSize.x, halfSize.y));
  vec2 q = abs(p) - (halfSize - vec2(r));
  return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}
void main() {
  int mode = int(v_params.x + 0.5);
  if (mode == 0) {
    fragColor = v_color;
  } else if (mode == 1) {
    vec2 p = (v_local - 0.5) * v_rect.zw;
    float dist = roundedBoxSdf4(p, v_rect.zw, v_radii);
    float aa = max(fwidth(dist), 1e-4);
    float outerA = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
    float a = outerA;
    float stroke = v_params.z;
    if (stroke > 0.0) {
      float innerA = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist + stroke);
      a = clamp(outerA - innerA, 0.0, 1.0);
      int borderStyle = int(v_params.w + 0.5);
      if (borderStyle > 0 && a > 0.0) {
        vec2 rectSize = max(v_rect.zw, vec2(1.0));
        vec2 halfSize = rectSize * 0.5;
        float totalPerim = max(2.0 * (rectSize.x + rectSize.y), 1.0);
        float dxEdge = halfSize.x - abs(p.x);
        float dyEdge = halfSize.y - abs(p.y);
        float s = 0.0;
        if (dyEdge <= dxEdge) {
          s = (p.y <= 0.0) ? (p.x + halfSize.x) : (rectSize.x + rectSize.y + (halfSize.x - p.x));
        } else {
          s = (p.x >= 0.0) ? (rectSize.x + (p.y + halfSize.y)) : (2.0 * rectSize.x + rectSize.y + (halfSize.y - p.y));
        }
        if (borderStyle == 1) {
          float nomPeriod = max(stroke * 5.0, 7.0);
          float segs = max(floor(totalPerim / nomPeriod + 0.5), 4.0);
          float period = totalPerim / segs;
          float dashW = period * 0.6;
          float phase = fract(s / period) * period;
          float dDash = (phase <= dashW) ? max(-phase, phase - dashW) : min(phase - dashW, period - phase);
          a *= clamp(0.5 - dDash / max(aa, 1.0), 0.0, 1.0);
        } else {
          float nomPeriod = max(stroke * 2.1, 3.0);
          float segs = max(floor(totalPerim / nomPeriod + 0.5), 4.0);
          float period = totalPerim / segs;
          float phase = (fract(s / period) - 0.5) * period;
          float radial = dist + stroke * 0.5;
          float dotDist = length(vec2(phase, radial)) - stroke * 0.48;
          a *= clamp(0.5 - dotDist / max(aa, 0.75), 0.0, 1.0);
        }
      }
    }
    fragColor = vec4(v_color.rgb, v_color.a * a);
  } else if (mode == 2) {
    vec2 totalSize = v_rect.zw;
    vec2 boxSize = max(totalSize - vec2(v_params.w * 2.0), vec2(0.001));
    vec2 p = (v_local - 0.5) * totalSize;
    float dist = roundedBoxSdf4(p, boxSize, v_radii);
    float sigma = max(v_params.z * 0.6, 0.5);
    float a = 1.0 - smoothstep(-sigma, sigma * 2.0, dist);
    fragColor = vec4(v_color.rgb, v_color.a * a);
  } else if (mode == 7) {
    vec2 p = (v_local - 0.5) * v_rect.zw;
    float dist = roundedBoxSdf4(p, v_rect.zw, v_radii);
    if (dist > 0.0) discard;
    float sigma = max(v_params.z * 0.6, 0.5);
    float innerEdge = smoothstep(-sigma * 2.0, sigma * 0.25, dist + v_params.w);
    fragColor = vec4(v_color.rgb, v_color.a * innerEdge);
  } else if (mode == 3) {
    vec4 s = texture(u_tex, v_uv);
    float mask = 1.0;
    if (max(max(v_radii.x, v_radii.y), max(v_radii.z, v_radii.w)) > 0.25) {
      vec2 p = (v_local - 0.5) * v_rect.zw;
      float dist = roundedBoxSdf4(p, v_rect.zw, v_radii);
      float aa = max(fwidth(dist), 1e-4);
      mask = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
    }
    vec4 col = vec4(s.rgb * v_color.rgb, s.a * v_color.a);
    fragColor = (v_params.y > 0.5) ? (col * mask) : vec4(col.rgb, col.a * mask);
  } else if (mode == 4) {
    float a = texture(u_tex, v_uv).a;
    fragColor = vec4(v_color.rgb, v_color.a * a);
  } else if (mode == 5) {
    vec4 s = texture(u_tex, v_uv);
    fragColor = vec4(s.rgb, s.a * v_color.a);
  } else {
    vec2 p = (v_local - 0.5) * v_rect.zw;
    float dist = roundedBoxSdf4(p, v_rect.zw, v_radii);
    if (dist > 0.0) discard;
    fragColor = vec4(0.0);
  }
}`;

const GRADIENT_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec2 a_corner;
uniform vec2 u_viewport;
uniform vec4 u_rect;
uniform vec4 u_xform0;
uniform vec2 u_xform1;
out vec2 v_local;
void main() {
  vec2 lp = u_rect.xy + a_corner * u_rect.zw;
  vec2 pos = vec2(
    u_xform0.x * lp.x + u_xform0.z * lp.y + u_xform1.x,
    u_xform0.y * lp.x + u_xform0.w * lp.y + u_xform1.y
  );
  vec2 ndc = vec2((pos.x / max(u_viewport.x, 1.0)) * 2.0 - 1.0,
                  1.0 - (pos.y / max(u_viewport.y, 1.0)) * 2.0);
  gl_Position = vec4(ndc, 0.0, 1.0);
  v_local = a_corner;
}`;

const GRADIENT_FS = `#version 300 es
precision highp float;
uniform vec4 u_rect;
uniform vec4 u_radii;
uniform float u_angle;
uniform vec4 u_gradParams;
uniform int u_kind;
uniform int u_repeating;
uniform int u_stopCount;
uniform float u_stopPos[${MAX_GRADIENT_STOPS}];
uniform vec4 u_stopColors[${MAX_GRADIENT_STOPS}];
in vec2 v_local;
out vec4 fragColor;
vec4 sampleStops(float t) {
  if (u_stopCount <= 0) return vec4(0.0);
  if (u_repeating != 0 && u_stopCount >= 2) {
    float span = max(1e-4, u_stopPos[u_stopCount - 1] - u_stopPos[0]);
    t = u_stopPos[0] + mod(t - u_stopPos[0], span);
  }
  if (u_stopCount == 1 || t <= u_stopPos[0]) return u_stopColors[0];
  for (int i = 0; i < ${MAX_GRADIENT_STOPS - 1}; i++) {
    if (i + 1 >= u_stopCount) break;
    float p0 = u_stopPos[i];
    float p1 = u_stopPos[i + 1];
    if (t <= p1) {
      float f = clamp((t - p0) / max(1e-5, p1 - p0), 0.0, 1.0);
      return mix(u_stopColors[i], u_stopColors[i + 1], f);
    }
  }
  return u_stopColors[u_stopCount - 1];
}
void main() {
  vec2 size = max(u_rect.zw, vec2(0.001));
  vec2 p = (v_local - 0.5) * size;
  float t = 0.0;
  if (u_kind == 0) {
    float rad = radians(u_angle);
    vec2 dir = vec2(sin(rad), -cos(rad));
    float halfProj = 0.5 * (abs(dir.x) * size.x + abs(dir.y) * size.y);
    t = (dot(p, dir) + halfProj) / max(1e-4, halfProj * 2.0);
    if (u_repeating == 0) t = clamp(t, 0.0, 1.0);
  } else if (u_kind == 1) {
    vec2 center = u_gradParams.xy;
    vec2 rad = max(u_gradParams.zw, vec2(1e-4));
    vec2 d = (v_local - center) / rad;
    t = length(d);
    if (u_repeating == 0) t = clamp(t, 0.0, 1.0);
  } else {
    vec2 cp = (v_local - u_gradParams.xy) * size;
    float startRad = radians(u_angle - 90.0);
    float ang = atan(cp.y, cp.x) - startRad;
    t = fract(ang / 6.28318530718);
  }
  vec4 col = sampleStops(t);
  if (max(max(u_radii.x, u_radii.y), max(u_radii.z, u_radii.w)) > 0.25) {
    vec2 halfSize = size * 0.5;
    float r = (p.x > 0.0)
      ? ((p.y > 0.0) ? u_radii.z : u_radii.y)
      : ((p.y > 0.0) ? u_radii.w : u_radii.x);
    r = clamp(r, 0.0, min(halfSize.x, halfSize.y));
    vec2 q = abs(p) - (halfSize - vec2(r));
    float dist = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
    float aa = max(fwidth(dist), 1e-4);
    col.a *= 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
  }
  fragColor = col;
}`;

const BACKDROP_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec2 a_corner;
uniform vec2 u_viewport;
uniform vec4 u_rect;
uniform vec4 u_uvRect;
uniform vec4 u_xform0;
uniform vec2 u_xform1;
out vec2 v_local;
out vec2 v_uv;
void main() {
  vec2 lp = u_rect.xy + a_corner * u_rect.zw;
  vec2 pos = vec2(
    u_xform0.x * lp.x + u_xform0.z * lp.y + u_xform1.x,
    u_xform0.y * lp.x + u_xform0.w * lp.y + u_xform1.y
  );
  vec2 ndc = vec2((pos.x / max(u_viewport.x, 1.0)) * 2.0 - 1.0,
                  1.0 - (pos.y / max(u_viewport.y, 1.0)) * 2.0);
  gl_Position = vec4(ndc, 0.0, 1.0);
  v_local = a_corner;
  v_uv = mix(u_uvRect.xy, u_uvRect.zw, a_corner);
}`;

const BACKDROP_FS = `#version 300 es
precision highp float;
uniform sampler2D u_tex;
uniform vec4 u_rect;
uniform vec4 u_radii;
uniform vec2 u_step;
uniform float u_opacity;
uniform int u_useColorMtx;
uniform vec4 u_colorRow0;
uniform vec4 u_colorRow1;
uniform vec4 u_colorRow2;
uniform vec4 u_colorOffset;
in vec2 v_local;
in vec2 v_uv;
out vec4 fragColor;
float roundedBoxSdf4(vec2 p, vec2 size, vec4 radii) {
  vec2 halfSize = max(size * 0.5, vec2(0.001));
  float r = (p.x > 0.0)
    ? ((p.y > 0.0) ? radii.z : radii.y)
    : ((p.y > 0.0) ? radii.w : radii.x);
  r = clamp(r, 0.0, min(halfSize.x, halfSize.y));
  vec2 q = abs(p) - (halfSize - vec2(r));
  return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}
void main() {
  vec4 acc;
  if (length(u_step) > 1e-6) {
    acc = texture(u_tex, v_uv) * 0.227027;
    acc += texture(u_tex, v_uv + u_step * 1.384615) * 0.316216;
    acc += texture(u_tex, v_uv - u_step * 1.384615) * 0.316216;
    acc += texture(u_tex, v_uv + u_step * 3.230769) * 0.070270;
    acc += texture(u_tex, v_uv - u_step * 3.230769) * 0.070270;
  } else {
    acc = texture(u_tex, v_uv);
  }
  if (u_useColorMtx != 0) {
    vec3 rgb = vec3(
      dot(acc.rgb, u_colorRow0.rgb) + u_colorOffset.r * acc.a,
      dot(acc.rgb, u_colorRow1.rgb) + u_colorOffset.g * acc.a,
      dot(acc.rgb, u_colorRow2.rgb) + u_colorOffset.b * acc.a
    );
    acc.rgb = clamp(rgb, 0.0, acc.a);
  }
  float mask = 1.0;
  if (max(max(u_radii.x, u_radii.y), max(u_radii.z, u_radii.w)) > 0.25) {
    vec2 p = (v_local - 0.5) * u_rect.zw;
    float dist = roundedBoxSdf4(p, u_rect.zw, u_radii);
    float aa = max(fwidth(dist), 1e-4);
    mask = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, dist);
  }
  fragColor = vec4(acc.rgb, acc.a) * (u_opacity * mask);
}`;

function compileProgram(gl, vsSrc, fsSrc) {
  const vs = gl.createShader(gl.VERTEX_SHADER);
  gl.shaderSource(vs, vsSrc);
  gl.compileShader(vs);
  if (gl.getShaderParameter(vs, gl.COMPILE_STATUS) === false) {
    const log = gl.getShaderInfoLog(vs);
    gl.deleteShader(vs);
    throw new Error(`WebGL2 vertex shader error: ${log}`);
  }
  const fs = gl.createShader(gl.FRAGMENT_SHADER);
  gl.shaderSource(fs, fsSrc);
  gl.compileShader(fs);
  if (gl.getShaderParameter(fs, gl.COMPILE_STATUS) === false) {
    const log = gl.getShaderInfoLog(fs);
    gl.deleteShader(vs);
    gl.deleteShader(fs);
    throw new Error(`WebGL2 fragment shader error: ${log}`);
  }
  const prog = gl.createProgram();
  gl.attachShader(prog, vs);
  gl.attachShader(prog, fs);
  gl.linkProgram(prog);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (gl.getProgramParameter(prog, gl.LINK_STATUS) === false) {
    const log = gl.getProgramInfoLog(prog);
    gl.deleteProgram(prog);
    throw new Error(`WebGL2 program link error: ${log}`);
  }
  return prog;
}

/**
 * Simple shelf packer for the shared 2048x2048 dynamic RGBA8 glyph atlas.
 */
export class ShelfAtlas {
  constructor(size = ATLAS_SIZE) {
    this.size = size;
    this.cursorX = 1;
    this.cursorY = 1;
    this.shelfH = 0;
    this.entries = new Map();
    this.generation = 1;
  }

  reset() {
    this.cursorX = 1;
    this.cursorY = 1;
    this.shelfH = 0;
    this.entries.clear();
    this.generation += 1;
  }

  /**
   * Allocates a `(w, h)` slot with 1px gutter. Returns `null` only if larger than atlas.
   * @param {number} w
   * @param {number} h
   * @returns {{ x: number, y: number, reset: boolean } | null}
   */
  allocate(w, h) {
    if (w <= 0 || h <= 0 || w + 2 > this.size || h + 2 > this.size) return null;
    let didReset = false;
    if (this.cursorX + w + 1 > this.size) {
      this.cursorX = 1;
      this.cursorY += this.shelfH + 1;
      this.shelfH = 0;
    }
    if (this.cursorY + h + 1 > this.size) {
      this.reset();
      didReset = true;
    }
    const x = this.cursorX;
    const y = this.cursorY;
    this.cursorX += w + 1;
    if (h > this.shelfH) this.shelfH = h;
    return { x, y, reset: didReset };
  }
}

function intersectRect(a, b) {
  const x0 = Math.max(a.x, b.x);
  const y0 = Math.max(a.y, b.y);
  const x1 = Math.min(a.x + a.width, b.x + b.width);
  const y1 = Math.min(a.y + a.height, b.y + b.height);
  return { x: x0, y: y0, width: Math.max(0, x1 - x0), height: Math.max(0, y1 - y0) };
}

export class WebGL2DrawListRenderer {
  /**
   * @param {WebGL2RenderingContext} gl
   * @param {object} [options]
   * @param {boolean} [options.overlayMode]
   * @param {[number, number, number, number] | null} [options.clearColor]
   * @param {number} [options.dpr]
   * @param {import("./text-provider.mjs").TextProvider | null} [options.textProvider]
   * @param {((path: string) => Uint8Array | null) | null} [options.readVfsFile]
   * @param {typeof fetch | null} [options.fetch]
   * @param {((blob: Blob) => Promise<any>) | null} [options.createImageBitmap]
   * @param {((info: { hostViewId: number, rect: { x: number, y: number, width: number, height: number }, opacity: number, gl: WebGL2RenderingContext }) => void) | null} [options.onHostView]
   * @param {() => void} [options.onAssetLoaded]
   * @param {Readonly<typeof EXPECTED_DRAWLIST_LAYOUT>} [options.layout]
   */
  constructor(gl, options = {}) {
    if (!gl) throw new Error("WebGL2DrawListRenderer requires a WebGL2RenderingContext");
    this.gl = gl;
    this.overlayMode = options.overlayMode === true;
    this.clearColor = options.clearColor !== undefined ? options.clearColor : (this.overlayMode ? null : [0, 0, 0, 0]);
    this.dpr = Math.max(1, Number(options.dpr) || 1);
    this.textProvider = options.textProvider || null;
    this._readVfsFile = options.readVfsFile || null;
    this._fetch = options.fetch !== undefined ? options.fetch : (typeof fetch === "function" ? fetch : null);
    this._createImageBitmap = options.createImageBitmap !== undefined
      ? options.createImageBitmap
      : (typeof options.env?.createImageBitmap === "function"
        ? options.env.createImageBitmap
        : (typeof createImageBitmap === "function" ? createImageBitmap : null));
    this.onHostView = options.onHostView || null;
    this.onAssetLoaded = options.onAssetLoaded || null;
    this.layout = options.layout || EXPECTED_DRAWLIST_LAYOUT;

    this._instanceData = new Float32Array(MAX_BATCH_INSTANCES * INSTANCE_FLOATS);
    this._instanceCount = 0;
    this._batchTexture = null;
    this._batchPremul = false;
    this._stopPosBuf = new Float32Array(MAX_GRADIENT_STOPS);
    this._stopColorBuf = new Float32Array(MAX_GRADIENT_STOPS * 4);

    this.atlas = new ShelfAtlas(ATLAS_SIZE);
    this._fontPathCache = new Map();
    /** @type {Map<number, { sourcePath: string, texture: WebGLTexture | null, width: number, height: number, loading: boolean }>} */
    this._imageCache = new Map();
    /** @type {Map<number, { source: any, texture: WebGLTexture | null, width: number, height: number, lastTime: number, isExternalTex: boolean }>} */
    this._videoCache = new Map();
    /** @type {Array<{ fbo: WebGLFramebuffer, tex: WebGLTexture, depthStencil: WebGLRenderbuffer, width: number, height: number, inUse: boolean }>} */
    this._fboPool = [];
    this._rasterScratchCap = 65536;
    this._rasterScratchPtr = 0;
    this._rasterInfoPtr = 0;
    this._texInfoPtr = 0;

    this._viewportW = 1;
    this._viewportH = 1;
    this._physW = 1;
    this._physH = 1;
    this._activeFbo = null;
    this._clipStack = [];
    this._layerStack = [];
    this._currentTransform = IDENTITY_TRANSFORM;
    this._stencilDepth = 0;
    this._docGen = 0;
    this._lastFboW = 0;
    this._lastFboH = 0;
    this._disposed = false;

    this.lastFrameStats = {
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

    this._initGlResources();
  }

  _initGlResources() {
    const gl = this.gl;
    const saved = this.overlayMode ? this._saveGlState() : null;
    try {
      this._uberProg = compileProgram(gl, UBER_VS, UBER_FS);
      this._uberViewportLoc = gl.getUniformLocation(this._uberProg, "u_viewport");
      this._uberTexLoc = gl.getUniformLocation(this._uberProg, "u_tex");
      this._uberXform0Loc = gl.getUniformLocation(this._uberProg, "u_xform0");
      this._uberXform1Loc = gl.getUniformLocation(this._uberProg, "u_xform1");

      this._gradProg = compileProgram(gl, GRADIENT_VS, GRADIENT_FS);
      this._gradLocs = {
        viewport: gl.getUniformLocation(this._gradProg, "u_viewport"),
        xform0: gl.getUniformLocation(this._gradProg, "u_xform0"),
        xform1: gl.getUniformLocation(this._gradProg, "u_xform1"),
        rect: gl.getUniformLocation(this._gradProg, "u_rect"),
        radii: gl.getUniformLocation(this._gradProg, "u_radii"),
        angle: gl.getUniformLocation(this._gradProg, "u_angle"),
        gradParams: gl.getUniformLocation(this._gradProg, "u_gradParams"),
        kind: gl.getUniformLocation(this._gradProg, "u_kind"),
        repeating: gl.getUniformLocation(this._gradProg, "u_repeating"),
        stopCount: gl.getUniformLocation(this._gradProg, "u_stopCount"),
        stopPos: gl.getUniformLocation(this._gradProg, "u_stopPos"),
        stopColors: gl.getUniformLocation(this._gradProg, "u_stopColors"),
      };

      this._backdropProg = compileProgram(gl, BACKDROP_VS, BACKDROP_FS);
      this._backdropLocs = {
        viewport: gl.getUniformLocation(this._backdropProg, "u_viewport"),
        rect: gl.getUniformLocation(this._backdropProg, "u_rect"),
        uvRect: gl.getUniformLocation(this._backdropProg, "u_uvRect"),
        xform0: gl.getUniformLocation(this._backdropProg, "u_xform0"),
        xform1: gl.getUniformLocation(this._backdropProg, "u_xform1"),
        tex: gl.getUniformLocation(this._backdropProg, "u_tex"),
        radii: gl.getUniformLocation(this._backdropProg, "u_radii"),
        step: gl.getUniformLocation(this._backdropProg, "u_step"),
        opacity: gl.getUniformLocation(this._backdropProg, "u_opacity"),
        useColorMtx: gl.getUniformLocation(this._backdropProg, "u_useColorMtx"),
        colorRow0: gl.getUniformLocation(this._backdropProg, "u_colorRow0"),
        colorRow1: gl.getUniformLocation(this._backdropProg, "u_colorRow1"),
        colorRow2: gl.getUniformLocation(this._backdropProg, "u_colorRow2"),
        colorOffset: gl.getUniformLocation(this._backdropProg, "u_colorOffset"),
      };

      this._quadVbo = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, this._quadVbo);
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STATIC_DRAW);

      this._instanceVbo = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, this._instanceVbo);
      gl.bufferData(gl.ARRAY_BUFFER, this._instanceData.byteLength, gl.DYNAMIC_DRAW);

      this._uberVao = gl.createVertexArray();
      gl.bindVertexArray(this._uberVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this._quadVbo);
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
      gl.vertexAttribDivisor(0, 0);

      gl.bindBuffer(gl.ARRAY_BUFFER, this._instanceVbo);
      for (let loc = 1; loc <= 5; loc += 1) {
        gl.enableVertexAttribArray(loc);
        gl.vertexAttribPointer(loc, 4, gl.FLOAT, false, INSTANCE_STRIDE, (loc - 1) * 16);
        gl.vertexAttribDivisor(loc, 1);
      }

      this._gradVao = gl.createVertexArray();
      gl.bindVertexArray(this._gradVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this._quadVbo);
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
      gl.bindVertexArray(null);

      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      if (gl.UNPACK_FLIP_Y_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, 0);
      if (gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, 0);

      // 1x1 white fallback texture for solid/SDF draws.
      this._whiteTex = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, this._whiteTex);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([255, 255, 255, 255]));
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);

      // Shared 2048x2048 RGBA8 dynamic glyph atlas (Canvas2D host glyphs + FreeType alpha8/RGBA8 glyphs).
      this._atlasTex = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, this._atlasTex);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, ATLAS_SIZE, ATLAS_SIZE, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
      gl.bindTexture(gl.TEXTURE_2D, null);
    } finally {
      if (saved) this._restoreGlState(saved);
    }
  }

  _saveGlState() {
    const gl = this.gl;
    const activeTex = gl.getParameter(gl.ACTIVE_TEXTURE);
    const activeTex2d = gl.getParameter(gl.TEXTURE_BINDING_2D);
    gl.activeTexture(gl.TEXTURE0);
    const tex0 = gl.getParameter(gl.TEXTURE_BINDING_2D);
    gl.activeTexture(activeTex);
    return {
      program: gl.getParameter(gl.CURRENT_PROGRAM),
      vao: gl.getParameter(gl.VERTEX_ARRAY_BINDING),
      arrayBuffer: gl.getParameter(gl.ARRAY_BUFFER_BINDING),
      framebuffer: gl.getParameter(gl.FRAMEBUFFER_BINDING),
      renderbuffer: gl.RENDERBUFFER_BINDING !== undefined ? gl.getParameter(gl.RENDERBUFFER_BINDING) : null,
      activeTex,
      activeTex2d,
      tex0,
      viewport: gl.getParameter(gl.VIEWPORT),
      scissorBox: gl.getParameter(gl.SCISSOR_BOX),
      colorMask: gl.getParameter(gl.COLOR_WRITEMASK),
      colorClearValue: gl.COLOR_CLEAR_VALUE !== undefined ? gl.getParameter(gl.COLOR_CLEAR_VALUE) : null,
      stencilClearValue: gl.STENCIL_CLEAR_VALUE !== undefined ? gl.getParameter(gl.STENCIL_CLEAR_VALUE) : 0,
      blend: gl.isEnabled(gl.BLEND),
      scissorTest: gl.isEnabled(gl.SCISSOR_TEST),
      stencilTest: gl.isEnabled(gl.STENCIL_TEST),
      depthTest: gl.isEnabled(gl.DEPTH_TEST),
      cullFace: gl.isEnabled(gl.CULL_FACE),
      blendSrcRgb: gl.getParameter(gl.BLEND_SRC_RGB),
      blendDstRgb: gl.getParameter(gl.BLEND_DST_RGB),
      blendSrcAlpha: gl.getParameter(gl.BLEND_SRC_ALPHA),
      blendDstAlpha: gl.getParameter(gl.BLEND_DST_ALPHA),
      blendEqRgb: gl.getParameter(gl.BLEND_EQUATION_RGB),
      blendEqAlpha: gl.getParameter(gl.BLEND_EQUATION_ALPHA),
      stencilFunc: gl.getParameter(gl.STENCIL_FUNC),
      stencilRef: gl.getParameter(gl.STENCIL_REF),
      stencilValueMask: gl.getParameter(gl.STENCIL_VALUE_MASK),
      stencilWriteMask: gl.getParameter(gl.STENCIL_WRITEMASK),
      stencilFail: gl.getParameter(gl.STENCIL_FAIL),
      stencilPassDepthFail: gl.getParameter(gl.STENCIL_PASS_DEPTH_FAIL),
      stencilPassDepthPass: gl.getParameter(gl.STENCIL_PASS_DEPTH_PASS),
      unpackAlignment: gl.getParameter(gl.UNPACK_ALIGNMENT),
      unpackFlipY: gl.UNPACK_FLIP_Y_WEBGL !== undefined ? gl.getParameter(gl.UNPACK_FLIP_Y_WEBGL) : false,
      unpackPremul: gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined ? gl.getParameter(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL) : false,
    };
  }

  _restoreGlState(s) {
    const gl = this.gl;
    gl.bindFramebuffer(gl.FRAMEBUFFER, s.framebuffer);
    if (gl.RENDERBUFFER !== undefined && typeof gl.bindRenderbuffer === "function") {
      gl.bindRenderbuffer(gl.RENDERBUFFER, s.renderbuffer ?? null);
    }
    if (s.viewport) gl.viewport(s.viewport[0], s.viewport[1], s.viewport[2], s.viewport[3]);
    if (s.scissorBox) gl.scissor(s.scissorBox[0], s.scissorBox[1], s.scissorBox[2], s.scissorBox[3]);
    if (s.colorMask) gl.colorMask(s.colorMask[0], s.colorMask[1], s.colorMask[2], s.colorMask[3]);
    if (s.colorClearValue && s.colorClearValue.length >= 4) {
      gl.clearColor(s.colorClearValue[0], s.colorClearValue[1], s.colorClearValue[2], s.colorClearValue[3]);
    }
    if (typeof gl.clearStencil === "function") {
      gl.clearStencil(s.stencilClearValue | 0);
    }

    s.blend ? gl.enable(gl.BLEND) : gl.disable(gl.BLEND);
    s.scissorTest ? gl.enable(gl.SCISSOR_TEST) : gl.disable(gl.SCISSOR_TEST);
    s.stencilTest ? gl.enable(gl.STENCIL_TEST) : gl.disable(gl.STENCIL_TEST);
    s.depthTest ? gl.enable(gl.DEPTH_TEST) : gl.disable(gl.DEPTH_TEST);
    s.cullFace ? gl.enable(gl.CULL_FACE) : gl.disable(gl.CULL_FACE);

    gl.blendFuncSeparate(s.blendSrcRgb, s.blendDstRgb, s.blendSrcAlpha, s.blendDstAlpha);
    gl.blendEquationSeparate(s.blendEqRgb, s.blendEqAlpha);
    gl.stencilFunc(s.stencilFunc, s.stencilRef, s.stencilValueMask);
    gl.stencilMask(s.stencilWriteMask);
    gl.stencilOp(s.stencilFail, s.stencilPassDepthFail, s.stencilPassDepthPass);
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, s.unpackAlignment);
    if (gl.UNPACK_FLIP_Y_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, s.unpackFlipY ? 1 : 0);
    if (gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, s.unpackPremul ? 1 : 0);

    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, s.tex0);
    gl.activeTexture(s.activeTex);
    gl.bindTexture(gl.TEXTURE_2D, s.activeTex2d);
    gl.bindVertexArray(s.vao);
    gl.bindBuffer(gl.ARRAY_BUFFER, s.arrayBuffer);
    gl.useProgram(s.program);
  }

  _queueQuad(texture, x, y, w, h, r, g, b, a, u0, v0, u1, v1, mode, p1, p2, p3, radii = null, premul = false) {
    if (w <= 0 || h <= 0) return;
    const tex = texture || this._whiteTex;
    const isPremul = premul === true;
    if (this._instanceCount > 0 && (this._batchTexture !== tex || this._batchPremul !== isPremul || this._instanceCount >= MAX_BATCH_INSTANCES)) {
      this._flushBatch();
    }
    this._batchTexture = tex;
    this._batchPremul = isPremul;
    const o = this._instanceCount * INSTANCE_FLOATS;
    const d = this._instanceData;
    d[o + 0] = x; d[o + 1] = y; d[o + 2] = w; d[o + 3] = h;
    d[o + 4] = r; d[o + 5] = g; d[o + 6] = b; d[o + 7] = a;
    d[o + 8] = u0; d[o + 9] = v0; d[o + 10] = u1; d[o + 11] = v1;
    d[o + 12] = mode; d[o + 13] = p1; d[o + 14] = p2; d[o + 15] = p3;
    if (radii) {
      d[o + 16] = radii[0]; d[o + 17] = radii[1]; d[o + 18] = radii[2]; d[o + 19] = radii[3];
    } else {
      d[o + 16] = p1; d[o + 17] = p1; d[o + 18] = p1; d[o + 19] = p1;
    }
    this._instanceCount += 1;
    this.lastFrameStats.instancedQuads += 1;
  }

  _flushBatch() {
    if (this._instanceCount === 0) return;
    const gl = this.gl;
    const m = this._currentTransform;
    const isPremul = this._batchPremul;
    if (isPremul) {
      gl.blendFuncSeparate(gl.ONE, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
    }
    gl.useProgram(this._uberProg);
    gl.uniform2f(this._uberViewportLoc, this._viewportW, this._viewportH);
    gl.uniform4f(this._uberXform0Loc, m[0], m[1], m[2], m[3]);
    gl.uniform2f(this._uberXform1Loc, m[4], m[5]);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, this._batchTexture || this._whiteTex);
    gl.uniform1i(this._uberTexLoc, 0);
    gl.bindVertexArray(this._uberVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this._instanceVbo);
    gl.bufferSubData(gl.ARRAY_BUFFER, 0, this._instanceData.subarray(0, this._instanceCount * INSTANCE_FLOATS));
    gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, this._instanceCount);
    if (isPremul) {
      gl.blendFuncSeparate(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
    }
    this.lastFrameStats.drawCalls += 1;
    this._instanceCount = 0;
  }

  _drawGradient(memoryView, cmd, kind) {
    const { rect, radii, radius, gradientAngle, stopCount, stopDataPtr } = cmd;
    if (rect.width <= 0 || rect.height <= 0) return;
    if (!stopDataPtr || stopCount === 0) {
      this._queueQuad(null, rect.x, rect.y, rect.width, rect.height, cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a, 0, 0, 1, 1, radius > 0.25 ? MODE_ROUNDED : MODE_RECT, radius, 0, 0, radii);
      return;
    }
    this._flushBatch();
    const dv = memoryView.dv();
    const count = Math.min(stopCount, MAX_GRADIENT_STOPS);
    const stopSize = this.layout.stopSize;
    for (let i = 0; i < count; i += 1) {
      const sp = stopDataPtr + i * stopSize;
      this._stopPosBuf[i] = dv.getFloat32(sp, true);
      this._stopColorBuf[i * 4 + 0] = dv.getFloat32(sp + 4, true);
      this._stopColorBuf[i * 4 + 1] = dv.getFloat32(sp + 8, true);
      this._stopColorBuf[i * 4 + 2] = dv.getFloat32(sp + 12, true);
      this._stopColorBuf[i * 4 + 3] = dv.getFloat32(sp + 16, true);
    }

    const gl = this.gl;
    const m = this._currentTransform;
    gl.useProgram(this._gradProg);
    gl.uniform2f(this._gradLocs.viewport, this._viewportW, this._viewportH);
    gl.uniform4f(this._gradLocs.xform0, m[0], m[1], m[2], m[3]);
    gl.uniform2f(this._gradLocs.xform1, m[4], m[5]);
    gl.uniform4f(this._gradLocs.rect, rect.x, rect.y, rect.width, rect.height);
    gl.uniform4f(this._gradLocs.radii, radii[0], radii[1], radii[2], radii[3]);
    gl.uniform1f(this._gradLocs.angle, gradientAngle);
    gl.uniform4f(this._gradLocs.gradParams, cmd.gradCx ?? 0.5, cmd.gradCy ?? 0.5, cmd.gradRx ?? 0.5, cmd.gradRy ?? 0.5);
    gl.uniform1i(this._gradLocs.kind, kind);
    gl.uniform1i(this._gradLocs.repeating, (cmd.flags & DONG_DRAW_FLAG.REPEATING) ? 1 : 0);
    gl.uniform1i(this._gradLocs.stopCount, count);
    gl.uniform1fv(this._gradLocs.stopPos, this._stopPosBuf);
    gl.uniform4fv(this._gradLocs.stopColors, this._stopColorBuf);
    gl.bindVertexArray(this._gradVao);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    this.lastFrameStats.drawCalls += 1;
    this.lastFrameStats.gradientDraws += 1;
  }

  _applyScissor(rect) {
    const gl = this.gl;
    if (!rect) {
      gl.disable(gl.SCISSOR_TEST);
      return;
    }
    const sx = Math.max(0, Math.floor(rect.x * this.dpr));
    const syTop = Math.max(0, Math.floor(rect.y * this.dpr));
    const sw = Math.max(0, Math.ceil(rect.width * this.dpr));
    const sh = Math.max(0, Math.ceil(rect.height * this.dpr));
    const syBottom = Math.max(0, this._physH - (syTop + sh));
    gl.enable(gl.SCISSOR_TEST);
    gl.scissor(sx, syBottom, sw, sh);
  }

  _drawStencilMask(rect, radii, op, refVal, maskTransform = this._currentTransform) {
    const gl = this.gl;
    this._flushBatch();
    const prevTransform = this._currentTransform;
    this._currentTransform = maskTransform;
    gl.enable(gl.STENCIL_TEST);
    gl.colorMask(false, false, false, false);
    gl.stencilMask(0xff);
    gl.stencilFunc(gl.EQUAL, refVal, 0xff);
    gl.stencilOp(gl.KEEP, gl.KEEP, op);
    this._queueQuad(null, rect.x, rect.y, rect.width, rect.height, 0, 0, 0, 0, 0, 0, 1, 1, MODE_STENCIL_MASK, 0, 0, 0, radii);
    this._flushBatch();
    this._currentTransform = prevTransform;
    gl.colorMask(true, true, true, true);
    gl.stencilMask(0x00);
  }

  _pushClip(cmd) {
    this._flushBatch();
    const prev = this._clipStack.length > 0 ? this._clipStack[this._clipStack.length - 1].rect : { x: 0, y: 0, width: this._viewportW, height: this._viewportH };
    const maskTransform = [...this._currentTransform];
    const aabb = transformRectAabb(cmd.rect, maskTransform);
    const clipped = intersectRect(prev, aabb);
    const radii = cmd.radii ? [cmd.radii[0], cmd.radii[1], cmd.radii[2], cmd.radii[3]] : [cmd.radius || 0, cmd.radius || 0, cmd.radius || 0, cmd.radius || 0];
    const maxR = Math.max(radii[0], radii[1], radii[2], radii[3]);
    const isRounded = maxR > 0.25;
    this._clipStack.push({ rect: clipped, rawRect: cmd.rect, radii, isRounded, maskTransform });
    if (this._clipStack.length > this.lastFrameStats.clipDepthMax) {
      this.lastFrameStats.clipDepthMax = this._clipStack.length;
    }
    this._applyScissor(clipped);

    if (isRounded) {
      const gl = this.gl;
      if (this._stencilDepth === 0) {
        gl.stencilMask(0xff);
        gl.clearStencil(0);
        gl.clear(gl.STENCIL_BUFFER_BIT);
      }
      this._drawStencilMask(cmd.rect, radii, gl.INCR, this._stencilDepth, maskTransform);
      this._stencilDepth += 1;
      gl.stencilFunc(gl.EQUAL, this._stencilDepth, 0xff);
      gl.stencilOp(gl.KEEP, gl.KEEP, gl.KEEP);
      this.lastFrameStats.stencilClips += 1;
    }
  }

  _popClip() {
    if (this._clipStack.length === 0) return;
    this._flushBatch();
    const popped = this._clipStack.pop();
    const gl = this.gl;
    if (popped.isRounded && this._stencilDepth > 0) {
      this._drawStencilMask(popped.rawRect, popped.radii, gl.DECR, this._stencilDepth, popped.maskTransform);
      this._stencilDepth -= 1;
      if (this._stencilDepth > 0) {
        gl.stencilFunc(gl.EQUAL, this._stencilDepth, 0xff);
        gl.stencilOp(gl.KEEP, gl.KEEP, gl.KEEP);
      } else {
        gl.disable(gl.STENCIL_TEST);
      }
    }
    const top = this._clipStack.length > 0 ? this._clipStack[this._clipStack.length - 1].rect : null;
    this._applyScissor(top);
  }

  _evictStaleFbos(width, height) {
    if (this._lastFboW === width && this._lastFboH === height) return;
    this._lastFboW = width;
    this._lastFboH = height;
    const gl = this.gl;
    const kept = [];
    for (const entry of this._fboPool) {
      if (entry.inUse || (entry.width === width && entry.height === height)) {
        kept.push(entry);
      } else {
        gl.deleteFramebuffer(entry.fbo);
        gl.deleteTexture(entry.tex);
        gl.deleteRenderbuffer(entry.depthStencil);
      }
    }
    this._fboPool = kept;
  }

  _acquireFbo(width, height) {
    const gl = this.gl;
    for (const entry of this._fboPool) {
      if (!entry.inUse && entry.width === width && entry.height === height) {
        entry.inUse = true;
        return entry;
      }
    }
    const fbo = gl.createFramebuffer();
    const tex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, width, height, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);

    const depthStencil = gl.createRenderbuffer();
    gl.bindRenderbuffer(gl.RENDERBUFFER, depthStencil);
    gl.renderbufferStorage(gl.RENDERBUFFER, gl.DEPTH24_STENCIL8, width, height);

    gl.bindFramebuffer(gl.FRAMEBUFFER, fbo);
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);
    gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_STENCIL_ATTACHMENT, gl.RENDERBUFFER, depthStencil);
    gl.bindFramebuffer(gl.FRAMEBUFFER, this._activeFbo);

    const entry = { fbo, tex, depthStencil, width, height, inUse: true };
    this._fboPool.push(entry);
    return entry;
  }

  _pushLayer(cmd) {
    this._flushBatch();
    const gl = this.gl;
    const opacity = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
    const localMat = (cmd.flags & DONG_DRAW_FLAG.HAS_TRANSFORM) && cmd.transform
      ? cmd.transform
      : IDENTITY_TRANSFORM;
    const prevTransform = this._currentTransform;
    const nextTransform = multiplyTransform2d(prevTransform, localMat);
    const useFbo = opacity < 0.999;

    let fboEntry = null;
    const prevFbo = this._activeFbo;
    const prevClipStack = this._clipStack;
    const prevStencilDepth = this._stencilDepth;

    if (useFbo) {
      fboEntry = this._acquireFbo(this._physW, this._physH);
      this._activeFbo = fboEntry.fbo;
      this._clipStack = [];
      this._stencilDepth = 0;

      gl.bindFramebuffer(gl.FRAMEBUFFER, fboEntry.fbo);
      gl.viewport(0, 0, this._physW, this._physH);
      gl.disable(gl.SCISSOR_TEST);
      gl.disable(gl.STENCIL_TEST);
      gl.clearColor(0, 0, 0, 0);
      gl.stencilMask(0xff);
      gl.clearStencil(0);
      gl.clear(gl.COLOR_BUFFER_BIT | gl.STENCIL_BUFFER_BIT);
    }

    this._currentTransform = nextTransform;
    this._layerStack.push({
      useFbo,
      fboEntry,
      opacity,
      prevFbo,
      prevClipStack,
      prevStencilDepth,
      prevTransform,
    });
    this.lastFrameStats.layerCount += 1;
  }

  _popLayer() {
    if (this._layerStack.length === 0) return;
    this._flushBatch();
    const gl = this.gl;
    const layer = this._layerStack.pop();

    if (layer.useFbo && layer.fboEntry) {
      this._activeFbo = layer.prevFbo;
      this._clipStack = layer.prevClipStack;
      this._stencilDepth = layer.prevStencilDepth;

      gl.bindFramebuffer(gl.FRAMEBUFFER, this._activeFbo);
      gl.viewport(0, 0, this._physW, this._physH);
      const topClip = this._clipStack.length > 0 ? this._clipStack[this._clipStack.length - 1].rect : null;
      this._applyScissor(topClip);
      if (this._stencilDepth > 0) {
        gl.enable(gl.STENCIL_TEST);
        gl.stencilFunc(gl.EQUAL, this._stencilDepth, 0xff);
      } else {
        gl.disable(gl.STENCIL_TEST);
      }

      // FBO color attachment holds premultiplied RGB written under (SRC_ALPHA, ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA).
      // Composite in viewport space with identity transform and premultiplied opacity.
      const op = layer.opacity;
      this._currentTransform = IDENTITY_TRANSFORM;
      this._queueQuad(layer.fboEntry.tex, 0, 0, this._viewportW, this._viewportH, op, op, op, op, 0, 1, 1, 0, MODE_IMAGE, 1, 0, 0, [0, 0, 0, 0], true);
      this._flushBatch();
      layer.fboEntry.inUse = false;
    }

    this._currentTransform = layer.prevTransform;
  }

  _ensureScratchBuffers(exports) {
    if (!this._rasterInfoPtr && typeof exports.dong_web_alloc === "function") {
      this._rasterInfoPtr = exports.dong_web_alloc(this.layout.glyphBitmapInfoSize) >>> 0;
      this._texInfoPtr = exports.dong_web_alloc(this.layout.texInfoSize) >>> 0;
      this._rasterScratchPtr = exports.dong_web_alloc(this._rasterScratchCap) >>> 0;
    }
  }

  _uploadAtlasRegion(w, h, rgbaPixels) {
    const slot = this.atlas.allocate(w, h);
    if (!slot) return null;
    if (slot.reset) {
      // Flush already-queued glyph quads before overwriting atlas pixels at (1, 1).
      this._flushBatch();
    }
    const gl = this.gl;
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, this._atlasTex);
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    if (gl.UNPACK_FLIP_Y_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, 0);
    if (gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, 0);
    gl.texSubImage2D(gl.TEXTURE_2D, 0, slot.x, slot.y, w, h, gl.RGBA, gl.UNSIGNED_BYTE, rgbaPixels);
    this.lastFrameStats.atlasUploads += 1;
    const inv = 1 / this.atlas.size;
    return {
      u0: slot.x * inv,
      v0: slot.y * inv,
      u1: (slot.x + w) * inv,
      v1: (slot.y + h) * inv,
    };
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

  _resolveGlyph(exports, memoryView, enginePtr, fontId, fontPath, glyphId, fontPx) {
    const quantizedPx = Math.max(1, Math.round(fontPx * 2) / 2);
    const key = `${fontId}|${fontPath}|${glyphId}|${quantizedPx}|${this.dpr}`;
    const cached = this.atlas.entries.get(key);
    if (cached && cached.gen === this.atlas.generation) return cached;

    // 1. Host system font glyph (`host://<family>:<weight>:<italic>`) rasterized via Canvas2D.
    if (fontPath.startsWith("host://") && this.textProvider) {
      const bmp = this.textProvider.rasterizeHostGlyph(fontPath, glyphId, quantizedPx, this.dpr);
      if (!bmp || bmp.width <= 0 || bmp.height <= 0) {
        const empty = { empty: true, gen: this.atlas.generation };
        this.atlas.entries.set(key, empty);
        return empty;
      }
      const uv = this._uploadAtlasRegion(bmp.width, bmp.height, bmp.pixels);
      if (!uv) return null;
      const entry = {
        empty: false,
        gen: this.atlas.generation,
        u0: uv.u0, v0: uv.v0, u1: uv.u1, v1: uv.v1,
        width: bmp.width / bmp.dpr,
        height: bmp.height / bmp.dpr,
        bearingX: bmp.bearingX / bmp.dpr,
        bearingY: bmp.bearingY / bmp.dpr,
        isRgba: bmp.isRgba,
      };
      this.atlas.entries.set(key, entry);
      return entry;
    }

    // 2. HarfBuzz-lean analytical Bezier + COLRv0/CBDT glyph rasterized inside Wasm via `dong_web_rasterize_glyph`.
    if (typeof exports.dong_web_rasterize_glyph !== "function") return null;
    this._ensureScratchBuffers(exports);
    if (!this._rasterInfoPtr || !this._rasterScratchPtr) return null;

    const rasterPx = Math.max(1, quantizedPx * this.dpr);
    let rc = exports.dong_web_rasterize_glyph(
      enginePtr >>> 0,
      fontId >>> 0,
      glyphId >>> 0,
      rasterPx,
      this._rasterScratchPtr,
      this._rasterScratchCap,
      this._rasterInfoPtr,
    ) | 0;

    let dv = memoryView.dv();
    const required = dv.getUint32(this._rasterInfoPtr + 24, true);
    if (!rc && required > this._rasterScratchCap && typeof exports.dong_web_alloc === "function") {
      const nextCap = Math.max(required, this._rasterScratchCap * 2);
      const nextPtr = exports.dong_web_alloc(nextCap) >>> 0;
      if (!nextPtr) return null;
      exports.dong_web_free?.(this._rasterScratchPtr);
      this._rasterScratchPtr = nextPtr;
      this._rasterScratchCap = nextCap;
      rc = exports.dong_web_rasterize_glyph(
        enginePtr >>> 0,
        fontId >>> 0,
        glyphId >>> 0,
        rasterPx,
        this._rasterScratchPtr,
        this._rasterScratchCap,
        this._rasterInfoPtr,
      ) | 0;
      dv = memoryView.dv();
    }

    if (!rc) return null;
    const bw = dv.getUint32(this._rasterInfoPtr + 0, true);
    const bh = dv.getUint32(this._rasterInfoPtr + 4, true);
    const bearingX = dv.getInt32(this._rasterInfoPtr + 8, true);
    const bearingY = dv.getInt32(this._rasterInfoPtr + 12, true);
    const isRgba = dv.getUint32(this._rasterInfoPtr + 20, true) !== 0;
    const actualRasterPx = dv.getUint32(this._rasterInfoPtr + 28, true);
    const byteCount = bw * bh * (isRgba ? 4 : 1);
    if (byteCount > this._rasterScratchCap) return null;

    if (bw === 0 || bh === 0) {
      const empty = { empty: true, gen: this.atlas.generation };
      this.atlas.entries.set(key, empty);
      return empty;
    }

    const u8 = memoryView.u8();
    let rgba;
    if (isRgba) {
      rgba = u8.slice(this._rasterScratchPtr, this._rasterScratchPtr + bw * bh * 4);
    } else {
      rgba = new Uint8Array(bw * bh * 4);
      for (let i = 0; i < bw * bh; i += 1) {
        const o = i * 4;
        rgba[o + 0] = 255;
        rgba[o + 1] = 255;
        rgba[o + 2] = 255;
        rgba[o + 3] = u8[this._rasterScratchPtr + i];
      }
    }

    const uv = this._uploadAtlasRegion(bw, bh, rgba);
    if (!uv) return null;
    const glyphScale = actualRasterPx > 0
      ? actualRasterPx / quantizedPx
      : (rasterPx < 4 || rasterPx > 256
        ? Math.min(256, Math.max(4, Math.round(rasterPx))) / quantizedPx
        : this.dpr);
    const entry = {
      empty: false,
      gen: this.atlas.generation,
      u0: uv.u0, v0: uv.v0, u1: uv.u1, v1: uv.v1,
      width: bw / glyphScale,
      height: bh / glyphScale,
      bearingX: bearingX / glyphScale,
      bearingY: bearingY / glyphScale,
      isRgba,
    };
    this.atlas.entries.set(key, entry);
    return entry;
  }

  _drawText(exports, memoryView, enginePtr, cmd) {
    if (!cmd.glyphDataPtr || cmd.glyphCount === 0) return;
    const hasMetrics = cmd.textFontSize > 0;
    const fontPx = Math.max(1, hasMetrics ? cmd.textFontSize : Math.max(8, cmd.rect.height * 0.85));
    const baseX = hasMetrics ? cmd.textBaselineX : cmd.rect.x;
    const baseY = hasMetrics ? cmd.textBaselineY : (cmd.rect.y + cmd.rect.height * 0.8);
    const glyphSize = this.layout.glyphSize;

    for (let i = 0; i < cmd.glyphCount; i += 1) {
      const dv = memoryView.dv();
      const gp = cmd.glyphDataPtr + i * glyphSize;
      const glyphId = dv.getUint32(gp + 0, true);
      const penXUnits = dv.getFloat32(gp + 4, true);
      const penYUnits = dv.getFloat32(gp + 8, true);
      const fontId = dv.getUint32(gp + 12, true);
      const unitsPerEm = dv.getUint32(gp + 16, true);

      const fontPath = this._resolveFontPath(exports, memoryView, enginePtr, fontId);
      const entry = this._resolveGlyph(exports, memoryView, enginePtr, fontId, fontPath, glyphId, fontPx);
      if (!entry || entry.empty) continue;

      const scale = unitsPerEm > 0 ? fontPx / unitsPerEm : 1;
      const gx = baseX + penXUnits * scale + entry.bearingX;
      const gy = baseY + penYUnits * scale - entry.bearingY;
      this._queueQuad(
        this._atlasTex,
        gx,
        gy,
        entry.width,
        entry.height,
        cmd.color.r,
        cmd.color.g,
        cmd.color.b,
        cmd.color.a,
        entry.u0,
        entry.v0,
        entry.u1,
        entry.v1,
        entry.isRgba ? MODE_TEXT_COLOR : MODE_TEXT_ALPHA,
        0,
        0,
        0,
      );
      this.lastFrameStats.textGlyphs += 1;
    }
  }

  _resolveImageTexture(exports, memoryView, enginePtr, imageId) {
    if (!imageId) return null;
    const existing = this._imageCache.get(imageId);
    if (existing) return existing.texture;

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

    // Fast path: Wasm already decoded RGBA8 pixels from VFS.
    if (rgbaPtr && rgbaLen >= iw * ih * 4 && iw > 0 && ih > 0) {
      const gl = this.gl;
      const tex = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, tex);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, iw, ih, 0, gl.RGBA, gl.UNSIGNED_BYTE,
                    memoryView.u8().subarray(rgbaPtr, rgbaPtr + iw * ih * 4));
      const record = { sourcePath, texture: tex, width: iw, height: ih, loading: false };
      this._imageCache.set(imageId, record);
      return tex;
    }

    const record = { sourcePath, texture: null, width: iw, height: ih, loading: true };
    this._imageCache.set(imageId, record);
    if (!sourcePath) return null;

    this._loadImageAsync(exports, enginePtr, imageId, record, this._docGen);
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
      if (!blob || !this._createImageBitmap) {
        record.loading = false;
        return;
      }
      const bitmap = await this._createImageBitmap(blob);
      if (this._disposed || docGen !== this._docGen) {
        bitmap.close?.();
        return;
      }
      const bw = bitmap.width;
      const bh = bitmap.height;
      const gl = this.gl;
      const prevTex = gl.getParameter(gl.TEXTURE_BINDING_2D);
      const prevAlign = gl.getParameter(gl.UNPACK_ALIGNMENT);
      const prevFlipY = gl.UNPACK_FLIP_Y_WEBGL !== undefined ? gl.getParameter(gl.UNPACK_FLIP_Y_WEBGL) : false;
      const prevPremul = gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined ? gl.getParameter(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL) : false;
      let tex = null;
      try {
        tex = gl.createTexture();
        gl.bindTexture(gl.TEXTURE_2D, tex);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
        if (gl.UNPACK_FLIP_Y_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, 0);
        if (gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, 0);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, bitmap);
      } finally {
        gl.bindTexture(gl.TEXTURE_2D, prevTex);
        gl.pixelStorei(gl.UNPACK_ALIGNMENT, prevAlign);
        if (gl.UNPACK_FLIP_Y_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, prevFlipY ? 1 : 0);
        if (gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, prevPremul ? 1 : 0);
        bitmap.close?.();
      }
      if (this._disposed || docGen !== this._docGen) {
        if (tex) gl.deleteTexture(tex);
        return;
      }
      record.texture = tex;
      record.width = bw;
      record.height = bh;
      record.loading = false;

      if (typeof exports.dong_web_set_image_dimensions === "function") {
        exports.dong_web_set_image_dimensions(enginePtr >>> 0, imageId >>> 0, record.width >>> 0, record.height >>> 0);
      }
      this.onAssetLoaded?.();
    } catch {
      record.loading = false;
    }
  }

  /**
   * Invalidates font-path and glyph-atlas caches without evicting decoded image textures.
   * Invoked when a memory/CDN font is registered or replaced at runtime.
   */
  invalidateFontCaches() {
    this._fontPathCache.clear();
    this.atlas.reset();
  }

  /**
   * Clears document-scoped `fontId` / `imageId` caches and deletes old image GL textures.
   * Must be invoked whenever `loadHtml()` replaces the document so reused IDs never collide.
   */
  resetDocumentCaches() {
    this._docGen += 1;
    const gl = this.gl;
    for (const entry of this._imageCache.values()) {
      if (entry.texture) gl.deleteTexture(entry.texture);
    }
    this._imageCache.clear();
    this._fontPathCache.clear();
    this.atlas.reset();
  }

  /**
   * Registers an already-uploaded WebGLTexture for an `image_id` (useful for external textures or tests).
   * @param {number} imageId
   * @param {WebGLTexture} texture
   * @param {number} [width]
   * @param {number} [height]
   */
  registerImageTexture(imageId, texture, width = 1, height = 1) {
    this._imageCache.set(imageId >>> 0, { sourcePath: "", texture, width, height, loading: false });
  }

  /**
   * Registers an `HTMLVideoElement`, canvas, `ImageBitmap`, or raw `WebGLTexture` for `VIDEO_FRAME` commands.
   * @param {number} videoId
   * @param {any} source
   * @param {{ isExternalTexture?: boolean, width?: number, height?: number }} [meta]
   */
  registerVideoSource(videoId, source, meta = {}) {
    const id = videoId >>> 0;
    const prev = this._videoCache.get(id);
    if (prev && !prev.isExternalTex && prev.texture && prev.source !== source) {
      this.gl.deleteTexture(prev.texture);
    }
    const isExternalTex = Boolean(meta.isExternalTexture);
    this._videoCache.set(id, {
      source,
      texture: isExternalTex ? source : null,
      width: meta.width || source?.videoWidth || source?.width || 0,
      height: meta.height || source?.videoHeight || source?.height || 0,
      lastTime: -1,
      isExternalTex,
    });
  }

  /**
   * Unregisters a video source and releases its owned WebGLTexture if created internally.
   * @param {number} videoId
   */
  unregisterVideoSource(videoId) {
    const id = videoId >>> 0;
    const prev = this._videoCache.get(id);
    if (!prev) return;
    if (!prev.isExternalTex && prev.texture) {
      this.gl.deleteTexture(prev.texture);
    }
    this._videoCache.delete(id);
  }

  _resolveVideoTexture(videoId) {
    const entry = this._videoCache.get(videoId >>> 0);
    if (!entry || !entry.source) return null;
    if (entry.isExternalTex) return entry.texture;
    const src = entry.source;
    const isVideoEl = typeof src.readyState === "number";
    if (isVideoEl && src.readyState < 2) return entry.texture;
    const w = src.videoWidth || src.width || entry.width;
    const h = src.videoHeight || src.height || entry.height;
    if (w <= 0 || h <= 0) return entry.texture;
    const curTime = typeof src.currentTime === "number" ? src.currentTime : -2;
    if (entry.texture && isVideoEl && curTime >= 0 && curTime === entry.lastTime) {
      return entry.texture;
    }
    const gl = this.gl;
    if (!entry.texture) {
      entry.texture = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, entry.texture);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    } else {
      gl.bindTexture(gl.TEXTURE_2D, entry.texture);
    }
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    if (gl.UNPACK_FLIP_Y_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, 0);
    if (gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, 0);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, src);
    entry.width = w;
    entry.height = h;
    entry.lastTime = curTime;
    return entry.texture;
  }

  _drawBackdropFilter(cmd) {
    const { rect, radii } = cmd;
    if (rect.width <= 0 || rect.height <= 0) return;
    this._flushBatch();
    const gl = this.gl;
    const blur = Math.max(0, Number(cmd.filterBlur) || 0);
    const opacity = Number.isFinite(cmd.filterOpacity) ? Math.max(0, Math.min(1, cmd.filterOpacity)) : 1;
    const hasColorMtx = (cmd.flags & DONG_DRAW_FLAG.COLOR_MATRIX) !== 0 && cmd.filterColorMtx;
    const mtx = cmd.filterColorMtx;
    const cap = this._acquireFbo(this._physW, this._physH);
    const useBlur = blur > 0.25;
    const tmp = useBlur ? this._acquireFbo(this._physW, this._physH) : null;

    const aabb = transformRectAabb(rect, this._currentTransform);
    const px = Math.max(0, Math.min(this._physW, Math.floor(aabb.x * this.dpr)));
    const pyTop = Math.max(0, Math.min(this._physH, Math.floor(aabb.y * this.dpr)));
    const pw = Math.max(1, Math.min(this._physW - px, Math.ceil(aabb.width * this.dpr)));
    const ph = Math.max(1, Math.min(this._physH - pyTop, Math.ceil(aabb.height * this.dpr)));
    const pyBottom = Math.max(0, this._physH - (pyTop + ph));
    const sigma = useBlur ? Math.min(blur * 0.5 * this.dpr, 16) : 0;
    const pad = useBlur ? Math.ceil(sigma * 3.5) : 0;
    const cx = Math.max(0, px - pad);
    const cyTop = Math.max(0, pyTop - pad);
    const cxEnd = Math.min(this._physW, px + pw + pad);
    const cyEnd = Math.min(this._physH, pyTop + ph + pad);
    const cw = cxEnd - cx;
    const ch = cyEnd - cyTop;
    const cyBottom = Math.max(0, this._physH - cyEnd);

    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, cap.tex);
    if (cw > 0 && ch > 0 && typeof gl.copyTexSubImage2D === "function") {
      gl.copyTexSubImage2D(gl.TEXTURE_2D, 0, cx, cyBottom, cx, cyBottom, cw, ch);
    }

    const u0 = px / this._physW;
    const u1 = (px + pw) / this._physW;
    const vTop = (pyBottom + ph) / this._physH;
    const vBot = pyBottom / this._physH;
    const L = this._backdropLocs;
    const m = this._currentTransform;

    gl.useProgram(this._backdropProg);
    gl.bindVertexArray(this._gradVao);
    gl.uniform1i(L.tex, 0);
    gl.uniform2f(L.viewport, this._viewportW, this._viewportH);

    if (useBlur && tmp) {
      gl.disable(gl.SCISSOR_TEST);
      gl.disable(gl.STENCIL_TEST);
      gl.disable(gl.BLEND);
      // Pass 1: horizontal separable blur into `tmp`.
      gl.bindFramebuffer(gl.FRAMEBUFFER, tmp.fbo);
      gl.viewport(0, 0, this._physW, this._physH);
      gl.bindTexture(gl.TEXTURE_2D, cap.tex);
      gl.uniform4f(L.rect, 0, 0, this._viewportW, this._viewportH);
      gl.uniform4f(L.uvRect, 0, 1, 1, 0);
      gl.uniform4f(L.xform0, 1, 0, 0, 1);
      gl.uniform2f(L.xform1, 0, 0);
      gl.uniform4f(L.radii, 0, 0, 0, 0);
      gl.uniform2f(L.step, sigma / this._physW, 0);
      gl.uniform1f(L.opacity, 1);
      gl.uniform1i(L.useColorMtx, 0);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      this.lastFrameStats.drawCalls += 1;

      // Restore active framebuffer, clip, and stencil before final vertical blur composite.
      gl.bindFramebuffer(gl.FRAMEBUFFER, this._activeFbo);
      gl.viewport(0, 0, this._physW, this._physH);
      const topClip = this._clipStack.length > 0 ? this._clipStack[this._clipStack.length - 1].rect : null;
      this._applyScissor(topClip);
      if (this._stencilDepth > 0) {
        gl.enable(gl.STENCIL_TEST);
        gl.stencilFunc(gl.EQUAL, this._stencilDepth, 0xff);
      }
      gl.enable(gl.BLEND);
      gl.blendFuncSeparate(gl.ONE, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      gl.bindTexture(gl.TEXTURE_2D, tmp.tex);
      gl.uniform2f(L.step, 0, sigma / this._physH);
    } else {
      gl.blendFuncSeparate(gl.ONE, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      gl.bindTexture(gl.TEXTURE_2D, cap.tex);
      gl.uniform2f(L.step, 0, 0);
    }

    gl.uniform4f(L.rect, rect.x, rect.y, rect.width, rect.height);
    gl.uniform4f(L.uvRect, u0, vTop, u1, vBot);
    gl.uniform4f(L.xform0, m[0], m[1], m[2], m[3]);
    gl.uniform2f(L.xform1, m[4], m[5]);
    gl.uniform4f(L.radii, radii[0], radii[1], radii[2], radii[3]);
    gl.uniform1f(L.opacity, opacity);
    gl.uniform1i(L.useColorMtx, hasColorMtx ? 1 : 0);
    if (hasColorMtx) {
      gl.uniform4f(L.colorRow0, mtx[0], mtx[1], mtx[2], mtx[3]);
      gl.uniform4f(L.colorRow1, mtx[4], mtx[5], mtx[6], mtx[7]);
      gl.uniform4f(L.colorRow2, mtx[8], mtx[9], mtx[10], mtx[11]);
      gl.uniform4f(L.colorOffset, mtx[12], mtx[13], mtx[14], mtx[15]);
    }
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    this.lastFrameStats.drawCalls += 1;
    this.lastFrameStats.backdropFilters += 1;

    gl.blendFuncSeparate(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
    cap.inUse = false;
    if (tmp) tmp.inUse = false;
  }

  /**
   * Renders the current frame's `DongDrawList` from Wasm linear memory.
   *
   * @param {Record<string, any>} exports
   * @param {import("./tsfg-host.mjs").LinearMemoryView} memoryView
   * @param {number} enginePtr
   * @param {number} width Logical viewport width in CSS pixels
   * @param {number} height Logical viewport height in CSS pixels
   * @param {number} [dpr]
   */
  render(exports, memoryView, enginePtr, width, height, dpr = this.dpr) {
    this.dpr = Math.max(1, Number(dpr) || 1);
    this._viewportW = Math.max(1, Number(width) || 1);
    this._viewportH = Math.max(1, Number(height) || 1);
    this._physW = Math.max(1, Math.round(this._viewportW * this.dpr));
    this._physH = Math.max(1, Math.round(this._viewportH * this.dpr));
    this._evictStaleFbos(this._physW, this._physH);

    const stats = this.lastFrameStats;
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

    const gl = this.gl;
    const savedState = this.overlayMode ? this._saveGlState() : null;

    try {
      this._activeFbo = this.overlayMode ? savedState.framebuffer : null;
      this._clipStack = [];
      this._layerStack = [];
      this._currentTransform = IDENTITY_TRANSFORM;
      this._stencilDepth = 0;
      this._instanceCount = 0;
      this._batchTexture = null;
      this._batchPremul = false;

      if (!this.overlayMode) {
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        gl.viewport(0, 0, this._physW, this._physH);
        if (this.clearColor) {
          gl.disable(gl.SCISSOR_TEST);
          gl.colorMask(true, true, true, true);
          gl.stencilMask(0xff);
          gl.clearColor(this.clearColor[0], this.clearColor[1], this.clearColor[2], this.clearColor[3]);
          gl.clearStencil(0);
          gl.clear(gl.COLOR_BUFFER_BIT | gl.STENCIL_BUFFER_BIT);
        }
      } else {
        gl.viewport(0, 0, this._physW, this._physH);
      }

      gl.disable(gl.DEPTH_TEST);
      gl.disable(gl.CULL_FACE);
      gl.disable(gl.SCISSOR_TEST);
      gl.disable(gl.STENCIL_TEST);
      gl.enable(gl.BLEND);
      gl.blendEquationSeparate(gl.FUNC_ADD, gl.FUNC_ADD);
      gl.blendFuncSeparate(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      gl.colorMask(true, true, true, true);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      if (gl.UNPACK_FLIP_Y_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, 0);
      if (gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL !== undefined) gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, 0);

      for (let i = 0; i < cmds.length; i += 1) {
        const cmd = cmds[i];
        switch (cmd.type) {
          case DONG_DRAW_CMD.RECT:
            this._queueQuad(null, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a, 0, 0, 1, 1, MODE_RECT, 0, 0, 0);
            break;

          case DONG_DRAW_CMD.ROUNDED_RECT: {
            const isPlain = cmd.radius <= 0.25 && cmd.strokeWidth <= 0;
            const borderStyle = cmd.strokeWidth > 0
              ? ((cmd.flags & DONG_DRAW_FLAG.BORDER_DASHED) ? 1 : (cmd.flags & DONG_DRAW_FLAG.BORDER_DOTTED) ? 2 : 0)
              : 0;
            if (borderStyle > 0) stats.dashedBorders += 1;
            this._queueQuad(
              null,
              cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height,
              cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a,
              0, 0, 1, 1,
              isPlain ? MODE_RECT : MODE_ROUNDED,
              cmd.radius,
              cmd.strokeWidth,
              borderStyle,
              cmd.radii,
            );
            break;
          }

          case DONG_DRAW_CMD.SHADOW: {
            const blur = Math.max(0.5, cmd.blur);
            const isInset = (cmd.flags & DONG_DRAW_FLAG.INSET_SHADOW) !== 0;
            if (isInset) {
              this._queueQuad(
                null,
                cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height,
                cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a,
                0, 0, 1, 1,
                MODE_INSET_SHADOW,
                cmd.radius,
                blur,
                cmd.spread,
                cmd.radii,
              );
            } else {
              const pad = Math.max(blur * 2.0 + Math.max(0, cmd.spread), 1.0);
              this._queueQuad(
                null,
                cmd.rect.x - pad, cmd.rect.y - pad, cmd.rect.width + pad * 2.0, cmd.rect.height + pad * 2.0,
                cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a,
                0, 0, 1, 1,
                MODE_SHADOW,
                cmd.radius,
                blur,
                pad - cmd.spread,
                cmd.radii,
              );
            }
            break;
          }

          case DONG_DRAW_CMD.LINEAR_GRADIENT:
            this._drawGradient(memoryView, cmd, 0);
            break;

          case DONG_DRAW_CMD.RADIAL_GRADIENT:
            this._drawGradient(memoryView, cmd, 1);
            break;

          case DONG_DRAW_CMD.CONIC_GRADIENT:
            this._drawGradient(memoryView, cmd, 2);
            break;

          case DONG_DRAW_CMD.IMAGE: {
            const tex = this._resolveImageTexture(exports, memoryView, enginePtr, cmd.imageId);
            if (!tex) break;
            const emptyUv = cmd.uv[0] === 0 && cmd.uv[1] === 0 && cmd.uv[2] === 0 && cmd.uv[3] === 0;
            const u0 = emptyUv ? 0.0 : cmd.uv[0];
            const v0 = emptyUv ? 0.0 : cmd.uv[1];
            const u1 = emptyUv ? 1.0 : cmd.uv[2];
            const v1 = emptyUv ? 1.0 : cmd.uv[3];
            const isPremul = (cmd.flags & DONG_DRAW_FLAG.TEXTURE_PREMUL) !== 0;
            const hasColor = cmd.color != null;
            const cr = hasColor ? cmd.color.r : 1;
            const cg = hasColor ? cmd.color.g : 1;
            const cb = hasColor ? cmd.color.b : 1;
            const ca = hasColor ? cmd.color.a : 1;
            const imgOp = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            const a = ca * imgOp;
            const r = isPremul ? cr * a : cr;
            const g = isPremul ? cg * a : cg;
            const b = isPremul ? cb * a : cb;
            this._queueQuad(tex, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, r, g, b, a, u0, v0, u1, v1, MODE_IMAGE, isPremul ? 1 : 0, 0, 0, cmd.radii, isPremul);
            break;
          }

          case DONG_DRAW_CMD.NINE_SLICE: {
            const tex = this._resolveImageTexture(exports, memoryView, enginePtr, cmd.imageId);
            if (!tex) break;
            const isPremul = (cmd.flags & DONG_DRAW_FLAG.TEXTURE_PREMUL) !== 0;
            const hasColor = cmd.color != null;
            const cr = hasColor ? cmd.color.r : 1;
            const cg = hasColor ? cmd.color.g : 1;
            const cb = hasColor ? cmd.color.b : 1;
            const ca = hasColor ? cmd.color.a : 1;
            const imgOp = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            const a = ca * imgOp;
            const r = isPremul ? cr * a : cr;
            const g = isPremul ? cg * a : cg;
            const b = isPremul ? cb * a : cb;
            const quads = computeNineSliceQuads(cmd.rect, cmd.uv, cmd.nineSliceUv, cmd.nineSliceBorder);
            for (let q = 0; q < quads.length; q += 1) {
              const cell = quads[q];
              this._queueQuad(tex, cell.x, cell.y, cell.width, cell.height, r, g, b, a, cell.u0, cell.v0, cell.u1, cell.v1, MODE_IMAGE, isPremul ? 1 : 0, 0, 0, [0, 0, 0, 0], isPremul);
            }
            stats.nineSlices += 1;
            break;
          }

          case DONG_DRAW_CMD.VIDEO_FRAME: {
            const tex = this._resolveVideoTexture(cmd.videoId);
            const imgOp = Number.isFinite(cmd.opacity) ? Math.max(0, Math.min(1, cmd.opacity)) : 1;
            if (!tex) {
              this._queueQuad(null, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, 0.094, 0.11, 0.141, 0.85 * imgOp, 0, 0, 1, 1, MODE_ROUNDED, cmd.radius, 0, 0, cmd.radii);
              this._queueQuad(null, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, 0.35, 0.4, 0.5, 0.6 * imgOp, 0, 0, 1, 1, MODE_ROUNDED, cmd.radius, 1, 0, cmd.radii);
              stats.videoFrames += 1;
              break;
            }
            const emptyUv = cmd.uv[0] === 0 && cmd.uv[1] === 0 && cmd.uv[2] === 0 && cmd.uv[3] === 0;
            const u0 = emptyUv ? 0.0 : cmd.uv[0];
            const v0 = emptyUv ? 0.0 : cmd.uv[1];
            const u1 = emptyUv ? 1.0 : cmd.uv[2];
            const v1 = emptyUv ? 1.0 : cmd.uv[3];
            const isPremul = (cmd.flags & DONG_DRAW_FLAG.TEXTURE_PREMUL) !== 0;
            const vc = isPremul ? imgOp : 1;
            this._queueQuad(tex, cmd.rect.x, cmd.rect.y, cmd.rect.width, cmd.rect.height, vc, vc, vc, imgOp, u0, v0, u1, v1, MODE_IMAGE, isPremul ? 1 : 0, 0, 0, cmd.radii, isPremul);
            stats.videoFrames += 1;
            break;
          }

          case DONG_DRAW_CMD.BACKDROP_FILTER:
            this._drawBackdropFilter(cmd);
            break;

          case DONG_DRAW_CMD.TEXT:
            this._drawText(exports, memoryView, enginePtr, cmd);
            break;

          case DONG_DRAW_CMD.CLIP_PUSH:
            this._pushClip(cmd);
            break;

          case DONG_DRAW_CMD.CLIP_POP:
            this._popClip();
            break;

          case DONG_DRAW_CMD.LAYER_PUSH:
            this._pushLayer(cmd);
            break;

          case DONG_DRAW_CMD.LAYER_POP:
            this._popLayer();
            break;

          case DONG_DRAW_CMD.HOST_VIEW:
            this._flushBatch();
            stats.hostViews += 1;
            this.onHostView?.({
              hostViewId: cmd.hostViewId,
              rect: cmd.rect,
              opacity: cmd.opacity,
              gl,
              transform: [...this._currentTransform],
            });
            break;

          default:
            break;
        }
      }

      this._flushBatch();
      while (this._layerStack.length > 0) this._popLayer();
      while (this._clipStack.length > 0) this._popClip();
    } finally {
      if (savedState) {
        this._restoreGlState(savedState);
        stats.overlayStateRestored = true;
      }
    }

    return { ...stats };
  }

  /** Releases WebGL2 resources and any cached scratch Wasm pointers. */
  destroy(exports = null) {
    if (this._disposed) return;
    this._disposed = true;
    const gl = this.gl;
    gl.deleteProgram(this._uberProg);
    gl.deleteProgram(this._gradProg);
    gl.deleteProgram(this._backdropProg);
    gl.deleteVertexArray(this._uberVao);
    gl.deleteVertexArray(this._gradVao);
    gl.deleteBuffer(this._quadVbo);
    gl.deleteBuffer(this._instanceVbo);
    gl.deleteTexture(this._whiteTex);
    gl.deleteTexture(this._atlasTex);
    for (const entry of this._imageCache.values()) {
      if (entry.texture) gl.deleteTexture(entry.texture);
    }
    this._imageCache.clear();
    for (const entry of this._videoCache.values()) {
      if (!entry.isExternalTex && entry.texture) gl.deleteTexture(entry.texture);
    }
    this._videoCache.clear();
    for (const f of this._fboPool) {
      gl.deleteFramebuffer(f.fbo);
      gl.deleteTexture(f.tex);
      gl.deleteRenderbuffer(f.depthStencil);
    }
    this._fboPool.length = 0;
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
