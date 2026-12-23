// SPDX-License-Identifier: MIT
import { IDENTITY_MATRIX, clampOp, hasR, mkOff, multiplyMatrix2d, nineSliceQuads, normUv, transformRectAabb } from "./transforms.mjs";

let c255 = (v) => Math.round(v * 255);
let rgba = (r, g, b, a) => `rgba(${c255(r)},${c255(g)},${c255(b)},${clampOp(a)})`;
let rr = (c, x, y, w, h, a0, a1, a2, a3) => {
  let m = Math.min(w, h) * .5, a = Math.min(Math.max(0, a0), m), b = Math.min(Math.max(0, a1), m), d = Math.min(Math.max(0, a2), m), e = Math.min(Math.max(0, a3), m);
  c.beginPath(); if (a < .25 && b < .25 && d < .25 && e < .25) return c.rect(x, y, w, h);
  c.moveTo(x + a, y); c.lineTo(x + w - b, y); b && c.arcTo(x + w, y, x + w, y + b, b);
  c.lineTo(x + w, y + h - d); d && c.arcTo(x + w, y + h, x + w - d, y + h, d);
  c.lineTo(x + e, y + h); e && c.arcTo(x, y + h, x, y + h - e, e);
  c.lineTo(x, y + a); a && c.arcTo(x, y, x + a, y, a); c.closePath();
};
let stp = (g, f, sp, o, n, rp) => {
  let s = []; for (let i = 0, p = (sp + o * 20) >>> 2; i < Math.min(n, 16); i++, p += 5) s.push([f[p], rgba(f[p + 1], f[p + 2], f[p + 3], f[p + 4])]);
  if (!s.length) return;
  if (!rp || s.length < 2) return s.map((v) => g.addColorStop(Math.max(0, Math.min(1, v[0])), v[1]));
  let s0 = s[0][0], w = Math.max(1e-4, s.at(-1)[0] - s0);
  for (let t = Math.floor(-s0 / w), hi = Math.min(t + 64, Math.ceil((1 - s0) / w)); t <= hi; t++)
    for (let v of s) { let q = s0 + t * w + (v[0] - s0); q >= -.001 && q <= 1.001 && g.addColorStop(Math.max(0, Math.min(1, q)), v[1]); }
};

