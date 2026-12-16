// SPDX-License-Identifier: MIT
/**
 * Zone billboards and 3D HTML/CSS interactive screens for Dong Web `3d-screens-simple`.
 * Mirrors the desktop `examples/3d_screens_simple/main.c` zone-row + billboard architecture.
 */

export function buildBillboardHtml(title, subtitle, accentHex) {
  return `<!DOCTYPE html>
<html>
<head>
  <style>
    html { background: transparent; }
    body {
      margin: 0;
      width: 640px;
      height: 180px;
      background: linear-gradient(135deg, #0b1324 0%, #17253f 100%);
      color: #f8fafc;
      font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif;
      display: flex;
      align-items: center;
      justify-content: space-between;
      padding: 20px 28px;
      box-sizing: border-box;
      border: 3px solid ${accentHex};
      border-radius: 18px;
    }
    .left { display: flex; flex-direction: column; gap: 6px; }
    .kicker { font-size: 13px; color: ${accentHex}; font-weight: 700; letter-spacing: 1px; }
    .title { font-size: 32px; font-weight: 700; color: #f8fafc; }
    .sub { font-size: 15px; color: #94a3b8; }
    .pill {
      padding: 10px 18px;
      border-radius: 999px;
      background: ${accentHex};
      color: #06101c;
      font-size: 14px;
      font-weight: 700;
    }
  </style>
</head>
<body>
  <div class="left">
    <div class="kicker">DONG WEB 3D ZONE</div>
    <div class="title">${title}</div>
    <div class="sub">${subtitle}</div>
  </div>
  <div class="pill">WebGL2 FBO</div>
</body>
</html>`;
}

export function buildHudHtml({ fps, screenCount, hoverLabel, totalCmds, cameraMode }) {
  return `<!DOCTYPE html>
<html>
<head>
  <style>
    html, body { margin: 0; background: transparent; font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif; }
    .hud {
      position: fixed;
      right: 16px;
      bottom: 16px;
      width: 300px;
      padding: 14px 16px;
      border-radius: 14px;
      background: rgba(11, 18, 32, 0.86);
      border: 1px solid rgba(56, 189, 248, 0.45);
      box-shadow: 0 10px 28px rgba(0, 0, 0, 0.5);
      color: #e2e8f0;
    }
    .hdr { display: flex; justify-content: space-between; align-items: center; margin-bottom: 8px; }
    .title { font-size: 14px; font-weight: 700; color: #38bdf8; }
    .tag { font-size: 11px; padding: 2px 8px; border-radius: 999px; background: #0284c7; color: #fff; }
    .row { display: flex; justify-content: space-between; font-size: 12px; color: #cbd5e1; margin-top: 5px; }
    .val { color: #34d399; font-weight: 600; }
    .bar-bg { margin-top: 10px; height: 6px; border-radius: 4px; background: #1e293b; overflow: hidden; }
    .bar-fg { width: 78%; height: 100%; background: linear-gradient(90deg, #38bdf8 0%, #a78bfa 100%); }
  </style>
</head>
<body>
  <div class="hud">
    <div class="hdr">
      <div class="title">Dong 2D HUD Overlay</div>
      <div class="tag">${cameraMode}</div>
    </div>
    <div class="row"><span>帧率 / 屏幕数</span><span class="val">${fps} FPS · ${screenCount} Views</span></div>
    <div class="row"><span>总 DrawList 指令</span><span class="val">${totalCmds} cmds</span></div>
    <div class="row"><span>射线命中目标</span><span class="val">${hoverLabel}</span></div>
    <div class="bar-bg"><div class="bar-fg"></div></div>
  </div>
</body>
</html>`;
}

