// SPDX-License-Identifier: MIT
import { IDENTITY_MATRIX, multiplyMatrix2d, transformRectAabb } from "./transforms.mjs";
import { fail } from "./constants.mjs";

const H0 = "#version 300 es\nprecision highp float;";
const VS = H0 + "in vec2 a;in vec4 r,c,u,p,d;uniform vec2 V,T1;uniform vec4 T0;out vec2 l,t,s;out vec4 v,w,rd;void main(){s=r.zw;vec2 q=r.xy+a*s;gl_Position=vec4(vec2(T0.x*q.x+T0.z*q.y+T1.x,T0.y*q.x+T0.w*q.y+T1.y)/max(V,1.)*vec2(2,-2)+vec2(-1,1),0,1);l=a;t=mix(u.xy,u.zw,a);v=c;w=p;rd=d;}";
const FS = H0 + "uniform sampler2D T;uniform int C,R;uniform float P[16];uniform vec4 L[16],G;in vec2 l,t,s;in vec4 v,w,rd;out vec4 o;float k(float x){return clamp(x,0.,1.);}float sd(vec2 p,vec2 h,vec4 rr){float r=clamp(p.x>0.?(p.y>0.?rr.z:rr.y):(p.y>0.?rr.w:rr.x),0.,min(h.x,h.y));vec2 q=abs(p)-h+r;return length(max(q,0.))+min(max(q.x,q.y),0.)-r;}float aa(float d){return k(.5-d/max(fwidth(d),1e-4));}void main(){float m=w.x,z=w.z,g=max(z*.6,.5);vec2 h=max(s*.5,1e-3),p=l*s-h;o=v;if(m>.5){if(m<1.5){float d=sd(p,h,rd);o.a*=z>0.?aa(d)-aa(d+z):aa(d);}else if(m<2.5)o.a*=1.-smoothstep(-g,g*2.,sd(p,max(h-w.w,1e-3),rd));else if(m<5.5){vec4 q=texture(T,t);o=m<3.5?q*v:vec4(m<4.5?v.rgb:q.rgb,v.a*q.a);if(m<3.5&&max(max(rd.x,rd.y),max(rd.z,rd.w))>.25)o.a*=aa(sd(p,h,rd));}else if(m<6.5){float d=sd(p,h,rd);if(d>0.)discard;o.a*=smoothstep(-g*2.,g*.25,d+w.w);}else if(m>9.5){if(sd(p,h,rd)>0.)discard;o=vec4(0.);}else{float c=cos(z),b=sin(z),e=abs(b)*h.x+abs(c)*h.y,x=m<7.5?(p.x*b-p.y*c+e)/max(1e-4,e*2.):m<8.5?length((l-G.xy)/max(G.zw,1e-4)):fract((atan((l.y-G.y)*s.y,(l.x-G.x)*s.x)-z+1.5708)/6.2832);x=R!=0&&C>1?P[0]+mod(x-P[0],max(1e-4,P[C-1]-P[0])):k(x);if(C>0){o=L[0];for(int i=1;i<16&&i<C;i++)o=mix(o,L[i],k((x-P[i-1])/max(1e-5,P[i]-P[i-1])));}if(max(max(rd.x,rd.y),max(rd.z,rd.w))>.25)o.a*=aa(sd(p,h,rd));o.a*=v.a;}}}";

