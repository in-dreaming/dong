# Dong Engine 库职责与架构分层

> 历史上的 `dong_legacy.lib`、`dong_sdl_backend.dll`、`dong_plugin_sdl.dll` 以及重复静态库 `dong_render` 均已全面退役。当前版本采用单次编译的平台无关核心 `dong.dll` + 唯一官方 GPU 后端 `dong_gpu_backend.dll`（`in-dreaming/gpu` + Slang）。

## 库职责划分

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                              应用层 (Applications)                           │
│  ┌─────────────┐  ┌──────────────────┐  ┌─────────────────┐  ┌───────────┐  │
│  │  dong_app   │  │ interactive_demo │  │ 3d_screens_sim  │  │ 游戏引擎  │  │
│  └──────┬──────┘  └────────┬─────────┘  └────────┬────────┘  └─────┬─────┘  │
└─────────┼──────────────────┼─────────────────────┼─────────────────┼────────┘
          │                  │                     │                 │
┌─────────┼──────────────────┼─────────────────────┼─────────────────┼────────┐
│         ▼                  ▼                     ▼                 │        │
│                    dong_appcore.dll (SHARED, 高层 C API)           │        │
│  ┌──────────────────────────────────────────────────────────────┐  │        │
│  │  dong_app_t, dong_scene3d_t, dong_overlay_t, dong_dock_t     │  │        │
│  │  基于 dong.h + dong_gpu_app_platform + dong_ui_graph         │  │        │
│  └──────────────────────────────────────────────────────────────┘  │        │
└────────────────────────────────────┬───────────────────────────────┼────────┘
                                     ▼                               ▼
┌─────────────────────────────────────────────────────────────────────────────┐
│                    dong.dll (SHARED, 单次编译平台无关 Core)                  │
│  ┌───────────────────┐  ┌───────────────────────────┐  ┌─────────────────┐  │
│  │ DOM/CSS/Animation │  │ Render IR / Painter /     │  │ Script Engine   │  │
│  │ Layout (Yoga)     │  │ GlyphAtlas / Slug / GTC / │  │ (tsfg v1.0.0-   │  │
│  │ (100% 平台无关)   │  │ UI Graph / GlobalShared   │  │  rc.2 VM + AOT) │  │
│  └───────────────────┘  └───────────────────────────┘  └─────────────────┘  │
│                                                                             │
│  ┌───────────────────────────────────────────────────────────────────────┐  │
│  │  Platform Singleton (纯 C vtable 接口注入点)                          │  │
│  │  - DongGPUDriver*    (由 backend 注入)                                │  │
│  │  - DongImageDecoder* (由 backend 注入)                                │  │
│  │  - DongFileSystem*   (由 backend 注入)                                │  │
│  │  - DongLogger*       (由 backend 注入)                                │  │
│  └───────────────────────────────────────────────────────────────────────┘  │
└────────────────────────────────────┬────────────────────────────────────────┘
                                     ▼
┌─────────────────────────────────────────────────────────────────────────────┐
│                 dong_gpu_backend.dll (SHARED, 唯一官方 GPU 后端)             │
│  ┌───────────────────────────────────────────────────────────────────────┐  │
│  │  in-dreaming/gpu (slang-rhi + Slang):                                 │  │
│  │  ├─ dong_gpu_platform.c / dong_gpu_app_platform.c (窗口与平台输入)    │  │
│  │  ├─ dong_gpu_image_decoder.c (stb_image 解码)                         │  │
│  │  ├─ gpu_gpu_driver*.cpp (DongGPUDriver vtable + UI Graph 执行)        │  │
│  │  ├─ gpu_pipeline_registry.cpp (多目标 Slang SPIR-V / DXIL / MSL)      │  │
│  │  ├─ gpu_resource_manager.cpp / gpu_image_atlas.cpp / gpu_gtc_service  │  │
│  │  ├─ scene3d_world_draw.cpp (原生 3D 屏幕与世界渲染)                   │  │
│  │  └─ shaders/*.slang (唯一着色器源码)                                  │  │
│  └───────────────────────────────────────────────────────────────────────┘  │
└────────────────────────────────────┬────────────────────────────────────────┘
                                     ▼
┌─────────────────────────────────────────────────────────────────────────────┐
│                                 第三方依赖                                   │
│  lexbor │ yoga │ tsfg_runtime (v1.0.0-rc.3) │ freetype │ harfbuzz │ msdfgen │
│  in-dreaming/gpu (slang-rhi + Slang) │ gpu_texture_compress                 │
└─────────────────────────────────────────────────────────────────────────────┘
```

## 核心库说明

### `dong.dll`（平台无关核心）

**职责**：单次编译提供完整 UI 引擎核心功能，零平台图形依赖。导出 `DONG_API`，作为 `GlobalShared`、`UI Graph`、`GTC` 等跨库共享符号的唯一归属。

**主要模块**：
- `src/core/` - `EngineView`、多 View `GlobalShared`、热重载
- `src/dom/` - DOM 树管理、Lexbor HTML 解析、CSS 级联/变量/`@media`、事件与焦点系统
- `src/animation/` - 每 View 独立 `AnimationController`
- `src/layout/` - 持久化增量 Yoga Flexbox/Grid 布局引擎
- `src/script/` - `tsfg v1.0.0-rc.3` 脚本引擎（`.tbc` VM 与 AOT `.dll`/`.so`）与 `@dong/ui` 桥接
- `src/render/` - 只读 Painter、DisplayList / GPU IR、`GlyphAtlas`、Slug、UI Graph、GTC

**公开 API** (`include/dong.h`, API version 3)：
```c
dong_engine_create() / dong_engine_create_shared_script()
dong_engine_tick()
dong_engine_load_html()
dong_engine_resize()
dong_engine_send_mouse_*() / dong_engine_send_key() / dong_engine_send_text()
dong_engine_load_tsfg_module() / dong_engine_load_tsfg_bytecode() / dong_engine_call_tsfg()
dong_engine_destroy()
```

### `dong_gpu_backend.dll`（`in-dreaming/gpu` 唯一官方后端）

**职责**：向 `dong.dll` 注入 `DongGPUDriver` 与 `DongImageDecoder`，并通过 `in-dreaming/gpu`（`slang-rhi` + Slang）提供跨平台 GPU 渲染、原生窗口、输入转换与 3D 屏幕渲染。直接链接 `dong.dll`，不重复编译任何核心源码。

### `dong_appcore.dll`（高层应用框架）

**职责**：封装窗口生命周期、帧循环、多 View 3D 屏幕（`dong_scene3d`）、即时叠加层（`dong_overlay`）与停靠布局（`dong_dock`），全部构建在 `dong.h` + `dong_gpu_backend` 之上。

## 使用场景

| 场景 | 推荐方案 |
|------|----------|
| 独立应用 / 编辑器 | `dong_app` + `dong_appcore.dll` + `dong.dll` + `dong_gpu_backend.dll` |
| 游戏引擎集成（自带渲染器） | `dong.dll`（`-Dbackend=none`）+ 自定义 `DongGPUDriver` 插件或 Tier-2 UI Graph |
| 3D 场景内嵌 UI | `dong_scene3d` / 离屏纹理 / `dong_drawlist.h` C ABI |

## 输入事件约定

- **滚轮语义**：`delta_y` 正值 = 向下滚动（内容向上移动）。
- **键盘码**：统一使用 `include/dong.h` 中平台中立的 `dong_key_code_t` 枚举。
