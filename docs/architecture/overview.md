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

1. **HTML 解析** — Lexbor → DOM 树
2. **CSS 处理** — 选择器匹配、`var(--*)` / `@media` 解析、样式计算与过渡/关键帧动画覆盖
3. **布局** — 持久化增量 Yoga Flexbox / Grid 引擎
4. **Display List** — Painter 只读遍历生成平台无关 GPU IR 命令
5. **GPU 执行** — `in-dreaming/gpu`（`slang-rhi`）+ Slang 着色器（SPIR-V / DXIL / MSL）

## Core 模块

| 目录 | 职责 |
|------|------|
| `src/core/` | EngineView、GlobalShared、热重载 |
| `src/dom/` | DOM 树、HTML/CSS 解析、事件与焦点系统 |
| `src/animation/` | 每 View 独立 `AnimationController`（transition / `@keyframes`） |
| `src/layout/` | 持久化 Yoga 封装、Grid、sticky、aspect-ratio |
| `src/script/` | `tsfg v1.0.0-rc.2` 静态 TypeScript 引擎（`ScriptEngine`、`ScriptHostBridge`、`TsfgModuleSlot`、`TsfgCmdDecoder`） |
| `packages/dong-ui/` | `@dong/ui` 官方 TypeScript UI 标准包（`Signal`、DOM、SceneGraph、零 GC DirectDraw） |
| `src/render/` | Painter、DisplayList、GlyphAtlas、Slug、UI Graph、GTC、OverlayDraw |
| `backends/gpu/` | `in-dreaming/gpu` GPU 驱动、Slang 着色器（`shaders/*.slang`）、输入/窗口平台 |
| `include/` | 公开 C API |

## 公开 C API

**引擎生命周期**（`dong.h`）：

```c
dong_engine_create(desc, &engine);
dong_engine_load_html(engine, html);
dong_engine_load_tsfg_module(engine, "app.tbc");
dong_engine_tick(engine);
dong_engine_resize(engine, w, h);
dong_engine_send_mouse_move(engine, x, y);
dong_engine_call_tsfg(engine, "onAction", args, argc, &result);
dong_engine_destroy(engine);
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

## GlobalShared

同进程多 View 共享 GlyphAtlas，避免每 View 独立字图集。`GlobalShared` 由 `dong.dll` 唯一拥有并导出 `DONG_API`。C API：`dong_global_shared.h`。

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
