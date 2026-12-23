# 架构概览（Dong v2）

## 设计原则

Dong v2 是以纯 **Zig 0.16** 单源构建的轻量原生 HTML / CSS / TypeScript UI 引擎，零 CMake、零 FreeType、零 Yoga、零 Lexbor、零 QuickJS、零 SDL3、零运行时着色器编译。

```text
游戏应用 / 编辑器 / Godot 4.3+ / 浏览器与微信・抖音小游戏宿主
         │
         ▼  include/dong_view_v2.h · dong_render_v2.h · dong_drawlist_v2.h · dong_script_v2.h · dong_tsfg_abi.h
┌──────────────────────────────────────────────────────────────────────────────┐
│                         Dong v2 Core (libdong.a / .so / .dll)                │
│  MiniHTML + DOMArena + StyleV2 (144 B CoW) + AnimationV2                     │
│  Taffy 0.17 Rust FFI (Flexbox / Grid / Named Areas / Table / baseline)       │
│  HarfBuzz-lean + FontResolverV2 + TextLayoutCoreV2 + Slug + ColorEmoji + stb │
│  tsfg v1.0.0-rc.8 ScriptEngineV2（或 -Dtsfg=false 下的 tsfg_script_stub_v2） │
│  PainterV2 (CSS 2.2 Appendix E + 2D Transform) -> DisplayListV2 -> BatchIR   │
└──────────────────────────────────────┬───────────────────────────────────────┘
         │                             │
         ▼                             ▼
  backends/gpu/ (Vulkan + Slang)   HostDrawListContextV2 (DongDrawListV2 C ABI)
  appcore/ v2 (Window + Scene3D)   @dong/web · @dong/minigame · Godot 4.3+
```

## 渲染管线

1. **HTML 解析** (`src/dom/html/mini_html_parser.cpp`)：流式解析直接写入代际句柄 `DOMArena`（32 B `NodeHeader`、48 B `ElementData`）。
2. **CSS 与动画解析** (`src/dom/css/style_v2.cpp`, `animation_v2.cpp`)：支持 `@font-face`、`@media`、`@keyframes`、`animation*`/`transition*`、从右到左 Bloom 过滤选择器、`var(--*)`、`calc()`、144 B CoW `ComputedStyleCore` 与 `StyleRareData`、`::before`/`::after` 伪元素物化。
3. **布局** (`deps/taffy_ffi/`, `src/core/dong_runtime_v2.cpp`)：同步 DOM 至持久化 Taffy 0.17 树（Flexbox、CSS Grid、`grid-template-areas`、原生 `<table>` 2D 网格映射、`aspect-ratio`、`display: contents`、`position: sticky` 与字母 `baseline` 对齐），通过 HarfBuzz / IFC 测量回调计算文本尺寸。
4. **绘制与合批** (`src/render/painter_v2.cpp`, `render_ir_v2.cpp`)：按 CSS 2.2 Appendix E 层叠顺序只读遍历（Painter 内零整形），生成 48 B `DisplayItemV2` 记录，经 `RenderBatchCompilerV2` 空间不相交分桶产出 32 B `GPUCommandV2` 指令流，或降级为宿主无关的 `DongDrawListV2`。
5. **执行**：
   - **原生 Vulkan**：`GpuDriverV2` + `dong_gpu_vk_ops_v2.cpp` 上传增量 Slug 曲线/带纹理与图集脏区，调度离线预编译 Slang 管线（`uber_quad_v2`、`slug_text_v2`、`video_yuv_v2`、`filter_blur_v2`、`scene3d_textured_v2`），输出预乘 RGBA（`One, InvSrcAlpha, Add`）。
   - **Web / 小游戏 / Godot**：`HostDrawListContextV2` 与纯 C++ 二次贝塞尔字形栅格化器驱动宿主 WebGL2 / `RenderingServer`。

## 核心模块映射

