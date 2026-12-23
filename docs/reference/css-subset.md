# CSS 子集参考（Dong v2）

> Dong v2 按**游戏与实时应用 UI 需求**实现精简高速 CSS 子集（`dong/include/dong_dom_abi.h` 共定义 251 项 `DONG_PROP_*` 属性，`DONG_PROP_COUNT = 251`），由 `src/dom/css/style_v2.cpp`、`style_parser_v2.cpp` 与 `style_selectors_v2.cpp` 解析并增量级联。

**图例**：✅ 已支持 · ⚠️ 部分支持 · ❌ 不支持

---

## 1. 渲染模式与 CSS 关系

| 模式 | CSS 支持范围 |
|------|-------------|
| **DOM**（默认） | 本文档全部适用 |
| **Scene Graph** | 轻量场景节点属性（`dong_scene_*`），跳过 CSS 选择器与布局重算 |
| **Direct Draw** | 无 CSS，直接提交 64 B `DongQuadInstance` |

---

## 2. 级联、全局关键字与选择器

### 2.1 全局级联关键字与增量更新

- **全局关键字**：`initial`、`inherit`、`unset`、`revert` 均已在 `style_parser_v2.cpp` 完整接入 `StyleResolveContext`。
- **增量脏标记**：`kNodeFlagDirtyStyle` / `kNodeFlagDirtyLayout` / `kNodeFlagDirtyPaint` 与 `InlineStyleStore` `unset`/`replace`/`freeRange` 联动，避免无关子树重算。
- **自定义属性与计算**：作用域 `var(--*)`、`calc()`（含百分比父基准）、`min()`/`max()`/`clamp()`。

### 2.2 At-rules

| 规则 | 状态 | 说明 |
|------|------|------|
| `@media` | ✅ | 支持 `screen`/`all`/`print`、`not`、`min-width`/`max-width`/`min-height`/`max-height`、`color`/`pointer`、`prefers-color-scheme`、`prefers-reduced-motion` |
| `@font-face` | ✅ | 接入 `FontFaceRegistry`（支持可变字体轴） |
| `@keyframes` | ✅ | 配合 `animation*` 与 `transition*`（`animation_v2.cpp`） |
| `@layer` / `@supports` | ✅ | 层叠层与特性查询 |
| `@page` | ❌ | 无打印需求 |

### 2.3 选择器与伪类/伪元素

| 选择器 | 状态 | 说明 |
|--------|------|------|
| 基础与组合 | ✅ | `*`、元素、`.class`、`#id`、后代、子 `>`、相邻 `+`、通用兄弟 `~`、`[attr]`/`[attr=val]`/`[attr~=val]`/`^=`/`$=`/`*=` |
| 逻辑伪类 | ✅ | `:not()`、`:is()`、`:where()`、`:empty` |
| 结构伪类 | ✅ | `:first-child`、`:last-child`、`:only-child`、`:nth-child()`、`:first-of-type`、`:last-of-type`、`:only-of-type`、`:nth-of-type()` |
| 交互与表单伪类 | ✅ | `:hover`、`:active`、`:focus`、`:focus-visible`、`:focus-within`、`:disabled`、`:checked`、`:root` |
| 伪元素 | ✅ | `::before`、`::after`、`::marker`、`::placeholder`、`::selection`、`::backdrop` |
| `:visited` | ❌ | 故意不支持 |

---

## 3. 布局（Taffy 0.17 Rust FFI）

底层由 `deps/taffy_ffi/` 持久化 `DongTaffyNode` 句柄树驱动，每个 DOM 槽位按脏标记增量同步：

### 3.1 Flexbox 与 CSS Grid

| 属性 | 状态 | 说明 |
|------|------|------|
| `display: flex` / `inline-flex` | ✅ | 完整 `flex-direction`、`flex-wrap`、`justify-content`、`align-items`、`align-content`、`align-self`、`flex`、`flex-grow`/`shrink`/`basis`、`order`、`gap`/`row-gap`/`column-gap` |
| `display: grid` | ✅ | `grid-template-columns`/`rows`、`grid-template-areas`/`grid-area`、`grid-column`/`row`、`repeat()`、`fr`/`px`/`%`/`em`/`rem`/`vw`/`vh`/`var()`/`auto`、`gap` |
| `display: contents` / `flow-root` / `list-item` | ✅ | `contents` 透传子节点；`flow-root` 阻断外边距合并；`list-item` 配合 `::marker` |
| `display: block` / `inline` / `inline-block` / `none` | ✅ | `inline-block` 支持 shrink-to-fit、垂直堆叠与基线对齐 |
| `aspect-ratio` | ✅ | 支持 min/max、替换元素与 flex 约束 |
| `box-sizing` / `width` / `height` / `min-*` / `max-*` | ✅ | 完整盒模型与约束解析 |

### 3.2 原生表格（`<table>`）

| 特性 | 状态 | 说明 |
|------|------|------|
| `<table>` / `<thead>` / `<tbody>` / `<tfoot>` / `<tr>` / `<th>` / `<td>` | ✅ | 映射为 2D Taffy Grid |
| `colspan` / `rowspan` | ✅ | 跨行跨列网格映射 |
| `<caption>` / `<col>` / `border-collapse: collapse` | ✅ | 标题布局、列宽定义与折叠边框 |

