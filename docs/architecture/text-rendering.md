# 文本渲染（Dong v2）

Dong v2 彻底移除 FreeType 与 MSDF 字体图集，采用 **HarfBuzz-lean + Slug 解析式 GPU 矢量文本**（原生 Vulkan / Metal / WebGPU）与 **纯 C++ 二次贝塞尔栅格化器 / 宿主文字提供者**（Web / 小游戏 / Godot）统一架构。

## 数据流

```text
HTML/CSS 文本 + @font-face + variable font axes
        │
        ▼  src/render/font_face_registry.cpp + font_resolver_v2.cpp
进程级字体索引缓存 + 68x64 位 cmap_pages 覆盖率位图 (U+0000..U+10FFFF)
+ 多语种回退链（Latin / CJK / Symbol / Emoji / 内嵌 14,672 B DejaVu Sans）
        │
        ▼  src/render/text_layout_core_v2.cpp（Multi-span IFC + Unicode UAX #9 Bidi）
ShapedRun + 行断行 + 字母基线（baseline）+ 装饰线（underline / line-through / overline）
        │
        ├──► 原生 GPU 端：src/render/slug/
        │      ├── slug_curve_encoder.cpp   (二次贝塞尔轮廓编码)
        │      ├── slug_band_builder.cpp    (水平/垂直加速带构建)
        │      ├── slug_cache_v2.cpp        (帧内锁定 + 动态扩容 + LRU 行块驱逐)
        │      └── slug_text_v2.slang       (像素级解析覆盖率着色)
        │
        ├──► 彩色 Emoji 图集：src/render/color_emoji_atlas_v2.cpp
        │      └── 软件 COLRv1 hb_paint_funcs_t 光栅化 + COLRv0 层 + CBDT/sbix 位图
        │
        └──► Web / 小游戏 / Godot 端：
               └── src/render/bezier_glyph_rasterizer.cpp（纯 C++ 轮廓光栅化，或宿主字体提供者）
```

## 关键组件与特性

- **HarfBuzz-lean（`third_party/harfbuzz`）**：仓库唯一 Git 子模块，经纯 Zig 0.16（`hb_config_override.h`）直接静态编译，无 FreeType 依赖。
- **内嵌兜底字体（`src/render/embedded_fallback_font.cpp`）**：内置 `14,672 B` 的 DejaVu Sans 2.37 ASCII/Latin 精简子集（Bitstream Vera 许可 / DejaVu 公共领域），确保在无系统字体或精简容器环境下仍可正常渲染基础字符。
- **`cmap` 覆盖率位图快速跳过（`font_resolver_v2.hpp`）**：每条字体记录维护 `std::array<uint64_t, 68> cmap_pages`（4,352 个 256 码点页，覆盖 `U+0000` 至 `U+10FFFF`），在多语种回退查询前 O(1) 排除不含目标码点的字体，并通过 `cmap_skipped` / `cmap_probed` 计数统计命中率。
- **Unicode UAX #9 双向排版（`text_layout_core_v2.cpp`）**：完整实现 UAX #9 Bidi 解析与重排（嵌入深度上限 `kMaxBidiDepth = 125`），支持阿拉伯文/希伯来文与 Latin/CJK 混排、多段内联格式上下文（Multi-span IFC）及 `direction: ltr | rtl`。
- **可变字体（`font_face_registry.cpp`）**：解析 OpenType `fvar` 变化轴信息，按 `(weight, width, italic, opsz)` 打包生成 `packVariationKey` 缓存键并在 HarfBuzz 整形实例上动态应用字重/宽度/光学字号变化。
- **软件 COLRv1 彩色 Emoji（`color_emoji_atlas_v2.cpp`）**：除 COLRv0 图层与 CBDT/sbix PNG 位图外，内置基于 HarfBuzz `hb_paint_funcs_t` 的软件 COLRv1 矢量光栅化器（最大嵌套深度 `kMaxColrDepth = 32`，输出预乘 RGBA8）。
- **`SlugCacheV2` 帧锁定与动态扩容（`slug_cache_v2.{hpp,cpp}`）**：
  - `beginFrame(frame_id)` 帧锁定保护：当前帧访问或插入的曲线/带行块（`pinned_frame`）在帧结束前绝不会被驱逐，避免同一帧内后发字形覆盖先发字形的纹理槽位。
  - 动态扩容：当所有槽位均被当前帧锁定时自动执行 `grow()` 扩大纹理池，并基于 `std::shared_mutex` 支持并发只读查询与LRU 块驱逐（绝不缓存无效墓碑条目）。
- **排版属性覆盖**：`letter-spacing`、`word-spacing`、`text-transform`、`overflow-wrap`、`word-break`、`text-indent`、`text-decoration`（线型/颜色/样式/粗细）、多阴影 `text-shadow`、`text-overflow: ellipsis`、`white-space`、软连字符与真实字母基线 `baseline` 对齐。

## 任意缩放清晰度

Slug 在片元着色器中基于二次贝塞尔曲线与加速带纹理直接计算像素覆盖率，不存在固定分辨率位图或 MSDF 距离场失真，适合 3D 透视 HTML 面板、HiDPI 缩放与超大字号标题。
