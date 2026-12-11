# Dong

GPU-accelerated HTML/CSS UI engine for games and interactive applications.

**Dong** 是一套用 HTML/CSS/DOM 子集描述、基于 **`in-dreaming/gpu` + Slang** 直接渲染的游戏 UI 引擎，面向游戏 editor 与 runtime（含 3D HUD / 世界空间 UI），面向嵌入与实时渲染场景。

[快速开始](./docs/getting-started/quickstart.md) · [文档索引](./docs/README.md) · [路线图](./docs/roadmap.md) · [贡献指南](./CONTRIBUTING.md)

---

## 特性

- **三轨渲染与紧凑 IR**：DOM（默认）、Scene Graph（高密度 HUD）、Direct Draw（即时 overlay），基于 24B `GPUCommand` + `FrameArena` + 驻留 `FontId`/`ImageId` 表
- **现代 CSS 子集与数据导向样式引擎**：Flexbox、Grid、sticky/fixed、gradient、mask、`var(--*)`、`@media`、transition / `@keyframes` 动画；112B 紧凑 `CSSRule` 声明列表 + 预编译选择器 AST + 零分配 CoW `ComputedStyle`（1,400B）
- **脚本引擎**：`tsfg v1.0.0-rc.3` 静态 TypeScript 引擎（VM `.tbc` 热更新 + AOT 原生 DLL/SO + 零 GC Direct Draw），提供 `@dong/ui` 标准包
- **文本渲染**：MSDF + Slug 双渲染器（Layout 与 Painter 共享段落整形缓存），Color Emoji 与 `text-shadow` 支持
- **统一 GPU 后端与离线着色器预编译**：平台无关 Core（`dong.dll`）+ 唯一图形后端 `in-dreaming/gpu`（`slang-rhi` + Slang 着色器，支持 Vulkan / D3D12 / Metal；构建期自动预编译 Slang 字节码并带运行时 `.slang` 自动回退）
- **多 View 上下文与 3D 集成**：显式 `dong_context_t` 共享图集与字体缓存、完整 `DongDrawList` C ABI、3D 多 HTML 屏幕、World Text / Decal / Overlay C API
- **开发工具**：DevTools (F12)、Live Reload、Chrome Trace Profiler

## 快速开始

前置条件：[Zig](https://ziglang.org/) 0.16、CMake、Ninja、Python 3.10+、Vulkan SDK（Windows 另需 Visual Studio Build Tools / `clang-cl`）。

```bash
git submodule update --init --recursive
cd dong
zig build examples                  # 自动拉取 tsfg Binary SDK，构建引擎、in-dreaming/gpu 后端、示例与 tsfg UI 模块
zig build tsfg-ui -Dtsfg-aot=true   # 可选：同时生成 AOT 原生 hot-dll / hot-so

# Windows
.\zig-out\bin\3d_screens_simple.exe
.\zig-out\bin\dong_app.exe --html data\tsfg-counter\index.html
.\zig-out\bin\dong_app.exe --html data\tsfg-todo\index.html
.\zig-out\bin\dong_app.exe --html data\tsfg-game-hud\index.html

# Linux / macOS
./zig-out/bin/dong_app --html data/tsfg-counter/index.html
```

开发态默认加载 `.tbc` 字节码；切换到 AOT 原生动态库只需设置环境变量（VM 与 AOT 渲染逐像素等价）：

```bash
# Windows
set DONG_TSFG_PREFER_AOT=1

# Linux / macOS
export DONG_TSFG_PREFER_AOT=1
```

更多示例见 [快速开始指南](./docs/getting-started/quickstart.md)。

### 图形后端选项（`-Dbackend`）

```bash
# 默认：in-dreaming/gpu + Slang（完整桌面渲染、AppCore、3D 场景与无头截图）
zig build -Dbackend=gpu
.\zig-out\bin\dong_app.exe --html data\gamelikeui\game_ui_offline.html
.\zig-out\bin\3d_screens_simple.exe
.\zig-out\bin\gpu_ui_inject.exe
.\zig-out\bin\html_render_test.exe data\gamelikeui\game_ui_offline.html out.bmp 800 600

# 运行单元测试与特性测试
zig build run-core-unit-tests       # 核心 C++ 单元测试（CSS/Animation、Layout/Render IR、Core/HitTester）
zig build run-tsfg-unit-tests       # tsfg VM + AOT 单元测试
zig build run-feature-tests         # 端到端 GPU 特性截图与像素校验测试
zig build precompile-shaders        # 离线预编译 Slang 着色器字节码

# 无头 / 仅构建平台无关 Core（供外部游戏引擎或移动平台自定义 Backend 接入）
zig build dong-core -Dbackend=none
```

## 示例程序

| 程序 | 说明 |
|------|------|
| `dong_app` | AppCore 独立应用入口（支持 `--html`、tsfg UI、Live Reload） |
| `minimal_dong_demo` | AppCore 最小示例 |
| `interactive_demo_new` | AppCore + tsfg 交互示例 |
| `3d_screens_simple` | 3D 多 HTML 屏幕 + HUD Overlay |
| `multiview_1js` | 多 View 共享 tsfg `ScriptEngine` 示例 |
| `dock_demo` | 多面板 Dock 布局示例 |
| `gpu_ui_inject` | Tier-2 UI Graph 注入测试 |
| `html_render_test` | 无头 BMP 截图与多帧回归工具 |

## 文档

| 文档 | 说明 |
|------|------|
| [docs/README.md](./docs/README.md) | 文档总索引 |
| [定位与边界](./docs/overview/positioning.md) | Dong 定位与边界 |
| [渲染模式](./docs/guide/render-modes.md) | DOM / Scene / Overlay 三轨 |
| [架构概览](./docs/architecture/overview.md) | 库分层与渲染管线 |
| [脚本 API 参考](./docs/reference/js-api.md) | `@dong/ui`、`tsfg v1.0.0-rc.3` 与 C API v3 |
| [CSS 子集](./docs/reference/css-subset.md) | 支持的 CSS 属性与限制 |
| [构建指南](./docs/getting-started/build-from-source.md) | 完整构建说明 |

维护者文档（Phase spec、编排、性能预算）见 [docs/developer/](./docs/developer/)。

## 项目状态

**Alpha** — API 与行为仍可能变动。详见 [路线图](./docs/roadmap.md)。

## 许可证

[Dong 本体](./LICENSE) 采用 MIT 许可证。第三方依赖各自遵循其原始许可证，见 [docs/reference/third-party-licenses.md](./docs/reference/third-party-licenses.md)。

## 贡献

欢迎提交 Issue 与 Pull Request。请先阅读 [CONTRIBUTING.md](./CONTRIBUTING.md)。

AI 编码助手请参阅 [AGENTS.md](./AGENTS.md)（唯一事实源）。
