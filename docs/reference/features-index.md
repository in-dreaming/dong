# Dong v2 特性索引

本文档列出 Dong v2 当前已落地且有源码与测试覆盖的核心能力。

## 1. 核心 DOM / CSS / 布局

| 领域 | 能力 | 源码路径 |
|------|------|----------|
| HTML 解析与 Arena | MiniHTML 流式解析、代际句柄 `DOMArena`（32 B `NodeHeader`、48 B `ElementData`） | `src/dom/html/`, `src/dom/dom_arena.{hpp,cpp}` |
| CSS 引擎 | 251 项 `DONG_PROP_*`（含 65+ 新增属性）、CoW `ComputedStyleCore`（`<= 160 B`）、全局关键字（`initial`/`inherit`/`unset`/`revert`）、Bloom 选择器（`:not()`/`:is()`/`:where()`/`:nth-child()`/`:nth-of-type()`/`:empty`/`:focus-visible`）、`@media not` / `prefers-color-scheme` / `prefers-reduced-motion` | `src/dom/css/style_v2.{hpp,cpp}`, `style_parser_v2.cpp`, `style_selectors_v2.cpp` |
| 增量级联与动画 | `kNodeFlagDirtyStyle`/`Layout`/`Paint`、`InlineStyleStore` 回收、`@keyframes` / `animation*` / `transition*` | `src/core/dong_runtime_v2.cpp`, `src/dom/css/animation_v2.{hpp,cpp}` |
| 布局引擎 | Taffy 0.17 Rust FFI 持久化 `DongTaffyNode`：Flexbox、CSS Grid（`rem`/`em`/`vw`/`vh`/`var()`、`grid-template-areas`）、原生 `<table>`（`<caption>`/`<col>`/`colspan`/`rowspan`/`border-collapse: collapse`）、`aspect-ratio`、`display: contents`、`position: sticky`、`position: fixed` 视口固定与裁剪豁免 | `deps/taffy_ffi/`, `src/core/dong_layout_taffy_v2.cpp` |
| 表单与交互 | `<select>` 滚动弹窗与 `<optgroup>`、`<dialog>` + `::backdrop`、`<details>`/`<summary>`、Radio 互斥、`<label>` 转发、Tab/D-pad 导航、多行 `<textarea>` 光标与选区、IME composition C API、可取消 `BEFORE_INPUT`/`TEXT_INPUT` | `src/core/dong_forms_events_v2.cpp`, `dong_hit_test_v2.cpp` |

## 2. 文本、字体与 Emoji

| 领域 | 能力 | 源码路径 |
|------|------|----------|
| 多段 IFC 与 Bidi | Multi-span IFC、`inline-block` 基线对齐、Unicode UAX #9 Bidi（深度 0 至 125） | `src/render/text_layout_core_v2.{hpp,cpp}` |
| 字体与回退 | HarfBuzz 可变字体轴、`cmap_pages` 68x64 位覆盖位图（`U+0000` 至 `U+10FFFF`）、内嵌 14,672 B DejaVu Sans 2.37 兜底字体 | `src/render/font_face_registry.cpp`, `font_resolver_v2.{hpp,cpp}`, `embedded_fallback_font.cpp` |
| 彩色 Emoji | 软件 COLRv1 `hb_paint_funcs_t` 光栅化 + COLRv0 + CBDT/sbix PNG | `src/render/color_emoji_atlas_v2.{hpp,cpp}` |
| Slug 矢量文本 | 解析式贝塞尔覆盖率着色、`SlugCacheV2` 帧锁定与动态扩容、CPU 二次贝塞尔回退栅格化器 | `src/render/slug/`, `src/render/bezier_glyph_rasterizer.{hpp,cpp}` |

## 3. 统一渲染前端、GPU HAL 与多后端

