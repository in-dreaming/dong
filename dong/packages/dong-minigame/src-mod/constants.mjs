// SPDX-License-Identifier: MIT
export const DONG_WEB_ABI_VERSION = 2;
export const DONG_DRAWLIST_ABI_VERSION = 3;
export const TSFG_CAPABILITY_DENIED = -100;
export const DONG_KEY = Object.freeze({ ENTER: 40, BACKSPACE: 42 });
export const DONG_DRAW_CMD = Object.freeze({
  RECT: 0, ROUNDED_RECT: 1, IMAGE: 2, TEXT: 3, SHADOW: 4,
  LINEAR_GRADIENT: 5, RADIAL_GRADIENT: 6, CONIC_GRADIENT: 7, NINE_SLICE: 8,
  CLIP_PUSH: 10, CLIP_POP: 11, LAYER_PUSH: 12, LAYER_POP: 13,
  HOST_VIEW: 20, VIDEO_FRAME: 21, BACKDROP_FILTER: 22,
});
export const DONG_DRAW_FLAG = Object.freeze({
  INSET_SHADOW: 1, BORDER_DASHED: 2, BORDER_DOTTED: 4, HAS_TRANSFORM: 8, REPEATING: 16,
  ELLIPTICAL_RADII: 32, HAS_FILTER: 64, COLOR_MATRIX: 128, TEXTURE_PREMUL: 256,
  ADDITIVE: 512, PIXELATED: 1024,
});

const TRAPS = "fuel,depth,divide-zero,bounds,borrow-conflict,span-expired,span-readonly,span-escape,undefined-numeric,tdz,narrow,oom,invalid-handle,remainder-zero,shift-count,invalid-utf8".split(",");
export const LAYOUT = [3, 32, 288, 0, 4, 8, 24, 40, 56, 60, 64, 68, 72, 76, 92, 96];
export const SANS = "sans-serif";
export const NS_MS = 1000000n;
export const SM_G = 0x9e3779b97f4a7c15n;

export class WebCapabilityError extends Error {
  constructor(r, m, c = -100) {
    super(m || r);
    this.name = "WebCapabilityError";
    this.reason = r;
    this.code = c;
  }
}

export const trapName = (c) =>
  !c ? "none" : c == 12 ? "r05-execution-abort-oom" : c > 0 && c < 17 ? `r01-t-${TRAPS[c - 1]}` : "unknown-trap";
export const fail = (m) => { throw Error(m); };
export const deny = (r, m, c = -100) => { throw new WebCapabilityError(r, m, c); };
export const toU8 = (d, e) =>
  typeof d == "string" ? e(d) : d instanceof Uint8Array ? d : d.buffer ? new Uint8Array(d.buffer, d.byteOffset, d.byteLength) : new Uint8Array(d);
export const u64 = (v) => BigInt.asUintN(64, v);
export const splitMix = (s, d) => {
  for (let i = 0, z; i < d.length; i++) {
    z = u64(((s = u64(s + SM_G)) ^ (s >> 30n)) * 0xbf58476d1ce4e5b9n);
    z = u64((z ^ (z >> 27n)) * 0x94d049bb133111ebn);
    d[i] = Number((z ^ (z >> 31n)) & 255n);
  }
  return s;
};
export const toNs = (v, m) => {
  let c = v > 0 ? v : 0, w = Math.trunc(c);
  return BigInt(w) * (m ? NS_MS : 1000n) + BigInt(Math.trunc((c - w) * (m ? 1e6 : 1e3)));
};
export const normPath = (p) => String(p || "").trim().replace(/\\+/g, "/").replace(/^[./]+/, "");
export const primaryFam = (f) => {
  for (let s of String(f || "").split(",")) if ((s = s.trim().replace(/^["']+|["']+$/g, ""))) return s;
  return SANS;
};
export const isBlank = (c) =>
  c < 33 || (c > 126 && c < 161) || c == 173 || (c > 8202 && c < 8208) ||
  (c > 8233 && c < 8239) || (c > 8287 && c < 8304) || c == 12288 ||
  (c > 65023 && c < 65040) || c == 65279;

export function validateStaticWasmPath(raw) {
  let p = typeof raw == "string" ? raw.trim() : "";
  (!p || /[\0\\\r\n\t?#]|\.\.|%2e|%2f|%5c|^(?:[a-z][a-z0-9+.-]*:|\/\/)/i.test(p) || !/[^/]\.wasm(?:\.br)?$/i.test(p)) && deny("InvalidStaticWasmPath", raw);
  return p;
}

export function detectMinigamePlatform(env = globalThis, pref = "auto") {
  pref != "auto" && pref != "wechat" && pref != "douyin" && deny("InvalidMinigamePlatform", pref);
  let h = env || globalThis, x = h.WXWebAssembly, t = h.TTWebAssembly;
  let wx = pref != "douyin" && x?.instantiate?.call, tt = !wx && pref != "wechat" && t?.instantiate?.call;
  !wx && !tt && deny("MinigameRuntimeUnavailable");
  return { platform: wx ? "wechat" : "douyin", wasmApi: wx ? x : t, runtimeApi: (wx ? h.wx : h.tt) || null };
}
