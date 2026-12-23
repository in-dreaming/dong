// SPDX-License-Identifier: MIT
/**
 * WeChat / Douyin Mini Game Entry (`game.js`) powered by `@dong/minigame` (< 20 KB).
 *
 * Highlights:
 * - Instantiates static package-local `wasm/dong.wasm.br` via `WXWebAssembly` / `TTWebAssembly`
 *   (strictly zero dynamic Wasm compilation or forbidden browser/Node globals).
 * - Renders Dong UI onto `wx.createCanvas()` (WebGL2) with 0-KB CJK system fonts via offscreen
 *   2D Canvas and persistent `wx.getFileSystemManager()` local CDN TTF font cache.
 * - Wires touch (`wx.onTouchStart/Move/End/Cancel`) and soft keyboard (`wx.onKeyboardInput/Confirm`).
 * - Demonstrates pure-data `.tbc` / signed `.tpak` hot-reload over `wx.request`.
 *
 * Packaging note: copy `packages/dong-minigame/src/index.mjs` alongside `game.js` (e.g.
 * `./dong-minigame.mjs`) and place `zig-out/web/dong.wasm.br` at `./wasm/dong.wasm.br`.
 */

import { createDongMinigameApp } from "../../../packages/dong-minigame/src/index.mjs";

const HUD_HTML = `<!DOCTYPE html>
<html>
<head>
  <style>
    body { margin: 0; padding: 24px; background: #0f172a; color: #f8fafc; font-family: sans-serif; }
    .panel {
      padding: 18px; border-radius: 14px;
      background: linear-gradient(135deg, #1e293b 0%, #312e81 100%);
      border: 1px solid #38bdf8;
    }
    h1 { font-size: 20px; margin: 0 0 10px 0; color: #38bdf8; }
    p { font-size: 14px; line-height: 1.5; color: #e2e8f0; margin: 0; }
  </style>
</head>
<body>
  <div class="panel">
    <h1>Dong 小游戏引擎</h1>
    <p>WXWebAssembly / TTWebAssembly · 0-KB 宿主系统中文 · 纯数据 .tbc/.tpak 热更新</p>
  </div>
</body>
</html>`;

async function main() {
  const rt = typeof wx !== "undefined" ? wx : (typeof tt !== "undefined" ? tt : null);
  const sys = rt?.getWindowInfo?.() || rt?.getSystemInfoSync?.() || {};
  const width = sys.windowWidth || 375;
  const height = sys.windowHeight || 667;
  const dpr = sys.pixelRatio || 2;

  const canvas = rt.createCanvas();
  canvas.width = Math.round(width * dpr);
  canvas.height = Math.round(height * dpr);

  const app = await createDongMinigameApp({
    wasmPath: "wasm/dong.wasm.br",
    canvas,
    width,
    height,
    dpr,
    // Optional CDN fallback TTF cached locally under `${USER_DATA_PATH}/dong_fonts/`
    cdnFallbackFontUrl: null,
    onHostEvent: (name, payload) => {
      console.log("[dong-minigame host_event]", name, payload);
    },
  });

  app.loadHtml(HUD_HTML);

  // Example: pure-data signed `.tpak` hot-patch helper (strictly zero dynamic native code!)
  // Register your 32-byte Ed25519 release public key before mounting any signed `.tpak`:
  //   app.setTpakPublicKey(pubkey32); // Uint8Array(32)
  //   rt.request({
  //     url: "https://cdn.example.com/patches/ui-patch.tpak",
  //     responseType: "arraybuffer",
  //     success: (res) => {
  //       if (res.statusCode === 200 && res.data) {
  //         const { status, epoch } = app.mountTpak(new Uint8Array(res.data));
  //         console.log("Mounted .tpak patch:", status, "epoch:", epoch);
  //       }
  //     },
  //   });

  const raf = typeof requestAnimationFrame === "function"
    ? requestAnimationFrame
    : (cb) => setTimeout(cb, 16);

  const nowFn = () => (typeof performance !== "undefined" && typeof performance.now === "function" ? performance.now() : Date.now());
  let lastNow = nowFn();

  function loop(ts) {
    const now = typeof ts === "number" ? ts : nowFn();
    const dtMs = Math.max(0, Math.min(100, now - lastNow));
    lastNow = now;
    app.tickAndRender(dtMs);
    raf(loop);
  }
  raf(loop);
}

main().catch((err) => {
  console.error("Dong minigame boot failed:", err);
});
