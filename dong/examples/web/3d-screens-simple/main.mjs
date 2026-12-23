// SPDX-License-Identifier: MIT
/**
 * Dong Web — 3D HTML Screens Simple Demo (`3d-screens-simple`).
 *
 * Ports the desktop `examples/3d_screens_simple/main.c` experience to Browser WebGL2:
 *   - Single `dong.wasm` reactor instance driving multiple independent Dong Views
 *   - Each 3D HTML screen & zone billboard renders offscreen into its own WebGL2 RGBA FBO texture
 *   - Perspective 3D scene with glowing floor grid, framed screens, hover highlight, and ray picking
 *   - First-person camera (Right-drag look + WASD/QE move + camera presets + angled/floor layout toggle)
 *   - Shared-context 2D Dong HUD Overlay rendered on top via `overlayMode: true`
 */

import {
  createDongWebApp,
  mapDomKeyToDong,
  mapDomMouseButtonToDong,
  normalizeWheelDelta,
} from "../../../packages/dong-web/src/index.mjs";
import {
  encodeUtf8,
  withWasmBytes,
} from "../../../packages/dong-web/src/tsfg-host.mjs";
import {
  ZONE_ROWS,
  buildBillboardHtml,
  buildHudHtml,
} from "./screens-data.mjs";

// ============================================================================
// Minimal 3D Math Helpers (Column-Major Mat4 for WebGL2)
// ============================================================================
function vec3Sub(a, b) { return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]; }
function vec3Add(a, b) { return [a[0] + b[0], a[1] + b[1], a[2] + b[2]]; }
function vec3Scale(a, s) { return [a[0] * s, a[1] * s, a[2] * s]; }
function vec3Dot(a, b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
function vec3Cross(a, b) {
  return [
    a[1] * b[2] - a[2] * b[1],
    a[2] * b[0] - a[0] * b[2],
    a[0] * b[1] - a[1] * b[0],
  ];
}
function vec3Normalize(a) {
  const len = Math.hypot(a[0], a[1], a[2]) || 1;
  return [a[0] / len, a[1] / len, a[2] / len];
}

function mat4Perspective(fovRad, aspect, near, far) {
  const f = 1 / Math.tan(fovRad * 0.5);
  const nf = 1 / (near - far);
  return new Float32Array([
    f / aspect, 0, 0, 0,
    0, f, 0, 0,
    0, 0, (far + near) * nf, -1,
    0, 0, 2 * far * near * nf, 0,
  ]);
}

function mat4LookAt(eye, target, up) {
  const z = vec3Normalize(vec3Sub(eye, target));
  const x = vec3Normalize(vec3Cross(up, z));
  const y = vec3Cross(z, x);
  return new Float32Array([
    x[0], y[0], z[0], 0,
    x[1], y[1], z[1], 0,
    x[2], y[2], z[2], 0,
    -vec3Dot(x, eye), -vec3Dot(y, eye), -vec3Dot(z, eye), 1,
  ]);
}

function mat4Multiply(a, b) {
  const out = new Float32Array(16);
  for (let c = 0; c < 4; c += 1) {
    for (let r = 0; r < 4; r += 1) {
      out[c * 4 + r] =
        a[0 * 4 + r] * b[c * 4 + 0] +
        a[1 * 4 + r] * b[c * 4 + 1] +
        a[2 * 4 + r] * b[c * 4 + 2] +
        a[3 * 4 + r] * b[c * 4 + 3];
    }
  }
  return out;
}

function buildPanelModelMatrix(pos, right, up, normal, width, height) {
  const hw = width * 0.5;
  const hh = height * 0.5;
  return new Float32Array([
    right[0] * hw, right[1] * hw, right[2] * hw, 0,
    up[0] * hh, up[1] * hh, up[2] * hh, 0,
    normal[0], normal[1], normal[2], 0,
    pos[0], pos[1], pos[2], 1,
  ]);
}

// ============================================================================
// WebGL2 Shaders (Grid Floor + Textured Framed 3D HTML Screens)
// ============================================================================
const LINE_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_col;
uniform mat4 u_vp;
out vec4 v_col;
void main() {
  gl_Position = u_vp * vec4(a_pos, 1.0);
  v_col = a_col;
}`;

const LINE_FS = `#version 300 es
precision highp float;
in vec4 v_col;
out vec4 fragColor;
void main() { fragColor = v_col; }`;

const SCREEN_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec2 a_local;
layout(location = 1) in vec2 a_uv;
uniform mat4 u_mvp;
out vec2 v_uv;
out vec2 v_local;
void main() {
  gl_Position = u_mvp * vec4(a_local, 0.0, 1.0);
  v_uv = a_uv;
  v_local = a_local;
}`;

const SCREEN_FS = `#version 300 es
precision highp float;
in vec2 v_uv;
in vec2 v_local;
uniform sampler2D u_tex;
uniform float u_hover;
uniform vec2 u_cursorUv;
uniform vec3 u_accent;
out vec4 fragColor;
void main() {
  vec4 texel = texture(u_tex, v_uv);
  float edgeX = abs(v_local.x);
  float edgeY = abs(v_local.y);
  float border = max(smoothstep(0.975, 0.996, edgeX), smoothstep(0.968, 0.995, edgeY));
  vec3 borderCol = mix(u_accent * 0.65, vec3(0.22, 0.95, 1.0), u_hover);
  vec3 col = mix(texel.rgb, borderCol, border * (0.55 + 0.45 * u_hover));
  if (u_hover > 0.5) {
    // Subtle glowing reticle where ray hits the 3D HTML screen
    vec2 duv = vec2(v_uv.x, 1.0 - v_uv.y) - u_cursorUv;
    float d = length(duv * vec2(1.5, 1.0));
    float ring = smoothstep(0.022, 0.015, d) * smoothstep(0.004, 0.010, d);
    col = mix(col, vec3(0.25, 0.95, 1.0), ring * 0.85);
  }
  fragColor = vec4(col, 1.0);
}`;

function compileProgram(gl, vsSrc, fsSrc) {
  const compile = (type, src) => {
    const sh = gl.createShader(type);
    gl.shaderSource(sh, src);
    gl.compileShader(sh);
    if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
      throw new Error(`Shader compile failed: ${gl.getShaderInfoLog(sh)}`);
    }
    return sh;
  };
  const prog = gl.createProgram();
  const vs = compile(gl.VERTEX_SHADER, vsSrc);
  const fs = compile(gl.FRAGMENT_SHADER, fsSrc);
  gl.attachShader(prog, vs);
  gl.attachShader(prog, fs);
  gl.linkProgram(prog);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
    throw new Error(`Program link failed: ${gl.getProgramInfoLog(prog)}`);
  }
  return prog;
}

