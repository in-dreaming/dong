# 快速开始

本指南帮助你在 5 分钟内构建并运行 Dong v2 示例。

## 前置条件

- [Zig](https://ziglang.org/) 0.16（零 CMake、零 Visual Studio 依赖）
- Python 3.10+（用于 `tsfg` SDK 拉取、`@dong/ui` 编译与离线 Slang 预编译）
- Vulkan SDK（`$VULKAN_SDK`，提供 Vulkan 头文件与离线 `slangc`；Linux 可安装 `libvulkan-dev` 与 `mesa-vulkan-drivers`）
- Node.js 22+（仅 Web / 小游戏开发服务器与 JS 模块检查需要）
- Rust 工具链（仅在修改 `dong/deps/taffy_ffi/src/lib.rs` 或缺少预编译静态库时需要）

## 初始化与构建

```bash
git clone <repo-url>
cd dong
git submodule update --init --recursive
cd dong

# 拉取 / 校验 tsfg v1.0.0-rc.8 Binary SDK（含跨平台 runtime-targets）
zig build tsfg-sdk

# 构建 Dong v2 核心库、AppCore v2 与全部旗舰示例
zig build examples -Doptimize=ReleaseFast

# 编译 @dong/ui (dong_ui.tpkg) 与所有 tsfg 示例/测试脚本
zig build tsfg-ui
```

如需同时编译 AOT 原生动态库（`.dll` / `.so`）：

```bash
zig build tsfg-sdk -Dtsfg-aot=true
zig build tsfg-ui -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable
```

构建产物位于 `zig-out/bin/`。

## 运行示例

```bash
# 3D 多 HTML 屏幕展廊（支持 --headless --frames N --dump preview.png）
./zig-out/bin/3d_screens_simple
./zig-out/bin/3d_screens_simple --headless --frames 2 --dump preview.png

# 通用 HTML + tsfg 查看器
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-rpg-hud/index.html
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-counter/index.html

# 无头 HTML 渲染截图（PNG/BMP）
./zig-out/bin/html_render_test examples/data/gamelikeui/game_ui_offline.html out.png 1280 860
```

| 示例 | 说明 |
|------|------|
| `3d_screens_simple` | 原生 Vulkan 3D 多 HTML 屏幕展廊 + 2D HUD Overlay |
| `dong_app --html zig-out/bin/data/tsfg-counter/index.html` | `@dong/ui` `Signal<T>` 计数器 |
| `dong_app --html zig-out/bin/data/tsfg-todo/index.html` | Todo 应用（动态 DOM + 闭包事件） |
| `dong_app --html zig-out/bin/data/tsfg-game-hud/index.html` | 游戏 HUD（零 GC Direct Draw + DOM 控制） |
| `dong_app --html zig-out/bin/data/tsfg-rpg-hud/index.html` | RPG HUD 综合示例 |
| `minimal_dong_demo` | AppCore v2 最小独立应用 |

## 单元测试

```bash
cd dong

# 全部 21 项 Dong v2 核心 / 渲染 / Vulkan / Taffy C-ABI 单元测试
zig build test-v2 -Doptimize=ReleaseFast

# 全部 36 项 tsfg VM + AOT 单元测试
zig build run-tsfg-unit-tests -Doptimize=ReleaseFast

# 验证无 tsfg 精简核心构建
zig build -Dtsfg=false -Doptimize=ReleaseFast dong-core
```

Linux 无头环境可通过 Mesa Lavapipe 运行 Vulkan 测试：

```bash
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json zig build test-v2 -Doptimize=ReleaseFast
```

## Web / 小游戏单 `.wasm` 构建

```bash
cd dong
zig build web
node examples/web/browser-demo/dev-server.mjs --port 8080
```

## 下一步

- [从源码构建](./build-from-source.md) — 构建选项、交叉编译与着色器预编译
- [架构概览](../architecture/overview.md) — Dong v2 库分层与公开 C ABI
- [渲染管线](../architecture/render-pipeline.md) — `DisplayItemV2`、`RenderBatchCompilerV2` 与 Uber Quad
- [文本渲染](../architecture/text-rendering.md) — HarfBuzz + Slug GPU 矢量文本
