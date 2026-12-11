# 架构概览

## 设计原则

**Core 层完全平台无关**：`dong.dll` 单次编译包含全部核心模块，平台图形与窗口能力通过 Plugin 接口注入。

```
Applications (dong_app / dong_appcore / 游戏引擎)
         │
    dong.dll (Core: DOM/CSS/Animation/Layout/Script/Render IR/GlobalShared)
         │ Platform Singleton (接口注入点)
         │  - DongGPUDriver*
         │  - DongImageDecoder*
         │  - DongFileSystem*
         │
    backends/gpu/ (in-dreaming/gpu + Slang 唯一官方 GPU 后端)
```

## 库职责

| 库 | 职责 |
|----|------|
| **dong.dll** | 平台无关 Core：DOM、CSS、Animation、Layout、tsfg 脚本引擎、Render IR、UI Graph、GlobalShared、GTC |
| **dong_gpu_backend.dll** | 唯一官方 GPU 后端：`in-dreaming/gpu`（`slang-rhi`）驱动、Slang 着色器、窗口与输入平台 |
| **dong_appcore.dll** | 高层 C API：`dong_app`、`dong_scene3d`、`dong_overlay`、`dong_dock` |

## 渲染管线

1. **HTML 解析** — Lexbor → DOM 树（每文档独立 `DocumentContext`）
2. **CSS 处理** — 112B 紧凑 `CSSRule` 声明列表与预编译从右到左 Selector AST、`var(--*)` / `@media` 解析、零分配 CoW `ComputedStyle`（1,400B + 惰性 `StyleRareData`）与非破坏性过渡/关键帧动画覆盖
3. **布局** — 持久化增量 Yoga Flexbox / Grid 引擎（`YGMeasureFunc` 期间缓存段落整形结果供 Painter 复用）
4. **紧凑 GPU IR / DrawList** — Painter 只读遍历生成 24B `GPUCommand` 头 + `FrameArena` 负载 + 驻留 `FontId`/`ImageId` 表（同时支持公开 C `DongDrawList` 输出）
5. **GPU 执行** — `in-dreaming/gpu`（`slang-rhi`）+ Slang 着色器（构建期通过 `scripts/precompile_slang_shaders.py` 预编译为 SPIR-V / DXIL / MSL，缺失时自动回退运行时 `.slang` 编译）

## Core 模块

| 目录 | 职责 |
|------|------|
| `src/core/` | 模块化核心：`engine_view`（生命周期/帧驱动）、`dong_context`（`dong_context_t`）、`hit_tester`、`input_controller`、`media_controller`、`live_reloader`、`global_shared` |
| `src/dom/` | DOM 树、HTML/CSS 紧凑规则与预编译选择器、CoW `ComputedStyle`、事件与焦点系统 |
| `src/animation/` | 每 View 独立 `AnimationController`（transition / `@keyframes`，非破坏性覆盖） |
| `src/layout/` | 模块化持久化 Yoga 引擎：`layout_engine`、`layout_text_measure`（共享整形缓存）、`layout_yoga_sync`、`layout_style_map`、`layout_bfc_ifc`、`layout_positioned`、Grid、Table、sticky、aspect-ratio |
| `src/script/` | `tsfg v1.0.0-rc.2` 静态 TypeScript 引擎（`ScriptEngine`、`ScriptHostBridge`、`TsfgModuleSlot`、`TsfgCmdDecoder`） |
| `packages/dong-ui/` | `@dong/ui` 官方 TypeScript UI 标准包（`Signal`、DOM、SceneGraph、零 GC DirectDraw） |
| `src/render/` | `FrameArena`、24B `GPUCommand` IR、Painter、`DrawListEmitter`、GlyphAtlas、Slug、UI Graph、GTC、OverlayDraw |
| `backends/gpu/` | `in-dreaming/gpu` GPU 驱动、Slang 着色器（`shaders/*.slang`）与离线预编译管线、输入/窗口平台 |
| `include/` | 公开 C API（`dong.h`、`dong_drawlist.h`、`dong_global_shared.h`、`dong_ui_graph.h`、`dong_gtc.h`） |
| `tests/` | 无头 C++ 核心单元测试（`css_anim_unit_tests`、`layout_render_unit_tests`、`core_hit_test_unit_tests`） |

## 公开 C API

**显式上下文与引擎生命周期**（`dong.h`）：

```c
dong_context_create(&ctx_desc, &ctx);     // 可选；desc.context = NULL 时使用进程默认上下文
dong_context_get_stats(ctx, &stats);

desc.context = ctx;
dong_engine_create(&desc, &engine);
dong_engine_load_html(engine, html);
dong_engine_load_tsfg_module(engine, "app.tbc");
dong_engine_tick(engine);
dong_engine_resize(engine, w, h);
dong_engine_send_mouse_move(engine, x, y);
dong_engine_call_tsfg(engine, "onAction", args, argc, &result);
dong_engine_destroy(engine);
dong_context_destroy(ctx);
```

**DrawList C ABI**（`dong_drawlist.h`，适用于自定义渲染器 / 游戏引擎）：

```c
dong_engine_get_drawlist(engine, &drawlist);
dong_engine_get_drawlist_texture_info(engine, image_id, &tex_info);
const dong_draw_glyph_t* glyphs = dong_draw_cmd_get_glyphs(cmd, &glyph_count);
const dong_draw_gradient_stop_t* stops = dong_draw_cmd_get_gradient_stops(cmd, &stop_count);
```

**AppCore**（`dong_app.h`）：

```c
dong_app_t* app = dong_app_create(&cfg);
dong_app_load_html(app, html);
dong_app_run(app, NULL, NULL);
dong_app_destroy(app);
```

**3D 场景**（`dong_scene3d.h`）：

```c
dong_scene3d_t* scene = dong_scene3d_create(app);
dong_scene3d_add_screen(scene, &scfg);
dong_scene3d_update(scene, dt);
dong_scene3d_render(scene);
```

## 多 View 上下文与 GlobalShared

同进程多 View 通过显式 **`dong_context_t`**（`dong_context_create/destroy/get_stats`）共享 MSDF `GlyphAtlas` 与 `SlugFontCache`，避免每 View 独立创建图集；`dong_app`、`dong_scene3d`、`dong_overlay`、`dong_dock` 已内置上下文共享。`GlobalShared` 单例继续作为进程默认共享层由 `dong.dll` 唯一拥有并导出 `DONG_API`（`dong_global_shared.h`）。

## 使用场景

| 场景 | 推荐方案 |
|------|----------|
| 独立应用 | `dong_app` + `dong_appcore.dll` + `dong.dll` + `dong_gpu_backend.dll` |
| 游戏引擎集成 | `dong.dll`（`-Dbackend=none`）+ 自定义 `DongGPUDriver` 插件或 Tier-2 UI Graph |
| 3D 内嵌 UI | `dong_scene3d` / 离屏纹理 / DrawList C ABI |

## 输入约定

滚轮语义：`delta_y` 正值 = 向下滚动（内容向上移动）。键盘事件使用平台中立的 `dong_key_code_t`（定义于 `include/dong.h`）。调用方需转换平台原始值。

## 相关文档

- [渲染管线优化](./render-pipeline.md)
- [渲染模式](../guide/render-modes.md)
- [Dong 扩展](../reference/extensions.md)

更详细的库职责与分层图见 [developer/arch/libraries-and-legacy.md](../developer/arch/libraries-and-legacy.md)。