function createRenderTarget(gl, width, height) {
  const tex = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, width, height, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);

  const rbo = gl.createRenderbuffer();
  gl.bindRenderbuffer(gl.RENDERBUFFER, rbo);
  gl.renderbufferStorage(gl.RENDERBUFFER, gl.DEPTH24_STENCIL8, width, height);

  const fbo = gl.createFramebuffer();
  gl.bindFramebuffer(gl.FRAMEBUFFER, fbo);
  gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);
  gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_STENCIL_ATTACHMENT, gl.RENDERBUFFER, rbo);
  gl.bindFramebuffer(gl.FRAMEBUFFER, null);
  gl.bindTexture(gl.TEXTURE_2D, null);
  gl.bindRenderbuffer(gl.RENDERBUFFER, null);

  return { fbo, tex, rbo, width, height };
}

function hexToRgb01(hex) {
  const clean = hex.replace("#", "");
  const n = parseInt(clean, 16);
  return [((n >> 16) & 255) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255];
}

function createFloorGridGeometry(gl) {
  const data = [];
  const pushLine = (x1, y1, z1, x2, y2, z2, r, g, b, a) => {
    data.push(x1, y1, z1, r, g, b, a, x2, y2, z2, r, g, b, a);
  };
  const extent = 28;
  for (let i = -extent; i <= extent; i += 1) {
    const major = i % 4 === 0;
    const c = major ? [0.18, 0.34, 0.56, 0.55] : [0.10, 0.17, 0.28, 0.35];
    pushLine(i, 0, -extent, i, 0, extent, c[0], c[1], c[2], c[3]);
    pushLine(-extent, 0, i, extent, 0, i, c[0], c[1], c[2], c[3]);
  }
  // Subtle origin axes
  pushLine(-2, 0.01, 0, 2, 0.01, 0, 0.22, 0.74, 0.97, 0.85);
  pushLine(0, 0.01, -2, 0, 0.01, 2, 0.65, 0.55, 0.98, 0.85);

  const verts = new Float32Array(data);
  const vao = gl.createVertexArray();
  const vbo = gl.createBuffer();
  gl.bindVertexArray(vao);
  gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
  gl.bufferData(gl.ARRAY_BUFFER, verts, gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 28, 0);
  gl.enableVertexAttribArray(1);
  gl.vertexAttribPointer(1, 4, gl.FLOAT, false, 28, 12);
  gl.bindVertexArray(null);
  return { vao, vertexCount: verts.length / 7 };
}

