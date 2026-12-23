# Godot 4.3+ GDExtension 集成指南

Dong v2 通过平台无关的 **`DongDrawListV2` ABI v3**（`include/dong_drawlist_v2.h`，`sizeof(DongDrawCmdV2) == 288`）和静态核心库（`zig build dong-core -Dvulkan=false`）为 **Godot 4.3+** 提供原生 GDExtension（`dong/integrations/godot/`），零 Vulkan、SDL3、FreeType、Yoga、Lexbor 或 FFmpeg 依赖。

## 1. 核心架构与节点类

| 类 / 模块 | 基类 / 角色 | 职责 |
| :--- | :--- | :--- |
| `DongContextSingleton` | 进程级单例 | 持有全局唯一的 `DongHostContextV2`，在所有 2D 与 3D 视图间共享 HarfBuzz 字体缓存、已解码图片与二次贝塞尔字形栅格化缓存 |
| `DongViewControl` | `godot::Control` | 2D UI 画布节点；将 `DongDrawListV2` 提交给 `DongDrawListRenderer`，处理透明区域命中穿透（`dong_view_v2_hit_test`）、HiDPI 缩放、IME、剪贴板、HTTP、光标映射、DevTools 检查与共享脚本引擎 |
| `DongScreen3D` | `godot::Node3D` | 3D 空间 HTML 屏幕；内部托管透明 `SubViewport` 与 `DongViewControl`、`MeshInstance3D`（`QuadMesh` + `ViewportTexture`）以及将 3D 射线拾取映射为 2D 输入的 `Area3D` 碰撞体 |
| `DongDrawListRenderer` | 渲染器 | 消费 `DongDrawListV2` ABI v3 并驱动 Godot `RenderingServer` / `CanvasItem` |
| `DongFileSystemBridge` | VFS 桥接 | 通过 `godot::FileAccess` 直接从 Godot `.pck` 挂载的 `res://` 与 `user://` 读取 HTML、CSS、图片、字体与 `.tbc`/`.tpak` |

`register_types.cpp` 在 `MODULE_INITIALIZATION_LEVEL_SCENE` 初始化阶段强制校验两项 ABI 守卫：

1. `dong_tsfg_verify_abi(DONG_TSFG_ABI_VERSION, DONG_TSFG_ABI_SCHEMA_HASH)`
2. `dong_drawlist_v2_layout_info(layout_info, 4u)` 校验运行时 ABI 版本为 `3u` 且 `sizeof(DongDrawCmdV2) == 288`

任意一项不匹配时，扩展会输出错误日志并拒绝加载，防止跨边界静默内存错位。

## 2. DrawList ABI v3 渲染器特性

`DongDrawListRenderer`（`dong/integrations/godot/gdextension/dong_drawlist_renderer.{hpp,cpp}`）基于 Godot 4.3 `RenderingServer` 实现：

- **池化材质与子节点**：按帧复用 `child_item_pool_` 以及五类 `ShaderMaterial` 池（`rounded_rect_mats_`、`shadow_mats_`、`gradient_mats_`、`image_mats_`、`backdrop_mats_`），消除高频重绘时的每帧材质分配。
- **内置 GPU 片元着色器**（无 CPU 网格细分）：
  - `kRoundedRectShaderCode`：四角独立圆形与椭圆 SDF 圆角矩形、`solid`/`dashed`/圆形 `dotted` 边框
  - `kShadowShaderCode`：外阴影与内阴影（`inset`）模糊渲染
  - `kGradientShaderCode`：GPU `linear`、`radial`、`conic` 与 `repeating-*` 渐变（支持最多 16 个色标 `kMaxShaderStops = 16`）
  - `kImageShaderCode`：RGBA8 与 `res://` 缓存 `ImageTexture` 四边形，支持圆角裁剪、最近邻像素化（`PIXELATED`）、加色混合（`ADDITIVE`）与 `filter_color_mtx` 颜色矩阵
  - `kBackdropFilterShaderCode`：屏幕空间毛玻璃 `DONG_DRAW_V2_BACKDROP_FILTER` 效果
- **完整 ABI v3 命令覆盖**：包含 9-slice 边框图像（`DONG_DRAW_V2_NINE_SLICE`）、视频帧纹理（`DONG_DRAW_V2_VIDEO_FRAME`）、2D 仿射变换、解析圆角裁剪栈以及 `opacity`/`filter_opacity` 调制。
- **混合文本管线**：优先走 Godot `TextServer` 字形运行，并内置 HarfBuzz-lean 解析二次贝塞尔 / COLRv0 / CBDT 栅格化回退（支持完整 32 位 `font_id`）。