export function createCanvas2DRenderer(c0, rt, H, o) {
  let [, V, F, , , , , , dw, , , , , , dl, , , rastG, frR, loadImg, bumpG] = H._;
  let ims = new Map(), vd = new Map(), gc = new Map(), pl = [];
  let st = { backend: "canvas2d", commandCount: 0, drawCalls: 0, instancedQuads: 0, gradientDraws: 0, textGlyphs: 0, layerCount: 0, nineSlices: 0, videoFrames: 0, backdropFilters: 0 };
  let sm = (c, m, d) => c.setTransform?.(m[0] * d, m[1] * d, m[2] * d, m[3] * d, m[4] * d, m[5] * d);
  let gL = (w, h) => {
    let e = pl.find((l) => !l.u && l.c.width == w && l.c.height == h);
    if (e) return e.u = 1, e.x.setTransform?.(1, 0, 0, 1, 0, 0), e.x.clearRect?.(0, 0, w, h), e;
    let c = mkOff(rt, w, h), x = c?.getContext?.("2d");
    return c && x ? (c.width = w, c.height = h, pl.push((e = { c, x, u: 1 })), e) : 0;
  };
  let resetCaches = () => (bumpG(), ims.clear(), gc.clear());
  return {
    stats: st, invalidateFonts: () => gc.clear(), resetCaches, registerVideoSource: (id, s) => vd.set(id >>> 0, s), unregisterVideoSource: (id) => vd.delete(id >>> 0),
    render(E, g0, w, h, d = 1) {
      let vw = Math.max(1, w), vh = Math.max(1, h), ds = Math.max(1, d), pw = Math.round(vw * ds), ph = Math.round(vh * ds);
      for (let k in st) k != "backend" && (st[k] = 0);
      let [cp0, cn0, gp0, sp0] = dl(E, g0); st.commandCount = cn0;
      let x = c0, cm = IDENTITY_MATRIX, cd = 0, lo = []; sm(x, cm, ds);
      !o.overlayMode && o.clearColor !== null && (x.clearRect?.(0, 0, vw, vh), o.clearColor?.[3] > 0 && (x.fillStyle = rgba(...o.clearColor), x.fillRect?.(0, 0, vw, vh)));
      for (let i = 0; i < cn0; i++) {
        let wu = V(), fv = F(), c = (cp0 + i * 288) >>> 2, tp = wu[c], fl = wu[c + 1];
        let [rx, ry, rw, rh, cr, cg, cb, ca, r0, r1, r2, r3, sw, bl, sp, op] = fv.subarray(c + 2, c + 18), col = rgba(cr, cg, cb, ca);
        let tr = () => rr(x, rx, ry, rw, rh, r0, r1, r2, r3), op0 = clampOp(op);
        if (!tp) x.fillStyle = col, x.fillRect?.(rx, ry, rw, rh), st.drawCalls++;
        else if (tp == 1) tr(), sw > 0 ? (x.strokeStyle = col, x.lineWidth = sw, x.setLineDash?.(fl & 2 ? [sw * 3, sw * 2] : fl & 4 ? [sw, sw * 1.5] : []), x.stroke?.(), x.setLineDash?.([])) : (x.fillStyle = col, x.fill?.()), st.drawCalls++;
        else if (tp == 4) x.save?.(), tr(), fl & 1 ? (x.clip?.(), x.strokeStyle = col, x.lineWidth = Math.max(1, bl + Math.max(0, sp)), x.stroke?.()) : (x.shadowColor = col, x.shadowBlur = Math.max(0, bl), x.fillStyle = col, x.fill?.()), x.restore?.(), st.drawCalls++;
        else if (tp > 4 && tp < 8) {
          x.save?.(); tr(); x.clip?.();
          let a = fv[c + 25] * .01745329, gx = rx + fv[c + 26] * rw, gy = ry + fv[c + 27] * rh, dx = Math.sin(a), dy = -Math.cos(a), hp = .5 * (Math.abs(dx) * rw + Math.abs(dy) * rh);
          let g = tp == 5 ? x.createLinearGradient?.(rx + rw * .5 - dx * hp, ry + rh * .5 - dy * hp, rx + rw * .5 + dx * hp, ry + rh * .5 + dy * hp) : tp == 6 ? x.createRadialGradient?.(gx, gy, 0, gx, gy, Math.max(1e-3, Math.max(fv[c + 28] * rw, fv[c + 29] * rh))) : x.createConicGradient?.(a - 1.5708, gx, gy);
          g ? (stp(g, fv, sp0, wu[c + 30], wu[c + 31], fl & 16), x.fillStyle = g) : (x.fillStyle = col);
          x.fillRect?.(rx, ry, rw, rh); x.restore?.(); st.drawCalls++; st.gradientDraws++;
        } else if (tp == 2 || tp == 8) {
          let id = wu[c + 18], im = ims.get(id);
          id && im === undefined && (ims.set(id, 0), loadImg(g0, id, 0, (m) => ims.set(id, m)));
          if (im && x.drawImage) {
            x.save?.(); x.globalAlpha *= ca * op0;
            if (tp == 2) hasR([r0, r1, r2, r3]) && (tr(), x.clip?.()), x.drawImage(im, rx, ry, rw, rh), st.drawCalls++;
            else { let w0 = im.width || rw, h0 = im.height || rh, qs = nineSliceQuads(rx, ry, rw, rh, normUv([...fv.subarray(c + 19, c + 23)]), fv.subarray(c + 42, c + 46), fv.subarray(c + 46, c + 50)); qs.map((q) => x.drawImage(im, q[4] * w0, q[5] * h0, Math.max(1e-3, (q[6] - q[4]) * w0), Math.max(1e-3, (q[7] - q[5]) * h0), q[0], q[1], q[2], q[3])); st.drawCalls += qs.length; st.nineSlices++; }
            x.restore?.();
          }
        } else if (tp == 21) {
          let s = vd.get(wu[c + 68]); x.save?.(); tr();
          s && (s.videoWidth || s.width) && (s.videoHeight || s.height) && (typeof s.readyState != "number" || s.readyState >= 2) && x.drawImage
            ? (x.globalAlpha *= op0, hasR([r0, r1, r2, r3]) && x.clip?.(), x.drawImage(s, rx, ry, rw, rh))
            : (x.fillStyle = rgba(.094, .11, .141, .85 * op0), x.fill?.());
          x.restore?.(); st.drawCalls++; st.videoFrames++;
        } else if (tp == 22) {
          let br = Math.max(0, fv[c + 50] || 0), fo = clampOp(fv[c + 51]), ab = transformRectAabb([rx, ry, rw, rh], cm);
          x.save?.(); tr(); x.clip?.();
          br > .25 && x.filter != null && x.canvas && x.drawImage ? (x.filter = `blur(${br}px)`, x.globalAlpha *= fo, x.drawImage(x.canvas, ab[0] * ds, ab[1] * ds, ab[2] * ds, ab[3] * ds, rx, ry, rw, rh), x.filter = "none") : (x.fillStyle = rgba(1, 1, 1, .14 * fo), x.fill?.());
          x.restore?.(); st.drawCalls++; st.backdropFilters++;
        } else if (tp == 3) {
          let sz = fv[c + 33] || Math.max(8, rh * .85), bx = fv[c + 33] ? fv[c + 34] : rx, by = fv[c + 33] ? fv[c + 35] : ry + rh * .8;
          let r8 = c255(cr), g8 = c255(cg), b8 = c255(cb), fn = dw("rasterize_glyph");
          x.fillStyle = col; x.font = sz + "px sans-serif"; x.textBaseline = "alphabetic";
          for (let k = (gp0 + wu[c + 23] * 24) >>> 2, e = k + wu[c + 24] * 6; k < e; k += 6) {
            let id = wu[k], fi = wu[k + 3], up = wu[k + 4], gf = wu[k + 5], sc = up ? sz / up : 1, gx = bx + fv[k + 1] * sc, gy = by + fv[k + 2] * sc;
            if (gf & 2) id > 0 && id <= 0x10ffff && x.fillText && (x.fillText(String.fromCodePoint(id), gx, gy), st.textGlyphs++);
            else {
              let ck = `${fi}:${id}:${Math.round(sz * 2)}:${ds}:${gf & 1 ? "c" : r8 + "," + g8 + "," + b8}`, ge = gc.get(ck);
              if (ge === undefined) {
                let b = rastG(fn, g0, fi, id, sz * ds, sz, ds, r8, g8, b8), [bw, bh, bx1, by1, px1, , sk] = b || [], cv = b && mkOff(rt, bw, bh), cx = cv?.getContext?.("2d"), id0;
                wu = V(); fv = F();
                ge = cv && cx?.createImageData ? (cv.width = bw, cv.height = bh, (id0 = cx.createImageData(bw, bh)).data.set(px1), cx.putImageData(id0, 0, 0), [cv, bw / sk, bh / sk, bx1 / sk, by1 / sk]) : 0;
                gc.set(ck, ge);
              }
              if (ge && x.drawImage) { let pa = x.globalAlpha; ca < .999 && (x.globalAlpha = pa * ca); x.drawImage(ge[0], gx + ge[3], gy - ge[4], ge[1], ge[2]); x.globalAlpha = pa; st.textGlyphs++; }
            }
          }
          st.drawCalls++;
        } else if (tp == 10) x.save?.(), sm(x, cm, ds), tr(), x.clip?.(), cd++;
        else if (tp == 11 && cd > 0) x.restore?.(), cd--;
        else if (tp == 12) {
          let lc = fl & 8 ? Array.from(fv.subarray(c + 36, c + 42)) : IDENTITY_MATRIX, e = op0 < .999 ? gL(pw, ph) : 0;
          lo.push({ pc: x, pm: cm, pd: cd, l0: op0, e }); cm = multiplyMatrix2d(cm, lc); e && (x = e.x, cd = 0); sm(x, cm, ds); st.layerCount++;
        } else if (tp == 13 && lo.length) {
          let l = lo.pop(); if (l.e) { while (cd-- > 0) x.restore?.(); x = l.pc; cd = l.pd; x.save?.(); sm(x, IDENTITY_MATRIX, ds); x.globalAlpha = l.l0; x.drawImage?.(l.e.c, 0, 0, vw, vh); x.restore?.(); l.e.u = 0; }
          cm = l.pm; sm(x, cm, ds);
        } else if (tp == 20) o.onHostView?.({ hostViewId: wu[c + 32], rect: { x: rx, y: ry, width: rw, height: rh }, opacity: op });
      }
      while (cd-- > 0) x.restore?.();
      return { ...st };
    },
    destroy: () => (resetCaches(), pl.length = 0, frR()),
  };
}
