// SPDX-License-Identifier: MIT
import { IDENTITY_MATRIX, clamp, clampOp, multiplyMatrix2d, nineSliceQuads, normUv, transformRectAabb } from "./transforms.mjs";
import { fail } from "./constants.mjs";

const H0 = "#version 300 es\nprecision highp float;";
const VS = H0 + "in vec2 a;in vec4 r,c,u,p,d;uniform vec2 V,T1;uniform vec4 T0;out vec2 l,t,s;out vec4 v,w,rd;void main(){s=r.zw;vec2 q=r.xy+a*s;gl_Position=vec4(vec2(T0.x*q.x+T0.z*q.y+T1.x,T0.y*q.x+T0.w*q.y+T1.y)/max(V,1.)*vec2(2,-2)+vec2(-1,1),0,1);l=a;t=mix(u.xy,u.zw,a);v=c;w=p;rd=d;}";
const FS = H0 + "uniform sampler2D T;uniform int C,R;uniform float P[16];uniform vec4 L[16],G;in vec2 l,t,s;in vec4 v,w,rd;out vec4 o;float k(float x){return clamp(x,0.,1.);}float sd(vec2 p,vec2 h,vec4 r){float a=clamp(p.x>0.?(p.y>0.?r.z:r.y):(p.y>0.?r.w:r.x),0.,min(h.x,h.y));vec2 q=abs(p)-h+a;return length(max(q,0.))+min(max(q.x,q.y),0.)-a;}float aa(float d){return k(.5-d/max(fwidth(d),1e-4));}void main(){float m=w.x,z=w.z,g=max(z*.6,.5),mr=max(max(rd.x,rd.y),max(rd.z,rd.w));vec2 h=max(s*.5,1e-3),p=l*s-h;o=v;if(m>.5){if(m<1.5){float d=sd(p,h,rd),a=z>0.?aa(d)-aa(d+z):aa(d);if(z>0.&&w.y>.5&&a>0.){float pm=2.*(s.x+s.y),e=w.y<1.5?1.:0.,ar=h.y-abs(p.y)<=h.x-abs(p.x)?(p.y<=0.?p.x+h.x:pm*.5+h.x-p.x):(p.x>=0.?s.x+p.y+h.y:pm-h.y-p.y),pr=pm/max(floor(pm/max(z*(e>0.?5.:2.1),e>0.?7.:3.)+.5),4.),ph=fract(ar/pr)*pr;a*=k(.5-(e>0.?abs(ph-pr*.3)-pr*.3:length(vec2(ph-pr*.5,d+z*.5))-z*.48));}o.a*=a;}else if(m<2.5)o.a*=1.-smoothstep(-g,g*2.,sd(p,max(h-w.w,1e-3),rd));else if(m<5.5){vec4 q=texture(T,t);o=m<3.5?q*v:vec4(m<4.5?v.rgb:q.rgb,v.a*q.a);if(m<3.5&&mr>.25){float e=aa(sd(p,h,rd));o=vec4(w.y>.5?o.rgb*e:o.rgb,o.a*e);}}else if(m<6.5){float d=sd(p,h,rd);if(d>0.)discard;o.a*=smoothstep(-g*2.,g*.25,d+w.w);}else if(m>10.5){vec2 u=G.xy;o=(texture(T,t)*4.+texture(T,t+u)+texture(T,t-u)+texture(T,t+vec2(u.x,-u.y))+texture(T,t-vec2(u.x,-u.y)))/8.;if(G.w>.5)o.rgb=clamp(mat3(L[0].rgb,L[1].rgb,L[2].rgb)*o.rgb+L[3].rgb*o.a,0.,o.a);o*=(mr>.25?aa(sd(p,h,rd)):1.)*G.z;}else if(m>9.5){if(sd(p,h,rd)>0.)discard;o=vec4(0.);}else{float c=cos(z),b=sin(z),e=abs(b)*h.x+abs(c)*h.y,x=m<7.5?(p.x*b-p.y*c+e)/max(1e-4,e*2.):m<8.5?length((l-G.xy)/max(G.zw,1e-4)):fract((atan((l.y-G.y)*s.y,(l.x-G.x)*s.x)-z+1.5708)/6.2832);x=R!=0&&C>1?P[0]+mod(x-P[0],max(1e-4,P[C-1]-P[0])):k(x);if(C>0){o=L[0];for(int i=1;i<16&&i<C;i++)o=mix(o,L[i],k((x-P[i-1])/max(1e-5,P[i]-P[i-1])));}if(mr>.25)o.a*=aa(sd(p,h,rd));o.a*=v.a;}}}";

