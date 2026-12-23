# Dong (v2)

**面向游戏与实时交互应用的跨端原生 GPU HTML / CSS / TypeScript UI 引擎**

用熟悉的 **HTML + 现代 CSS 子集 + TypeScript（`@dong/ui`）** 编写 2D HUD、3D 世界空间界面与游戏编辑器，底层由纯 Zig 0.16 编排的 **Dong v2 C++20 核心**、**Taffy 0.17 (Rust FFI) Flexbox/Grid 布局**、**HarfBuzz + Slug 矢量文本渲染**、**`tsfg v1.0.0-rc.8` 静态 TypeScript 引擎** 与 **原生 Vulkan + Slang 离线预编译着色器 / WebGL2 Wasm DrawListV2** 驱动，覆盖桌面、移动端、Web、微信/抖音小游戏与 Godot 4.3+。

[核心亮点](#核心亮点) · [三轨渲染与 3D UI](#三轨渲染与-3d-空间-ui) · [平台支持](#平台支持) · [快速开始](#快速开始) · [架构概览](#架构概览) · [示例与核心包](#示例与核心包) · [文档](#文档)

---

## 核心亮点

Dong v2 采用自研轻量架构——零内嵌浏览器开销、零运行时着色器编译、零 FreeType / Yoga / Lexbor / CMake 依赖：

- **紧凑 Arena DOM + 现代 CSS 子集**：自研高速 **MiniHTML** 解析器与 **DOMArena**（32 B `NodeHeader` / 48 B `ElementData` / 144 B CoW `ComputedStyleCore`），支持 CSS 2.2 Appendix E 层叠上下文（`z-index`）、完整 2D `transform`（`translate`/`rotate`/`scale`/`skew`/`transform-origin`）及逆变换命中测试、`@font-face`、`@media`、`@keyframes`、`::before`/`::after` 伪元素、元素级 `var(--*)`、`calc()`、多段渐变、椭圆 `%` 圆角、`dashed`/`dotted` 边框与 `outline`、多阴影/模糊 `text-shadow`、`text-decoration`、列表标记与表单控件。
- **Taffy 0.17 原生 Flexbox & CSS Grid 布局**：通过 Rust FFI（`deps/taffy_ffi`）原生支持 Flexbox、CSS Grid、`grid-template-areas`/`grid-area`、原生 `<table>` 2D 网格映射、`aspect-ratio`、`display: contents`、`position: sticky` 与真实字母基线 `baseline` 对齐。
- **HarfBuzz + Slug GPU 矢量文本（无 MSDF 模糊）**：任意缩放与 3D 透视下文字始终锐利，集成多语种（Latin / CJK / 符号）、内嵌 DejaVu Sans ASCII/Latin 兜底字体与 COLR / 位图彩色 Emoji 回退链及进程级字体索引缓存；Web / 小游戏 / Godot 端同时支持无损二次贝塞尔 CPU 栅格化器与宿主文字提供者。
- **`tsfg v1.0.0-rc.8` 静态 TypeScript 与安全热更**：通过 `dong_tsfg_abi.h` 与 `dong_script_v2.h` 零封送对接 `@dong/ui`（`Signal`、`VirtualList`、DOM、Scene Graph、零 GC Direct Draw）。开发态支持 `.tbc` 字节码热重载；发布态支持原生 AOT 动态库（`hot-dll`/`hot-so`）与多模块静态合链 `.o`，并支持 **Ed25519 签名 `.tpak` 帧末静默热更新与原子回滚**。可通过 `-Dtsfg=false` 编译轻量无脚本核心（自动链接 `tsfg_script_stub_v2.cpp`）。
- **一套核心覆盖桌面、Web、小游戏与游戏引擎**：桌面端使用原生 **Vulkan + 离线预编译 Slang 着色器**（`uber_quad_v2` / `slug_text_v2` / `video_yuv_v2` / `filter_blur_v2` / `scene3d_textured_v2`，同步产出 SPIR-V / MSL / WGSL）；Web、微信/抖音小游戏与 Godot 4.3+ 使用平台无关 **`DongDrawListV2` C ABI**（`dong_drawlist_v2.h`），单 `.wasm` Reactor 搭配 `@dong/minigame` 运行层。

---

## 三轨渲染与 3D 空间 UI

所有渲染轨道统一汇入 `DisplayListV2`（48 B POD）与 `RenderBatchCompilerV2` 空间不相交合批器：

| 轨道 | 适用场景 | 核心特点 |
| :--- | :--- | :--- |
| **DOM**（默认） | 游戏编辑器、设置面板、商城/背包、表单 | 完整 HTML/CSS 布局、渐变、圆角裁剪、表单输入与焦点/滚动 |
| **Scene Graph** | 高密度常驻游戏 HUD（血条、技能栏、状态面板） | 轻量场景节点直出绘制指令，绕过样式与布局重算 |
| **Direct Draw** | 伤害浮字、头顶标签、调试 Overlay | `tsfg` 零 GC 即时绘图 API（`dong_draw_*`），适配高频逐帧更新 |

面向 3D 场景，`appcore` v2（`appcore/include/dong_app.h` / `appcore/include/dong_scene3d.h`）提供原生 Vulkan 多屏离屏渲染（含 Mipmap、各向异性采样、圆角透明面板、背面实色衬底、由远及近排序与持久 Per-Slot 缓冲池）、3D 射线拾取与 2D HUD Overlay 叠加。

---

## 平台支持

| 平台 / 引擎 | 构建方式 | 图形后端 | 脚本与热更形态 |
| :--- | :--- | :--- | :--- |
| **Windows x64** | `zig build` (Zig 0.16) | 原生 Vulkan + 离线预编译 Slang SPIR-V | `.tbc` / `hot-dll` / 静态 AOT `.o` / `.tpak` |
| **Linux x64 / ARM64** | `zig build` | 原生 Vulkan / `-Dvulkan=false` | `.tbc` / `hot-so` / 静态 AOT `.o` / `.tpak` |
| **macOS ARM64** | `zig build` | 预编译 Slang MSL / `DongDrawListV2` | `.tbc` / `hot-dylib` / 静态 AOT `.o` / `.tpak` |
| **Web 浏览器** | `zig build web` | 单 `.wasm` + WebGL2 DrawListV2 (`@dong/web`) | `.tbc` / 多模块静态 AOT 合链 `.o` / `.tpak` |
| **微信 / 抖音小游戏** | `zig build web` | 单 `.wasm` + WebGL2 (`@dong/minigame`) | `.tbc` / 多模块静态 AOT 合链 `.o` / `.tpak` |
| **Godot 4.3+** | `dong-core` + GDExtension | `DongDrawListV2` → Godot `RenderingServer` / `SubViewport` | `DongView` + `dong_script_v2` 共享脚本引擎 |

---

## 快速开始

前置条件：[Zig](https://ziglang.org/) 0.16、Python 3.10+、Vulkan SDK（提供 Vulkan 头文件与离线 `slangc`）；修改 Rust 布局桥接时需 Rust 工具链（`cargo`）；Web 本地开发与验证需 **Node.js 22+**。

```bash
git submodule update --init --recursive
cd dong
```

### 1. 桌面端（纯 Zig 0.16 + Vulkan + Slang）

```bash
# 拉取/校验 tsfg v1.0.0-rc.8 SDK（含 runtime-targets）
zig build tsfg-sdk

# 构建核心库、示例程序与 @dong/ui tsfg 脚本产物
zig build examples -Doptimize=ReleaseFast
zig build tsfg-ui -Dtsfg-aot=true

# 运行 3D 多屏展廊（支持 --headless --frames N --dump out.png）与独立应用
./zig-out/bin/3d_screens_simple
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-rpg-hud/index.html
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-counter/index.html
./zig-out/bin/html_render_test examples/data/gamelikeui/game_ui_offline.html out.png 1280 860
```

### 2. Web 浏览器（WebGL2）与微信/抖音小游戏

```bash
# 纯 .tbc 单 .wasm Reactor -> zig-out/web/dong.{wasm,wasm.br}
zig build web

# 启动本地 Web 开发与演示服务（需 Node.js 22+）
node examples/web/browser-demo/dev-server.mjs --port 8080
```

### 3. 测试与着色器预编译

```bash
# 运行全部 21 项 Dong v2 核心/渲染/Vulkan/Taffy C-ABI 单元测试
zig build test-v2 -Doptimize=ReleaseFast

# 运行全部 36 项 tsfg VM + AOT 单元测试
zig build run-tsfg-unit-tests -Doptimize=ReleaseFast

# 验证无脚本精简核心构建
zig build -Dtsfg=false -Doptimize=ReleaseFast dong-core

# 重新离线预编译 Slang 着色器（自动探测 $VULKAN_SDK/Bin/slangc）
python scripts/precompile_slang_shaders.py
```

Godot 4.3+ GDExtension（2D `DongViewControl` + 3D `DongScreen3D`）构建与接入见 [`dong/integrations/godot/README.md`](./dong/integrations/godot/README.md)。

---

## 架构概览

```text
游戏应用 / 编辑器 / Godot 4.3+ / 浏览器与小游戏宿主
  │
  ▼  dong_view_v2.h · dong_render_v2.h · dong_drawlist_v2.h · dong_script_v2.h · dong_tsfg_abi.h · appcore v2
Dong v2 Core（C++20，纯 Zig 0.16 构建）
  ├── MiniHTML Parser + DOMArena + StyleV2（CoW 144 B ComputedStyleCore / Bloom 选择器 / @font-face / @media / @keyframes / calc() / var()）
  ├── Taffy 0.17 Rust FFI（Flexbox / Grid / Named Areas / Table / aspect-ratio / display:contents / baseline）
  ├── HarfBuzz + FontResolverV2 + TextLayoutCoreV2 + Slug GPU 矢量文本 + ColorEmojiAtlasV2 + ImageAtlasV2 (stb_image) + Bezier CPU 栅格化器
  ├── tsfg v1.0.0-rc.8 ScriptEngineV2（VM .tbc / AOT hot-dll / 静态 AOT .o / 签名 .tpak / 0-GC DirectDraw；-Dtsfg=false 链接桩库）
  └── PainterV2（CSS 2.2 Appendix E 层叠 + 2D Transform）→ DisplayListV2（48 B）→ RenderBatchCompilerV2
        │
        ├──► 桌面端：backends/gpu（GpuDriverV2 + Vulkan Ops + 离线预编译 Slang SPIR-V/MSL/WGSL）
        ├──► Web / 小游戏：HostDrawListContextV2 + 单 .wasm Reactor（@dong/web / @dong/minigame）
        └──► 游戏引擎：Godot 4.3+ GDExtension（DongDrawListV2 C ABI）
```

---

## 示例与核心包

| 目录 / 程序 | 说明 |
| :--- | :--- |
| `3d_screens_simple` | 原生 Vulkan 3D 多 HTML 屏幕展廊（16 面板 + 4 分区 Billboard + 2D HUD Overlay） |
| `dong_app` / `minimal_dong_demo` | AppCore v2 独立应用入口与极简演示 |
| `html_render_test` | 无头 Vulkan PNG/BMP 截图与渲染回归工具 |
| [`dong/examples/web/`](./dong/examples/web/) | 浏览器工作台、WebGL2 多屏展廊与微信小游戏模板 |
| [`dong/packages/dong-ui/`](./dong/packages/dong-ui/) | `@dong/ui` 官方 TypeScript UI 框架（`Signal`、`VirtualList`、DOM、SceneGraph、DirectDraw） |
| [`dong/packages/dong-web/`](./dong/packages/dong-web/) · [`dong-minigame/`](./dong/packages/dong-minigame/) | 浏览器与微信/抖音小游戏 Wasm + WebGL2 `DongDrawListV2` 运行层 |
| [`dong/integrations/godot/`](./dong/integrations/godot/) | Godot 4.3+ GDExtension（基于 Dong v2 C API 与 `DongDrawListV2`） |

---

## 文档

| 文档 | 说明 |
| :--- | :--- |
| [快速开始](./docs/getting-started/quickstart.md) · [构建指南](./docs/getting-started/build-from-source.md) | 环境配置、跨平台编译与运行说明 |
| [定位与边界](./docs/overview/positioning.md) · [架构概览](./docs/architecture/overview.md) | 引擎定位、库分层与渲染管线 |
| [渲染模式](./docs/guide/render-modes.md) · [CSS 子集](./docs/reference/css-subset.md) | DOM / Scene / Direct Draw 三轨与 CSS 支持范围 |
| [脚本 API 参考](./docs/reference/js-api.md) · [Dong 扩展](./docs/reference/extensions.md) | `@dong/ui`、`tsfg v1.0.0-rc.8` 与 v2 C ABI |
| [文档总索引](./docs/README.md) · [路线图](./docs/roadmap.md) | 完整用户文档与维护者规范（[docs/developer/](./docs/developer/)） |

---

## 项目状态、许可证与贡献

- **状态**：**Alpha (Dong v2)** — 核心架构、Vulkan/Slug、Taffy、tsfg、Web/Minigame Wasm 与 Godot 4.3+ 全链路已打通。
- **许可证**：[Dong 本体](./LICENSE) 采用 MIT 许可证；第三方依赖许可证见 [docs/reference/third-party-licenses.md](./docs/reference/third-party-licenses.md)。
- **贡献**：欢迎提交 Issue 与 Pull Request，请先阅读 [CONTRIBUTING.md](./CONTRIBUTING.md)；AI 编码助手请参阅 [AGENTS.md](./AGENTS.md)。
