# 渲染管线（Dong v2）

Dong v2 采用完全数据驱动的 **DisplayItemV2 → RenderBatchCompilerV2 → GpuDriverV2 / HostDrawListV2** 管线，所有矩形、圆角、阴影、渐变、描边与图片图元统一合批至 **`uber_quad_v2`** 管线，矢量文本统一经 **`slug_text_v2`** 渲染。

## 管线全景

```text
DOMArena + ComputedStyleCore (144 B CoW) + Taffy 0.17 Layout
        │
        ▼  src/render/painter_v2.cpp（只读遍历，CSS 2.2 Appendix E 层叠 + 2D Transform）
DisplayListV2（48 B DisplayItemV2 POD 序列，零文本整形）
        │
        ▼  src/render/render_ir_v2.cpp（RenderBatchCompilerV2 空间不相交分桶）
GPUCommandStreamV2（32 B GPUCommandV2 指令流）
        │
        ├──► backends/gpu/gpu_driver_v2.cpp + dong_gpu_vk_ops_v2.cpp
        │      ├── uber_quad_v2.slang       (实色/圆角/渐变/边框/阴影/图片/Emoji)
        │      ├── slug_text_v2.slang       (解析式贝塞尔矢量文本)
        │      ├── video_yuv_v2.slang       (平面 NV12 / BGRA8 视频)
        │      ├── filter_blur_v2.slang     (GPU filter / backdrop-filter)
        │      └── scene3d_textured_v2.slang (3D HTML 屏幕合成 + Mipmap/各向异性)
        │
        └──► src/render/host_drawlist_v2.cpp
               └── DongDrawListV2 C ABI -> WebGL2 (@dong/web, @dong/minigame) / Godot 4.3+
```

## 离线预编译 Slang 着色器

- 源码目录：`dong/backends/gpu/shaders/*_v2.slang`（共享类型头 `dong_shader_types_v2.h`）
- 预编译脚本：`dong/scripts/precompile_slang_shaders.py`（自动探测 `--slangc`、`$SLANGC`、`PATH` 与 `$VULKAN_SDK/Bin/slangc(.exe)`）
- 输出产物：`dong/backends/gpu/generated_shaders/dong_shaders_embedded.hpp`
- 目标字节码：同步产出 **SPIR-V**、**MSL** 与 **WGSL**（运行期零着色器编译器依赖）
- 矩阵约定：编译统一加 `-matrix-layout-column-major`
- 混合约定：全部管线使用预乘 RGBA（`One, InvSrcAlpha, Add`）
- WGSL 合规：使用 `abs(ddx(v)) + abs(ddy(v))` 替代 `fwidth(float2)`，将 `fwidth(float)` 保留在一致控制流内

## 合批与层叠正确性

- **空间不相交分桶（`RenderBatchCompilerV2`）**：在不破坏 CSS 2.2 Appendix E 绘制顺序与 `ClipRect` / 离屏合成边界的前提下合并连续同管线命令，显著降低每帧管线切换与 Draw Call 数量。
- **离屏合成与滤镜**：`opacity`、`filter`、`backdrop-filter` 与复杂裁剪边界自动切分 Pass，调用 `filter_blur_v2` 完成后回写主目标。
- **图片与彩色 Emoji 图集**：`ImageAtlasV2`（经隔离单 TU 的 `src/render/stb_image_impl.cpp` 解码）与 `ColorEmojiAtlasV2` 统一通过脏区增量上传至 GPU。
- **原生视频**：`VideoControllerV2` 搭配 Win32 Media Foundation 异步解码器输出 NV12/BGRA8，由 `video_yuv_v2.slang` 完成颜色空间转换与显示窗口裁剪。

## 宿主无关 DrawList v2

在 Web、微信/抖音小游戏和 Godot 4.3+ 中，无需 Vulkan 或 Slang：

- `HostDrawListContextV2` 将 `DisplayListV2` 降低为稳定 C ABI 的 `DongDrawListV2`
- `@dong/web` / `@dong/minigame` 在浏览器或小游戏侧用轻量 WebGL2 渲染器执行
- Godot GDExtension (`dong/integrations/godot/`) 直接桥接至 `RenderingServer` / `SubViewport`
