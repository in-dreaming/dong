# 贡献指南

感谢你对 Dong v2 的关注！本文档面向人类贡献者。AI 编码助手请参阅 [AGENTS.md](./AGENTS.md)。

## 开发环境

| 工具 | 版本 / 说明 |
|------|-------------|
| [Zig](https://ziglang.org/) | 0.16（唯一构建系统，零 CMake / 零 Visual Studio 依赖） |
| Vulkan SDK | 提供 Vulkan 头文件与离线 `slangc`（`$VULKAN_SDK`） |
| Python 3.10+ | `tsfg` SDK 下载、`@dong/ui` 编译、离线 Slang 预编译、构建矩阵与黄金像素回归脚本 |
| Rust (`cargo`) | 仅在修改 `dong/deps/taffy_ffi/src/lib.rs` 时必需（目标 `x86_64-pc-windows-gnu` / `wasm32-wasip1`） |
| Node.js | 22+（`@dong/web`、`@dong/minigame` 打包与 Node / Wasm E2E 测试） |

详细构建步骤见 [docs/getting-started/build-from-source.md](./docs/getting-started/build-from-source.md)。

克隆后初始化唯一的 Git 子模块 `dong/third_party/harfbuzz`：

```bash
git submodule update --init --recursive
```

## 快速构建与测试

所有命令在 `dong/` 子目录执行：

```bash
cd dong

# 拉取 / 校验 tsfg v1.0.0-rc.8 Binary SDK（含 runtime-targets）
zig build tsfg-sdk

# 构建核心库（libdong / dong_static.lib、libdong_appcore）与全部示例
zig build -Doptimize=ReleaseFast
zig build examples -Doptimize=ReleaseFast

# 编译 @dong/ui (dong_ui.tpkg) 与 tsfg 示例 / 测试脚本
zig build tsfg-ui
zig build tsfg-ui -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable

# Dong v2 全量单元测试（25/25：18 核心 + 5 Vulkan + 1 AppCore + 1 Taffy C-ABI）
zig build test-v2 -Doptimize=ReleaseFast

# tsfg C++ 单元测试（48/48：24 VM + 24 AOT_DYNAMIC）
zig build run-tsfg-unit-tests -Dtsfg-aot=true -Doptimize=ReleaseFast

# 无 tsfg 纯核心构建与自动化构建矩阵验证
zig build -Dtsfg=false -Doptimize=ReleaseFast dong-core
python scripts/verify_build_matrix.py

# WebAssembly 单 .wasm Reactor（Browser + 微信/抖音小游戏）与测试
zig build web
node packages/dong-web/test/run_tests.mjs
node packages/dong-minigame/test/run_tests.mjs
node tests/wasm_e2e_test.mjs
node --test tests/web/*.test.mjs

# 黄金像素回归（Lavapipe 2D + 3D Scene3D）
python scripts/run_golden_regression.py

# 单页无头渲染
./zig-out/bin/html_render_test examples/data/gamelikeui/game_ui_offline.html out.png 1280 860

# 批量渲染测试页
zig build render-all-tests
```

Windows 构建产物说明：共享库为 `zig-out/bin/dong.dll` 与导入库 `zig-out/lib/dong.lib`；静态核心库命名为 `zig-out/lib/dong_static.lib` 以避免覆盖 `dong.lib` 导入库（POSIX 平台保持 `libdong.so`/`libdong.dylib` + `libdong.a`）。

Debug 构建：

```bash
zig build examples -Doptimize=Debug
```

## 代码组织

```text
dong/
├── include/          # 公开 C ABI（dong_dom_abi.h、dong_tsfg_abi.h、dong_view_v2.h、dong_render_v2.h、dong_gpu_ops_v2.h、dong_gpu_wgpu_ops_v2.h、dong_drawlist_v2.h、dong_script_v2.h、dong_video_provider.h、dong_audio_sink_v2.h）
├── src/
│   ├── core/         # DongViewV2、DongRenderContextV2、tsfg ABI、LiveReloaderV2、Profiler
│   ├── dom/          # AtomTable、DOMArena、MiniHTML、StyleV2 (<= 160 B CoW)、AnimationV2
│   ├── media/        # VideoControllerV2、平台原生解码器（MF / AVAssetReader / AMediaCodec / GStreamer）、AudioSinkV2
│   ├── render/       # SharedPaintFrontendV2、PainterV2、RenderIRV2、TextLayoutCoreV2、FontResolverV2、Slug、ColorEmojiAtlasV2、ImageAtlasV2、HostDrawListV2、stb_image_impl
│   ├── script/       # tsfg_script_engine_v2、tsfg_module_slot、tsfg_script_stub_v2（-Dtsfg=false）
│   └── web/          # 单 .wasm Reactor 导出（dong_web_exports_v2.cpp）
├── backends/gpu/     # GpuDriverV2、Vulkan / Native Metal / WebGPU Ops、Slang 着色器与预编译嵌入式字节码
├── deps/taffy_ffi/   # Taffy 0.17 Rust FFI 静态库与 C-ABI 测试
├── third_party/      # harfbuzz 子模块（及自动下载忽略的 tsfg_sdk）
├── appcore/          # 高层 C API（dong_app、dong_scene3d、dong_overlay）
├── packages/         # @dong/ui、@dong/web、@dong/minigame、@dong/devtools
├── integrations/     # Godot 4.3+ GDExtension
├── examples/         # 示例程序与回归测试页
├── tests/            # 24 项 v2 C++ 单元测试 + golden/ 黄金基线 + Node/Wasm E2E（另加 deps/taffy_ffi/tests/test_dong_taffy.c）
└── scripts/          # SDK 下载、离线 Slang 预编译、verify_build_matrix.py 与 run_golden_regression.py
```

**核心原则**：

- 零运行时着色器编译、零 FreeType / Yoga / Lexbor / QuickJS / SDL3 / CMake 依赖
- `-Dtsfg=false` 通过 `tsfg_script_stub_v2.cpp` 安全提供完整 `dong_script_v2_*` 桩符号
- 滚轮语义：`delta_y` 正值 = 向下滚动（内容向上移动）
- 预乘 Alpha：全部 v2 `.slang` 着色器输出预乘 RGBA（`One, InvSrcAlpha, Add`）
- `.slang` 可移植性：保持可同时编译为 `spirv`、`msl` 与 `wgsl`

## 提交 Pull Request

1. Fork 仓库并创建特性分支
2. 确保 `zig build test-v2`、`zig build run-tsfg-unit-tests -Dtsfg-aot=true`（如涉及脚本）、`zig build -Dtsfg=false dong-core` 与 `python scripts/verify_build_matrix.py` 通过
3. 渲染相关改动请运行 `python scripts/run_golden_regression.py`（Lavapipe 2D + 3D 黄金基线）与 `html_render_test`
4. 修改 `packages/dong-minigame/src-mod/` 后运行 `node packages/dong-minigame/tools/build.mjs` 重新生成 `src/index.mjs`
5. PR 描述说明改动原因与验证方式
6. 大功能请先开 Issue 讨论方向（参考 [定位文档](./docs/overview/positioning.md)）

## 日志与调试

```powershell
# PowerShell
$env:DONG_LOG_LEVEL = "DEBUG"
$env:DONG_LOG_TO_STDOUT = "1"
$env:DONG_GPU_STATS = "1"
$env:DONG_PROFILER = "1"
$env:DONG_PROFILER_OUTPUT = "trace.json"
```

完整环境变量列表见 [docs/reference/env-vars.md](./docs/reference/env-vars.md)。

## 文档

- **用户 / 集成方文档**：[`docs/`](./docs/)
- **内部维护文档**：[`docs/developer/`](./docs/developer/)

修改公开行为时请同步更新 `docs/` 对应页面。

## 许可证

贡献代码即表示你同意在 [MIT License](./LICENSE) 下发布你的贡献。
