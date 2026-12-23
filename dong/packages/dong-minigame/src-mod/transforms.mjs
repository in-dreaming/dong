// SPDX-License-Identifier: MIT
export const IDENTITY_MATRIX = Object.freeze([1, 0, 0, 1, 0, 0]);

export const multiplyMatrix2d = (p, l) => [
  p[0] * l[0] + p[2] * l[1],
  p[1] * l[0] + p[3] * l[1],
  p[0] * l[2] + p[2] * l[3],
  p[1] * l[2] + p[3] * l[3],
  p[0] * l[4] + p[2] * l[5] + p[4],
  p[1] * l[4] + p[3] * l[5] + p[5],
];

export const transformRectAabb = ([x, y, w, h], [a, b, c, d, e, f]) => {
  let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  for (let i = 0; i < 4; i++) {
    let px = x + (i & 1) * w, py = y + (i >> 1) * h;
    let tx = a * px + c * py + e, ty = b * px + d * py + f;
    if (tx < x0) x0 = tx;
    if (tx > x1) x1 = tx;
    if (ty < y0) y0 = ty;
    if (ty > y1) y1 = ty;
  }
  return [x0, y0, Math.max(0, x1 - x0), Math.max(0, y1 - y0)];
};

export const diffCumulativeInput = (prev, next) => {
  let a = Array.from(String(prev ?? "")), b = Array.from(String(next ?? "")), i = 0, n = Math.min(a.length, b.length);
  while (i < n && a[i] == b[i]) i++;
  return { deleteCount: a.length - i, insertText: b.slice(i).join("") };
};