| 领域 | 能力 | 源码路径 |
|------|------|----------|
| 统一绘制前端 | `SharedPaintFrontendV2` 统一控件、列表标记、弹窗、文本、SceneGraph、DirectDraw | `src/render/shared_paint_frontend_v2.{hpp,cpp}` |
| C11 GPU HAL | `dong_gpu_ops_v2.h`（192 B `DongGpuOpsV2`、56 B `DongGpuSurfaceOpsV2`、72 B `DongGpuExternalTextureDescV2`） | `include/dong_gpu_ops_v2.h`, `backends/gpu/gpu_driver_v2.{hpp,cpp}` |
| 原生 GPU 后端 | Vulkan 1.2+（2 帧在飞单次提交）、Native Metal（`CAMetalLayer`/`IOSurface` 零 MoltenVK）、WebGPU（`WGPUSurface`） | `backends/gpu/dong_gpu_{vk,mtl,wgpu}_ops_v2.*` |
| Slang 着色器与特效 | 离线预编译 SPIR-V/MSL/WGSL、9-slice `border-image*`、Dual-Kawase `filter`/`backdrop-filter` 模糊、平面 YUV 视频、3D 屏幕合成 | `backends/gpu/shaders/*_v2.slang`, `scripts/precompile_slang_shaders.py` |
| DrawList ABI v3 | `sizeof(DongDrawCmdV2) == 288`（`NINE_SLICE`/`VIDEO_FRAME`/`BACKDROP_FILTER`、椭圆圆角、虚线/点线边框、颜色矩阵） | `include/dong_drawlist_v2.h`, `src/render/host_drawlist_v2.{hpp,cpp}` |

## 4. 原生音视频 v2

| 领域 | 能力 | 源码路径 |
|------|------|----------|
| `<video>` ABI v2 | 168 B `DongVideoDecoderVTable`、`open_memory` VFS 沙箱契约、音频提取回调、Win32 MF / Apple `AVAssetReader` / Android `dlopen` `AMediaCodec` / Linux `dlopen` GStreamer 1.0 | `include/dong_video_provider.h`, `src/media/video_*` |
| Audio Sink v2 | WASAPI / CoreAudio / Linux `dlopen` Pulse 与 ALSA / Android `dlopen` AAudio / Wasm、宿主混音回调、Audio Master Clock A/V 同步 | `include/dong_audio_sink_v2.h`, `src/media/audio_sink_v2.{hpp,cpp}` |

## 5. 脚本、跨端宿主与 AppCore

| 领域 | 能力 | 源码路径 |
|------|------|----------|
| `tsfg v1.0.0-rc.8` | 零封送 `dong_tsfg_abi.h`（32 B `DongDomMutation`、64 B `DongUiEvent`、64 B `DongQuadInstance`）、Per-slot 模块隔离、静态 AOT 注册、签名 `.tpak` 热更新与回滚 | `include/dong_tsfg_abi.h`, `include/dong_script_v2.h`, `src/script/` |
| `@dong/web` 与 `@dong/minigame` | 单 `.wasm` Reactor、WebGL2 + Canvas2D 回退（含 `NINE_SLICE`/`VIDEO_FRAME`/`BACKDROP_FILTER`/虚线点线边框）；小游戏模块化 `src-mod/*` + `tools/build.mjs`，实测 `15,552 B` brotli（`< 16 KB` 目标，门禁 `< 18,500 B`）与 `34,486 B` raw（`< 35.5 KB` 门禁） | `src/web/dong_web_exports_v2.cpp`, `packages/dong-web/`, `packages/dong-minigame/` |
| Godot 4.3+ GDExtension | `DongContextSingleton`、`DongViewControl`、`DongScreen3D`、池化材质、GPU 渐变/毛玻璃着色器、IME/剪贴板/HTTP/光标 | `integrations/godot/`, [godot.md](../guide/integrations/godot.md) |
| AppCore v2 | Win32/X11/macOS/无头窗口、HiDPI、原生 IME/剪贴板、全屏、手柄导航、严格 VFS、动态 `Scene3D` 多屏展廊 | `appcore/` |

## 6. 测试与验证矩阵

| 套件 / 工具 | 命令 | 说明 |
|-------------|------|------|
| `test-v2` | `zig build test-v2 -Doptimize=ReleaseFast` | 当前注册 22 项（1 Taffy + 16 单元 + 5 Vulkan）；Wave 4 新增 `test_appcore_v2`、`test_media_av_v2`、`test_fuzz_resilience_v2` 后共 25 项 |
| `tsfg` 单元测试 | `zig build run-tsfg-unit-tests -Dtsfg-aot=true -Doptimize=ReleaseFast` | 48 项（24 VM + 24 `AOT_DYNAMIC`） |
| Web / 小游戏测试 | `node packages/dong-web/test/run_tests.mjs`、`node packages/dong-minigame/test/run_tests.mjs`、`node tests/web/dong-wasm-e2e.test.mjs` | Host、Renderer、体积门禁与 Wasm E2E |
| 构建矩阵校验 | `python scripts/verify_build_matrix.py` | Native ReleaseFast、`-Dtsfg=false`、Web `-Dtsfg=false`/default 及交叉目标校验 |
| 黄金像素回归 | `scripts/run_golden_regression.py` | 5 个 640x480 Lavapipe 基线，RMSE 对比与非空白校验 |
