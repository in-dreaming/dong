# 架构概览（Dong v2）

## 设计原则

Dong v2 是以纯 **Zig 0.16** 单源构建的轻量原生 HTML / CSS / TypeScript UI 引擎，零 CMake、零 FreeType、零 Yoga、零 Lexbor、零 QuickJS、零 FFmpeg、零 SDL3、零运行时着色器编译。

```text
游戏应用 / 编辑器 / Godot 4.3+ / 浏览器与微信・抖音小游戏宿主
         │
         ▼  dong_view_v2.h · dong_render_v2.h · dong_gpu_ops_v2.h · dong_drawlist_v2.h (ABI v3)
            dong_script_v2.h · dong_tsfg_abi.h · dong_video_provider.h (v2) · dong_audio_sink_v2.h
┌──────────────────────────────────────────────────────────────────────────────┐
│                         Dong v2 Core (libdong.a / .so / .dll)                │
│  MiniHTML + DOMArena + StyleV2 (251 props, CoW <= 160 B) + AnimationV2       │
│  Taffy 0.17 Rust FFI (persistent DongTaffyNode Flexbox/Grid/Table/baseline)  │
│  HarfBuzz-lean + Multi-span IFC + UAX #9 Bidi + COLRv1 + SlugCacheV2         │
│  Media v2: VideoControllerV2 + MF/AVAssetReader/AMediaCodec/GStreamer + Audio│
│  tsfg v1.0.0-rc.8 ScriptEngineV2（或 -Dtsfg=false 下的 tsfg_script_stub_v2） │
│  SharedPaintFrontendV2 + PainterV2 (CSS 2.2 Appendix E) -> DisplayListV2     │
└──────────────────────────────────────┬───────────────────────────────────────┘
         │                             │
         ▼                             ▼
  C11 GPU HAL (dong_gpu_ops_v2.h)    HostDrawListContextV2 (ABI v3, 288 B)
  Vulkan (2 FiF) / Metal / WebGPU    @dong/web · @dong/minigame (< 16 KB br)
  appcore/ v2 (HiDPI/IME/Scene3D)    Godot 4.3+ GDExtension
```

## 端到端渲染管线

1. **HTML 解析** (`src/dom/html/mini_html_parser.cpp`)：流式解析直接写入代际句柄 `DOMArena`（32 B `NodeHeader`、48 B `ElementData`、16 B `AttrEntry`、16 B `TextData`）。
2. **增量 CSS 与动画解析** (`src/dom/css/style_v2.cpp`, `style_parser_v2.cpp`, `style_selectors_v2.cpp`, `animation_v2.cpp`)：基于 `kNodeFlagDirtyStyle` 增量级联，支持 251 项 `DONG_PROP_*`（含 9-slice `border-image*`）、全局关键字（`initial`/`inherit`/`unset`/`revert`）、Bloom 过滤选择器（`:not()`/`:is()`/`:where()`/`:nth-child()`/`:nth-of-type()`/`:empty`/`:focus-visible`）、`@font-face`、`@media`（含 `not`、`prefers-color-scheme`、`prefers-reduced-motion`）、`@keyframes`、`var(--*)`、`calc()`、`<= 160 B` CoW `ComputedStyleCore` 与 `StyleRareData`、`::before`/`::after` 物化。
3. **持久化布局** (`deps/taffy_ffi/`, `src/core/dong_layout_taffy_v2.cpp`)：每个 DOM 槽位绑定持久化 `DongTaffyNode`，仅增量同步脏节点；支持 Flexbox、CSS Grid（含 `rem`/`em`/`vw`/`vh`/`var()` 与 `grid-template-areas`）、原生 `<table>`（`<caption>`/`<col>`/`colspan`/`rowspan`/`border-collapse: collapse`）、`aspect-ratio`、`display: contents`、`position: sticky`、`position: fixed` 视口固定与多段 IFC / UAX #9 Bidi 字母 `baseline` 对齐。
4. **统一绘制前端与合批** (`src/render/shared_paint_frontend_v2.cpp`, `painter_v2.cpp`, `render_ir_v2.cpp`)：`SharedPaintFrontendV2` 统一控件、列表标记、弹窗、文本、SceneGraph 与 DirectDraw 发射，经只读 CSS 2.2 Appendix E 遍历产出 48 B `DisplayItemV2`，再由 `RenderBatchCompilerV2` 分桶产出 32 B `GPUCommandV2` 指令流，或降级为 288 B `DongDrawCmdV2`（ABI v3）。
5. **多后端执行**：
   - **原生 GPU HAL（`include/dong_gpu_ops_v2.h`）**：`GpuDriverV2` 驱动 **Vulkan 1.2+**（2 帧在飞、单次提交）、**Native Metal**（`CAMetalLayer`/`IOSurface`，零 MoltenVK）与 **WebGPU**，执行离线预编译 Slang 着色器（`uber_quad_v2`、`slug_text_v2`、`video_yuv_v2`、`filter_blur_v2` Dual-Kawase、`scene3d_textured_v2`），输出预乘 RGBA（`One, InvSrcAlpha, Add`）。
   - **Web / 小游戏 / Godot**：`HostDrawListContextV2` 与纯 C++ 二次贝塞尔字形栅格化器驱动宿主 WebGL2 / Canvas2D / Godot `RenderingServer`。