export const ZONE_ROWS = [
  {
    id: "zone-apps",
    title: "Zone 01 · 游戏 HUD 与状态面板",
    subtitle: "多屏离屏渲染 · Flexbox/Grid · 实时悬停响应",
    accent: "#38bdf8",
    panels: [
      {
        id: "rpg-hud",
        title: "RPG 战斗 HUD",
        rtWidth: 800,
        rtHeight: 520,
        width: 4.2,
        height: 2.73,
        html: `<!DOCTYPE html>
<html><head><style>
  body { margin: 0; padding: 26px; width: 800px; height: 520px; box-sizing: border-box;
    background: linear-gradient(145deg, #0b1220 0%, #17253d 100%); color: #f8fafc;
    font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif; }
  .top { display: flex; justify-content: space-between; align-items: center; margin-bottom: 18px; }
  .hero { font-size: 26px; font-weight: 700; color: #38bdf8; }
  .lvl { padding: 6px 14px; border-radius: 999px; background: #0ea5e9; color: #06101c; font-weight: 700; font-size: 14px; }
  .bars { display: flex; flex-direction: column; gap: 12px; margin-bottom: 20px; }
  .bar-row { background: #111c30; border: 1px solid #263652; border-radius: 10px; padding: 10px 14px; }
  .bar-label { display: flex; justify-content: space-between; font-size: 14px; margin-bottom: 6px; color: #cbd5e1; }
  .track { height: 12px; border-radius: 6px; background: #1e293b; overflow: hidden; }
  .hp { width: 84%; height: 100%; background: linear-gradient(90deg, #10b981, #34d399); }
  .mp { width: 62%; height: 100%; background: linear-gradient(90deg, #3b82f6, #818cf8); }
  .skills { display: flex; gap: 12px; }
  .skill { flex: 1; padding: 14px; border-radius: 12px; background: #162238; border: 1px solid #334155; text-align: center; }
  .skill:hover { border-color: #38bdf8; background: #1e3354; }
  .sk-key { font-size: 12px; color: #38bdf8; font-weight: 700; }
  .sk-name { font-size: 16px; font-weight: 600; margin-top: 6px; }
</style></head>
<body>
  <div class="top"><div class="hero">星海游侠 · 战术面板</div><div class="lvl">LV.60 · AOT READY</div></div>
  <div class="bars">
    <div class="bar-row"><div class="bar-label"><span>生命值 HP</span><span>8,420 / 10,000</span></div><div class="track"><div class="hp"></div></div></div>
    <div class="bar-row"><div class="bar-label"><span>能量值 MP</span><span>1,240 / 2,000</span></div><div class="track"><div class="mp"></div></div></div>
  </div>
  <div class="skills">
    <div class="skill"><div class="sk-key">[Q] 冷却就绪</div><div class="sk-name">相位脉冲</div></div>
    <div class="skill"><div class="sk-key">[W] 冷却就绪</div><div class="sk-name">重力护盾</div></div>
    <div class="skill"><div class="sk-key">[E] 充能 92%</div><div class="sk-name">轨道轰炸</div></div>
    <div class="skill"><div class="sk-key">[R] 终极技能</div><div class="sk-name">奇点跃迁</div></div>
  </div>
</body></html>`,
      },
      {
        id: "telemetry-grid",
        title: "渲染遥测看板",
        rtWidth: 800,
        rtHeight: 520,
        width: 4.2,
        height: 2.73,
        html: `<!DOCTYPE html>
<html><head><style>
  body { margin: 0; padding: 26px; width: 800px; height: 520px; box-sizing: border-box;
    background: linear-gradient(135deg, #0d1526 0%, #1d1b3a 100%); color: #f8fafc;
    font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif; }
  h2 { margin: 0 0 16px 0; font-size: 24px; color: #a78bfa; }
  .grid { display: flex; flex-wrap: wrap; gap: 14px; }
  .card { width: 360px; padding: 16px; border-radius: 14px; background: rgba(15, 23, 42, 0.85);
    border: 1px solid #3b3768; box-sizing: border-box; }
  .card:hover { border-color: #a78bfa; background: rgba(30, 27, 75, 0.9); }
  .k { font-size: 13px; color: #94a3b8; }
  .v { font-size: 28px; font-weight: 700; color: #f8fafc; margin: 6px 0; }
  .d { font-size: 13px; color: #34d399; }
</style></head>
<body>
  <h2>Dong WebGL2 管线遥测</h2>
  <div class="grid">
    <div class="card"><div class="k">Wasm 单包体积 (Brotli)</div><div class="v">2.55 MB</div><div class="d">单 Reactor 驱动多 View 零拷贝</div></div>
    <div class="card"><div class="k">字体三层管线</div><div class="v">ASCII + CJK</div><div class="d">0-KB 宿主中文光栅 + 内置回退</div></div>
    <div class="card"><div class="k">DrawList 批处理</div><div class="v">Instanced</div><div class="d">圆角 / 渐变 / 阴影单 Uber 着色器</div></div>
    <div class="card"><div class="k">tsfg 脚本内核</div><div class="v">v1.0.0-rc.6</div><div class="d">支持 .tbc / .tpak 零重启热更</div></div>
  </div>
</body></html>`,
      },
      {
        id: "counter-app",
        title: "交互式任务清单",
        rtWidth: 800,
        rtHeight: 520,
        width: 4.2,
        height: 2.73,
        html: `<!DOCTYPE html>
<html><head><style>
  body { margin: 0; padding: 26px; width: 800px; height: 520px; box-sizing: border-box;
    background: linear-gradient(150deg, #091a1c 0%, #112a32 100%); color: #ecfeff;
    font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif; }
  h2 { margin: 0 0 14px 0; font-size: 24px; color: #2dd4bf; }
  .item { display: flex; justify-content: space-between; align-items: center; padding: 14px 16px;
    margin-bottom: 10px; border-radius: 12px; background: rgba(15, 35, 42, 0.88); border: 1px solid #1e4d57; }
  .item:hover { border-color: #2dd4bf; background: #143c47; }
  .name { font-size: 16px; font-weight: 600; }
  .pill { padding: 4px 12px; border-radius: 999px; font-size: 12px; font-weight: 700; background: #0d9488; color: #fff; }
  .pill.wait { background: #334155; color: #cbd5e1; }
</style></head>
<body>
  <h2>3D 空间交互清单 (鼠标悬停/点击测试)</h2>
  <div class="item"><span class="name">1. WebGL2 离屏 FBO 多屏纹理渲染</span><span class="pill">已完成</span></div>
  <div class="item"><span class="name">2. 3D 射线拾取 → Dong View 坐标映射</span><span class="pill">运行中</span></div>
  <div class="item"><span class="name">3. 第一人称 WASD / 右键自由视角漫游</span><span class="pill">已就绪</span></div>
  <div class="item"><span class="name">4. 共享上下文 2D HUD Overlay 叠加</span><span class="pill">已开启</span></div>
  <div class="item"><span class="name">5. 点击顶部「切换地板平铺」体验桌面原版布局</span><span class="pill wait">可切换</span></div>
</body></html>`,
      },
    ],
  },
  {
    id: "zone-forms",
    title: "Zone 02 · 表单控件与滚轮交互",
    subtitle: "3D 内直接悬停、点击、输入文本与滚轮滚动",
    accent: "#34d399",
    panels: [
      {
        id: "form-controls",
        title: "交互表单控件",
        rtWidth: 800,
        rtHeight: 520,
        width: 4.2,
        height: 2.73,
        html: `<!DOCTYPE html>
<html><head><style>
  body { margin: 0; padding: 26px; width: 800px; height: 520px; box-sizing: border-box;
    background: linear-gradient(145deg, #0b1622 0%, #152836 100%); color: #f1f5f9;
    font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif; }
  h2 { margin: 0 0 16px 0; font-size: 24px; color: #34d399; }
  .row { margin-bottom: 14px; }
  label { display: block; font-size: 13px; color: #94a3b8; margin-bottom: 6px; }
  input, textarea {
    width: 100%; box-sizing: border-box; padding: 10px 12px; border-radius: 8px;
    background: #0f172a; border: 1px solid #334155; color: #f8fafc; font-size: 15px;
  }
  .btns { display: flex; gap: 12px; margin-top: 16px; }
  button { padding: 10px 18px; border-radius: 8px; border: 1px solid #34d399; background: #065f46; color: #ecfdf5; font-size: 14px; font-weight: 700; }
  button:hover { background: #059669; }
</style></head>
<body>
  <h2>3D 空间表单与焦点输入</h2>
  <div class="row"><label>指挥官代号 (点击输入框获取焦点)</label><input type="text" value="Dong-Web-Explorer" /></div>
  <div class="row"><label>任务备忘 (支持点击光标与编辑)</label><textarea rows="3">在 3D 场景中直接通过射线点击操作 HTML 表单控件，全部由 dong.wasm 驱动。</textarea></div>
  <div class="btns"><button>保存配置</button><button>重置字段</button></div>
</body></html>`,
      },
      {
        id: "scroll-list",
        title: "可滚动日志列表",
        rtWidth: 800,
        rtHeight: 520,
        width: 4.2,
        height: 2.73,
        html: `<!DOCTYPE html>
<html><head><style>
  body { margin: 0; padding: 24px; width: 800px; height: 520px; box-sizing: border-box;
    background: #0f172a; color: #e2e8f0;
    font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif; }
  h2 { margin: 0 0 12px 0; font-size: 22px; color: #fbbf24; }
  .box { height: 420px; overflow-y: scroll; padding: 10px; border-radius: 12px; background: #090e1a; border: 1px solid #334155; }
  .log { padding: 10px 12px; margin-bottom: 8px; border-radius: 8px; background: #162033; font-size: 14px; border-left: 4px solid #fbbf24; }
  .log:hover { background: #1f2e47; }
</style></head>
<body>
  <h2>3D 悬停滚轮滚动列表 (将鼠标指向此屏滚轮滚动)</h2>
  <div class="box">
    <div class="log">[01] 初始化 WebGL2 共享上下文与 FBO 纹理池</div>
    <div class="log">[02] 加载 dong.wasm (13.3 MB raw / 2.55 MB brotli)</div>
    <div class="log">[03] 挂载内置 ASCII 矢量回退字体 + 宿主 CJK 字体</div>
    <div class="log">[04] 创建 9 块交互式 3D 屏幕 + 3 块分区 Billboard</div>
    <div class="log">[05] 启用 Ray-OBB 精确射线求交与局部 UV 映射</div>
    <div class="log">[06] 屏幕内支持 :hover、点击焦点与滚轮滚动</div>
    <div class="log">[07] Yoga Flexbox + CSS Grid 排版实时输出 DrawList</div>
    <div class="log">[08] 支持倾斜展台与桌面原版 XZ 地板平铺双布局</div>
    <div class="log">[09] 右下角 2D Dong HUD Overlay 自动保存/恢复 GL 状态</div>
    <div class="log">[10] 滚动到底部：全部 10 条引擎日志验证完毕！</div>
  </div>
</body></html>`,
      },
      {
        id: "visual-showcase",
        title: "渐变圆角与阴影展板",
        rtWidth: 800,
        rtHeight: 520,
        width: 4.2,
        height: 2.73,
        html: `<!DOCTYPE html>
<html><head><style>
  body { margin: 0; padding: 26px; width: 800px; height: 520px; box-sizing: border-box;
    background: linear-gradient(135deg, #1a1033 0%, #0f172a 100%); color: #f8fafc;
    font-family: system-ui, "PingFang SC", "Microsoft YaHei", sans-serif; }
  h2 { margin: 0 0 18px 0; font-size: 24px; color: #f472b6; }
  .row { display: flex; gap: 16px; margin-bottom: 18px; }
  .swatch { flex: 1; height: 150px; border-radius: 22px; padding: 16px; box-sizing: border-box;
    display: flex; flex-direction: column; justify-content: flex-end; font-weight: 700; font-size: 16px;
    box-shadow: 0 16px 32px rgba(0, 0, 0, 0.45); }
  .s1 { background: linear-gradient(135deg, #06b6d4 0%, #3b82f6 100%); }
  .s2 { background: linear-gradient(135deg, #ec4899 0%, #8b5cf6 100%); }
  .s3 { background: linear-gradient(135deg, #f59e0b 0%, #ef4444 100%); }
  .note { padding: 16px 18px; border-radius: 14px; background: rgba(15, 23, 42, 0.8); border: 1px solid rgba(244, 114, 182, 0.4); font-size: 15px; color: #cbd5e1; }
</style></head>
<body>
  <h2>WebGL2 Uber Shader · 渐变 / 圆角 / 阴影</h2>
  <div class="row">
    <div class="swatch s1">Cyan → Blue</div>
    <div class="swatch s2">Pink → Violet</div>
    <div class="swatch s3">Amber → Red</div>
  </div>
  <div class="note">所有渐变色带、SDF 抗锯齿圆角边框与柔和投影均在 Wasm DrawList → WebGL2 管线内实时光栅化并贴图至 3D 平面。</div>
</body></html>`,
      },
    ],
  },
];
