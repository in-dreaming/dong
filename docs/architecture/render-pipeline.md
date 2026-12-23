# 渲染管线与 GPU HAL（Dong v2）

Dong v2 采用统一绘制前端 **`SharedPaintFrontendV2`** 搭配数据驱动的 **DisplayItemV2 → RenderBatchCompilerV2 → `dong_gpu_ops_v2.h` HAL / `DongDrawListV2` ABI v3** 架构，原生桌面/移动与 Web/小游戏/Godot 宿主共享同一套控件、列表标记、弹窗、文本、SceneGraph 与 DirectDraw 语义。

## 管线全景

```text
DOMArena + ComputedStyleCore (<= 160 B CoW) + Persistent Taffy 0.17 Layout
        │
        ▼  src/render/shared_paint_frontend_v2.cpp + painter_v2.cpp
           (CSS 2.2 Appendix E 层叠 + 2D 3x2 仿射变换 + position: fixed 视口固定与裁剪豁免)
DisplayListV2（48 B DisplayItemV2 POD 序列）
        │
        ├──► 原生 GPU 路径：src/render/render_ir_v2.cpp（RenderBatchCompilerV2 空间不相交分桶）
        │      └── GPUCommandStreamV2（32 B GPUCommandV2 指令流）
        │            └── backends/gpu/gpu_driver_v2.cpp → include/dong_gpu_ops_v2.h（C11 HAL）
        │                  ├── dong_gpu_vk_ops_v2.cpp   (Vulkan 1.2+, 2 帧在飞, 单次 vkQueueSubmit)
        │                  ├── dong_gpu_mtl_ops_v2.mm   (Native Metal, CAMetalLayer / IOSurface, 零 MoltenVK)
        │                  └── dong_gpu_wgpu_ops_v2.cpp (WebGPU, WGPUSurface)
        │                        ├── uber_quad_v2.slang       (实色/圆角/渐变/9-slice/边框/阴影/图片/Emoji)
        │                        ├── slug_text_v2.slang       (解析式贝塞尔矢量文本)
        │                        ├── video_yuv_v2.slang       (平面 NV12 / NV21 / I420 / BGRA8 视频)
        │                        ├── filter_blur_v2.slang     (Dual-Kawase 多级模糊 / 13-tap Gaussian / backdrop-filter)
        │                        └── scene3d_textured_v2.slang (3D HTML 屏幕合成 + Mipmap / 各向异性)
        │
        └──► 宿主无关路径：src/render/host_drawlist_v2.cpp
               └── DongDrawListV2 ABI v3（sizeof(DongDrawCmdV2) == 288）
                     ├── @dong/web & @dong/minigame (WebGL2 + Canvas2D 回退)
                     └── Godot 4.3+ GDExtension (RenderingServer / ShaderMaterial 池)
```

## 统一前端（`SharedPaintFrontendV2`）

`src/render/shared_paint_frontend_v2.hpp` 定义 `SharedPaintBackend` 函数指针适配表，使 `DongRenderContextV2`（Vulkan/Metal/WebGPU + Slug）与 `HostDrawListContextV2`（Web/Minigame/Godot）复用完全一致的：

- 表单控件、滚动 `<select>` 弹窗、`<dialog>` 遮罩、光标与文本选区绘制
- 列表标记（`::marker`）、`<video>` 控制栏与 `poster` 回退
- 文本运行（含 `text-shadow` 与 `collect_emojis` 前景分离）
- `SceneGraph` 节点与 `DirectDraw`（64 B `DongQuadInstance`）发射

## 公开 C11 GPU HAL（`include/dong_gpu_ops_v2.h`）

`dong_gpu_ops_v2.h` 是零 Vulkan / Metal / WebGPU / D3D12 / Win32 / X11 / C++ stdlib 头文件依赖的独立 C11/C++20 契约：

| 结构体 | 64 位尺寸 | 用途 |
| :--- | :--- | :--- |
| `DongGpuOpsV2` | `192 B` | buffer / texture / sampler / pipeline 创建与销毁、copy pass（含 `copy_texture_subrect`）、render pass、`submit_and_signal` / fence 同步、零拷贝外部纹理导入/释放与 RGBA8 回读 |
| `DongGpuSurfaceOpsV2` | `56 B` | 窗口表面挂载、尺寸/DPI 调整、VSync 控制与纹理呈递（Win32 / Xlib / Wayland / Android / `CAMetalLayer` / `WGPUSurface`） |
| `DongGpuExternalTextureDescV2` | `72 B` | 零拷贝外部纹理导入（`VkImage`、`id<MTLTexture>`、`IOSurfaceRef`、`WGPUTexture` 或宿主句柄） |
| `DongGpuSurfaceDescV2` | `40 B` | 原生窗口表面与 DPI/VSync 描述符 |
| `DongGpuUniformsV2` | `80 B` | 16 字节对齐的视口与正交投影矩阵 Uniform 块 |
| `DongGpuDrawDescV2` / `DongGpuBindingV2` | `40 B` | 零顶点/索引缓冲实例化四顶点条带绘制（`SV_VertexID` `0..3`） |