export function createWebGL2Renderer(g, rt, H, o) {
  let [U, V, F, rC, , rh, al0, fr, dw, nr, , , , , dl] = H._;
  let A = 2048, T = 3553, B = 34962, R0 = 6408, FB = 36160;
  let pr = g.createProgram(), bt = (t) => g.bindTexture(T, t), bb = (b) => g.bindBuffer(B, b), bf = (f) => g.bindFramebuffer(FB, f);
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
  let wh = mkT(1, 1, new Uint8Array(4).fill(255)), at = mkT(A, A, null);
  let [uV, uT0, uT1, uC, uR, uP, uL, uG] = ["V", "T0", "T1", "C", "R", "P", "L", "G"].map((k) => g.getUniformLocation(pr, k));
  let fP = new Map(), gp = new Map(), img = new Map(), fb0 = [];
  let st = { commandCount: 0, drawCalls: 0, instancedQuads: 0, gradientDraws: 0, textGlyphs: 0, layerCount: 0 };
  let ax = 1, ay = 1, ah = 0, cn = 0, bx = 0, dp = 1, cm = IDENTITY_MATRIX, aF = null, lw = 0, lh = 0, rB = 0, rC0 = 32768, rI = 0, tI = 0, dn = 0, dg = 0;
  let fl = () => {
    if (!cn) return;
    bt(bx || wh); g.uniform4f(uT0, cm[0], cm[1], cm[2], cm[3]); g.uniform2f(uT1, cm[4], cm[5]);
    g.bufferSubData(B, 0, in0.subarray(0, cn * 20)); g.drawArraysInstanced(5, 0, 4, cn); st.drawCalls++; cn = 0;
  };
  let ps = (tx, ...a) => {
    if (a[2] <= 0 || a[3] <= 0) return;
    let t = tx || wh; cn && (bx != t || cn > 2047) && fl(); bx = t;
    in0.set(a, cn++ * 20); st.instancedQuads++;
  };
  let qs = (x, y, w, h, r, g0, b, a, m, p2, p3, r0, r1, r2, r3) => ps(0, x, y, w, h, r, g0, b, a, 0, 0, 1, 1, m, 0, p2, p3, r0, r1, r2, r3);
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
  let invalidateFonts = () => (fP.clear(), gp.clear(), ax = ay = 1, ah = 0);
  let resetCaches = () => { dg++; invalidateFonts(); for (let t of img.values()) t && dt(t); img.clear(); };
  return {
    stats: st, invalidateFonts, resetCaches,
    render(E, g0, w, h, d = 1) {
      let vw = Math.max(1, w), vh = Math.max(1, h), pw = Math.round(vw * (dp = Math.max(1, d))), ph = Math.round(vh * dp);
      if (lw != pw || lh != ph) for (let i = (lw = pw, lh = ph, fb0.length - 1), f; i >= 0; i--) !(f = fb0[i]).inUse && (f.w != pw || f.h != ph) && (g.deleteFramebuffer(f.f), dt(f.tx), g.deleteRenderbuffer(f.rb), fb0.splice(i, 1));
      for (let k in st) st[k] = 0;
      let [cp0, cn0, gp0, sp0] = dl(E, g0); st.commandCount = cn0;
      let cl = [], lo = [], sd = 0; aF = null; cm = IDENTITY_MATRIX; cn = 0; bx = 0;
      let sc = (r) => r ? (en(3089), g.scissor(Math.max(0, (r[0] * dp) | 0), Math.max(0, ph - Math.ceil((r[1] + r[3]) * dp)), Math.max(0, Math.ceil(r[2] * dp)), Math.max(0, Math.ceil(r[3] * dp)))) : di(3089);
      let mk = (b, r0, r1, r2, r3, op, rv, mt) => { fl(); let pm = cm; cm = mt; en(2960); cm0(0); sm(255); sf(rv); so(op); qs(b[0], b[1], b[2], b[3], 0, 0, 0, 0, 10, 0, 0, r0, r1, r2, r3); fl(); cm = pm; cm0(1); sm(0); };
      bf(null); vp(pw, ph); g.activeTexture(33984); g.useProgram(pr); g.uniform2f(uV, vw, vh); g.bindVertexArray(vao); bb(iv);
      [2929, 2884, 3089, 2960].map(di);
      !o.overlayMode && o.clearColor !== null && (cm0(1), sm(255), g.clearColor(...(o.clearColor || [0, 0, 0, 0])), g.clearStencil(0), g.clear(17408));
      en(3042); bl(770);
      for (let i = 0; i < cn0; i++) {
        let wu = V(), fv = F(), c = (cp0 + i * 168) >>> 2, tp = wu[c], f0 = wu[c + 1];
        let [rx, ry, rw, rh0, cr, cg, cb, ca, r0, r1, r2, r3, sw, b0, spr, op] = fv.subarray(c + 2, c + 18), mx = Math.max(r0, r1, r2, r3);
        if (tp < 2) qs(rx, ry, rw, rh0, cr, cg, cb, ca, tp && (mx > .25 || sw > 0) ? 1 : 0, sw, 0, r0, r1, r2, r3);
        else if (tp == 4) { let br = Math.max(.5, b0), pd = Math.max(br * 2 + Math.max(0, spr), 1); f0 & 1 ? qs(rx, ry, rw, rh0, cr, cg, cb, ca, 6, br, spr, r0, r1, r2, r3) : qs(rx - pd, ry - pd, rw + pd * 2, rh0 + pd * 2, cr, cg, cb, ca, 2, br, pd - spr, r0, r1, r2, r3); }
        else if (tp == 2) {
          let id = wu[c + 18], uv = fv.subarray(c + 19, c + 23), tx = img.get(id); uv.some(Boolean) || (uv = [0, 0, 1, 1]);
          if (id && tx == null) {
            img.set(id, 0); tI || (tI = al0(24));
            if (dw("get_texture_info")?.(g0, id, tI)) {
              let j = tI >>> 2, tw = V(), iw = tw[j + 1], ih = tw[j + 2], rp = tw[j + 4] >>> 0, s0 = rt?.createImage && rC(tw[j + 3]), d0 = dg;
              if (rp && tw[j + 5] >= iw * ih * 4 && iw && ih) img.set(id, tx = mkT(iw, ih, U().subarray(rp, rp + iw * ih * 4)));
              else if (s0) { let im = rt.createImage(); im.onload = () => { if (dn || d0 != dg) return; let pv = g.getParameter(32873); img.set(id, mkT(0, 0, im)); bt(pv); dw("set_image_dimensions")?.(g0, id, im.width, im.height); nr(); }; im.src = s0; }
            }
          }
          tx && ps(tx, rx, ry, rw, rh0, ca ? cr : 1, ca ? cg : 1, ca ? cb : 1, (ca || 1) * (op >= 0 ? Math.min(1, op) : 1), uv[0], uv[1], uv[2], uv[3], 3, 0, 0, 0, r0, r1, r2, r3);
        } else if (tp > 4 && tp < 8) {
          fl(); let sn = Math.min(wu[c + 31], 16);
          for (let j = 0, p0 = (sp0 + wu[c + 30] * 20) >>> 2; j < sn; j++, p0 += 5) sP[j] = fv[p0], sC.set(fv.subarray(p0 + 1, p0 + 5), j * 4);
          g.uniform1i(uC, sn); g.uniform1i(uR, f0 & 16 ? 1 : 0); g.uniform1fv(uP, sP); g.uniform4fv(uL, sC);
          g.uniform4f(uG, fv[c + 26], fv[c + 27], fv[c + 28], fv[c + 29]);
          qs(rx, ry, rw, rh0, 0, 0, 0, 1, tp + 2, fv[c + 25] * .01745329, 0, r0, r1, r2, r3); fl(); st.gradientDraws++;
        } else if (tp == 3) {
          let sz0 = fv[c + 33], sz = sz0 || Math.max(8, rh0 * .85), bx0 = sz0 ? fv[c + 34] : rx, by0 = sz0 ? fv[c + 35] : ry + rh0 * .8;
          let qr = Math.round(sz * 2) / 2 || 1, q0 = qr * dp, fn = dw("rasterize_glyph"), pf = dw("get_font_path");
          for (let k = (gp0 + wu[c + 23] * 24) >>> 2, e0 = k + wu[c + 24] * 6; k < e0; k += 6) {
            let a0 = V(), f1 = F(), id = a0[k], px = f1[k + 1], py = f1[k + 2], fi = a0[k + 3], up = a0[k + 4], k0 = `${fi}:${id}:${qr}:${dp}`, ge = gp.get(k0);
            if (ge == null) {
              let fp = fP.get(fi); fp == null && fP.set(fi, fp = fi ? rC(pf?.(g0, fi)) : "");
              let b = fp[4] == ":" ? rh(fp, id, qr, dp) : 0, ds = dp;
              if (!b && fn) {
                rI || (rI = al0(32), rB = al0(rC0));
                let go = () => fn(g0, fi, id, q0, rB, rC0, rI), ok = go(), ww = V(), j0 = rI >>> 2, rq = ww[j0 + 6];
                if (!ok && rq > rC0) { let nb = al0(rq) >>> 0; nb && (fr(rB), rB = nb, rC0 = rq, ok = go(), ww = V()); }
                if (ok) {
                  let m = U(), [w1, h1, x1, y1, , rg, , ap] = ww.subarray(j0, j0 + 8), np = w1 * h1;
                  ds = ap ? ap / qr : q0 < 4 || q0 > 256 ? Math.max(4, Math.min(256, Math.round(q0))) / qr : dp;
                  if (np && np * (rg ? 4 : 1) <= rC0) {
                    let p1 = rg ? m.subarray(rB, rB + np * 4) : new Uint8Array(np * 4).fill(255);
                    for (let z = 0; !rg && z < np; z++) p1[z * 4 + 3] = m[rB + z];
                    b = [w1, h1, x1 | 0, y1 | 0, p1, rg];
                  }
                }
              }
              gp.set(k0, ge = b ? upG(b, ds) : 0);
            }
            if (ge) { let s = up ? sz / up : 1; ps(at, bx0 + px * s + ge[6], by0 + py * s - ge[7], ge[4], ge[5], cr, cg, cb, ca, ge[0], ge[1], ge[2], ge[3], ge[8]); st.textGlyphs++; }
          }
        } else if (tp == 10) {
          fl(); let pv = cl.at(-1)?.b || [0, 0, vw, vh], mt = cm.slice(), ab = transformRectAabb([rx, ry, rw, rh0], mt);
          let x = Math.max(pv[0], ab[0]), y = Math.max(pv[1], ab[1]), b = [x, y, Math.max(0, Math.min(pv[0] + pv[2], ab[0] + ab[2]) - x), Math.max(0, Math.min(pv[1] + pv[3], ab[1] + ab[3]) - y)], ir = mx > .25;
          cl.push({ b, rw: [rx, ry, rw, rh0], rd: [r0, r1, r2, r3], ir, mt }); sc(b);
          ir && (sd || (sm(255), g.clearStencil(0), g.clear(1024)), mk([rx, ry, rw, rh0], r0, r1, r2, r3, 7682, sd++, mt), sf(sd), so(7680));
        } else if (tp == 11 && cl.length) {
          fl(); let pp = cl.pop();
          pp.ir && sd > 0 && (mk(pp.rw, pp.rd[0], pp.rd[1], pp.rd[2], pp.rd[3], 7683, sd--, pp.mt), sd ? (sf(sd), so(7680)) : di(2960));
          sc(cl.at(-1)?.b);
        } else if (tp == 12) {
          fl(); let l0 = Number.isFinite(op) ? Math.max(0, Math.min(1, op)) : 1, lc = f0 & 8 ? Array.from(fv.subarray(c + 36, c + 42)) : IDENTITY_MATRIX;
          let uf = l0 < .999, e = uf ? getF(pw, ph) : 0, pF = aF, pC = cl, pS = sd;
          uf && (aF = e.f, cl = [], sd = 0, bf(e.f), vp(pw, ph), di(3089), di(2960), g.clearColor(0, 0, 0, 0), sm(255), g.clearStencil(0), g.clear(17408));
          lo.push({ uf, e, l0, pF, pC, pS, pm: cm }); cm = multiplyMatrix2d(cm, lc); st.layerCount++;
        } else if (tp == 13 && lo.length) {
          fl(); let l = lo.pop();
          l.uf && (aF = l.pF, cl = l.pC, sd = l.pS, bf(aF), vp(pw, ph), sc(cl.at(-1)?.b), sd ? (en(2960), sf(sd)) : di(2960), cm = IDENTITY_MATRIX, bl(1), ps(l.e.tx, 0, 0, vw, vh, l.l0, l.l0, l.l0, l.l0, 0, 1, 1, 0, 3), fl(), bl(770), l.e.inUse = 0);
          cm = l.pm;
        } else if (tp == 20) fl(), o.onHostView?.({ hostViewId: wu[c + 32], rect: { x: rx, y: ry, width: rw, height: rh0 }, opacity: op });
      }
      return fl(), { ...st };
    },
    destroy() {
      dn = 1; resetCaches(); g.deleteProgram(pr); g.deleteVertexArray(vao);
      [qv, iv].map((b) => g.deleteBuffer(b)); [wh, at].map(dt);
      fb0.map((f) => (g.deleteFramebuffer(f.f), dt(f.tx), g.deleteRenderbuffer(f.rb))); [rB, rI, tI].map(fr);
    },
  };
}