### 3.3 定位与溢出

| 属性 | 状态 | 说明 |
|------|------|------|
| `position: static` / `relative` / `absolute` | ✅ | 支持 `top`/`right`/`bottom`/`left`/`inset` |
| `position: fixed` | ✅ | 视口级附着，滚动与祖先裁剪豁免（`SharedPaintFrontendV2` 与 `PainterV2` 统一处理） |
| `position: sticky` | ✅ | 布局占位 + 滚动吸附夹紧 |
| `z-index` / `isolation` | ✅ | CSS 2.2 Appendix E 层叠上下文 |
| `overflow` / `overflow-x` / `overflow-y` | ✅ | 裁剪与叠加滚动条 |
| `float` / `clear` / `visibility` | ✅ | 基础浮动清除与可见性控制 |

---

## 4. 盒模型、65+ 新增属性与 9-Slice `border-image`

Wave 2 在 `style_parser_v2.cpp` 接通了 65+ 项此前静默的 CSS 属性（总数达到 `DONG_PROP_COUNT = 251`），涵盖：

- **9-slice `border-image*`**：`border-image`、`border-image-source`、`border-image-slice`、`border-image-width`、`border-image-repeat`、`border-image-fill`，在原生 GPU（`uber_quad_v2.slang`）与 `DongDrawListV2` ABI v3（`DONG_DRAW_V2_NINE_SLICE`）全链路一致渲染。
- **圆角与边框**：`border-radius` 支持椭圆百分比及超过 `4096px` 的大半径（如胶囊形），`border-style` 支持 `solid`/`dashed`/`dotted`/`none`，完整支持 `outline*`。
- **阴影与逻辑属性**：多层 `box-shadow`（含 `inset`）、`margin-*`/`padding-*`/`border-*`/`inset-*` 逻辑与物理属性。
- **动画与过渡属性**：`transition*`、`animation*`（`name`/`duration`/`timing-function`/`delay`/`iteration-count`/`direction`/`fill-mode`/`play-state`）。
- **交互与计数器**：`clip-path`、`pointer-events`、`user-select`、`touch-action`、`caret-color`、`counter-reset`、`counter-increment`、`quotes`、`content`。

---

## 5. 排版、多段 IFC、Bidi 与字体

| 特性 | 状态 | 说明 |
|------|------|------|
| **多段内联格式上下文（Multi-span IFC）** | ✅ | 支持混排不同字号/字重/颜色的内联 `<span>`、`inline-block` 与真实字母基线 `baseline` |
| **Unicode UAX #9 Bidi** | ✅ | `text_layout_core_v2.cpp` 支持嵌入深度 0 至 125 的双向重排（`direction: ltr \| rtl`） |
| **HarfBuzz 可变字体（Variable Fonts）** | ✅ | 解析 `fvar` 变化轴并按 `(weight, width, italic, opsz)` 缓存整形实例 |
| **COLRv1 / COLRv0 / CBDT / sbix Emoji** | ✅ | 内置软件 COLRv1 `hb_paint_funcs_t` 光栅化器 |
| **文本装饰与阴影** | ✅ | `letter-spacing`、`word-spacing`、`text-transform`、`overflow-wrap`、`word-break`、`text-indent`、`text-decoration`、多层 `text-shadow`、`text-overflow: ellipsis`、`white-space` |
| **列表与 `::marker`** | ✅ | `list-style-type`、`list-style-position`、`list-style` 与 `::marker` |

详见 [文本渲染](../architecture/text-rendering.md)。

---

## 6. 颜色、渐变、变换与 Dual-Kawase 滤镜

| 特性 | 状态 | 说明 |
|------|------|------|
| 颜色 | ✅ | `#rgb`/`#rrggbb`/`rgb()`/`rgba()`/`hsl()`/`oklab()`/`oklch()`/`color-mix()`/`currentColor` |
| 渐变 | ✅ | `linear-gradient()`、`radial-gradient()`、`conic-gradient()` 及 `repeating-*-gradient()`（原生与 Godot/WebGL2 均为 GPU 着色器执行） |
| 2D 变换 | ✅ | 完整 3x2 仿射矩阵合成（`translate`/`rotate`/`scale`/`skew`/`matrix`/`transform-origin`）与逆变换命中测试 |
| `filter` / `backdrop-filter` | ✅ | 原生 GPU HAL 走 **Dual-Kawase** 多级模糊降/升采样链（小半径走 13-tap Gaussian），`DrawList` ABI v3 通过 `DONG_DRAW_V2_BACKDROP_FILTER` 与 `filter_color_mtx` 传导 |
| `object-fit` / `object-position` | ✅ | 替换元素（`<img>`、`<video>`）裁剪与对齐 |

---

## 7. 验证方式

```bash
cd dong
zig build test-v2 -Doptimize=ReleaseFast
./zig-out/bin/html_render_test examples/data/gamelikeui/game_ui_offline.html out.png 1280 860
```

## 相关文档

- [渲染管线与 GPU HAL](../architecture/render-pipeline.md)
- [文本渲染](../architecture/text-rendering.md)
- [特性索引](./features-index.md)
- [Dong 扩展](./extensions.md)
- [脚本 API 参考](./js-api.md)
