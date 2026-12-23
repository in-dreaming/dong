// SPDX-License-Identifier: MIT
import {
  NS_MS, SANS, SM_G, fail, isBlank, normPath, primaryFam, splitMix, toNs, toU8, trapName, u64,
} from "./constants.mjs";

export function createMinigameHostImports(opts = {}) {
  let env = opts.env || globalThis, rt = opts.runtimeApi || env.wx || env.tt;
  let tk = (k) => (k in env ? env[k] : globalThis[k]), TE = tk("TextEncoder"), TD = tk("TextDecoder");
  let te = TE?.call && new TE(), td = TD?.call && new TD();
  let enc = (s) => (te ? te.encode(s) : Uint8Array.from(unescape(encodeURIComponent(s)), (c) => c.charCodeAt()));
  let dec = (b) => {
    if (!b.length) return "";
    if (td) return td.decode(b);
    let s = "";
    for (let i = 0; i < b.length; i += 4096) s += String.fromCharCode(...b.subarray(i, i + 4096));
    try { return decodeURIComponent(escape(s)); } catch { return s; }
  };
  let vf = new Map(), L0 = [], P0 = new Set(), tM = new Map(), bM = new Map(), fS = new Set(), mC = new Map();
  let st = { probeHits: 0, tofuMisses: 0, fsCacheHits: 0, cdnRequests: 0, fontsRegistered: 0, measureCacheHits: 0, measureCacheMisses: 0 };
  let mm = 0, bf = 0, m8, m3, mf, md, gc = 0, lt = null, ts = 0, fb = null, ex = 0, g0 = 0, oF = 0, c2 = 0, x2 = 0, clp = "";
  let rs = opts.entropySeed != null ? u64(BigInt(opts.entropySeed)) : null;
  let sy = () => { if (mm.buffer != bf) { bf = mm.buffer; m8 = new Uint8Array(bf); m3 = new Uint32Array(bf); mf = new Float32Array(bf); md = new DataView(bf); } };
  let U = () => (sy(), m8), V = () => (sy(), m3), F = () => (sy(), mf), D = () => (sy(), md);
  let z2 = (a, b) => (V()[a >>> 2] = V()[b >>> 2] = 0);
  let s64 = (p, v) => D().setBigUint64(p >>> 0, v, 1);
  let f0 = (f) => ((f |= 0) < 0 || f > 2 ? 8 : 0), z0 = () => 0, e8 = () => 8;
  let dw = (k) => ex?.["dong_web_" + k], nr = () => opts.onNeedsRender?.();
  let rS = (p, n) => (n >>> 0 ? dec(U().subarray(p >>> 0, (p >>> 0) + (n >>> 0))) : "");
  let rC = (p) => { let a = p >>> 0, m = U(), i = a; while (a && m[i] && i - a < 512) i++; return a ? dec(m.subarray(a, i)) : ""; };
  let al0 = (n) => (dw("alloc")(Math.max(1, n)) >>> 0) || fail("OOM"), fr = (p) => p && dw("free")?.(p);
  let al = (n, fn) => { let p = al0(n); try { return fn(p); } finally { fr(p); } };
  let wb = (d, fn) => { let b = toU8(d, enc), l = b.length; return al(l, (p) => (l && U().set(b, p), fn(p, l))); };
  let ws = (s, fn) => wb(enc(String(s)), fn), wz = (n, fn) => al(n, (p) => (n && U().fill(0, p, p + n), fn(p)));
  let trk = (p) => (P0.add(p), p.finally(() => P0.delete(p)));
  let gFs = () => rt?.getFileSystemManager?.(), req = (url, success, failCb) => rt.request({ url, responseType: "arraybuffer", success, fail: failCb });
  let nw = () => BigInt(Date.now()) * NS_MS;
  if (opts.monotonicNowNs) nw = () => BigInt(opts.monotonicNowNs());
  else if (opts.deterministicClock) { let c = BigInt(opts.deterministicClock.startNs || 0), s = BigInt(opts.deterministicClock.stepNs ?? 1e3); nw = () => (c += s) - s; }
  else if (rt?.getPerformance?.()?.now) {
    let p = rt.getPerformance(), m = opts.platform == "douyin" || (rt == env.tt && !env.wx), t = p.now();
    if (!m) try { m = /devtools/i.test((rt.getDeviceInfo || rt.getSystemInfoSync)?.()?.platform); } catch {}
    nw = () => toNs(p.now() - t, m);
  } else if (env.performance?.now) nw = () => toNs(env.performance.now(), 1);
  for (let [k, v] of Object.entries(opts.files || {})) vf.set(normPath(k), toU8(v, enc));
  let fR = (d) => {
    if (rs != null) return void (rs = splitMix(rs, d));
    if (env.crypto?.getRandomValues) { for (let k = 0; k < d.length; k += 65536) env.crypto.getRandomValues(d.subarray(k, Math.min(65536 + k, d.length))); return; }
    let t = nw(); fb = splitMix(fb == null ? u64(t ^ 0x243f6a8885a308d3n) : u64(fb ^ (t * SM_G)), d);
  };
  let g2d = (w = 64, h = 64) => {
    if (!c2) { c2 = rt?.createOffscreenCanvas?.({ type: "2d", width: w, height: h }) || rt?.createCanvas?.() || 0; x2 = c2?.getContext?.("2d") || 0; }
    if (c2 && x2) { c2.width < w && (c2.width = w); c2.height < h && (c2.height = h); }
    return x2;
  };
  let cf = (f, w, i, s) => `${i ? "italic " : ""}${w || 400} ${s}px ${f?.trim() || SANS}`;
  let dr2 = (cx, fn, ch, x, y, w, h) => (cx.clearRect(0, 0, w, h), cx.font = fn, cx.fillStyle = "#fff", cx.textBaseline = "alphabetic", cx.fillText(ch, x, y), cx.getImageData(0, 0, w, h).data);
  let rf = (f, b, w = 400, i = 0) => {
    let fn = dw("register_memory_font");
    if (!fn || !g0 || !b?.length) return -1;
    let rc = ws(primaryFam(f), (p, n) => wb(b, (q, m) => fn(p, n, w | 0, i ? 1 : 0, q, m) | 0));
    rc || (st.fontsRegistered++, mC.clear(), dw("invalidate_commands")?.(g0), oF && oF(), nr());
    return rc;
  };
  let setClip = (s) => {
    clp = String(s ?? "");
    if (opts.clipboard?.setText) opts.clipboard.setText(clp);
    else if (rt?.setClipboardData) try { rt.setClipboardData({ data: clp }); } catch {}
    return !0;
  };
  let getClip = () => (opts.clipboard?.getText ? String(opts.clipboard.getText() ?? "") : clp);
  let lCdn = (f, s, w = 400, i = 0) => {
    f = primaryFam(f);
    let s0 = String(s || "").trim(), c = opts.cdnFallbackFontUrl, u0 = /^(java|vb)script:/i.test(s0) ? "" : s0 || (c?.call ? c(f, s) : c);
    let k = `${f}|${w | 0}|${+!!i}|${u0}`, rm = () => fS.delete(k);
    if (!u0 || fS.has(k)) return;
    fS.add(k);
    let h = 0, fs = gFs(), dir = rt?.env?.USER_DATA_PATH;
    for (let ch of u0) h = (h * 31 + ch.charCodeAt()) | 0;
    let fp = (dir = dir && dir + "/dong_fonts") && `${dir}/${(h >>> 0).toString(16)}.ttf`;
    try { let d = fp && fs?.readFileSync?.(fp); if (d && !rf(f, toU8(d, enc), w, i)) return void st.fsCacheHits++; } catch {}
    if (!rt?.request) return void rm();
    st.cdnRequests++;
    trk(new Promise((r) => req(u0, (v) => {
      let b = ((v?.statusCode / 100) | 0) == 2 && v.data && toU8(v.data, enc);
      b?.length && !rf(f, b, w, i) ? (() => { try { fp && fs && (fs.mkdirSync?.(dir, 1), fs.writeFileSync(fp, b.slice().buffer)); } catch {} })() : rm();
      r();
    }, () => (rm(), r()))));
  };
  let rLoc = (p) => {
    let k = normPath(p);
    if (vf.has(k)) return vf.get(k);
    try { let d = gFs()?.readFileSync?.(p); if (d) return toU8(d, enc); } catch {}
    return null;
  };
  let dNet = (id, sc, bd, er = "") => {
    let fn = dw("complete_fetch"), b = bd && toU8(bd, enc), eb = er && enc(String(er));
    if (!fn || !g0) return;
    let call = (p, n, ep, el) => fn(g0, id >>> 0, sc | 0, p, n, ep, el);
    let go = (p, n) => (eb?.length ? wb(eb, (ep, el) => call(p, n, ep, el)) : call(p, n, 0, 0));
    b?.length ? wb(b, go) : go(0, 0);
  };
  let lg = (l, p, n) => {
    let m = rS(p, n), t = nw();
    L0.length >= (opts.maxLogEntries || 1024) && L0.shift();
    L0.push({ level: l | 0, message: m, timestampNs: t });
    opts.onLog?.(l | 0, m, t);
  };
  let imports = {
    wasi_snapshot_preview1: {
      clock_time_get: (i, _p, r) => (s64(r, i ? nw() : BigInt(Date.now()) * NS_MS), 0),
      fd_write: (f, iv, n, ow) => {
        if (f < 1 || f > 2) return 8;
        let w = V(), m = U(), t = 0, s = "";
        for (let i = n >>> 0, j = iv >>> 2, l; i--; j += 2) (l = w[j + 1]) && (s += dec(m.subarray(w[j], w[j] + l)), t += l);
        w[ow >>> 2] = t; s && opts.onLog?.(f > 1 ? 3 : 1, s, nw()); return 0;
      },
      fd_seek: (f, _o, _w, r) => (s64(r, 0n), f0(f) ? 8 : 29),
      fd_close: f0, fd_read: (f, _i, _l, r) => (V()[r >>> 2] = 0, f0(f)),
      fd_fdstat_get: (f, s) => f0(f) || (U().fill(0, (s >>>= 0), s + 24)[s] = 2, 0),
      fd_fdstat_set_flags: e8, fd_prestat_get: e8, fd_prestat_dir_name: e8, path_open: e8,
      environ_sizes_get: z2, environ_get: z0, args_sizes_get: z2, args_get: z0, proc_exit: fail,
      random_get: (p, n) => ((n >>> 0) && fR(U().subarray(p >>> 0, (p >>> 0) + (n >>> 0))), 0),
    },
    tsfg_host: {
      monotonic_now_ns: () => nw(),
      fill_entropy: (p, n) => {
        p >>>= 0; n >>>= 0; if (!n) return 0;
        let m = U(); if (p + n > m.length) return -1;
        if (!opts.fillEntropy) return (fR(m.subarray(p, p + n)), 0);
        let t = new Uint8Array(n), r = opts.fillEntropy(t) | 0;
        return r || ((m = U()), p + n > m.length ? -1 : (m.set(t, p), 0));
      },
      on_memory_grow: (a, b) => (gc++, bf = 0, mm && sy(), opts.onMemoryGrow?.(a >>> 0, b >>> 0)),
      log_write: lg,
      on_trap: (c, p, n) => (ts++, opts.onTrap?.((lt = { trapCode: c, trapName: trapName(c), message: rS(p, n), timestampNs: nw() }))),
    },
    dong_host: {
      log: lg, fs_exists: (p, n) => +!!rLoc(rS(p, n)),
      fs_read_all: (p, n, a, c) => {
        let b = rLoc(rS(p, n)); if (!b) return (z2(a, c), 1);
        let l = b.length, d = l ? al0(l) : 0; l && U().set(b, d); V()[a >>> 2] = d; V()[c >>> 2] = l; return 0;
      },
      fetch_async: (_v, i, p, n) => {
        let q = rS(p, n), l = rLoc(q);
        trk(l || !rt?.request
          ? Promise.resolve().then(() => dNet(i, l ? 200 : 0, l, l ? "" : "no-req"))
          : new Promise((r) => req(q, (v) => (dNet(i, v?.statusCode ?? 200, v?.data, v?.statusCode == 0 ? "net" : ""), r()), (e) => (dNet(i, 0, 0, e?.errMsg || e?.message || "err"), r()))));
        return 0;
      },
      host_event: (a, b, c, d) => opts.onHostEvent?.(rS(a, b), rS(c, d)),
      can_handle_codepoint: (cp, fp, fn) => {
        let c = cp >>> 0, f = rS(fp, fn) || SANS, cx = g2d();
        if (!cx?.getImageData) return (lCdn(f), 0);
        if (isBlank(c)) return 1;
        let bk = f + "|" + (c >>> 8);
        if (bM.has(bk)) return (st.probeHits++, bM.get(bk));
        if (c > 0x10ffff) return 0;
        let g1 = (x) => dr2(cx, cf(f, 400, 0, 10), x, 1, 10, 12, 12);
        let tf = tM.get(f) || tM.set(f, g1("\u0378")).get(f), gs = g1(String.fromCodePoint(c));
        let ok = +(gs.some(Boolean) && !(tf.some(Boolean) && gs.every((v, i) => v == tf[i])));
        bM.set(bk, ok); ok || (st.tofuMisses++, lCdn(f)); return ok;
      },
      text_measure: (tp, tl, fp, fn, w, i, sz, op) => {
        let cx = g2d(); if (!cx?.measureText) return 0;
        let s = Math.max(1, sz || 16), f = rS(fp, fn), t = rS(tp, tl), k = `${f}|${w | 0}|${+!!i}|${s}|${t}`, met = mC.get(k);
        if (met) st.measureCacheHits++;
        else {
          st.measureCacheMisses++; cx.font = cf(f, w, i, s);
          let m = cx.measureText(t), a = m.actualBoundingBoxAscent || s * .8, d = m.actualBoundingBoxDescent || s * .2;
          met = [m.width || 0, a, d, Math.max(s * 1.2, a + d)];
          mC.size >= 2048 && mC.delete(mC.keys().next().value); mC.set(k, met);
        }
        F().set(met, op >>> 2); return 1;
      },
      request_font_load: (a, b, w, i, c, d) => {
        let f = primaryFam(rS(a, b) || SANS), s = rS(c, d), l = s && rLoc(s);
        l ? rf(f, l, (w | 0) > 0 ? w | 0 : 400, i ? 1 : 0) : lCdn(f, s, (w | 0) > 0 ? w | 0 : 400, i ? 1 : 0);
      },
      clipboard_get_text: (op, ol) => {
        let s = getClip(); if (!s) return (z2(op, ol), 0);
        let b = enc(s), d = al0(b.length + 1), m = U(); m.set(b, d); m[d + b.length] = 0;
        let w = V(); w[op >>> 2] = d; w[ol >>> 2] = b.length; return 1;
      },
      clipboard_set_text: (p, n) => +setClip(rS(p, n)),
      clipboard_has_text: () => +(getClip().length > 0),
    },
  };
  let rh = (sp, cp, px, d) => {
    let c = cp >>> 0, cx = g2d();
    if (isBlank(c) || !cx?.getImageData || c > 0x10ffff) return 0;
    let [, f, wt, it] = /^host:\/\/(.*):(\d+):(\d+)$/.exec(sp) || [, sp.slice(7), 400, 0];
    let ch = String.fromCodePoint(c), sc = Math.round(px * d) || 1, pd = Math.max(2, Math.ceil(2 * d)), fn = cf(f, +wt, +it, sc);
    cx.font = fn;
    let m = cx.measureText(ch), mb = (k, v) => Math.ceil(m["actualBoundingBox" + k] > 0 ? m["actualBoundingBox" + k] : v);
    let dx = mb("Left", 0) + pd, dy = mb("Ascent", sc * .85) + pd, w = dx + mb("Right", m.width || sc) + pd, h = dy + mb("Descent", sc * .25) + pd;
    let d0 = dr2(g2d(w, h), fn, ch, dx, dy, w, h), rg = 0;
    for (let i = 0, r; i < d0.length; i += 4) if (d0[i + 3] > 16 && (Math.abs((r = d0[i]) - d0[i + 1]) > 12 || Math.abs(r - d0[i + 2]) > 12)) { rg = 1; break; }
    return [w, h, -dx, dy, toU8(d0, enc), rg];
  };
  let rB = 0, rC0 = 32768, rI = 0, tI = 0, dg = 0, dn = 0;
  let rastG = (fn, g, fi, id, q0, qr, dp, r8 = 255, g8 = 255, b8 = 255) => {
    if (!fn) return 0;
    rI || (rI = al0(32), rB = al0(rC0));
    let go = () => fn(g, fi, id, q0, rB, rC0, rI), ok = go(), w = V(), j = rI >>> 2, rq = w[j + 6];
    !ok && rq > rC0 && (rq = al0(rq) >>> 0) && (fr(rB), rB = rq, rC0 = w[j + 6], ok = go(), w = V());
    if (!ok) return 0;
    let m = U(), [w1, h1, x1, y1, , rg, , ap] = w.subarray(j, j + 8), np = w1 * h1, ds = ap ? ap / qr : q0 < 4 || q0 > 256 ? Math.max(4, Math.min(256, Math.round(q0))) / qr : dp;
    if (!np || np * (rg ? 4 : 1) > rC0) return 0;
    let p1 = rg ? m.subarray(rB, rB + np * 4) : new Uint8Array(np * 4);
    if (!rg) for (let z = 0; z < np * 4; z += 4) p1[z] = r8, p1[z + 1] = g8, p1[z + 2] = b8, p1[z + 3] = m[rB + (z >> 2)];
    return [w1, h1, x1 | 0, y1 | 0, p1, rg, ds];
  };
  let loadImg = (g, id, onP, onI) => {
    tI || (tI = al0(24));
    if (!dw("get_texture_info")?.(g, id, tI)) return;
    let j = tI >>> 2, t = V(), w = t[j + 1], h = t[j + 2], p = t[j + 4] >>> 0, s = rt?.createImage && rC(t[j + 3]), d = dg;
    if (p && t[j + 5] >= w * h * 4 && w && h && onP) return onP(w, h, U().subarray(p, p + w * h * 4));
    if (s) { let m = rt.createImage(); m.onload = () => !dn && d == dg && (onI(m), dw("set_image_dimensions")?.(g, id, m.width, m.height), nr()); m.src = s; }
  };
  let readDL = (e, p) => wz(32, (ptr) => e.dong_web_get_drawlist(p, ptr) ? [0, 0, 0, 0] : [V()[ptr >>> 2] >>> 0, V()[(ptr >>> 2) + 1], V()[(ptr >>> 2) + 2] >>> 0, V()[(ptr >>> 2) + 4] >>> 0]);
  return {
    imports, enc, dec, logs: L0, fontStats: st,
    attachMemory: (m) => (mm = m, bf = 0, sy()),
    mountFile: (p, d) => vf.set(normPath(p), toU8(d, enc)),
    clearLastTrap: () => (lt = null),
    clearMeasureCache: () => mC.clear(),
    clearMemoryFonts: () => (dw("clear_memory_fonts")?.(), mC.clear()),
    setClipboardText: setClip,
    getClipboardText: getClip,
    flushPending: () => Promise.allSettled(P0).then(z0),
    get lastTrap() { return lt; },
    get growCount() { return gc; },
    _: [U, V, F, rC, wz, rh, al0, fr, dw, nr, D, wb, ws, rf, readDL, () => ts, (x, p, f) => { ex = x; g0 = p >>> 0; f != null && (oF = f); }, rastG, () => (dn = 1, fr(rB), fr(rI), fr(tI), rB = rI = tI = 0), loadImg, () => ++dg],
  };
}