| 目录 | 职责 |
|------|------|
| `include/` | 公开 C ABI：`dong_dom_abi.h`、`dong_tsfg_abi.h`、`dong_view_v2.h`、`dong_render_v2.h`、`dong_drawlist_v2.h`、`dong_script_v2.h`、`dong_platform.h` |
| `src/core/` | `DongViewV2` 运行时、`DongRenderContextV2` 多 View 离屏上下文、`dong_tsfg_abi.cpp`、`LiveReloaderV2`、`profiler` |
| `src/dom/` | `AtomTable`、`DOMArena`、MiniHTML 解析器、`StyleV2`、`AnimationV2` |
| `src/media/` | `VideoControllerV2` 与 Win32 Media Foundation 异步硬解（NV12/BGRA8） |
| `src/render/` | `PainterV2`、`RenderIRV2`、`TextLayoutCoreV2`、`FontFaceRegistry`、`FontResolverV2`、`ColorEmojiAtlasV2`、`ImageAtlasV2`（`stb_image_impl.cpp`）、`embedded_fallback_font.cpp`、`BezierGlyphRasterizer`、`HostDrawListV2`、`slug/` |
| `src/script/` | `tsfg_script_engine_v2`、`tsfg_module_slot`、`tsfg_static_registry_default`、`tsfg_script_stub_v2`（`-Dtsfg=false`） |
| `src/web/` | `dong_web_exports_v2.cpp`（单 `.wasm` Reactor 导出） |
| `backends/gpu/` | `GpuDriverV2`、`dong_gpu_vk_ops_v2.cpp`、`shaders/*_v2.slang`、`generated_shaders/dong_shaders_embedded.hpp` |
| `deps/taffy_ffi/` | Taffy 0.17 Rust FFI 静态库、`include/dong_taffy.h`、`tests/test_dong_taffy.c`、`strip_builtins.py` |
| `appcore/` | Win32/X11/无头窗口、DPI、Unicode/IME、Vulkan Swapchain、3D HTML 屏幕与射线拾取（`dong_app.h`、`dong_scene3d.h`） |
| `packages/` | `@dong/ui`、`@dong/web`、`@dong/minigame`、`@dong/devtools` |
| `integrations/godot/` | Godot 4.3+ GDExtension（`DongContextSingleton`、`DongViewControl`、`DongScreen3D`） |

## 公开 C API 速览

```c
// 1. 视图与渲染上下文
DongRenderContextV2* ctx = dong_render_ctx_v2_create(&ctx_desc);
DongView* view = dong_view_v2_create(&view_desc);
dong_view_v2_load_html(view, html, html_len);
dong_view_v2_layout(view, width, height);

// 2. 脚本引擎（tsfg v1.0.0-rc.8；-Dtsfg=false 下返回 DONG_RESULT_ERR_NOT_IMPLEMENTED）
DongScriptEngineV2* script = dong_script_v2_create(view, "main");
dong_script_v2_load_module(script, "app.tbc");
dong_script_v2_tick(script, dt_ms);

// 3. 宿主无关 DrawList v2（Web / 小游戏 / Godot）
DongHostContextV2* host = dong_host_ctx_v2_create();
const DongDrawListV2* list = dong_host_ctx_v2_render_view(host, view);
```

## 输入与渲染约定

- **滚轮方向**：`delta_y > 0` 表示向下滚动（内容向上移动），平台符号反转在 AppCore 边界完成。
- **预乘 Alpha**：所有 v2 GPU 着色器输出预乘 RGBA（`One, InvSrcAlpha, Add`）。
- **着色器跨端兼容**：避免 `fwidth(float2)`（使用 `abs(ddx(v)) + abs(ddy(v))`），确保 `slangc` 无警告编译到 SPIR-V / MSL / WGSL。

## 相关文档

- [渲染管线](./render-pipeline.md)
- [文本渲染](./text-rendering.md)
- [从源码构建](../getting-started/build-from-source.md)
- [第三方许可证](../reference/third-party-licenses.md)
