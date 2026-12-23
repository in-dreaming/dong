# Dong (v2)

**面向游戏与实时交互应用的跨端原生 GPU HTML / CSS / TypeScript UI 引擎**

用熟悉的 **HTML + 现代 CSS 子集 + TypeScript（`@dong/ui`）** 编写 2D HUD、3D 世界空间界面与游戏编辑器，底层由纯 Zig 0.16 编排的 **Dong v2 C++20 核心**、**Taffy 0.17 (Rust FFI) 持久化 Flexbox/Grid 布局**、**HarfBuzz + Slug 矢量文本渲染**、**`tsfg v1.0.0-rc.8` 静态 TypeScript 引擎**、**统一 `SharedPaintFrontendV2` 与 C11 `dong_gpu_ops_v2.h` GPU HAL**（Vulkan / Native Metal / WebGPU）以及 **`DongDrawListV2` ABI v3（`288 B`）** 驱动，覆盖桌面、移动端、Web、微信/抖音小游戏与 Godot 4.3+。

[核心亮点](#核心亮点) · [三轨渲染与 3D 空间 UI](#三轨渲染与-3d-空间-ui) · [平台支持](#平台支持) · [快速开始](#快速开始) · [架构概览](#架构概览) · [示例与核心包](#示例与核心包) · [文档](#文档)

---

## 核心亮点

Dong v2 采用自研轻量架构——零内嵌浏览器开销、零运行时着色器编译、零 FreeType / Yoga / Lexbor / QuickJS / FFmpeg / SDL3 / CMake 依赖：

- **紧凑 Arena DOM + 现代 CSS 子集**：自研 **MiniHTML** 解析器与 **DOMArena**（32 B `NodeHeader` / 48 B `ElementData` / `<= 160 B` CoW `ComputedStyleCore`），支持增量脏标记级联（Style / Layout / Paint）、251 项 `DONG_PROP_*` 属性（含 9-slice `border-image*`）、全局关键字（`initial`/`inherit`/`unset`/`revert`）、`:not()`/`:is()`/`:where()`/`:nth-child()`/`:nth-of-type()`/`:empty`/`:focus-visible` 选择器、`@media not` / `prefers-color-scheme` / `prefers-reduced-motion`、`@font-face`、`@keyframes`、`::before`/`::after`、`var(--*)`、`calc()`、`position: fixed` 视口固定与裁剪豁免、Dual-Kawase `filter`/`backdrop-filter` 模糊、多段渐变、椭圆圆角、`dashed`/`dotted` 边框与完整表单/IME/剪贴板交互。
- **Taffy 0.17 持久化 Flexbox & CSS Grid 布局**：每个 DOM 槽位绑定持久化 `DongTaffyNode` 增量同步（`deps/taffy_ffi`），原生支持 Flexbox、CSS Grid（含 `rem`/`em`/`vw`/`vh`/`var()`）、`grid-template-areas`/`grid-area`、原生 `<table>`（含 `<caption>`/`<col>`/`colspan`/`rowspan`/`border-collapse: collapse`）、`aspect-ratio`、`display: contents`、`position: sticky`、多段内联格式上下文（Multi-span IFC）与字母基线 `baseline` 对齐。
- **HarfBuzz + Slug GPU 矢量文本**：支持 Unicode UAX #9 双向排版（Bidi 嵌套深度 0 至 125）、HarfBuzz 可变字体（Variable Fonts）、68x64 位 `cmap_pages` 覆盖率位图（`U+0000` 至 `U+10FFFF`）、内嵌 14,672 B DejaVu Sans 2.37 ASCII/Latin 兜底字体、软件 COLRv1（`hb_paint_funcs_t`）与 COLRv0/CBDT/sbix 彩色 Emoji 图集，以及 `SlugCacheV2` 帧内锁定与动态扩容；Web / 小游戏 / Godot 端同时提供纯 C++ 二次贝塞尔栅格化器与宿主字体提供者。
- **原生 `<video>` v2 与 `DongAudioSinkV2` 音视频管线**：通过 `dong_video_provider.h` ABI v2（`open_memory` VFS 沙箱契约 + 音频 PCM 提取回调）对接 Win32 Media Foundation、Apple `AVAssetReader`、Android `dlopen` `AMediaCodec` 与 Linux `dlopen` GStreamer 1.0；搭配 `dong_audio_sink_v2.h`（WASAPI / CoreAudio / Linux Pulse 与 ALSA / Android AAudio / Wasm / 宿主混音回调）实现 Audio Master Clock 音画同步。
- **`tsfg v1.0.0-rc.8` 零封送静态 TypeScript 与热更新**：通过 `dong_tsfg_abi.h`（32 B `DongDomMutation` 批缓冲 / 64 B `DongUiEvent` / 64 B `DongQuadInstance`；旧 `tsfg_cmd_protocol.h` 已移除）与 `dong_script_v2.h`（Per-slot 模块隔离、`register_static_modules`、`get_loaded_tier`、`clear_last_error`）驱动 `@dong/ui`。支持 `.tbc` VM、AOT 动态库（`hot-dll`/`hot-so`）、多模块静态合链 `.o` 与 Ed25519 签名 `.tpak` 帧末静默热更新/回滚。可通过 `-Dtsfg=false` 编译无脚本精简核心。
- **统一渲染前端、C11 GPU HAL 与跨宿主 `DongDrawListV2` ABI v3**：`SharedPaintFrontendV2` 统一驱动桌面 **Vulkan**（2 帧在飞、单次 `vkQueueSubmit`）、**Native Metal**（`CAMetalLayer`/`IOSurface`，零 MoltenVK）、**WebGPU**（离线预编译 Slang SPIR-V/MSL/WGSL），以及面向 `@dong/web`、`@dong/minigame`（**`< 16 KB brotli` / `< 35.5 KB raw`**）和 **Godot 4.3+ GDExtension** 的 `DongDrawListV2` ABI v3（`288 B` 命令）。

---

## 三轨渲染与 3D 空间 UI

所有渲染轨道统一汇入 `SharedPaintFrontendV2` → `DisplayListV2`（48 B POD）与 `RenderBatchCompilerV2` 空间不相交合批器：

| 轨道 | 适用场景 | 核心特点 |
| :--- | :--- | :--- |
| **DOM**（默认） | 游戏编辑器、设置面板、商城/背包、表单 | 完整 HTML/CSS 增量布局、渐变、圆角裁剪、IME 与表单交互 |
| **Scene Graph** | 高密度常驻游戏 HUD（血条、技能栏、状态面板） | 轻量场景节点直出绘制指令，绕过样式与布局重算 |
| **Direct Draw** | 伤害浮字、头顶标签、调试 Overlay | `tsfg` 零 GC 即时绘图 API（64 B `DongQuadInstance`），适配逐帧高频更新 |

面向 3D 场景，`appcore` v2（`appcore/include/dong_app.h` / `dong_scene3d.h`）提供原生 HiDPI、IME/剪贴板、全屏、手柄导航、严格 VFS 与动态多屏 3D HTML 展廊（Mipmap、各向异性采样、圆角透明面板、射线拾取与 2D HUD Overlay）。

---

## 平台支持

| 平台 / 引擎 | 构建方式 | 图形后端 | 音视频与脚本形态 |
| :--- | :--- | :--- | :--- |
| **Windows x64** | `zig build` (Zig 0.16) | Vulkan 1.2+ (2 帧在飞) / WebGPU | Media Foundation + WASAPI / `.tbc`, `hot-dll`, 静态 AOT `.o`, `.tpak` |
| **Linux x64 / ARM64** | `zig build` | Vulkan / `-Dvulkan=false` | `dlopen` GStreamer + Pulse/ALSA / `.tbc`, `hot-so`, 静态 AOT `.o`, `.tpak` |
| **macOS / iOS** | `zig build` | Native Metal (`CAMetalLayer`) | `AVAssetReader` + CoreAudio / `.tbc`, `hot-dylib`, 静态 AOT `.o`, `.tpak` |
| **Android** | `zig build -Dtarget=aarch64-linux-android` | `-Dvulkan=false` / `DongDrawListV2` | `dlopen` `AMediaCodec` + `AAudio` / `.tbc`, 静态 AOT `.o`, `.tpak` |
| **Web 浏览器** | `zig build web` | 单 `.wasm` + WebGL2 / Canvas2D (`@dong/web`) | 宿主音频时钟 / `.tbc`, 静态 AOT `.o`, `.tpak` |
| **微信 / 抖音小游戏** | `zig build web` | 单 `.wasm` + WebGL2 / Canvas2D (`@dong/minigame`, `< 16 KB brotli`) | 宿主音频时钟 / `.tbc`, 静态 AOT `.o`, `.tpak` |
| **Godot 4.3+** | `dong-core` + GDExtension | `DongDrawListV2` ABI v3 → `RenderingServer` / `SubViewport` | 宿主混音回调 / 共享 `DongScriptEngineV2` |

---

## 快速开始

前置条件：[Zig](https://ziglang.org/) 0.16、Python 3.10+、Vulkan SDK（提供 Vulkan 头文件与离线 `slangc`）；重建 Rust 布局桥接时需 Rust 工具链（`cargo`）；Web/小游戏测试需 **Node.js 22+**。

```bash
git submodule update --init --recursive
cd dong
```

### 1. 桌面端（纯 Zig 0.16 + Vulkan + Slang）

```bash
zig build tsfg-sdk
zig build examples -Doptimize=ReleaseFast
zig build tsfg-ui -Dtsfg-aot=true

./zig-out/bin/3d_screens_simple
./zig-out/bin/3d_screens_simple --headless --frames 2 --dump preview.png
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-rpg-hud/index.html
./zig-out/bin/html_render_test examples/data/gamelikeui/game_ui_offline.html out.png 1280 860
```

### 2. Web 浏览器（WebGL2 / Canvas2D）与微信/抖音小游戏

```bash
zig build web
node packages/dong-web/test/run_tests.mjs
node packages/dong-minigame/test/run_tests.mjs
node tests/wasm_e2e_test.mjs
node --test tests/web/*.test.mjs
node examples/web/browser-demo/dev-server.mjs --port 8080
```

### 3. 测试与构建矩阵验证

```bash
# 25 项 Dong v2 测试（1 Taffy + 18 单元测试 + 5 Vulkan + 1 AppCore）
zig build test-v2 -Doptimize=ReleaseFast

# 48 项 tsfg VM + AOT_DYNAMIC 单元测试
zig build run-tsfg-unit-tests -Dtsfg-aot=true -Doptimize=ReleaseFast

# 无脚本精简核心与自动化构建矩阵校验
zig build -Dtsfg=false -Doptimize=ReleaseFast dong-core
python scripts/verify_build_matrix.py

# 重新离线预编译 Slang 着色器
python scripts/precompile_slang_shaders.py
```

Godot 4.3+ GDExtension（2D `DongViewControl` + 3D `DongScreen3D`）详见 [docs/guide/integrations/godot.md](./docs/guide/integrations/godot.md)。

---

## 架构概览

```text
游戏应用 / 编辑器 / Godot 4.3+ / 浏览器与小游戏宿主
  │
  ▼  dong_view_v2.h · dong_render_v2.h · dong_gpu_ops_v2.h · dong_drawlist_v2.h (ABI v3)
     dong_script_v2.h · dong_tsfg_abi.h · dong_video_provider.h (v2) · dong_audio_sink_v2.h
Dong v2 Core（C++20，纯 Zig 0.16 构建）
  ├── MiniHTML Parser + DOMArena + StyleV2（251 属性 / 增量脏级联 / CoW <= 160 B / Bloom 选择器）
  ├── Taffy 0.17 Rust FFI（持久化 DongTaffyNode：Flexbox / Grid / Table / aspect-ratio / baseline）
  ├── HarfBuzz-lean + Multi-span IFC + UAX #9 Bidi + 可变字体 + COLRv1 + SlugCacheV2（帧锁定）
  ├── Media v2（VideoControllerV2 + MF/AVAssetReader/AMediaCodec/GStreamer + AudioSinkV2 主时钟）
  ├── tsfg v1.0.0-rc.8 ScriptEngineV2（零封送 C ABI / Per-slot 隔离 / 签名 .tpak / -Dtsfg=false 桩）
  └── SharedPaintFrontendV2 + PainterV2（CSS 2.2 Appendix E）→ DisplayListV2（48 B）→ BatchIR（32 B）
        │
        ├──► 桌面/移动 GPU HAL：dong_gpu_ops_v2.h → Vulkan (2 FiF) / Native Metal / WebGPU + Dual-Kawase
        ├──► Web / 小游戏：HostDrawListContextV2 + 单 .wasm Reactor（@dong/web / @dong/minigame）
        └──► 游戏引擎：Godot 4.3+ GDExtension（DongDrawListV2 ABI v3）
```

---

## 示例与核心包

| 目录 / 程序 | 说明 |
| :--- | :--- |
| `3d_screens_simple` | 原生 Vulkan 3D 多 HTML 屏幕展廊与 2D HUD Overlay |
| `dong_app` / `minimal_dong_demo` | AppCore v2 独立应用入口与极简演示 |
| `html_render_test` | 无头 Vulkan PNG/BMP 截图与渲染回归工具 |
| [`dong/examples/web/`](./dong/examples/web/) | 浏览器工作台、WebGL2 多屏展廊与微信小游戏模板 |
| [`dong/packages/dong-ui/`](./dong/packages/dong-ui/) | `@dong/ui` 官方 TypeScript UI 框架（基于 `dong_tsfg_abi.h`） |
| [`dong/packages/dong-web/`](./dong/packages/dong-web/) · [`dong-minigame/`](./dong/packages/dong-minigame/) | 浏览器与微信/抖音小游戏 Wasm + WebGL2/Canvas2D 运行层（小游戏包 `< 16 KB brotli` / `< 35.5 KB raw`） |
| [`dong/integrations/godot/`](./dong/integrations/godot/) | Godot 4.3+ GDExtension（`DongContextSingleton`、`DongViewControl`、`DongScreen3D`） |

---

## 文档

| 文档 | 说明 |
| :--- | :--- |
| [快速开始](./docs/getting-started/quickstart.md) · [构建指南](./docs/getting-started/build-from-source.md) | 环境配置、跨平台编译、验证脚本与运行说明 |
| [架构概览](./docs/architecture/overview.md) · [渲染管线](./docs/architecture/render-pipeline.md) · [文本渲染](./docs/architecture/text-rendering.md) | `SharedPaintFrontendV2`、GPU HAL、DrawList ABI v3、Bidi 与 Slug |
| [渲染模式](./docs/guide/render-modes.md) · [Godot 4.3+ 集成](./docs/guide/integrations/godot.md) · [Zig 包接入](./docs/guide/integrations/zig-package.md) | 三轨渲染、引擎接入与包依赖说明 |
| [CSS 子集](./docs/reference/css-subset.md) · [脚本 API 参考](./docs/reference/js-api.md) · [Dong 扩展](./docs/reference/extensions.md) | CSS 属性矩阵、`dong_tsfg_abi.h`、`dong_video_provider.h` 与 `dong_audio_sink_v2.h` |
| [环境变量](./docs/reference/env-vars.md) · [特性索引](./docs/reference/features-index.md) · [文档总索引](./docs/README.md) | 运行时配置、能力索引与维护者文档（[docs/developer/](./docs/developer/)） |

---

## 项目状态、许可证与贡献

- **状态**：**Alpha (Dong v2)** — 核心 DOM/CSS/Taffy/Text、统一渲染前端、Vulkan/Metal/WebGPU HAL、音视频 v2、`tsfg` 零封送 ABI、Web/Minigame Wasm 与 Godot 4.3+ 全链路已打通。
- **许可证**：[Dong 本体](./LICENSE) 采用 MIT 许可证；第三方依赖许可证见 [docs/reference/third-party-licenses.md](./docs/reference/third-party-licenses.md)。
- **贡献**：欢迎提交 Issue 与 Pull Request，请先阅读 [CONTRIBUTING.md](./CONTRIBUTING.md)；AI 编码助手请参阅 [AGENTS.md](./AGENTS.md)。