## 核心模块映射

| 目录 | 职责 |
|------|------|
| `include/` | 公开 C11/C++20 ABI：`dong_dom_abi.h`、`dong_tsfg_abi.h`、`dong_script_v2.h`、`dong_view_v2.h`、`dong_render_v2.h`、`dong_gpu_ops_v2.h`、`dong_drawlist_v2.h`、`dong_video_provider.h`、`dong_audio_sink_v2.h`、`dong_platform.h`、`dong_file_system.h`、`dong_clipboard.h`、`dong_http_client.h`、`dong_logger.h` |
| `src/core/` | `dong_runtime_v2.{hpp,cpp}`、`dong_layout_taffy_v2.cpp`、`dong_forms_events_v2.cpp`、`dong_hit_test_v2.cpp`、`dong_render_context_v2.{hpp,cpp}`、`dong_tsfg_abi.cpp`、`live_reloader_v2.{hpp,cpp}`、`profiler.{h,cpp}`、`platform.c` |
| `src/dom/` | `AtomTable`、`DOMArena`、MiniHTML 解析器、`StyleV2`、`style_parser_v2.cpp`、`style_selectors_v2.cpp`、`AnimationV2` |
| `src/media/` | `VideoControllerV2`、`video_provider_{mf,android,linux}.cpp`、`video_provider_apple.mm`、`audio_sink_v2.{hpp,cpp}`（Audio Master Clock A/V 同步） |
| `src/render/` | `SharedPaintFrontendV2`、`PainterV2`、`StackingContextV2`、`RenderIRV2`、`TextLayoutCoreV2`、`FontFaceRegistry`、`FontResolverV2`、`embedded_fallback_font.cpp`、`ColorEmojiAtlasV2`（COLRv1）、`ImageAtlasV2`（`stb_image_impl.cpp`）、`BezierGlyphRasterizer`、`HostDrawListV2`、`slug/` |
| `src/script/` | `tsfg_script_engine_v2`、`tsfg_module_slot`（Per-slot 隔离）、`tsfg_static_registry_default`、`tsfg_script_stub_v2`（`-Dtsfg=false`） |
| `src/web/` | `dong_web_exports_v2.cpp`（单 `.wasm` Reactor 导出） |
| `backends/gpu/` | `GpuDriverV2`、`dong_gpu_vk_ops_v2.cpp`、`dong_gpu_mtl_ops_v2.mm`、`dong_gpu_wgpu_ops_v2.cpp`、`shaders/*_v2.slang`、`generated_shaders/dong_shaders_embedded.hpp` |
| `deps/taffy_ffi/` | Taffy 0.17 Rust FFI 静态库、`include/dong_taffy.h`、`tests/test_dong_taffy.c`、`strip_builtins.py` |
| `appcore/` | Win32/X11/macOS/无头窗口、HiDPI、原生 IME/剪贴板、全屏、手柄导航、严格 VFS 与动态 3D HTML 屏幕（`dong_app.h`、`dong_scene3d.h`、`dong_overlay.h`、`dong_math.h`） |
| `packages/` | `@dong/ui`、`@dong/web`、`@dong/minigame`（`src-mod/*` + `tools/build.mjs`，`< 16 KB brotli` / `< 35.5 KB raw`） |
| `integrations/godot/` | Godot 4.3+ GDExtension（`DongContextSingleton`、`DongViewControl`、`DongScreen3D`、`DongDrawListRenderer`、`DongFileSystemBridge`） |

## 公开 C API 速览

```c
// 1. 视图与渲染上下文
DongRenderContextV2* ctx = dong_render_ctx_v2_create(&ctx_desc);
DongView* view = dong_view_v2_create(&view_desc);
dong_view_v2_load_html(view, html, html_len);
dong_view_v2_layout(view, width, height);

// 2. 脚本引擎（tsfg v1.0.0-rc.8；-Dtsfg=false 下链接安全桩）
DongScriptEngineV2* script = dong_script_v2_create(view, "main");
dong_script_v2_load_module(script, "app.tbc");
dong_script_v2_tick(script, dt_ms);

// 3. 宿主无关 DrawList ABI v3（Web / 小游戏 / Godot）
DongHostContextV2* host = dong_host_ctx_v2_create();
DongDrawListV2 list;
dong_host_ctx_v2_attach_view(host, view);
dong_host_ctx_v2_build_drawlist(host, view, &list);
```

## 输入与渲染约定

- **滚轮方向**：`delta_y > 0` 表示向下滚动（内容向上移动），平台符号反转在 AppCore 边界完成。
- **预乘 Alpha**：所有 v2 GPU 着色器输出预乘 RGBA（`One, InvSrcAlpha, Add`）。
- **着色器跨端兼容**：避免 `fwidth(float2)`（使用 `abs(ddx(v)) + abs(ddy(v))`），确保 `slangc` 无警告编译到 SPIR-V / MSL / WGSL。

## 相关文档

- [渲染管线](./render-pipeline.md)
- [文本渲染](./text-rendering.md)
- [Godot 4.3+ 集成指南](../guide/integrations/godot.md)
- [从源码构建](../getting-started/build-from-source.md)
- [第三方许可证](../reference/third-party-licenses.md)
