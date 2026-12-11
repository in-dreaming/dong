# 快速开始

本指南帮助你在 5 分钟内构建并运行 Dong 示例。

## 前置条件

- [Zig](https://ziglang.org/) 0.16
- CMake、Ninja
- Python 3.10+（用于自动拉取 `tsfg` Binary SDK 及编译 `@dong/ui` 与 TypeScript 示例）
- **Windows**：Visual Studio Build Tools（`clang-cl`）与 Vulkan SDK（`VULKAN_SDK`，用于 `in-dreaming/gpu` + Slang）
- **macOS / Linux**：clang 或 gcc（Linux 需 Vulkan 开发头文件）

## 构建

```bash
git clone <repo-url>
cd dong/dong          # 进入构建根目录
zig build examples
```

如需同时编译 AOT 原生动态库（`.dll` / `.so`），追加 `-Dtsfg-aot=true`：

```bash
zig build -Dtsfg-aot=true
```

构建产物位于 `zig-out/bin/`。首次构建会自动拉取 `tsfg v1.0.0-rc.3` Binary SDK 并编译第三方依赖（Lexbor、Yoga、FreeType、HarfBuzz、msdfgen、`in-dreaming/gpu` + Slang 等），可能需要数分钟。

## 运行 dong_app

`dong_app` 是通用 HTML + tsfg 查看器：

```bash
cd zig-out/bin

# Windows
.\dong_app.exe --html data\tsfg-counter\index.html

# Linux / macOS
./dong_app --html data/tsfg-counter/index.html
```

点击 `+` / `-` 按钮验证响应式交互。默认以 VM `.tbc` 模式运行；设置 `DONG_TSFG_PREFER_AOT=1` 可无缝切换至 AOT 原生动态库（VM 与 AOT 渲染逐像素等价）：

```bash
# Windows
set DONG_TSFG_PREFER_AOT=1

# Linux / macOS
export DONG_TSFG_PREFER_AOT=1
```

## 推荐 Demo

| 命令 | 说明 |
|------|------|
| `dong_app --html data/tsfg-counter/index.html` | `@dong/ui` `Signal<T>` 计数器 |
| `dong_app --html data/tsfg-todo/index.html` | Todo 应用（动态 DOM + 闭包事件） |
| `dong_app --html data/tsfg-game-hud/index.html` | 游戏 HUD（零 GC Direct Draw + DOM 控制） |
| `dong_app --html data/gamelikeui/game_ui_offline.html` | 游戏 UI 布局展示 |
| `dong_app --html data/video/video_play_test.html` | 视频播放 |
| `multiview_1js` | 多 View 共享同一 tsfg ScriptEngine |
| `3d_screens_simple` | 3D 场景多 HTML 屏幕 + tsfg HUD |

## Live Reload

开发时开启热重载（监听 HTML 与 `.tbc` 变更并原地重载，无需重建 GPU 图集）：

```bash
# 命令行开关
dong_app --html data/tsfg-counter/index.html --watch

# 或通过环境变量
DONG_LIVE_RELOAD=1 dong_app --html data/tsfg-counter/index.html
```

## 单元测试与无头渲染（截图）

运行核心与 tsfg C++ 单元回归套件（自动覆盖 VM 与 AOT 双模）：

```bash
cd dong
zig build run-core-unit-tests
zig build run-tsfg-unit-tests
```

无头渲染输出 BMP 截图（支持 `--call-after-frame0` 与 `--zero-gc-frames`）：

```bash
# 通过 zig build 调用
zig build run-html-test -- data/tsfg-counter/index.html output.bmp 800 600 --call-after-frame0 stepCounter:3

# 或直接运行二进制
./zig-out/bin/html_render_test data/tests/test_grid_basic.html output.bmp 800 600
```

## 下一步

- [从源码构建](./build-from-source.md) — 交叉编译、`build.env` 配置
- [脚本 API 参考](../reference/js-api.md) — `@dong/ui` 与 C API v3
- [渲染模式](../guide/render-modes.md) — 选择 DOM / Scene / Overlay
- [架构概览](../architecture/overview.md) — 理解库分层