export function createWebGL2Renderer(g, rt, H, o) {
  let [, V, F, rC, , rh, , , dw, , , , , , dl, , , rastG, frR, loadImg, bumpG] = H._;
  let A = 2048, T = 3553, B = 34962, R0 = 6408, FB = 36160, pr = g.createProgram();
  let bt = (t) => g.bindTexture(T, t), bb = (b) => g.bindBuffer(B, b), bf = (f) => g.bindFramebuffer(FB, f);
  let en = (k) => g.enable(k), di = (k) => g.disable(k), dt = (t) => g.deleteTexture(t), sm = (m) => g.stencilMask(m);
  let sf = (r) => g.stencilFunc(514, r, 255), so = (op) => g.stencilOp(7680, 7680, op), cm0 = (v) => g.colorMask(v, v, v, v);
  let bl = (s) => g.blendFuncSeparate(s, 771, 1, 771), vp = (w, h) => g.viewport(0, 0, w, h);
  let sh = (k, s) => { let x = g.createShader(k); g.shaderSource(x, s); g.compileShader(x); g.getShaderParameter(x, 35713) || fail(4); g.attachShader(pr, x); g.deleteShader(x); };
  sh(35633, VS); sh(35632, FS);
  for (let i = 0; i < 6; i++) g.bindAttribLocation(pr, i, "arcupd"[i]);
  g.linkProgram(pr); g.getProgramParameter(pr, 35714) || fail(5);
  let in0 = new Float32Array(40960), sP = new Float32Array(16), sC = new Float32Array(64), qv = g.createBuffer(), iv = g.createBuffer(), vao = g.createVertexArray();
  let mkT = (w, h, px, t = g.createTexture()) => {
    bt(t); for (let k = 10240; k < 10244; k++) g.texParameteri(T, k, k < 10242 ? 9729 : 33071);
    w ? g.texImage2D(T, 0, R0, w, h, 0, R0, 5121, px) : g.texImage2D(T, 0, R0, R0, 5121, px); return t;
  };
  bb(qv); g.bufferData(B, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), 35044);
  bb(iv); g.bufferData(B, in0.byteLength, 35048); g.bindVertexArray(vao);
  for (let i = 0; i < 6; i++) bb(i ? iv : qv), g.enableVertexAttribArray(i), g.vertexAttribPointer(i, i ? 4 : 2, 5126, 0, i ? 80 : 0, i ? (i - 1) * 16 : 0), g.vertexAttribDivisor(i, i ? 1 : 0);
  g.pixelStorei(3317, 1);
  let wh = mkT(1, 1, new Uint8Array(4).fill(255)), at = mkT(A, A, null), Z4 = [0, 0, 0, 0];
  let [uV, uT0, uT1, uC, uR, uP, uL, uG] = ["V", "T0", "T1", "C", "R", "P", "L", "G"].map((k) => g.getUniformLocation(pr, k));
  let fP = new Map(), gp = new Map(), img = new Map(), vid = new Map(), fb0 = [];
  let st = { commandCount: 0, drawCalls: 0, instancedQuads: 0, gradientDraws: 0, textGlyphs: 0, layerCount: 0, nineSlices: 0, videoFrames: 0, backdropFilters: 0 };
  let ax = 1, ay = 1, ah = 0, cn = 0, bx = 0, bp = 0, dp = 1, cm = IDENTITY_MATRIX, aF = null, lw = 0, lh = 0;
  let fl = () => {
    if (!cn) return;
    bp && bl(1); bt(bx || wh); g.uniform4f(uT0, cm[0], cm[1], cm[2], cm[3]); g.uniform2f(uT1, cm[4], cm[5]);
    g.bufferSubData(B, 0, in0.subarray(0, cn * 20)); g.drawArraysInstanced(5, 0, 4, cn); bp && bl(770); st.drawCalls++; cn = 0;
  };
  let ps = (tx, x, y, w, h, r, g0, b, a, u0 = 0, v0 = 0, u1 = 1, v1 = 1, m = 0, p1 = 0, p2 = 0, p3 = 0, rd = Z4, pm = 0) => {
    if (w <= 0 || h <= 0) return;
    let t = tx || wh; cn && (bx != t || bp != pm || cn > 2047) && fl(); bx = t; bp = pm;
    in0.set([x, y, w, h, r, g0, b, a, u0, v0, u1, v1, m, p1, p2, p3, ...rd], cn++ * 20); st.instancedQuads++;
  };
  let qs = (x, y, w, h, r, g0, b, a, m, p1, p2, p3, rd) => ps(0, x, y, w, h, r, g0, b, a, 0, 0, 1, 1, m, p1, p2, p3, rd);
  let upG = (b, ds = dp) => {
    let [w, h] = b; ax + w > 2047 && (ax = 1, ay += ah + 1, ah = 0); ay + h > 2047 && (fl(), ax = ay = 1, ah = 0, gp.clear());
    let x = ax, y = ay; ax += w + 1; ah = Math.max(ah, h); bt(at); g.texSubImage2D(T, 0, x, y, w, h, R0, 5121, b[4]);
    return [x / A, y / A, (x + w) / A, (y + h) / A, w / ds, h / ds, b[2] / ds, b[3] / ds, b[5] ? 5 : 4];
  };
  let getF = (w, h) => {
    let e = fb0.find((f) => !f.inUse && f.w == w && f.h == h); if (e) return e.inUse = 1, e;
    let f = g.createFramebuffer(), tx = mkT(w, h, null), rb = g.createRenderbuffer();
    g.bindRenderbuffer(36161, rb); g.renderbufferStorage(36161, 35056, w, h);
    bf(f); g.framebufferTexture2D(FB, 36064, T, tx, 0); g.framebufferRenderbuffer(FB, 33306, 36161, rb); bf(aF);
    return fb0.push((e = { f, tx, rb, w, h, inUse: 1 })), e;
  };
  let regV = (id, s, mt = {}) => {
    let k = id >>> 0, pv = vid.get(k); pv && !pv.ex && pv.tx && pv.s != s && dt(pv.tx);
    vid.set(k, { s, tx: mt.isExternalTexture ? s : 0, lt: -1, ex: !!mt.isExternalTexture });
  };
  let unregV = (id) => { let k = id >>> 0, pv = vid.get(k); pv && (!pv.ex && pv.tx && dt(pv.tx), vid.delete(k)); };
  let resV = (id) => {
    let e = vid.get(id >>> 0), s = e?.s; if (!s || e.ex) return e?.tx || 0;
    let iv0 = typeof s.readyState == "number", ct = typeof s.currentTime == "number" ? s.currentTime : -2;
    if ((iv0 && s.readyState < 2) || !(s.videoWidth || s.width) || !(s.videoHeight || s.height) || (e.tx && iv0 && ct >= 0 && ct == e.lt)) return e.tx;
    return e.lt = ct, e.tx = mkT(0, 0, s, e.tx || g.createTexture());
  };
  let invalidateFonts = () => (fP.clear(), gp.clear(), ax = ay = 1, ah = 0);
  let resetCaches = () => { bumpG(); invalidateFonts(); for (let t of img.values()) t && dt(t); img.clear(); };
  return {
    stats: st, invalidateFonts, resetCaches, registerVideoSource: regV, unregisterVideoSource: unregV,
    render(E, g0, w, h, d = 1) {
      let vw = Math.max(1, w), vh = Math.max(1, h), pw = Math.round(vw * (dp = Math.max(1, d))), ph = Math.round(vh * dp);
      if (lw != pw || lh != ph) for (let i = (lw = pw, lh = ph, fb0.length - 1), f; i >= 0; i--) !(f = fb0[i]).inUse && (f.w != pw || f.h != ph) && (g.deleteFramebuffer(f.f), dt(f.tx), g.deleteRenderbuffer(f.rb), fb0.splice(i, 1));
      for (let k in st) st[k] = 0;
      let [cp0, cn0, gp0, sp0] = dl(E, g0); st.commandCount = cn0;
      let cl = [], lo = [], sd = 0; aF = null; cm = IDENTITY_MATRIX; cn = 0; bx = 0; bp = 0;
      let sc = (r) => r ? (en(3089), g.scissor(Math.max(0, (r[0] * dp) | 0), Math.max(0, ph - Math.ceil((r[1] + r[3]) * dp)), Math.max(0, Math.ceil(r[2] * dp)), Math.max(0, Math.ceil(r[3] * dp)))) : di(3089);
      let mk = (b, rd, op, rv, mt) => { fl(); let pm = cm; cm = mt; en(2960); cm0(0); sm(255); sf(rv); so(op); qs(...b, 0, 0, 0, 0, 10, 0, 0, 0, rd); fl(); cm = pm; cm0(1); sm(0); };
      let ldIm = (id) => { let tx = img.get(id); if (id && tx == null) { img.set(id, 0); loadImg(g0, id, (iw, ih, px) => img.set(id, (tx = mkT(iw, ih, px))), (im) => { let pv = g.getParameter(32873); img.set(id, mkT(0, 0, im)); bt(pv); }); } return tx; };
      bf(null); vp(pw, ph); g.activeTexture(33984); g.useProgram(pr); g.uniform2f(uV, vw, vh); g.bindVertexArray(vao); bb(iv);
      [2929, 2884, 3089, 2960].map(di);
      !o.overlayMode && o.clearColor !== null && (cm0(1), sm(255), g.clearColor(...(o.clearColor || Z4)), g.clearStencil(0), g.clear(17408));
      en(3042); bl(770);
      for (let i = 0; i < cn0; i++) {
        let wu = V(), fv = F(), c = (cp0 + i * 288) >>> 2, tp = wu[c], f0 = wu[c + 1];
        let [rx, ry, rw, rh0, cr, cg, cb, ca, r0, r1, r2, r3, sw, b0, spr, op] = fv.subarray(c + 2, c + 18), rd = [r0, r1, r2, r3], mx = Math.max(...rd);
        let op0 = clampOp(op), uv = normUv([...fv.subarray(c + 19, c + 23)]);
        if (tp < 2) qs(rx, ry, rw, rh0, cr, cg, cb, ca, tp && (mx > .25 || sw > 0) ? 1 : 0, sw > 0 ? (f0 & 2 ? 1 : f0 & 4 ? 2 : 0) : 0, sw, 0, rd);
        else if (tp == 4) { let br = Math.max(.5, b0), pd = Math.max(br * 2 + Math.max(0, spr), 1); f0 & 1 ? qs(rx, ry, rw, rh0, cr, cg, cb, ca, 6, 0, br, spr, rd) : qs(rx - pd, ry - pd, rw + pd * 2, rh0 + pd * 2, cr, cg, cb, ca, 2, 0, br, pd - spr, rd); }
        else if (tp == 2 || tp == 8) {
          let tx = ldIm(wu[c + 18]), pm = f0 & 256 ? 1 : 0, ta = clamp(ca, 0, 1) * op0, tr = pm ? cr * ta : cr, tg = pm ? cg * ta : cg, tb = pm ? cb * ta : cb;
          tx && (tp == 2 ? ps(tx, rx, ry, rw, rh0, tr, tg, tb, ta, ...uv, 3, pm, 0, 0, rd, pm) : (nineSliceQuads(rx, ry, rw, rh0, uv, fv.subarray(c + 42, c + 46), fv.subarray(c + 46, c + 50)).map((q) => ps(tx, q[0], q[1], q[2], q[3], tr, tg, tb, ta, q[4], q[5], q[6], q[7], 3, pm, 0, 0, Z4, pm)), st.nineSlices++));
        } else if (tp == 21) { let tx = resV(wu[c + 68]), pm = f0 & 256 ? 1 : 0, vc = pm ? op0 : 1; tx ? ps(tx, rx, ry, rw, rh0, vc, vc, vc, op0, ...uv, 3, pm, 0, 0, rd, pm) : qs(rx, ry, rw, rh0, .094, .11, .141, .85 * op0, 1, 0, 0, 0, rd); st.videoFrames++; }
        else if (tp == 22 && rw > 0 && rh0 > 0) {
          fl(); let br = Math.max(0, fv[c + 50] || 0), fo = clampOp(fv[c + 51]), hm = f0 & 128 ? 1 : 0, sg = br > .25 ? Math.min(br * .5 * dp, 16) : 0;
          let cp = getF(pw, ph), ab = transformRectAabb([rx, ry, rw, rh0], cm);
          let px = clamp(Math.floor(ab[0] * dp), 0, pw), pt = clamp(Math.floor(ab[1] * dp), 0, ph);
          let bw = clamp(Math.ceil(ab[2] * dp), 1, pw - px), bh = clamp(Math.ceil(ab[3] * dp), 1, ph - pt), pb = Math.max(0, ph - pt - bh);
          let pd = Math.ceil(sg * 2), cx = clamp(px - pd, 0, pw), ct = clamp(pt - pd, 0, ph);
          let ce = Math.min(pw, px + bw + pd), cf = Math.min(ph, pt + bh + pd), cw = ce - cx, ch = cf - ct, cb = ph - cf;
          bt(cp.tx); cw > 0 && ch > 0 && g.copyTexSubImage2D?.(T, 0, cx, cb, cx, cb, cw, ch);
          hm && (sC.set(fv.subarray(c + 52, c + 68)), g.uniform4fv(uL, sC));
          g.uniform4f(uG, sg / pw, sg / ph, fo, hm);
          ps(cp.tx, rx, ry, rw, rh0, 1, 1, 1, 1, px / pw, (pb + bh) / ph, (px + bw) / pw, pb / ph, 11, 0, 0, 0, rd, 1); fl();
          cp.inUse = 0; st.backdropFilters++;
        } else if (tp > 4 && tp < 8) {
          fl(); let sn = Math.min(wu[c + 31], 16);
          for (let j = 0, p0 = (sp0 + wu[c + 30] * 20) >>> 2; j < sn; j++, p0 += 5) sP[j] = fv[p0], sC.set(fv.subarray(p0 + 1, p0 + 5), j * 4);
          g.uniform1i(uC, sn); g.uniform1i(uR, f0 & 16 ? 1 : 0); g.uniform1fv(uP, sP); g.uniform4fv(uL, sC);
          g.uniform4f(uG, fv[c + 26], fv[c + 27], fv[c + 28], fv[c + 29]);
          qs(rx, ry, rw, rh0, 0, 0, 0, 1, tp + 2, 0, fv[c + 25] * .01745329, 0, rd); fl(); st.gradientDraws++;
        } else if (tp == 3) {
          let sz0 = fv[c + 33], sz = sz0 || Math.max(8, rh0 * .85), bx0 = sz0 ? fv[c + 34] : rx, by0 = sz0 ? fv[c + 35] : ry + rh0 * .8;
          let qr = Math.round(sz * 2) / 2 || 1, q0 = qr * dp, fn = dw("rasterize_glyph"), pf = dw("get_font_path");
          for (let k = (gp0 + wu[c + 23] * 24) >>> 2, e0 = k + wu[c + 24] * 6; k < e0; k += 6) {
            let a0 = V(), f1 = F(), id = a0[k], px = f1[k + 1], py = f1[k + 2], fi = a0[k + 3], up = a0[k + 4], k0 = `${fi}:${id}:${qr}:${dp}`, ge = gp.get(k0);
            if (ge == null) {
              let fp = fP.get(fi); fp == null && fP.set(fi, fp = fi ? rC(pf?.(g0, fi)) : "");
              let b = fp[4] == ":" ? rh(fp, id, qr, dp) : rastG(fn, g0, fi, id, q0, qr, dp);
              gp.set(k0, ge = b ? upG(b, b[6] || dp) : 0);
            }
            if (ge) { let s = up ? sz / up : 1; ps(at, bx0 + px * s + ge[6], by0 + py * s - ge[7], ge[4], ge[5], cr, cg, cb, ca, ge[0], ge[1], ge[2], ge[3], ge[8]); st.textGlyphs++; }
          }
        } else if (tp == 10) {
          fl(); let pv = cl.at(-1)?.b || [0, 0, vw, vh], mt = cm.slice(), ab = transformRectAabb([rx, ry, rw, rh0], mt);
          let x = Math.max(pv[0], ab[0]), y = Math.max(pv[1], ab[1]), b = [x, y, Math.max(0, Math.min(pv[0] + pv[2], ab[0] + ab[2]) - x), Math.max(0, Math.min(pv[1] + pv[3], ab[1] + ab[3]) - y)], ir = mx > .25;
          cl.push({ b, rw: [rx, ry, rw, rh0], rd, ir, mt }); sc(b);
          ir && (sd || (sm(255), g.clearStencil(0), g.clear(1024)), mk([rx, ry, rw, rh0], rd, 7682, sd++, mt), sf(sd), so(7680));
        } else if (tp == 11 && cl.length) {
          fl(); let pp = cl.pop();
          pp.ir && sd > 0 && (mk(pp.rw, pp.rd, 7683, sd--, pp.mt), sd ? (sf(sd), so(7680)) : di(2960));
          sc(cl.at(-1)?.b);
        } else if (tp == 12) {
          fl(); let lc = f0 & 8 ? Array.from(fv.subarray(c + 36, c + 42)) : IDENTITY_MATRIX;
          let uf = op0 < .999, e = uf ? getF(pw, ph) : 0, pF = aF, pC = cl, pS = sd;
          uf && (aF = e.f, cl = [], sd = 0, bf(e.f), vp(pw, ph), di(3089), di(2960), g.clearColor(...Z4), sm(255), g.clearStencil(0), g.clear(17408));
          lo.push({ uf, e, l0: op0, pF, pC, pS, pm: cm }); cm = multiplyMatrix2d(cm, lc); st.layerCount++;
        } else if (tp == 13 && lo.length) {
          fl(); let l = lo.pop();
          l.uf && (aF = l.pF, cl = l.pC, sd = l.pS, bf(aF), vp(pw, ph), sc(cl.at(-1)?.b), sd ? (en(2960), sf(sd)) : di(2960), cm = IDENTITY_MATRIX, ps(l.e.tx, 0, 0, vw, vh, l.l0, l.l0, l.l0, l.l0, 0, 1, 1, 0, 3, 1, 0, 0, Z4, 1), fl(), l.e.inUse = 0);
          cm = l.pm;
        } else if (tp == 20) fl(), o.onHostView?.({ hostViewId: wu[c + 32], rect: { x: rx, y: ry, width: rw, height: rh0 }, opacity: op });
      }
      return fl(), { ...st };
    },
    destroy() {
      resetCaches(); for (let v of vid.values()) !v.ex && v.tx && dt(v.tx); vid.clear();
      g.deleteProgram(pr); g.deleteVertexArray(vao);
      [qv, iv].map((b) => g.deleteBuffer(b)); [wh, at].map(dt);
      fb0.map((f) => (g.deleteFramebuffer(f.f), dt(f.tx), g.deleteRenderbuffer(f.rb))); frR();
    },
  };
}
