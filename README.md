# Dong

**面向游戏与实时交互应用的跨端 GPU HTML/CSS UI 引擎。**

使用熟悉的 **HTML + 现代 CSS 子集 + TypeScript（`@dong/ui`）** 编写游戏界面与 3D 世界空间 UI，底层由平台无关的 **C++20 核心**、**`tsfg v1.0.0-rc.8` 静态 TypeScript 引擎** 与 **原生 GPU（`in-dreaming/gpu` + Slang） / WebGL2 Wasm** 驱动，覆盖桌面、移动端、浏览器与微信/抖音小游戏。

[核心亮点](#核心亮点) · [平台支持](#平台支持) · [快速开始](#快速开始) · [架构概览](#架构概览) · [示例](#示例程序) · [文档](#文档)

---

## 核心亮点

- **Web 开发体验，游戏级实时性能**：支持 Flexbox、Grid、`position: sticky`、`aspect-ratio`、渐变/遮罩、CSS 变量、`@media`、transition/`@keyframes` 动画与 MSDF/Slug 矢量文本渲染，无浏览器多进程与 JS GC 抖动开销。
- **`tsfg v1.0.0-rc.8` 静态 TypeScript 脚本与安全热更**：开发态 `.tbc` 字节码秒级热重载，发布态可无缝切换至原生 AOT 动态库或零 `dlopen` 多模块静态合链 `.o`（VM 与 AOT 渲染逐像素等价），并支持 Ed25519 签名 `.tpak` 帧末静默热更新与原子回滚。
- **三轨渲染与 3D 世界空间 UI**：按场景自由组合 **DOM**（常规界面）、**Scene Graph**（高密度 HUD）与 **Direct Draw**（零 GC 即时叠加），内置 3D 多 HTML 屏幕、World Text、Decal 与多 View 共享资源上下文（`dong_context_t`）。
- **一套核心覆盖桌面、移动与 Web/小游戏**：`dong` 核心完全平台无关；桌面端通过 `in-dreaming/gpu` + Slang（Vulkan / D3D12 / Metal，支持离线着色器预编译）渲染，Web 与小游戏编译为单 `.wasm` Reactor + WebGL2 DrawList（`@dong/minigame` 适配器 `< 20 KB`，支持零 KB 系统 CJK 字体启动）。
- **低侵入嵌入与完整工具链**：提供稳定 C API v3 与 `DongDrawList` C ABI 接入任意自研/商业引擎，内置 DevTools (F12)、Live Reload、Chrome Trace Profiler 与无头像素回归测试工具。

---

## 平台支持

| 平台 | 构建方式 | 图形后端 | 脚本与热更形态 |
| :--- | :--- | :--- | :--- |
| **Windows x64** | `zig build` (`-Dbackend=gpu`) | `in-dreaming/gpu` + Slang (D3D12 / Vulkan) | `.tbc` / `hot-dll` / 静态 AOT `.o` / `.tpak` |
| **Linux x64 / ARM64** | `zig build` / `-Dtarget=aarch64-linux-gnu.2.36` | `in-dreaming/gpu` + Slang (Vulkan) / `-Dbackend=none` | `.tbc` / `hot-so` / 静态 AOT `.o` / `.tpak` |
| **macOS ARM64** | `zig build` / `-Dtarget=aarch64-macos` | `in-dreaming/gpu` + Slang (Metal) / `-Dbackend=none` | `.tbc` / `hot-dylib` / 静态 AOT `.o` / `.tpak` |
| **Web 浏览器** | `zig build web` | 单 `.wasm` + WebGL2 DrawList (`@dong/web`) | `.tbc` / 多模块静态 AOT 合链 `.o` / `.tpak` |
| **微信 / 抖音小游戏** | `zig build web` | 单 `.wasm` + WebGL2 (`@dong/minigame`, `< 20 KB`) | `.tbc` / 多模块静态 AOT 合链 `.o` / `.tpak` |
| **Android ARM64** | CMake / Zig `libs-only` (API 24+, 16 KB 页对齐) | 宿主图形后端 / `DongDrawList` | `.tbc` / `hot-so` / 静态 AOT `.o` / `.tpak` |
| **iOS & Simulator** | Zig `libs-only` (iOS 16.0+, **零 `dlopen`**) | 宿主图形后端 / `DongDrawList` | `.tbc` / 静态 AOT `.o` / `.tpak`（禁动态库加载） |

---

## 快速开始

前置条件：[Zig](https://ziglang.org/) 0.16、Python 3.10+；桌面 GPU 渲染另需 CMake、Ninja 与 Vulkan SDK（Windows 需 Visual Studio Build Tools / `clang-cl`）。

```bash
git submodule update --init --recursive
cd dong
```

### 1. 桌面端（默认 `in-dreaming/gpu` + Slang）

```bash
# 自动拉取锁定版 tsfg v1.0.0-rc.8 SDK，构建引擎、GPU 后端、示例与 @dong/ui 应用
zig build examples

# 运行 TypeScript UI 示例（开发态默认加载 .tbc；设置 DONG_TSFG_PREFER_AOT=1 切换 AOT 原生库）
./zig-out/bin/dong_app --html data/tsfg-counter/index.html
./zig-out/bin/dong_app --html data/tsfg-game-hud/index.html
./zig-out/bin/3d_screens_simple
```

> Windows 请使用 `.\zig-out\bin\dong_app.exe` 等对应路径，并用 `zig build tsfg-ui -Dtsfg-aot=true` 编译 AOT 动态库。更多配置见 [快速开始指南](./docs/getting-started/quickstart.md)。

### 2. Web 浏览器与微信/抖音小游戏

```bash
# 纯 .tbc 单 .wasm 产物 -> zig-out/web/dong.{wasm,wasm.br}
zig build web

# 生产构建：将多模块静态 AOT .o 直接合链进 dong.wasm（默认 counter,rpg_hud,test_mixed_tier_tpak）
zig build web -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable
```

配套适配层与示例位于 [`dong/packages/dong-web/`](./dong/packages/dong-web/)、[`dong/packages/dong-minigame/`](./dong/packages/dong-minigame/) 与 [`dong/examples/web/`](./dong/examples/web/)（含浏览器 Demo、Three.js 3D HUD 叠加与微信小游戏模板）。

### 3. 平台无关核心、跨平台构建与测试

```bash
# 仅构建平台无关 Core 静态库（供游戏引擎或移动端接入）
zig build dong-core -Dbackend=none
zig build -Dtarget=aarch64-linux-gnu.2.36 -Dbackend=none dong-core   # Linux ARM64 (glibc 2.36)

# 运行单元测试、tsfg VM+AOT 测试与 GPU 特性回归
zig build run-core-unit-tests -Dbackend=none
zig build run-tsfg-unit-tests -Dbackend=none -Dtsfg-aot=true
zig build run-feature-tests
```

---

## 架构概览

```text
游戏应用 / 编辑器 / 浏览器与小游戏宿主
  │
  ▼  Public C API v3 (dong.h) · DongDrawList C ABI (dong_drawlist.h) · AppCore
dong Core（C++20，完全平台无关）
  ├── HTML / CSS / CoW ComputedStyle / AnimationController
  ├── 持久化增量 Yoga Layout + MSDF / Slug 共享文本整形缓存
  ├── tsfg v1.0.0-rc.8 ScriptEngine（VM .tbc / AOT / 静态多模块 .o / 签名 .tpak）
  └── Display List & 紧凑 GPU IR / DongDrawList
        │
        ├──► 桌面端：backends/gpu（in-dreaming/gpu + 预编译 Slang 着色器）
        ├──► Web/小游戏：单 .wasm Reactor + WebGL2 DrawList（@dong/web / @dong/minigame）
        └──► 自定义引擎 / 移动端：通过 DongGPUDriver / DongDrawList 注入渲染
```

---

## 示例程序

| 示例 | 说明 |
| :--- | :--- |
| `dong_app` | AppCore 独立应用入口（支持 `--html`、tsfg UI、Live Reload） |
| `3d_screens_simple` | 3D 场景多 HTML 屏幕 + tsfg HUD Overlay |
| `multiview_1js` | 多 View 共享同一 `tsfg` `ScriptEngine` 与 `dong_context_t` |
| `dock_demo` / `gpu_ui_inject` | 多面板 Dock 布局 / Tier-2 UI Graph 注入 |
| `html_render_test` | 无头 BMP 截图与多帧确定性回归工具 |
| `dong/examples/web/*` | 浏览器 Demo、Three.js HUD Overlay 与微信小游戏示例 |

---

## 文档

| 文档 | 说明 |
| :--- | :--- |
| [快速开始](./docs/getting-started/quickstart.md) · [构建指南](./docs/getting-started/build-from-source.md) | 环境配置、跨平台编译与运行说明 |
| [定位与边界](./docs/overview/positioning.md) · [架构概览](./docs/architecture/overview.md) | 引擎定位、库分层与渲染管线 |
| [渲染模式](./docs/guide/render-modes.md) · [CSS 子集](./docs/reference/css-subset.md) | DOM / Scene / Overlay 三轨与 CSS 支持范围 |
| [脚本 API 参考](./docs/reference/js-api.md) | `@dong/ui`、`tsfg v1.0.0-rc.8` 与 C API v3 |
| [文档总索引](./docs/README.md) · [路线图](./docs/roadmap.md) | 完整用户文档与维护者规范（[docs/developer/](./docs/developer/)） |

---

## 项目状态、许可证与贡献

- **状态**：Alpha — API 与行为持续演进，详见 [路线图](./docs/roadmap.md)。
- **许可证**：[Dong 本体](./LICENSE) 采用 MIT 许可证；第三方依赖许可证见 [docs/reference/third-party-licenses.md](./docs/reference/third-party-licenses.md)。
- **贡献**：欢迎提交 Issue 与 Pull Request，请先阅读 [CONTRIBUTING.md](./CONTRIBUTING.md)；AI 编码助手请参阅 [AGENTS.md](./AGENTS.md)。