### 三个内置原生后端

- **Vulkan 1.2+（`dong_gpu_vk_ops_v2.cpp`）**：`kVulkanFramesInFlightV2 = 2u` 双帧在飞、每帧单次 `vkQueueSubmit`；支持 `VK_KHR_swapchain` 呈递、`copy_texture_subrect` 与无头 Mesa Lavapipe 回读。
- **Native Metal（`dong_gpu_mtl_ops_v2.mm`）**：直接基于 Metal / `CAMetalLayer` / `IOSurface` 零拷贝运行（零 MoltenVK），内置深度附着与 `Scene3D` Metal 管线，并在加载 Slang MSL 字节码时自动执行 OpenGL `[-1, 1]` 至 Metal `[0, 1]` 裁剪空间 Z 修正。
- **WebGPU（`dong_gpu_wgpu_ops_v2.cpp`）**：便携 WebGPU 适配器，挂载 `WGPUSurface` 并消费离线预编译 WGSL 着色器，空裁剪矩形绘制自动抑制。

## 离线预编译 Slang 着色器

- 源码目录：`dong/backends/gpu/shaders/*_v2.slang`（共享类型头 `dong_shader_types_v2.h`）
- 预编译脚本：`dong/scripts/precompile_slang_shaders.py`（自动探测 `--slangc`、`$SLANGC`、`PATH` 与 `$VULKAN_SDK/Bin/slangc(.exe)`）
- 输出产物：`dong/backends/gpu/generated_shaders/dong_shaders_embedded.hpp`
- 目标字节码：同步产出 **SPIR-V**、**MSL** 与 **WGSL**（运行期零着色器编译器依赖）
- 矩阵与混合约定：统一 `-matrix-layout-column-major` 与预乘 RGBA（`One, InvSrcAlpha, Add`）
- WGSL 合规：使用 `abs(ddx(v)) + abs(ddy(v))` 替代 `fwidth(float2)`，将 `fwidth(float)` 保持在一致控制流内

## Dual-Kawase 模糊与离屏合成

- **`filter` / `backdrop-filter`**：`GpuDriverV2` 根据模糊 `sigma` 自动规划多级 **Dual-Kawase** 降采样/升采样链（`DONG_FILTER_FLAG_KAWASE_DOWN` / `DONG_FILTER_FLAG_KAWASE_UP`），配合 `copy_texture_subrect` 完成屏幕空间毛玻璃采样；小半径模糊走 13-tap Gaussian 路径。
- **空间不相交分桶（`RenderBatchCompilerV2`）**：在不破坏 CSS 2.2 Appendix E 绘制顺序与 `ClipRect` / 离屏合成边界的前提下合并连续同管线命令，减少管线切换与 Draw Call。
- **图集与视频**：`ImageAtlasV2`（经隔离单 TU 的 `src/render/stb_image_impl.cpp` 解码）与 `ColorEmojiAtlasV2`（COLRv1/COLRv0/CBDT/sbix）均通过脏区增量上传；`VideoControllerV2` 输出平面 YUV/BGRA8 或外部零拷贝纹理，由 `video_yuv_v2.slang` 转换并按显示窗口裁剪。

## 宿主无关 `DongDrawListV2` ABI v3

在浏览器、微信/抖音小游戏和 Godot 4.3+ 中，无需 Vulkan / Metal / Slang：

- `DONG_DRAWLIST_V2_ABI_VERSION` 为 `3u`，`sizeof(DongDrawCmdV2) == 288`（保留 v2 的 `0..167` 偏移，追加 `nine_slice_uv[4]`、`nine_slice_border[4]`、`filter_blur`、`filter_opacity`、`filter_color_mtx[16]`、`video_id`/`video_format`/`video_color_space`/`video_color_range`）。
- 新增命令：`DONG_DRAW_V2_NINE_SLICE`（8）、`DONG_DRAW_V2_VIDEO_FRAME`（21）、`DONG_DRAW_V2_BACKDROP_FILTER`（22）；新增标志：`ELLIPTICAL_RADII`、`HAS_FILTER`、`COLOR_MATRIX`、`TEXTURE_PREMUL`、`ADDITIVE`、`PIXELATED`。
- `@dong/web` 与 `@dong/minigame` 的 WebGL2 与 Canvas2D 渲染器、以及 Godot 4.3+ `DongDrawListRenderer` 均通过 `dong_drawlist_v2_layout_info` 校验二进制布局后执行。
