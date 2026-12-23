// SPDX-License-Identifier: MIT
export declare const DONG_WEB_ABI_VERSION: 2;
export declare const DONG_DRAWLIST_ABI_VERSION: 3;
export declare const TSFG_CAPABILITY_DENIED: -100;

export declare const DONG_KEY: Readonly<{
  ENTER: 40;
  BACKSPACE: 42;
}>;

export declare const DONG_DRAW_CMD: Readonly<{
  RECT: 0;
  ROUNDED_RECT: 1;
  IMAGE: 2;
  TEXT: 3;
  SHADOW: 4;
  LINEAR_GRADIENT: 5;
  RADIAL_GRADIENT: 6;
  CONIC_GRADIENT: 7;
  NINE_SLICE: 8;
  CLIP_PUSH: 10;
  CLIP_POP: 11;
  LAYER_PUSH: 12;
  LAYER_POP: 13;
  HOST_VIEW: 20;
  VIDEO_FRAME: 21;
  BACKDROP_FILTER: 22;
}>;

export declare const DONG_DRAW_FLAG: Readonly<{
  INSET_SHADOW: number;
  BORDER_DASHED: number;
  BORDER_DOTTED: number;
  HAS_TRANSFORM: number;
  REPEATING: number;
  ELLIPTICAL_RADII: number;
  HAS_FILTER: number;
  COLOR_MATRIX: number;
  TEXTURE_PREMUL: number;
  ADDITIVE: number;
  PIXELATED: number;
}>;

export declare class WebCapabilityError extends Error {
  reason: string;
  code: number;
  constructor(reason: string, message?: string, code?: number);
}

export type Matrix2D = readonly [number, number, number, number, number, number];
export declare const IDENTITY_MATRIX: Matrix2D;
export declare function multiplyMatrix2d(
  parent: ArrayLike<number>,
  local: ArrayLike<number>,
): [number, number, number, number, number, number];
export declare function transformRectAabb(
  rect: ArrayLike<number>,
  m: ArrayLike<number>,
): [number, number, number, number];
export declare function diffCumulativeInput(
  prev: string,
  next: string,
): { deleteCount: number; insertText: string };

export declare function validateStaticWasmPath(rawPath: string): string;
export declare function detectMinigamePlatform(
  env?: any,
  preferred?: "auto" | "wechat" | "douyin",
): {
  platform: "wechat" | "douyin";
  wasmApi: any;
  runtimeApi: any;
};

export interface MinigameFontStats {
  probeHits: number;
  tofuMisses: number;
  fsCacheHits: number;
  cdnRequests: number;
  fontsRegistered: number;
  measureCacheHits: number;
  measureCacheMisses: number;
}

export interface MinigameHostOptions {
  env?: any;
  runtimeApi?: any;
  platform?: "auto" | "wechat" | "douyin";
  files?: Record<string, Uint8Array | ArrayBuffer | string>;
  clipboard?: { getText?: () => string; setText?: (text: string) => void };
  cdnFallbackFontUrl?: string | ((family: string, src?: string) => string | null) | null;
  monotonicNowNs?: () => bigint;
  deterministicClock?: { startNs?: bigint | number; stepNs?: bigint | number };
  entropySeed?: bigint | number;
  maxLogEntries?: number;
  fillEntropy?: (buf: Uint8Array) => number;
  onMemoryGrow?: (prevPages: number, nextPages: number) => void;
  onLog?: (level: number, message: string, timestampNs: bigint) => void;
  onHostEvent?: (name: string, payload: string) => void;
  onTrap?: (trap: { trapCode: number; trapName: string; message: string; timestampNs: bigint }) => void;
  onNeedsRender?: () => void;
}

export declare function createMinigameHostImports(options?: MinigameHostOptions): any;
export declare function createWebGL2Renderer(gl: WebGL2RenderingContext, rt: any, host: any, options?: any): any;
export declare function createCanvas2DRenderer(ctx: CanvasRenderingContext2D, rt: any, host: any, options?: any): any;

export interface DongMinigameAppOptions extends MinigameHostOptions {
  wasmPath: string;
  canvas?: any;
  gl?: WebGL2RenderingContext | null;
  ctx2d?: CanvasRenderingContext2D | null;
  width?: number;
  height?: number;
  dpr?: number;
  overlayMode?: boolean;
  clearColor?: [number, number, number, number] | null;
  bindInput?: boolean;
  heapBytes?: number;
  arenaBytes?: number;
  onHostView?: (info: { hostViewId: number; rect: { x: number; y: number; width: number; height: number }; opacity: number }) => void;
}

export interface DongMinigameApp {
  readonly platform: "wechat" | "douyin";
  readonly mode: "single";
  readonly wasmPath: string;
  readonly dynamicNativeCode: false;
  readonly enginePtr: number;
  readonly exports: Record<string, any>;
  readonly fontStats: MinigameFontStats;
  readonly renderer: any;
  mountFile(path: string, data: Uint8Array | ArrayBuffer | string): void;
  loadHtml(html: string): number;
  loadStaticModule(slug: string): number;
  registerFont(family: string, bytes: Uint8Array | ArrayBuffer, weight?: number, italic?: number): number;
  clearMemoryFonts(): void;
  setClipboardText(text: string): boolean;
  getClipboardText(): string;
  loadTbc(name: string, bytes: Uint8Array | ArrayBuffer): number;
  hotReloadTbc(name: string, bytes: Uint8Array | ArrayBuffer): number;
  callTsfg(name: string, args?: number[]): { status: number; value: bigint; trap: any };
  setTpakPublicKey(pubkey: Uint8Array | ArrayBuffer | null): number;
  mountTpak(bytes: Uint8Array | ArrayBuffer): { status: number; epoch: bigint };
  rollbackTpak(): { status: number; epoch: bigint };
  commitPendingHotReload(): number;
  prepareNativePatch(): { ok: false; status: number; code: number; reason: string };
  applyNativePatch(): never;
  getGcAllocCount(): bigint;
  getLastTrap(): { code: number; hostTrap: any };
  getCursor(x: number, y: number): string;
  tickAndRender(dtMs?: number): { status: number; stats: Record<string, any> | null };
  resize(width: number, height: number, dpr?: number): number;
  flushPending(): Promise<number>;
  getLogs(): Array<{ level: number; message: string; timestampNs: bigint }>;
  destroy(): void;
}

export declare function createDongMinigameApp(options: DongMinigameAppOptions): Promise<DongMinigameApp>;
