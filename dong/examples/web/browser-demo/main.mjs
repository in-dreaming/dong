// SPDX-License-Identifier: MIT
/**
 * Dong Web standalone browser demo:
 * - Loads `dong.wasm` (served with Brotli `Content-Encoding: br` when supported by `dev-server.mjs`)
 * - Renders interactive HTML/CSS with CJK text, gradients, rounded borders, and shadows via WebGL2
 * - Connects to dev WebSocket `/hmr` for instant zero-reload `.tbc` / `.tpak` / HTML hot-reload
 */

import {
  createDongWebApp,
  connectDongHotReload,
} from "../../../packages/dong-web/src/index.mjs";

const DEMO_HTML = `<!DOCTYPE html>
<html>
<head>
  <style>
    body {
      margin: 0;
      padding: 32px;
      background: linear-gradient(135deg, #0f172a 0%, #1e293b 100%);
      color: #f8fafc;
      font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif;
    }
    .card {
      width: 520px;
      padding: 24px;
      border-radius: 16px;
      background: #1e293b;
      border: 1px solid #38bdf8;
      box-shadow: 0 12px 32px rgba(0, 0, 0, 0.45);
    }
    h1 { font-size: 24px; margin: 0 0 12px 0; color: #38bdf8; }
    p { font-size: 15px; line-height: 1.6; color: #cbd5e1; margin: 0 0 16px 0; }
    .badge {
      display: inline-block;
      padding: 6px 12px;
      border-radius: 999px;
      background: linear-gradient(90deg, #0284c7 0%, #6366f1 100%);
      color: #ffffff;
      font-size: 13px;
    }
  </style>
</head>
<body>
  <div class="card">
    <h1>Dong Web — 浏览器 Wasm + WebGL2</h1>
    <p>三层字体管线：零延迟内置 ASCII + 0-KB 宿主系统 CJK + 自动 CDN 回退；支持 .tbc / .tpak 纯数据热更新。</p>
    <div class="badge">WebGL2 Instanced DrawList · tsfg v1.0.0-rc.8</div>
  </div>
</body>
</html>`;

async function boot() {
  const canvas = document.getElementById("dong-canvas");
  const imeInput = document.getElementById("ime-proxy");
  const statCmds = document.getElementById("stat-cmds");
  const statDraws = document.getElementById("stat-draws");
  const statGlyphs = document.getElementById("stat-glyphs");
  const statHmr = document.getElementById("stat-hmr");

  const dpr = Math.max(1, window.devicePixelRatio || 1);
  const rect = canvas.getBoundingClientRect();
  canvas.width = Math.max(1, Math.round(rect.width * dpr));
  canvas.height = Math.max(1, Math.round(rect.height * dpr));

  const wasmUrl = new URLSearchParams(location.search).get("wasm") || "/dist/dong.wasm";
  const app = await createDongWebApp({
    wasm: wasmUrl,
    canvas,
    imeTarget: imeInput,
    width: Math.max(1, Math.round(rect.width)),
    height: Math.max(1, Math.round(rect.height)),
    dpr,
    clearColor: [0.06, 0.09, 0.16, 1],
    onHostEvent: (name, payload) => console.log("[dong host_event]", name, payload),
  });

  app.loadHtml(DEMO_HTML);

  // Optionally auto-load a static AOT module slug from ?static=<slug>
  const staticSlug = new URLSearchParams(location.search).get("static");
  if (staticSlug) {
    app.loadStaticModule(staticSlug);
  }

  // Connect dev hot-reload WebSocket (if served via dev-server.mjs)
  const wsProto = location.protocol === "https:" ? "wss:" : "ws:";
  let hmr = null;
  try {
    statHmr.textContent = "hmr: connecting...";
    hmr = connectDongHotReload({
      url: `${wsProto}//${location.host}/hmr`,
      app,
      onOpen: () => {
        statHmr.textContent = "hmr: ready";
      },
      onReload: (ev) => {
        statHmr.textContent = `hmr: ${ev.kind} ok`;
      },
      onClose: () => {
        statHmr.textContent = "hmr: offline";
      },
      onError: () => {
        statHmr.textContent = "hmr: offline";
      },
    });
  } catch {
    statHmr.textContent = "hmr: disabled";
  }

  const onResize = () => {
    const r = canvas.getBoundingClientRect();
    const curDpr = Math.max(1, window.devicePixelRatio || 1);
    const w = Math.max(1, Math.round(r.width));
    const h = Math.max(1, Math.round(r.height));
    canvas.width = Math.round(w * curDpr);
    canvas.height = Math.round(h * curDpr);
    app.resize(w, h, curDpr);
  };
  window.addEventListener("resize", onResize);

  let rafId = 0;
  let lastNowMs = null;
  function frame(nowMs) {
    const t = typeof nowMs === "number" ? nowMs : (typeof performance !== "undefined" ? performance.now() : Date.now());
    const dtMs = lastNowMs === null ? 16.6667 : Math.max(0, Math.min(100, t - lastNowMs));
    lastNowMs = t;
    const { stats } = app.tickAndRender(dtMs);
    if (hmr?.hasPendingCommit) {
      hmr.flushFrameEndCommit();
    }
    if (stats) {
      statCmds.textContent = `cmds: ${stats.commandCount}`;
      statDraws.textContent = `draws: ${stats.drawCalls}`;
      statGlyphs.textContent = `glyphs: ${stats.textGlyphs}`;
    }
    rafId = requestAnimationFrame(frame);
  }
  rafId = requestAnimationFrame(frame);

  window.addEventListener("beforeunload", () => {
    cancelAnimationFrame(rafId);
    window.removeEventListener("resize", onResize);
    hmr?.close();
    app.destroy();
  });
}

boot().catch((err) => {
  console.error("Dong Web boot failed:", err);
  const el = document.getElementById("stat-hmr");
  if (el) el.textContent = `error: ${err?.message || err}`;
});
