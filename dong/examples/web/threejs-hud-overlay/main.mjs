// SPDX-License-Identifier: MIT
/**
 * Dong Web `overlayMode: true` demo over an external 3D WebGL2 scene.
 *
 * Demonstrates sharing ONE WebGL2RenderingContext between a 3D engine (e.g. Three.js via
 * `renderer.getContext()`, Babylon.js, Cocos, or custom WebGL2) and Dong UI without
 * corrupting the host 3D engine's GL state (`CURRENT_PROGRAM`, `VERTEX_ARRAY_BINDING`,
 * `DEPTH_TEST`, `CULL_FACE`, `BLEND`, `FRAMEBUFFER_BINDING`, `VIEWPORT`, `SCISSOR_BOX`).
 *
 * Drop-in Three.js usage:
 *   const threeRenderer = new THREE.WebGLRenderer({ canvas, antialias: true });
 *   const hud = await createDongWebApp({
 *     wasm: "/dist/dong.wasm",
 *     canvas,
 *     gl: threeRenderer.getContext(),
 *     overlayMode: true,
 *     clearColor: null,
 *   });
 *   // In animate():
 *   //   threeRenderer.render(scene, camera);
 *   //   hud.tickAndRender(); // saves & restores GL state automatically!
 */

import { createDongWebApp } from "../../../packages/dong-web/src/index.mjs";

