// SPDX-License-Identifier: MIT
export const IDENTITY_MATRIX = Object.freeze([1, 0, 0, 1, 0, 0]);

export const multiplyMatrix2d = (p, l) => [
  p[0] * l[0] + p[2] * l[1], p[1] * l[0] + p[3] * l[1],
  p[0] * l[2] + p[2] * l[3], p[1] * l[2] + p[3] * l[3],
  p[0] * l[4] + p[2] * l[5] + p[4], p[1] * l[4] + p[3] * l[5] + p[5],
];

export const transformRectAabb = ([x, y, w, h], [a, b, c, d, e, f]) => {
  let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  for (let i = 0; i < 4; i++) {
    let px = x + (i & 1) * w, py = y + (i >> 1) * h, tx = a * px + c * py + e, ty = b * px + d * py + f;
    if (tx < x0) x0 = tx; if (tx > x1) x1 = tx; if (ty < y0) y0 = ty; if (ty > y1) y1 = ty;
  }
  return [x0, y0, Math.max(0, x1 - x0), Math.max(0, y1 - y0)];
};

export const diffCumulativeInput = (prev, next) => {
  let a = Array.from(String(prev ?? "")), b = Array.from(String(next ?? "")), i = 0, n = Math.min(a.length, b.length);
  while (i < n && a[i] == b[i]) i++;
  return { deleteCount: a.length - i, insertText: b.slice(i).join("") };
};

export const clamp = (v, lo, hi) => (v < lo ? lo : v > hi ? hi : v);
export const clampOp = (v) => (Number.isFinite(v) ? clamp(v, 0, 1) : 1);
export const hasR = (r) => Math.max(...r) > 0.25;
export const mkOff = (rt, w, h) => rt?.createOffscreenCanvas?.({ type: "2d", width: w, height: h }) || rt?.createCanvas?.() || 0;
export const normUv = (u) => (u.some(Boolean) ? u : [0, 0, 1, 1]);

export const nineSliceQuads = (rx, ry, rw, rh, uv, s, b) => {
  if (rw <= 0 || rh <= 0) return [];
  let [u0, v0, u1, v1] = normUv(uv), du = u1 - u0, dv = v1 - v0;
  let k = (a, c, t = 1) => (a + c > t ? t / (a + c) : 1);
  let st = clamp(s[0] || 0, 0, 1), sr = clamp(s[1] || 0, 0, 1), sb = clamp(s[2] || 0, 0, 1), sl = clamp(s[3] || 0, 0, 1);
  let wt = Math.max(0, b[0] || 0), wr = Math.max(0, b[1] || 0), wb = Math.max(0, b[2] || 0), wl = Math.max(0, b[3] || 0);
  let kx = k(sl, sr), ky = k(st, sb), sx = k(wl, wr, rw), sy = k(wt, wb, rh);
  let xs = [rx, rx + wl * sx, rx + rw - wr * sx, rx + rw], ys = [ry, ry + wt * sy, ry + rh - wb * sy, ry + rh];
  let us = [u0, u0 + du * sl * kx, u1 - du * sr * kx, u1], vs = [v0, v0 + dv * st * ky, v1 - dv * sb * ky, v1], q = [];
  for (let r = 0; r < 3; r++) for (let c = 0, w, h; c < 3; c++)
    (w = xs[c + 1] - xs[c]) > 1e-4 && (h = ys[r + 1] - ys[r]) > 1e-4 && us[c + 1] > us[c] && vs[r + 1] > vs[r] &&
      q.push([xs[c], ys[r], w, h, us[c], vs[r], us[c + 1], vs[r + 1]]);
  return q;
};