function createScreenQuadGeometry(gl) {
  // Note: Dong's WebGL2DrawListRenderer maps HTML y=0 to NDC y=+1 (FBO texture v=1).
  // Setting top vertices v=1 and bottom vertices v=0 keeps every 3D HTML screen right-side up.
  const verts = new Float32Array([
    -1, -1, 0, 0,
     1, -1, 1, 0,
     1,  1, 1, 1,
    -1, -1, 0, 0,
     1,  1, 1, 1,
    -1,  1, 0, 1,
  ]);
  const vao = gl.createVertexArray();
  const vbo = gl.createBuffer();
  gl.bindVertexArray(vao);
  gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
  gl.bufferData(gl.ARRAY_BUFFER, verts, gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 16, 0);
  gl.enableVertexAttribArray(1);
  gl.vertexAttribPointer(1, 2, gl.FLOAT, false, 16, 8);
  gl.bindVertexArray(null);
  return { vao };
}

// ============================================================================
// Camera & Ray Picking
// ============================================================================
const CAMERA_PRESETS = {
  gallery: { pos: [0, 3.6, 10.6], yaw: 0, pitch: -0.22, label: "展廊视角" },
  overview: { pos: [0, 12.2, 13.5], yaw: 0, pitch: -0.78, label: "俯瞰全景" },
  closeup: { pos: [-4.6, 2.2, 5.1], yaw: 0, pitch: -0.18, label: "近景交互" },
};

function getCameraBasis(cam) {
  const cy = Math.cos(cam.yaw);
  const sy = Math.sin(cam.yaw);
  const cp = Math.cos(cam.pitch);
  const sp = Math.sin(cam.pitch);
  const forward = [sy * cp, sp, -cy * cp];
  const right = [cy, 0, sy];
  const up = vec3Cross(right, forward);
  return { forward, right, up };
}

function screenPointToRay(ndcX, ndcY, cam, fovRad, aspect) {
  const { forward, right, up } = getCameraBasis(cam);
  const tanHalf = Math.tan(fovRad * 0.5);
  const dir = vec3Normalize(
    vec3Add(
      vec3Add(forward, vec3Scale(right, ndcX * tanHalf * aspect)),
      vec3Scale(up, ndcY * tanHalf),
    ),
  );
  return { origin: cam.pos, dir };
}

function raycastScreens(ray, screens) {
  let best = null;
  for (const s of screens) {
    const denom = vec3Dot(ray.dir, s.normal);
    if (Math.abs(denom) < 1e-5) continue;
    const t = vec3Dot(vec3Sub(s.pos, ray.origin), s.normal) / denom;
    if (t <= 0.05 || (best && t >= best.t)) continue;

    const hit = vec3Add(ray.origin, vec3Scale(ray.dir, t));
    const rel = vec3Sub(hit, s.pos);
    const localX = vec3Dot(rel, s.right);
    const localY = vec3Dot(rel, s.up);
    if (Math.abs(localX) <= s.width * 0.5 && Math.abs(localY) <= s.height * 0.5) {
      const u = localX / s.width + 0.5;
      const v = 0.5 - localY / s.height; // HTML top-down v in [0..1]
      best = { screen: s, t, u, v };
    }
  }
  return best;
}

