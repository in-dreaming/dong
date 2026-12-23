# 文本渲染（Dong v2）

Dong v2 彻底移除 FreeType 与 MSDF 字体图集，采用 **HarfBuzz-lean + Slug 解析式 GPU 矢量文本**（原生桌面端）与 **纯 C++ 二次贝塞尔栅格化器**（Web / 小游戏 / Godot 端）统一架构。

## 数据流

```text
HTML/CSS 文本 + @font-face
        │
        ▼  src/render/font_face_registry.cpp + font_resolver_v2.cpp
进程级字体索引缓存 + 多语种回退链（Latin / CJK / Symbol / Emoji / 内嵌 DejaVu Sans）
        │
        ▼  src/render/text_layout_core_v2.cpp（HarfBuzz-lean 整形，仅在布局/文本阶段运行）
ShapedRun + 行断行 + 字母基线（baseline）+ 装饰线（underline / line-through / overline）
        │
        ├──► 原生 Vulkan 端：src/render/slug/
        │      ├── slug_curve_encoder.cpp   (二次贝塞尔轮廓编码)
        │      ├── slug_band_builder.cpp    (水平/垂直加速带构建)
        │      ├── slug_cache_v2.cpp        (增量曲线/带纹理行上传)
        │      └── slug_text_v2.slang       (像素级解析覆盖率着色)
        │
        └──► Web / 小游戏 / Godot 端：
               └── src/render/bezier_glyph_rasterizer.cpp（纯 C++ 轮廓光栅化，或宿主字体提供者）
```

## 关键组件

- **HarfBuzz-lean（`third_party/harfbuzz`）**：仓库唯一 Git 子模块，经纯 Zig 0.16（`hb_config_override.h`）直接静态编译，无 FreeType 依赖。
- **内嵌兜底字体（`src/render/embedded_fallback_font.cpp`）**：内置 14.3 KiB DejaVu Sans 2.37 ASCII/Latin 精简子集，保证在无系统字体或精简容器环境下仍可正常渲染基础字符。
- **字体解析与多语种回退（`font_resolver_v2.cpp`）**：进程级缓存系统字体扫描结果，按脚本自动回退 Latin、CJK、符号及彩色 Emoji。
- **彩色 Emoji（`color_emoji_atlas_v2.cpp`）**：独立图集支持 COLR 与位图（PNG）彩色 Emoji，与矢量文本无缝混排。
- **Painter 零整形原则**：文本测量与整形在 Taffy 布局回调与 `TextLayoutCoreV2` 中完成，`PainterV2` 仅消费缓存结果发射 `DisplayItemV2`。
- **排版特性支持**：`letter-spacing`、`word-spacing`、`text-transform`、`overflow-wrap`、`text-indent`、`text-decoration`、多阴影 `text-shadow` 与真实字母基线 `baseline` 对齐。

## 任意缩放清晰度

Slug 在片元着色器中基于二次贝塞尔曲线与加速带纹理直接计算像素覆盖率，不存在固定分辨率位图或 MSDF 距离场失真，适合 3D 透视 HTML 面板、高 DPI 缩放与超大字号标题。