const CUBE_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_col;
uniform mat4 u_mvp;
out vec3 v_col;
void main() {
  gl_Position = u_mvp * vec4(a_pos, 1.0);
  v_col = a_col;
}`;

const CUBE_FS = `#version 300 es
precision highp float;
in vec3 v_col;
out vec4 fragColor;
void main() { fragColor = vec4(v_col, 1.0); }`;

/** Builds a minimal 3D rotating cube renderer with DEPTH_TEST + CULL_FACE enabled. */
function createHost3DScene(gl) {
  const compile = (type, src) => {
    const sh = gl.createShader(type);
    gl.shaderSource(sh, src);
    gl.compileShader(sh);
    return sh;
  };
  const prog = gl.createProgram();
  const vs = compile(gl.VERTEX_SHADER, CUBE_VS);
  const fs = compile(gl.FRAGMENT_SHADER, CUBE_FS);
  gl.attachShader(prog, vs);
  gl.attachShader(prog, fs);
  gl.linkProgram(prog);
  gl.deleteShader(vs);
  gl.deleteShader(fs);

  const verts = new Float32Array([
    // Front (+Z)
    -1,-1, 1, 0.2,0.7,1.0,   1,-1, 1, 0.2,0.7,1.0,   1, 1, 1, 0.4,0.9,1.0,
    -1,-1, 1, 0.2,0.7,1.0,   1, 1, 1, 0.4,0.9,1.0,  -1, 1, 1, 0.4,0.9,1.0,
    // Back (-Z)
     1,-1,-1, 0.9,0.3,0.5,  -1,-1,-1, 0.9,0.3,0.5,  -1, 1,-1, 1.0,0.5,0.6,
     1,-1,-1, 0.9,0.3,0.5,  -1, 1,-1, 1.0,0.5,0.6,   1, 1,-1, 1.0,0.5,0.6,
    // Top (+Y)
    -1, 1, 1, 0.3,0.9,0.5,   1, 1, 1, 0.3,0.9,0.5,   1, 1,-1, 0.5,1.0,0.7,
    -1, 1, 1, 0.3,0.9,0.5,   1, 1,-1, 0.5,1.0,0.7,  -1, 1,-1, 0.5,1.0,0.7,
    // Right (+X)
     1,-1, 1, 0.9,0.7,0.2,   1,-1,-1, 0.9,0.7,0.2,   1, 1,-1, 1.0,0.9,0.4,
     1,-1, 1, 0.9,0.7,0.2,   1, 1,-1, 1.0,0.9,0.4,   1, 1, 1, 1.0,0.9,0.4,
    // Left (-X)
    -1,-1,-1, 0.6,0.4,1.0,  -1,-1, 1, 0.6,0.4,1.0,  -1, 1, 1, 0.8,0.6,1.0,
    -1,-1,-1, 0.6,0.4,1.0,  -1, 1, 1, 0.8,0.6,1.0,  -1, 1,-1, 0.8,0.6,1.0,
    // Bottom (-Y)
    -1,-1,-1, 0.2,0.3,0.4,   1,-1,-1, 0.2,0.3,0.4,   1,-1, 1, 0.3,0.4,0.5,
    -1,-1,-1, 0.2,0.3,0.4,   1,-1, 1, 0.3,0.4,0.5,  -1,-1, 1, 0.3,0.4,0.5,
  ]);

  const vao = gl.createVertexArray();
  const vbo = gl.createBuffer();
  gl.bindVertexArray(vao);
  gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
  gl.bufferData(gl.ARRAY_BUFFER, verts, gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 24, 0);
  gl.enableVertexAttribArray(1);
  gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 24, 12);
  gl.bindVertexArray(null);

  const uMvp = gl.getUniformLocation(prog, "u_mvp");
  const mvp = new Float32Array(16);

  // Set persistent 3D engine state ONCE to verify Dong overlay restores it every frame!
  gl.enable(gl.DEPTH_TEST);
  gl.enable(gl.CULL_FACE);
  gl.disable(gl.BLEND);
  gl.useProgram(prog);
  gl.bindVertexArray(vao);

  return {
    render(tSec, widthPx, heightPx) {
      const aspect = Math.max(0.1, widthPx / Math.max(1, heightPx));
      const f = 1 / Math.tan(Math.PI / 6);
      const near = 0.1;
      const far = 50;
      const ca = Math.cos(tSec * 0.8);
      const sa = Math.sin(tSec * 0.8);
      const cb = Math.cos(tSec * 0.5);
      const sb = Math.sin(tSec * 0.5);

      // Model-View-Projection (rotate Y then X, translate Z = -5, perspective)
      const r00 = ca, r01 = sa * sb, r02 = sa * cb;
      const r10 = 0, r11 = cb, r12 = -sb;
      const r20 = -sa, r21 = ca * sb, r22 = ca * cb;
      const nf = 1 / (near - far);

      mvp[0] = (f / aspect) * r00; mvp[1] = f * r10; mvp[2] = (far + near) * nf * r20; mvp[3] = -r20;
      mvp[4] = (f / aspect) * r01; mvp[5] = f * r11; mvp[6] = (far + near) * nf * r21; mvp[7] = -r21;
      mvp[8] = (f / aspect) * r02; mvp[9] = f * r12; mvp[10] = (far + near) * nf * r22; mvp[11] = -r22;
      mvp[12] = 0; mvp[13] = 0; mvp[14] = (far + near) * nf * -5 + 2 * far * near * nf; mvp[15] = 5;

      gl.viewport(0, 0, widthPx, heightPx);
      gl.clearColor(0.04, 0.06, 0.11, 1.0);
      gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
      // Notice we intentionally rely on `prog`, `vao`, `DEPTH_TEST`, `CULL_FACE` remaining intact!
      gl.uniformMatrix4fv(uMvp, false, mvp);
      gl.drawArrays(gl.TRIANGLES, 0, 36);
    },
    destroy() {
      gl.deleteProgram(prog);
      gl.deleteVertexArray(vao);
      gl.deleteBuffer(vbo);
    },
  };
}

const HUD_HTML = `<!DOCTYPE html>
<html>
<head>
  <style>
    body { margin: 0; background: transparent; font-family: system-ui, "PingFang SC", sans-serif; color: #f8fafc; }
    .hud-panel {
      position: absolute; left: 20px; top: 20px; width: 280px; padding: 14px 16px;
      border-radius: 12px; background: rgba(15, 23, 42, 0.72); border: 1px solid rgba(56, 189, 248, 0.65);
    }
    .title { font-size: 16px; color: #38bdf8; margin-bottom: 8px; }
    .bar-bg { width: 100%; height: 10px; border-radius: 5px; background: rgba(255,255,255,0.15); margin-bottom: 8px; }
    .bar-hp { width: 78%; height: 10px; border-radius: 5px; background: linear-gradient(90deg, #22c55e, #86efac); }
    .hint { font-size: 12px; color: #cbd5e1; }
  </style>
</head>
<body>
  <div class="hud-panel">
    <div class="title">Dong 3D HUD 叠加层</div>
    <div class="bar-bg"><div class="bar-hp"></div></div>
    <div class="hint">overlayMode: true · 完整 WebGL2 状态保存/恢复</div>
  </div>
</body>
</html>`;

async function boot() {
  const canvas = document.getElementById("scene-canvas");
  const statusEl = document.getElementById("overlay-status");
  const toggleBtn = document.getElementById("btn-toggle-hud");

  const dpr = Math.max(1, window.devicePixelRatio || 1);
  const w = Math.max(1, Math.round(window.innerWidth));
  const h = Math.max(1, Math.round(window.innerHeight));
  canvas.width = Math.round(w * dpr);
  canvas.height = Math.round(h * dpr);

  const gl = canvas.getContext("webgl2", { alpha: false, depth: true, stencil: true, antialias: true });
  if (!gl) throw new Error("WebGL2 unavailable");

  const scene3d = createHost3DScene(gl);
  const wasmUrl = new URLSearchParams(location.search).get("wasm") || "/dist/dong.wasm";

  const hud = await createDongWebApp({
    wasm: wasmUrl,
    canvas,
    gl,
    width: w,
    height: h,
    dpr,
    overlayMode: true,
    clearColor: null, // Never clear host 3D framebuffer!
  });
  hud.loadHtml(HUD_HTML);

  let showHud = true;
  toggleBtn.addEventListener("click", () => { showHud = !showHud; });

  const onResize = () => {
    const curDpr = Math.max(1, window.devicePixelRatio || 1);
    const nextW = Math.max(1, Math.round(window.innerWidth));
    const nextH = Math.max(1, Math.round(window.innerHeight));
    canvas.width = Math.round(nextW * curDpr);
    canvas.height = Math.round(nextH * curDpr);
    hud.resize(nextW, nextH, curDpr);
  };
  window.addEventListener("resize", onResize);

  let rafId = 0;
  let lastNowMs = null;
  function animate(nowMs) {
    const t = typeof nowMs === "number" ? nowMs : (typeof performance !== "undefined" ? performance.now() : Date.now());
    const dtMs = lastNowMs === null ? 16.6667 : Math.max(0, Math.min(100, t - lastNowMs));
    lastNowMs = t;
    scene3d.render(t * 0.001, canvas.width, canvas.height);
    if (showHud) {
      const { stats } = hud.tickAndRender(dtMs);
      statusEl.textContent = `overlayMode: true · restored=${stats?.overlayStateRestored} · cmds=${stats?.commandCount}`;
    } else {
      statusEl.textContent = "overlayMode: hidden";
    }
    rafId = requestAnimationFrame(animate);
  }
  rafId = requestAnimationFrame(animate);

  window.addEventListener("beforeunload", () => {
    cancelAnimationFrame(rafId);
    window.removeEventListener("resize", onResize);
    hud.destroy();
    scene3d.destroy();
  });
}

boot().catch((err) => {
  console.error("3D HUD overlay failed:", err);
  const el = document.getElementById("overlay-status");
  if (el) el.textContent = `error: ${err?.message || err}`;
});
