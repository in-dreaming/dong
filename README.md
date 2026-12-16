# Dong

**面向游戏与实时交互应用的跨端原生 GPU HTML / CSS / TypeScript UI 引擎**

用熟悉的 **HTML + 现代 CSS 子集 + TypeScript（`@dong/ui`）** 编写 2D HUD、3D 世界空间界面与游戏编辑器，底层由平台无关的 **C++20 核心**、**`tsfg v1.0.0-rc.8` 静态 TypeScript 引擎** 与 **原生 GPU（`in-dreaming/gpu` + Slang） / WebGL2 Wasm** 驱动，以游戏引擎级的帧预算与可嵌入性覆盖桌面、移动端、Web、微信/抖音小游戏与主流游戏引擎。

[核心亮点](#核心亮点) · [三轨渲染与 3D UI](#三轨渲染与-3d-空间-ui) · [平台支持](#平台支持) · [快速开始](#快速开始) · [架构概览](#架构概览) · [示例与核心包](#示例与核心包) · [文档](#文档)

---

## 核心亮点

Dong 走 **Ultralight 路线**——为游戏 UI 自研裁剪内核，彻底摆脱内嵌 Chromium / CEF 的多进程内存开销与框架束缚：

- **Web 开发体验，游戏级实时性能**：支持 Flexbox、Grid、`position: sticky`、`aspect-ratio`、渐变/遮罩、CSS 变量、`@media`、transition/`@keyframes` 动画，配合 **Slug（GPU 矢量轮廓）+ MSDF** 双文本渲染器，在任意缩放与 3D 透视下文字始终锐利，无浏览器多进程与 JS GC 抖动。
- **`tsfg v1.0.0-rc.8` 静态 TypeScript 与安全热更**：提供 `@dong/ui` 标准库（`Signal`、`VirtualList`、DOM、Scene Graph、零 GC Direct Draw）。开发态支持 `.tbc` 字节码秒级热重载；发布态支持原生 AOT 动态库或零 `dlopen` 多模块静态合链 `.o`（VM 与 AOT 渲染逐像素等价），并支持 **Ed25519 签名 `.tpak` 帧末静默热更新与原子回滚**。
- **三轨渲染与 3D 世界空间 UI**：按场景自由组合 **DOM**、**Scene Graph** 与 **Direct Draw**，多 View 通过 `dong_context_t` 共享图集与字体缓存；内置 3D 多 HTML 屏幕、World Text、Decal 与共享上下文 3D HUD 叠加。
- **一套核心覆盖桌面、移动、Web 与小游戏**：桌面端通过 `in-dreaming/gpu` + Slang（Vulkan / D3D12 / Metal，支持离线着色器预编译）渲染；Web 与微信/抖音小游戏编译为单文件 `.wasm` Reactor（`dong.wasm.br` ~2.5 MB）+ WebGL2 DrawList（`@dong/minigame` `< 20 KB`，支持零 KB 系统 CJK 字体启动）。
- **低侵入嵌入与完整工具链**：通过稳定 **C API v3** 与 **`DongDrawList` C ABI**（RT-free，不抢占窗口、相机与 Swapchain）接入任意自研/商业引擎，内置 **Godot 4.3+ GDExtension**、DevTools (F12)、Live Reload、Chrome Trace Profiler 与无头像素回归测试。

---

## 三轨渲染与 3D 空间 UI

按界面密度通过 `<meta name="dong-render-mode">` 选用最合适的渲染轨道（DOM 与 Direct Draw 可同 View 叠加，三轨共用同一图集与 GPU 管线）：

| 模式 | 适用场景 | 核心特点 |
| :--- | :--- | :--- |
| **DOM**（默认） | 游戏编辑器、设置面板、商城/背包、表单 | 完整 HTML/CSS 布局、渐变、遮罩、动画、焦点与 IME 输入 |
| **Scene Graph** | 高密度常驻游戏 HUD（血条、技能栏、状态面板） | 轻量节点直出绘制指令，压缩样式与布局开销 |
| **Direct Draw** | 伤害浮字、头顶标签、调试 Overlay | `tsfg` 零 GC 即时绘图 API，适配高频逐帧更新 |

面向 3D 场景，Dong 提供宿主可直接采样的生产级原语：**HTML → GPU Texture / WebGL2 FBO**（离屏贴图到 3D 网格）、`dong_world_text_t`（世界空间文字）、`dong_decal_t`（几何贴花投影）、`dong_world_overlay_t`（世界空间叠加）与 **`DongDrawList` C ABI**（无独立 RenderTarget 依赖，支持共享 GL 上下文 `overlayMode: true`）。

---

## 平台支持

| 平台 / 引擎 | 构建方式 | 图形后端 | 脚本与热更形态 |
| :--- | :--- | :--- | :--- |
| **Windows x64** | `zig build` (`-Dbackend=gpu`) | `in-dreaming/gpu` + Slang (D3D12 / Vulkan) | `.tbc` / `hot-dll` / 静态 AOT `.o` / `.tpak` |
| **Linux x64 / ARM64** | `zig build` / `-Dtarget=aarch64-linux-gnu.2.36` | `in-dreaming/gpu` + Slang (Vulkan) / `-Dbackend=none` | `.tbc` / `hot-so` / 静态 AOT `.o` / `.tpak` |
| **macOS ARM64** | `zig build` / `-Dtarget=aarch64-macos` | `in-dreaming/gpu` + Slang (Metal) / `-Dbackend=none` | `.tbc` / `hot-dylib` / 静态 AOT `.o` / `.tpak` |
| **Web 浏览器** | `zig build web` | 单 `.wasm` + WebGL2 DrawList (`@dong/web`) | `.tbc` / 多模块静态 AOT 合链 `.o` / `.tpak` |
| **微信 / 抖音小游戏** | `zig build web` | 单 `.wasm` + WebGL2 (`@dong/minigame`, `< 20 KB`) | `.tbc` / 多模块静态 AOT 合链 `.o` / `.tpak` |
| **Godot 4.3+** | `dong-core -Dbackend=none` + GDExtension | `DongDrawList` → Godot `RenderingServer` / `SubViewport` | 共享 `tsfg` ScriptEngine + `res://` 虚拟文件系统 |
| **Android ARM64** | CMake / Zig `libs-only` (API 24+, 16 KB 页对齐) | 宿主图形后端 / `DongDrawList` | `.tbc` / `hot-so` / 静态 AOT `.o` / `.tpak` |
| **iOS & Simulator** | Zig `libs-only` (iOS 16.0+, **零 `dlopen`**) | 宿主图形后端 / `DongDrawList` | `.tbc` / 静态 AOT `.o` / `.tpak`（禁动态库加载） |

---

## 快速开始

前置条件：[Zig](https://ziglang.org/) 0.16、Python 3.10+；桌面 GPU 渲染另需 CMake、Ninja 与 Vulkan SDK（Windows 需 Visual Studio Build Tools / `clang-cl`）；Web 本地开发服务需 Node.js 18+。

```bash
git submodule update --init --recursive
cd dong
```

### 1. 桌面端（`in-dreaming/gpu` + Slang）

```bash
# 自动拉取锁定版 tsfg v1.0.0-rc.8 SDK，构建引擎、GPU 后端、示例与 @dong/ui 应用
zig build examples

# 运行 TypeScript UI 与 3D 多屏示例（默认加载 .tbc；设置 DONG_TSFG_PREFER_AOT=1 切换 AOT）
./zig-out/bin/3d_screens_simple
./zig-out/bin/dong_app --html data/tsfg-rpg-hud/index.html
./zig-out/bin/dong_app --html data/tsfg-counter/index.html
```

> Windows 请使用 `.\zig-out\bin\dong_app.exe` 等路径，并可用 `zig build tsfg-ui -Dtsfg-aot=true` 编译 AOT 动态库。更多配置见 [快速开始指南](./docs/getting-started/quickstart.md)。

### 2. Web 浏览器（WebGL2）与微信/抖音小游戏

```bash
# 纯 .tbc 单 .wasm 产物 -> zig-out/web/dong.{wasm,wasm.br}
zig build web

# 生产构建：将多模块静态 AOT .o 直接合链进 dong.wasm（默认 counter,rpg_hud,test_mixed_tier_tpak）
zig build web -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable

# 启动本地 Web 开发与演示服务
node examples/web/browser-demo/dev-server.mjs --port 8080
```

启动后即可访问：

- **浏览器工作台**：`http://127.0.0.1:8080/`
- **3D 多 HTML 屏幕交互展廊（8 Views FBO + 射线拾取 + 2D HUD）**：`http://127.0.0.1:8080/examples/web/3d-screens-simple/`
- **共享上下文 3D HUD Overlay**：`http://127.0.0.1:8080/examples/web/threejs-hud-overlay/`

### 3. 平台无关核心、引擎嵌入与测试

```bash
# 仅构建平台无关 Core 静态库（供 Godot / 自研引擎 / 移动端通过 DongDrawList 接入）
zig build dong-core -Dbackend=none -Doptimize=ReleaseFast
zig build -Dtarget=aarch64-linux-gnu.2.36 -Dbackend=none dong-core   # Linux ARM64 (glibc 2.36)

# 运行单元测试、tsfg VM+AOT 测试、GPU 特性回归与着色器预编译
zig build run-core-unit-tests -Dbackend=none
zig build run-tsfg-unit-tests -Dbackend=none -Dtsfg-aot=true
zig build run-feature-tests
zig build precompile-shaders
```

Godot 4.3+ GDExtension（2D `DongViewControl` + 3D `DongScreen3D`）构建与接入见 [`dong/integrations/godot/README.md`](./dong/integrations/godot/README.md)。

---

## 架构概览

```text
游戏应用 / 编辑器 / Godot / 浏览器与小游戏宿主
  │
  ▼  Public C API v3 (dong.h) · DongDrawList C ABI (dong_drawlist.h) · AppCore
dong-core（C++20，完全平台无关）
  ├── Lexbor HTML / 紧凑 CSS / CoW ComputedStyle / AnimationController
  ├── 持久化增量 Yoga Flexbox & Grid + Slug / MSDF 共享文本整形缓存
  ├── tsfg v1.0.0-rc.8 ScriptEngine（VM .tbc / AOT / 静态多模块 .o / 签名 .tpak）
  └── Display List & 紧凑 GPU IR / DongDrawList / 显式多 View 上下文 (dong_context_t)
        │
        ├──► 桌面端：backends/gpu（in-dreaming/gpu + 离线预编译 Slang 着色器）
        ├──► Web / 小游戏：单 .wasm Reactor + WebGL2 DrawList（@dong/web / @dong/minigame）
        └──► 游戏引擎 / 移动端：Godot 4.3+ GDExtension / 自定义 DongGPUDriver / DongDrawList
```

---

## 示例与核心包

| 目录 / 程序 | 说明 |
| :--- | :--- |
| `dong_app` / `tsfg-rpg-hud` | AppCore 独立入口与旗舰 RPG HUD 示例（支持 `--html`、Live Reload、F12 DevTools） |
| `3d_screens_simple` | 原生 3D 多 HTML 屏幕、分区 Billboard 与 2D HUD Overlay |
| `multiview_1js` / `dock_demo` / `gpu_ui_inject` | 多 View 共享 `tsfg` / 多面板编辑器 Dock / Tier-2 UI Graph 注入 |
| `html_render_test` | 无头 BMP 截图与多帧确定性像素回归工具 |
| [`dong/examples/web/`](./dong/examples/web/) | 浏览器工作台、`3d-screens-simple` WebGL2 多屏展廊、3D HUD Overlay 与微信小游戏模板 |
| [`dong/packages/dong-ui/`](./dong/packages/dong-ui/) | `@dong/ui` 官方 TypeScript UI 框架（`Signal`、`VirtualList`、DOM、SceneGraph、DirectDraw） |
| [`dong/packages/dong-web/`](./dong/packages/dong-web/) · [`dong-minigame/`](./dong/packages/dong-minigame/) | 浏览器与微信/抖音小游戏 Wasm + WebGL2 运行层与热重载适配 |
| [`dong/integrations/godot/`](./dong/integrations/godot/) | Godot 4.3+ GDExtension（`DongViewControl`、`DongScreen3D`、`DongContextSingleton`） |

---

## 文档

| 文档 | 说明 |
| :--- | :--- |
| [快速开始](./docs/getting-started/quickstart.md) · [构建指南](./docs/getting-started/build-from-source.md) | 环境配置、跨平台编译与运行说明 |
| [定位与边界](./docs/overview/positioning.md) · [架构概览](./docs/architecture/overview.md) | 引擎定位、Ultralight 路线、库分层与渲染管线 |
| [渲染模式](./docs/guide/render-modes.md) · [CSS 子集](./docs/reference/css-subset.md) | DOM / Scene / Direct Draw 三轨与 CSS 支持范围 |
| [脚本 API 参考](./docs/reference/js-api.md) · [Dong 扩展](./docs/reference/extensions.md) | `@dong/ui`、`tsfg v1.0.0-rc.8` 与 C API v3 |
| [文档总索引](./docs/README.md) · [路线图](./docs/roadmap.md) | 完整用户文档与维护者规范（[docs/developer/](./docs/developer/)） |

---

## 项目状态、许可证与贡献

- **状态**：**Alpha** — 核心架构与多端链路已打通，API 与行为持续演进，详见 [路线图](./docs/roadmap.md)。
- **许可证**：[Dong 本体](./LICENSE) 采用 MIT 许可证；第三方依赖许可证见 [docs/reference/third-party-licenses.md](./docs/reference/third-party-licenses.md)。
- **贡献**：欢迎提交 Issue 与 Pull Request，请先阅读 [CONTRIBUTING.md](./CONTRIBUTING.md)；AI 编码助手请参阅 [AGENTS.md](./AGENTS.md)。