// ============================================================================
// Main Boot
// ============================================================================
async function boot() {
  const canvas = document.getElementById("stage-canvas");
  const loadingMask = document.getElementById("loading-mask");
  const statFps = document.getElementById("stat-fps");
  const statScreens = document.getElementById("stat-screens");
  const statHover = document.getElementById("stat-hover");

  const gl = canvas.getContext("webgl2", {
    alpha: false,
    antialias: true,
    depth: true,
    stencil: true,
    preserveDrawingBuffer: false,
  });
  if (!gl) throw new Error("WebGL2 context unavailable");

  const syncCanvasSize = () => {
    const dpr = Math.max(1, window.devicePixelRatio || 1);
    const w = Math.max(1, Math.round(window.innerWidth));
    const h = Math.max(1, Math.round(window.innerHeight));
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
    return { w, h, dpr };
  };
  let viewSize = syncCanvasSize();

  const wasmUrl = new URLSearchParams(location.search).get("wasm") || "/dist/dong.wasm";
  const hudApp = await createDongWebApp({
    wasm: wasmUrl,
    canvas,
    gl,
    width: viewSize.w,
    height: viewSize.h,
    dpr: viewSize.dpr,
    overlayMode: true,
    clearColor: null,
    bindInput: false,
  });

  const { exports, memoryView, renderer } = hudApp;
  const lineProg = compileProgram(gl, LINE_VS, LINE_FS);
  const lineVpLoc = gl.getUniformLocation(lineProg, "u_vp");
  const screenProg = compileProgram(gl, SCREEN_VS, SCREEN_FS);
  const screenLocs = {
    mvp: gl.getUniformLocation(screenProg, "u_mvp"),
    tex: gl.getUniformLocation(screenProg, "u_tex"),
    hover: gl.getUniformLocation(screenProg, "u_hover"),
    cursorUv: gl.getUniformLocation(screenProg, "u_cursorUv"),
    accent: gl.getUniformLocation(screenProg, "u_accent"),
  };
  const floorGrid = createFloorGridGeometry(gl);
  const screenQuad = createScreenQuadGeometry(gl);

  // Build 3D screen views (zone billboards + interactive panels) sharing the single dong.wasm instance
  const screens = [];
  const createScreenView = ({ id, title, html, rtWidth, rtHeight, width, height, accent, isBillboard, zoneIdx, colIdx }) => {
    const engPtr = exports.dong_web_create(rtWidth, rtHeight);
    if (!engPtr) throw new Error(`dong_web_create failed for ${id}`);
    withWasmBytes(exports, memoryView, encodeUtf8(html), (ptr, len) =>
      exports.dong_web_load_html(engPtr, ptr, len),
    );
    const rt = createRenderTarget(gl, rtWidth, rtHeight);
    return {
      id,
      title,
      engPtr,
      rt,
      width,
      height,
      accentRgb: hexToRgb01(accent),
      isBillboard,
      zoneIdx,
      colIdx,
      dirty: true,
      lastCmds: 0,
      pos: [0, 0, 0],
      right: [1, 0, 0],
      up: [0, 1, 0],
      normal: [0, 0, 1],
      model: new Float32Array(16),
    };
  };

  ZONE_ROWS.forEach((zone, zoneIdx) => {
    screens.push(
      createScreenView({
        id: `${zone.id}-billboard`,
        title: zone.title,
        html: buildBillboardHtml(zone.title, zone.subtitle, zone.accent),
        rtWidth: 640,
        rtHeight: 180,
        width: 5.4,
        height: 1.52,
        accent: zone.accent,
        isBillboard: true,
        zoneIdx,
        colIdx: -1,
      }),
    );
    zone.panels.forEach((panel, colIdx) => {
      screens.push(
        createScreenView({
          id: panel.id,
          title: panel.title,
          html: panel.html,
          rtWidth: panel.rtWidth,
          rtHeight: panel.rtHeight,
          width: panel.width,
          height: panel.height,
          accent: zone.accent,
          isBillboard: false,
          zoneIdx,
          colIdx,
        }),
      );
    });
  });

  // Two layout presets: angled gallery stands (great readability) vs flat XZ floor (desktop 3d_screens_simple)
  let floorFlatLayout = false;
  function applyScreenLayout() {
    for (const s of screens) {
      const rowZ = s.zoneIdx === 0 ? 2.2 : -5.4;
      if (s.isBillboard) {
        s.pos = [0, floorFlatLayout ? 1.55 : 4.05, rowZ - 1.9];
        s.right = [1, 0, 0];
        s.up = [0, 1, 0];
        s.normal = [0, 0, 1];
      } else {
        const x = (s.colIdx - 1) * 4.85;
        if (floorFlatLayout) {
          s.pos = [x, 0.04, rowZ];
          s.right = [1, 0, 0];
          s.up = [0, 0, -1];
          s.normal = [0, 1, 0];
        } else {
          // Slightly tilted gallery stands facing the viewer (+Z, tilted 14 deg back)
          const tilt = 0.24;
          const ct = Math.cos(tilt);
          const st = Math.sin(tilt);
          s.pos = [x, 1.52, rowZ];
          s.right = [1, 0, 0];
          s.up = [0, ct, -st];
          s.normal = [0, st, ct];
        }
      }
      s.model = buildPanelModelMatrix(s.pos, s.right, s.up, s.normal, s.width, s.height);
    }
  }
  applyScreenLayout();

  // Camera & Input State
  const cam = { ...CAMERA_PRESETS.gallery, pos: [...CAMERA_PRESETS.gallery.pos] };
  let hudVisible = true;
  let activeCameraMode = CAMERA_PRESETS.gallery.label;
  let rightDragging = false;
  let lastMouseX = 0;
  let lastMouseY = 0;
  let pointerNdc = { x: 0, y: 0, inside: false };
  let hoveredHit = null;
  let focusedScreen = null;
  const pressedKeys = new Set();

  function applyPreset(key) {
    const preset = CAMERA_PRESETS[key];
    cam.pos = [...preset.pos];
    cam.yaw = preset.yaw;
    cam.pitch = preset.pitch;
    activeCameraMode = preset.label;
    for (const k of ["gallery", "overview", "closeup"]) {
      document.getElementById(`btn-cam-${k}`)?.classList.toggle("active", k === key);
    }
  }

  document.getElementById("btn-cam-gallery").addEventListener("click", () => applyPreset("gallery"));
  document.getElementById("btn-cam-overview").addEventListener("click", () => applyPreset("overview"));
  document.getElementById("btn-cam-closeup").addEventListener("click", () => applyPreset("closeup"));
  document.getElementById("btn-layout").addEventListener("click", (ev) => {
    floorFlatLayout = !floorFlatLayout;
    ev.currentTarget.textContent = floorFlatLayout ? "切换展廊立屏" : "切换地板平铺";
    applyScreenLayout();
    if (floorFlatLayout) applyPreset("overview");
  });
  document.getElementById("btn-hud").addEventListener("click", (ev) => {
    hudVisible = !hudVisible;
    ev.currentTarget.classList.toggle("active", hudVisible);
  });

  window.addEventListener("resize", () => {
    viewSize = syncCanvasSize();
    hudApp.resize(viewSize.w, viewSize.h, viewSize.dpr);
  });

  canvas.addEventListener("contextmenu", (ev) => ev.preventDefault());
  canvas.addEventListener("mousedown", (ev) => {
    canvas.focus();
    if (ev.button === 2) {
      rightDragging = true;
      lastMouseX = ev.clientX;
      lastMouseY = ev.clientY;
      return;
    }
    if (hoveredHit && !hoveredHit.screen.isBillboard) {
      const s = hoveredHit.screen;
      focusedScreen = s;
      const px = Math.round(hoveredHit.u * s.rt.width);
      const py = Math.round(hoveredHit.v * s.rt.height);
      exports.dong_web_mouse_move(s.engPtr, px, py);
      exports.dong_web_mouse_button(s.engPtr, mapDomMouseButtonToDong(ev.button), 1);
      s.dirty = true;
    }
  });
  window.addEventListener("mouseup", (ev) => {
    if (ev.button === 2) {
      rightDragging = false;
      return;
    }
    if (hoveredHit && !hoveredHit.screen.isBillboard) {
      const s = hoveredHit.screen;
      exports.dong_web_mouse_button(s.engPtr, mapDomMouseButtonToDong(ev.button), 0);
      s.dirty = true;
    }
  });
  window.addEventListener("mousemove", (ev) => {
    if (rightDragging) {
      const dx = ev.clientX - lastMouseX;
      const dy = ev.clientY - lastMouseY;
      lastMouseX = ev.clientX;
      lastMouseY = ev.clientY;
      cam.yaw += dx * 0.0045;
      cam.pitch = Math.max(-1.48, Math.min(1.48, cam.pitch - dy * 0.0045));
      return;
    }
    const rect = canvas.getBoundingClientRect();
    pointerNdc.x = ((ev.clientX - rect.left) / Math.max(1, rect.width)) * 2 - 1;
    pointerNdc.y = 1 - ((ev.clientY - rect.top) / Math.max(1, rect.height)) * 2;
    pointerNdc.inside = true;
  });
  canvas.addEventListener("wheel", (ev) => {
    ev.preventDefault();
    if (hoveredHit && !hoveredHit.screen.isBillboard) {
      const s = hoveredHit.screen;
      const norm = normalizeWheelDelta(ev);
      exports.dong_web_mouse_wheel(s.engPtr, norm.deltaX, norm.deltaY);
      s.dirty = true;
    } else {
      const { forward } = getCameraBasis(cam);
      const step = ev.deltaY > 0 ? -0.9 : 0.9;
      cam.pos = vec3Add(cam.pos, vec3Scale(forward, step));
    }
  }, { passive: false });

  window.addEventListener("keydown", (ev) => {
    const code = ev.code;
    if (focusedScreen && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
      const dk = mapDomKeyToDong(ev);
      if (dk !== undefined && dk !== 0) {
        exports.dong_web_key(focusedScreen.engPtr, dk, 1);
        focusedScreen.dirty = true;
      }
      if (ev.key.length === 1) {
        withWasmBytes(exports, memoryView, encodeUtf8(ev.key), (ptr, len) =>
          exports.dong_web_text(focusedScreen.engPtr, ptr, len),
        );
        focusedScreen.dirty = true;
      }
      if (code === "Escape") focusedScreen = null;
      return;
    }
    pressedKeys.add(code);
  });
  window.addEventListener("keyup", (ev) => {
    pressedKeys.delete(ev.code);
    if (focusedScreen) {
      const dk = mapDomKeyToDong(ev);
      if (dk !== undefined && dk !== 0) {
        exports.dong_web_key(focusedScreen.engPtr, dk, 0);
        focusedScreen.dirty = true;
      }
    }
  });

  // Render an offscreen Dong screen view into its WebGL2 FBO texture
  function renderScreenToFbo(s, dtMs = 16.6667) {
    if (typeof exports.dong_web_tick_dt === "function") {
      exports.dong_web_tick_dt(s.engPtr, dtMs);
    } else {
      exports.dong_web_tick(s.engPtr);
    }
    gl.bindFramebuffer(gl.FRAMEBUFFER, s.rt.fbo);
    gl.viewport(0, 0, s.rt.width, s.rt.height);
    gl.disable(gl.SCISSOR_TEST);
    gl.clearColor(0.05, 0.08, 0.14, 1.0);
    gl.clearStencil(0);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT | gl.STENCIL_BUFFER_BIT);
    renderer.render(exports, memoryView, s.engPtr, s.rt.width, s.rt.height, 1);
    s.lastCmds = renderer.lastFrameStats.commandCount;
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    s.dirty = false;
  }

  // Initial pass for all 3D screens + HUD
  for (const s of screens) {
    renderScreenToFbo(s);
  }
  statScreens.textContent = `Screens: ${screens.length}`;
  loadingMask.classList.add("hidden");

  let lastTs = performance.now();
  let fpsFrames = 0;
  let fpsLast = lastTs;
  let currentFps = 60;
  let hudLastRefresh = 0;

  function frame(now) {
    requestAnimationFrame(frame);
    const dtMs = Math.max(0, Math.min(100, now - lastTs));
    const dt = Math.min(0.05, dtMs / 1000);
    lastTs = now;

    // 1. Update WASD/QE free-fly camera
    const { forward, right } = getCameraBasis(cam);
    const moveSpeed = (pressedKeys.has("ShiftLeft") || pressedKeys.has("ShiftRight") ? 11.0 : 5.2) * dt;
    if (pressedKeys.has("KeyW")) cam.pos = vec3Add(cam.pos, vec3Scale(forward, moveSpeed));
    if (pressedKeys.has("KeyS")) cam.pos = vec3Add(cam.pos, vec3Scale(forward, -moveSpeed));
    if (pressedKeys.has("KeyD")) cam.pos = vec3Add(cam.pos, vec3Scale(right, moveSpeed));
    if (pressedKeys.has("KeyA")) cam.pos = vec3Add(cam.pos, vec3Scale(right, -moveSpeed));
    if (pressedKeys.has("KeyE") || pressedKeys.has("Space")) cam.pos[1] += moveSpeed;
    if (pressedKeys.has("KeyQ")) cam.pos[1] = Math.max(0.5, cam.pos[1] - moveSpeed);

    // 2. Ray pick against 3D HTML screens
    const fov = Math.PI / 3.2;
    const aspect = Math.max(0.1, canvas.width / Math.max(1, canvas.height));
    if (pointerNdc.inside && !rightDragging) {
      const ray = screenPointToRay(pointerNdc.x, pointerNdc.y, cam, fov, aspect);
      hoveredHit = raycastScreens(ray, screens);
      if (hoveredHit && !hoveredHit.screen.isBillboard) {
        const s = hoveredHit.screen;
        const px = Math.round(hoveredHit.u * s.rt.width);
        const py = Math.round(hoveredHit.v * s.rt.height);
        exports.dong_web_mouse_move(s.engPtr, px, py);
        s.dirty = true;
      }
    }

    // 3. Re-render dirty 3D screens into their FBO textures
    let totalCmds = 0;
    for (const s of screens) {
      if (s.dirty) renderScreenToFbo(s, dtMs);
      totalCmds += s.lastCmds;
    }

    // 4. Render 3D world to main framebuffer
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.viewport(0, 0, canvas.width, canvas.height);
    gl.disable(gl.SCISSOR_TEST);
    gl.enable(gl.DEPTH_TEST);
    gl.disable(gl.CULL_FACE);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
    gl.clearColor(0.035, 0.055, 0.105, 1.0);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT | gl.STENCIL_BUFFER_BIT);

    const proj = mat4Perspective(fov, aspect, 0.1, 140.0);
    const { forward: fDir } = getCameraBasis(cam);
    const view = mat4LookAt(cam.pos, vec3Add(cam.pos, fDir), [0, 1, 0]);
    const vp = mat4Multiply(proj, view);

    // Draw floor grid
    gl.useProgram(lineProg);
    gl.uniformMatrix4fv(lineVpLoc, false, vp);
    gl.bindVertexArray(floorGrid.vao);
    gl.drawArrays(gl.LINES, 0, floorGrid.vertexCount);

    // Draw 3D HTML screens
    gl.useProgram(screenProg);
    gl.bindVertexArray(screenQuad.vao);
    gl.activeTexture(gl.TEXTURE0);
    gl.uniform1i(screenLocs.tex, 0);

    for (const s of screens) {
      const mvp = mat4Multiply(vp, s.model);
      const isHit = hoveredHit && hoveredHit.screen === s && !s.isBillboard;
      gl.uniformMatrix4fv(screenLocs.mvp, false, mvp);
      gl.uniform1f(screenLocs.hover, isHit ? 1.0 : 0.0);
      gl.uniform2f(screenLocs.cursorUv, isHit ? hoveredHit.u : -1, isHit ? hoveredHit.v : -1);
      gl.uniform3fv(screenLocs.accent, s.accentRgb);
      gl.bindTexture(gl.TEXTURE_2D, s.rt.tex);
      gl.drawArrays(gl.TRIANGLES, 0, 6);
    }
    gl.bindVertexArray(null);

    // 5. Render 2D Dong HUD Overlay on top (automatically preserves/restores GL state)
    fpsFrames += 1;
    if (now - fpsLast >= 400) {
      currentFps = Math.round((fpsFrames * 1000) / (now - fpsLast));
      fpsFrames = 0;
      fpsLast = now;
      statFps.textContent = `FPS: ${currentFps}`;
      statHover.textContent = hoveredHit
        ? `Hover: ${hoveredHit.screen.title} (${(hoveredHit.u * 100).toFixed(0)}%, ${(hoveredHit.v * 100).toFixed(0)}%)`
        : "Hover: none";
    }

    if (hudVisible) {
      if (now - hudLastRefresh >= 450) {
        hudLastRefresh = now;
        hudApp.loadHtml(
          buildHudHtml({
            fps: currentFps,
            screenCount: screens.length,
            hoverLabel: hoveredHit ? hoveredHit.screen.title : "无",
            totalCmds,
            cameraMode: activeCameraMode,
          }),
        );
      }
      hudApp.tickAndRender(dtMs);
    }
  }

  requestAnimationFrame(frame);
}

boot().catch((err) => {
  console.error("Dong Web 3D Screens boot failed:", err);
  const mask = document.getElementById("loading-mask");
  if (mask) {
    mask.classList.remove("hidden");
    mask.textContent = `启动失败: ${err?.message || err}`;
  }
});
