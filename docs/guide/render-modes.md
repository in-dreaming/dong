# 渲染模式

Dong v2 提供三种渲染模式，全部汇入统一的 **`SharedPaintFrontendV2`**，共享字体系统、图集、`dong_gpu_ops_v2.h` HAL 与 `DongDrawListV2` ABI v3。

## DOM 模式（默认）

完整 MiniHTML / `DOMArena` / `StyleV2` / 持久化 Taffy 0.17 布局 / 单遍 Capture→Target→Bubble 事件路径。适用于游戏编辑器、设置面板、背包商城与表单应用。

```html
<!-- 默认，可省略 -->
<meta name="dong-render-mode" content="dom">
```

**示例**：`tsfg-counter/index.html`、`tsfg-todo/index.html`、`tsfg-rpg-hud/index.html`

## Scene Graph 模式

跳过 CSS 选择器重算与 Taffy 布局重算，将节点编译为扁平保留场景节点，通过 `dong_scene_*`（`include/dong_tsfg_abi.h`）执行 O(1) 属性更新。

```html
<meta name="dong-render-mode" content="scene">
```

在 `@dong/ui` 中直接通过强类型绑定调用：

- `getSceneGraph()`、`addBox` / `addText` / `addImage`
- `SceneNode.setTransform` / `setColor` / `setVisible` / `remove`
- 零封送批量 C ABI：`dong_scene_create_node`、`dong_scene_set_f32`、`dong_scene_set_color`、`dong_scene_set_text`、`dong_scene_set_bool`

## Direct Draw（即时模式）

无 DOM 节点，直接向 `DisplayListV2` 提交 pointer-free 的 64 B `DongQuadInstance` 实例化四边形记录，可与 DOM 或 Scene Graph **同屏叠加**。

- C ABI：`dong_direct_draw_clear`、`dong_direct_draw_quads`、`dong_direct_draw_quads_layered`（支持 `SOLID`、`ROUNDED`、`SHADOW`、`TEXTURED`、`ROUNDED4`、`SDF_GLYPH` 材质及 `ADDITIVE`、`PIXELATED`、`INSET`、`SCREEN_ABS` 标志）
- `@dong/ui` 零 GC 热循环：`getDirectDraw()`、`ddWriteClear`、`ddWriteRect`、`ddWriteCircle`、`ddWriteText` 搭配 `withScratch` 与 `ScratchByteWriter`（VM 与 AOT 均 0 次 GC 分配）

**示例**：`tsfg-game-hud/index.html`、`tsfg-rpg-hud/index.html`

## 模式选择指南

| 需求 | 推荐模式 |
|------|----------|
| 游戏编辑器、复杂表单、完整 CSS 布局 | DOM |
| 高密度固定布局游戏 HUD（格子、技能栏） | Scene Graph |
| 高频伤害浮字、粒子、雷达标点、调试 Overlay | Direct Draw |
| DOM 框架 + 实时动态战斗浮字 | DOM + Direct Draw |

## 性能与增量特性

- **增量脏标记管线**：`kNodeFlagDirtyStyle` / `kNodeFlagDirtyLayout` / `kNodeFlagDirtyPaint` 搭配持久化 `DongTaffyNode`，静态帧或局部属性变更避免整树重建。
- **空间不相交合批（`RenderBatchCompilerV2`）**：合并连续同管线 `GPUCommandV2`（32 B），降低 Draw Call 与管线切换。
- **2 帧在飞单次提交（Vulkan）**：`kVulkanFramesInFlightV2 = 2u`，每帧仅一次 `vkQueueSubmit`。
- **3D 多屏 HTML 展廊**：`appcore` v2（`3d_screens_simple`）通过原生 `dong_scene3d_*` 渲染多张动态 3D HTML 屏幕，支持 Mipmap、各向异性采样、射线拾取与 2D HUD Overlay。

## 相关文档

- [渲染管线与 GPU HAL](../architecture/render-pipeline.md)
- [架构概览](../architecture/overview.md)
- [脚本 API 参考](../reference/js-api.md)
- [Godot 4.3+ 集成指南](./integrations/godot.md)