## 3. 宿主平台桥接（IME / 剪贴板 / HTTP / 光标）

- **剪贴板**：`DongViewControl::install_platform_bridges()` 注册 `DongClipboardVTable`，桥接至 `godot::DisplayServer` 的 `clipboard_get()`、`clipboard_set()` 与 `clipboard_has()`。
- **HTTP**：同步 `DongHttpClient` 桥接至 `godot::HTTPClient`（`METHOD_GET` 状态机），支持脚本与样式拉取。
- **IME 输入法**：`sync_ime_state()` 维护焦点输入控件的 IME 激活状态与候选框坐标，对接 Dong v2 公共 IME composition C API。
- **CSS 光标映射**：`map_css_cursor_shape()` 根据 `dong_view_v2_hit_test` 返回的级联 `cursor` 属性动态切换 Godot `Control::CursorShape`。
- **透明穿透**：`_has_point()` 结合 `transparent_passthrough` 属性实现非透明区域拦截、透明背景透传给下层 Godot UI 或 3D 场景。

## 4. 脚本引擎与热更新

- 支持单视图独立脚本或跨多视图共享同一个 `DongScriptEngineV2` 堆：在 GDScript 中调用 `share_script_from(other_view, view_name)` 或 `share_script_from_screen(other_screen, view_name)`。
- 支持加载 `.tbc` 字节码、静态注册 AOT 模块（`load_tsfg_static_module(slug)`）以及 Ed25519 签名 `.tpak` 在线热更新与回滚（`mount_tpak_file(path)`、`rollback_tpak()`）。
- 提供 DevTools 与诊断方法：`get_devtools_stats()`、`hit_test_node(pos)`、`inspect_node_json(node_id)`、`set_node_inline_style(node_id, prop, value)`、`get_gc_alloc_count()`、`get_last_tsfg_trap()`、`get_last_tsfg_error()`。

## 5. 构建与接入步骤

### 前置条件

1. Zig 0.16（以及修改 `deps/taffy_ffi` 时的 Rust 工具链）。
2. `dong/third_party/tsfg_sdk/`（通过 `zig build tsfg-sdk` 安装）。
3. `godot-cpp` 4.3+：
   ```bash
   git clone --depth 1 -b 4.3 https://github.com/godotengine/godot-cpp.git dong/integrations/godot/godot-cpp
   ```
4. CMake 3.20+（或 SCons）。

### 步骤 1：构建无 Vulkan 的 Dong v2 静态库

```bash
cd dong
zig build dong-core -Dvulkan=false -Doptimize=ReleaseFast
```

产物位于 `dong/zig-out/lib/`：`libdong.a`、`libharfbuzz_lean.a`、`libdong_taffy.a`（Windows GNU 静态库为 `dong_static.lib`、`harfbuzz_lean.lib`、`libdong_taffy.a`，MSVC 为 `dong_taffy.lib`；共享库导入库为 `dong.lib`，配合 `dong/zig-out/bin/dong.dll`）。

### 步骤 2：构建 GDExtension（`libdong_godot`）

**CMake（推荐）**：

```bash
cd dong/integrations/godot
cmake -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DDONG_GODOT_TARGET=template_release \
  -DGODOT_CPP_DIR=godot-cpp
cmake --build build-release
```

Windows 上若使用 MSVC 编译 `godot-cpp` 而 `dong-core` 由默认 `x86_64-windows-gnu` 构建，建议添加 `-DDONG_LINK_SHARED=ON`，通过纯 C ABI 导入库 `dong.lib` / `dong.dll` 链接以避免 C++ 运行时冲突。

**SCons**：

```bash
cd dong/integrations/godot
scons platform=linux target=template_release arch=x86_64 godot_cpp_dir=godot-cpp
```

CMake 会自动将共享库输出至 `demo_project/addons/dong_ui/bin/libdong_godot.<platform>.<target>.<arch>.<ext>`，直接打开 `demo_project/` 即可运行 2D HUD（`hud_2d.tscn`）与 3D 终端面板示例。

## 6. 相关文档

- [渲染管线与 GPU HAL](../../architecture/render-pipeline.md)
- [渲染模式](../render-modes.md)
- [音频与视频管线](../../reference/extensions.md)
- [源码目录 README](../../../dong/integrations/godot/README.md)
