// SPDX-License-Identifier: MIT
import { LAYOUT, deny, detectMinigamePlatform, fail, toU8, validateStaticWasmPath } from "./constants.mjs";
import { createMinigameHostImports } from "./host-imports.mjs";
import { diffCumulativeInput } from "./transforms.mjs";
import { createWebGL2Renderer } from "./webgl2-renderer.mjs";
import { createCanvas2DRenderer } from "./canvas2d-renderer.mjs";

export async function createDongMinigameApp(opts) {
  const wp = validateStaticWasmPath(opts?.wasmPath), env = opts.env || globalThis;
  const { platform: pl, wasmApi: wa, runtimeApi: rt } = detectMinigamePlatform(env, opts.platform);
  const H = createMinigameHostImports({ ...opts, runtimeApi: rt, platform: pl });
  const raw = await wa.instantiate(wp, H.imports), E = (raw?.instance || raw)?.exports;
  E?.memory?.buffer || fail("no-mem");
  H.attachMemory(E.memory); E._initialize?.();

  const [, g32, , rC, withZ, , , , dw, , gDv, withB, withS, regFont, , tSq, bind] = H._;
  bind(E, 0);
  const av = dw("abi_version"), li = dw("drawlist_layout_info");
  av && av() !== 2 && deny("AbiVersionMismatch");
  li && withZ(64, (p) => ((li(p, 16) >>> 0) < 16 || LAYOUT.some((v, i) => g32()[(p >>> 2) + i] !== v)) && fail("abi"));
  dw("set_script_quota")?.((opts.heapBytes || 8 << 20) >>> 0, (opts.arenaBytes || 1 << 19) >>> 0);

  let w = opts.width >>> 0 || 375, h = opts.height >>> 0 || 667, dp = Math.max(1, +opts.dpr || 1), dead = 0, kb = "";
  const g0 = (dw("create")(w, h) >>> 0) || fail("create");
  const W = (k, ...a) => dw(k)?.(g0, ...a), cph = () => W("commit_pending_hot_reload") | 0, ci = dw("call_tsfg_i32"), spk = (p) => W("set_tpak_pubkey", p) | 0;
  const cv = opts.canvas || rt?.createCanvas?.();
  const gl = opts.gl || cv?.getContext?.("webgl2", { alpha: 1, stencil: 1, premultipliedAlpha: 1 });
  const c2 = !gl ? opts.ctx2d || cv?.getContext?.("2d") : 0;
  const R = gl ? createWebGL2Renderer(gl, rt, H, opts) : c2 ? createCanvas2DRenderer(c2, rt, H, opts) : null;

  const mv = (v, b) => { const t = v?.changedTouches?.[0] || v?.touches?.[0]; t && W("mouse_move", t.clientX | 0, t.clientY | 0); b != null && W("mouse_button", 0, b); };
  const kbUp = (v, cm) => {
    const s = String(v?.value ?? ""), { deleteCount, insertText } = diffCumulativeInput(kb, s);
    for (let i = 0; i < deleteCount; i++) { W("key", 42, 1); W("key", 42, 0); }
    insertText && withS(insertText, (p, n) => W("text", p, n));
    cm ? (W("key", 40, 1), W("key", 40, 0), kb = "") : (kb = s);
  };
  const ev = [(v) => mv(v, 1), mv, (v) => mv(v, 0), () => mv(0, 0), (v) => kbUp(v, 0), (v) => kbUp(v, 1), () => (kb = "")];
  const hook = (p) => rt && "TouchStart,TouchMove,TouchEnd,TouchCancel,KeyboardInput,KeyboardConfirm,KeyboardComplete".split(",").map((k, i) => rt[p + k]?.(ev[i]));
  const ck = () => dead && fail("dead");
  const sc = (k, s, r) => (ck(), r && (kb = "", R?.resetCaches()), withS(s, (p, n) => W(k, p, n) | 0));
  const mc = (k, n, b) => (ck(), withS(n, (p, l) => withB(b, (q, m) => W(k, p, l, q, m) | 0)));
  const ep = (k, b) => (ck(), (b ? withB : withZ)(b || 0, (p, n) => withZ(8, (q) => ({ status: (b ? W(k, p, n, q) : W(k, q)) | 0, epoch: gDv().getBigUint64(q, 1) }))));

  bind(E, g0, R ? R.invalidateFonts : 0);
  opts.bindInput !== false && hook("on");

  return Object.freeze({
    platform: pl, mode: "single", wasmPath: wp, dynamicNativeCode: false, enginePtr: g0, exports: E, fontStats: H.fontStats, renderer: R,
    mountFile: (p, d) => (ck(), H.mountFile(p, d)),
    loadHtml: (s) => sc("load_html", s, 1),
    loadStaticModule: (s) => sc("load_static_module", s, 0),
    registerFont: (f, b, wt = 400, it = 0) => (ck(), regFont(f, b, wt, it)),
    registerVideoSource: (id, s, m) => (ck(), R?.registerVideoSource?.(id, s, m)),
    unregisterVideoSource: (id) => (ck(), R?.unregisterVideoSource?.(id)),
    clearMemoryFonts: () => (ck(), H.clearMemoryFonts()),
    setClipboardText: (s) => (ck(), H.setClipboardText(s)),
    getClipboardText: () => (ck(), H.getClipboardText()),
    loadTbc: (n, b) => mc("load_tbc", n, b),
    hotReloadTbc: (n, b) => mc("hot_reload_tbc", n, b),
    callTsfg: (k, a = []) => (ck(), withS(k, (p, n) => withZ(8, (op) => { H.clearLastTrap(); const sq = tSq(), s = (a.length && ci ? ci(g0, p, n, a.length, a[0] | 0, a[1] | 0, op) : W("call_tsfg", p, n, op)) | 0; return { status: s, value: gDv().getBigInt64(op, 1), trap: s && tSq() !== sq ? H.lastTrap : null }; }))),
    setTpakPublicKey: (k) => { ck(); if (!k) return spk(0); const b = toU8(k, H.enc); if (b.length !== 32) throw new RangeError("pk32"); return withB(b, spk); },
    mountTpak: (b) => ep("mount_tpak", b),
    rollbackTpak: () => ep("rollback_tpak", 0),
    commitPendingHotReload: () => (ck(), cph()),
    prepareNativePatch: () => ({ ok: false, status: -100, code: -100, reason: "CapabilityDenied" }),
    applyNativePatch: () => deny("CapabilityDenied"),
    getGcAllocCount: () => (ck(), BigInt(W("get_gc_alloc_count") ?? 0)),
    getLastTrap: () => (ck(), { code: W("get_last_trap") | 0, hostTrap: H.lastTrap }),
    getCursor: (x, y) => { ck(); const p = W("get_cursor", x | 0, y | 0) >>> 0; return p ? rC(p) : "default"; },
    tickAndRender: (dt = 16.6667) => { ck(); const t = dw("tick_dt"), c = Number.isFinite(dt) ? Math.max(0, Math.min(100, dt)) : 16.6667, status = (t ? t(g0, c) : W("tick")) | 0, stats = R?.render(E, g0, w, h, dp) ?? null; return (cph(), { status, stats }); },
    resize: (a, b, d = dp) => (ck(), w = Math.max(1, a | 0), h = Math.max(1, b | 0), dp = Math.max(1, d), cv && !opts.overlayMode && (cv.width = Math.round(w * dp), cv.height = Math.round(h * dp)), W("resize", w, h) | 0),
    flushPending: H.flushPending,
    getLogs: () => H.logs.slice(),
    destroy: () => dead || (dead = 1, hook("off"), R?.destroy(), bind(E, 0, 0), W("destroy")),
  });
}
