# 脚本 API 参考（tsfg & `@dong/ui`）

Dong 使用 **`tsfg v1.0.0-rc.3`** 静态 TypeScript 引擎作为唯一脚本运行时，支持开发态字节码 VM（`.tbc`）与发布态 AOT 原生动态库（`hot-dll` / `hot-so`）统一单通道执行，并通过官方标准库 **`@dong/ui`**（`dong_ui.tpkg`，内嵌源码模块原生链接）与 `tsfgc bindgen --lang cpp` 自动生成的 C++ 宿主绑定层提供强类型 DOM、响应式信号、Scene Graph 与零拷贝零 GC Direct Draw API。

## 1. 在 HTML 中加载 tsfg 模块

在 HTML `<head>` 或 `<body>` 中使用 `<script type="application/tsfg">` 声明预编译模块：

```html
<script type="application/tsfg" src="counter.tbc" data-aot="counter.dll"></script>
```

- 默认加载 `src` 指向的 `.tbc` 字节码模块；设置 `DONG_TSFG_PREFER_AOT=1` 时自动优先加载对应平台的 AOT 原生动态库（按宿主平台扩展名 `.dll` / `.so` / `.dylib` 解析），找不到时回退到 `.tbc`。
- 传统内联 `<script>` 与 `onclick="..."` 等 JS 处理器已移除，引擎解析时仅输出 `DONG_LOG_WARN` 并忽略。

## 2. `@dong/ui` 标准库

应用模块通过 `tsfg.project.json` 原生链接 `dong_ui.tpkg` 依赖，只需导入所需的 `@dong/ui` 类型与函数并导出 `main(): i32`（`compile_tsfg_apps.py` 构建阶段会自动补齐 9 个统一生命周期桥接导出）：

```ts
import { Document, Signal, UiEvent, registerApp } from "@dong/ui";

export function main(): i32 {
  registerApp((doc: Document): void => {
    const count = new Signal<i32>(0);
    const label = doc.mustById("count-label");

    count.subscribe((val: i32): void => {
      label.setText(`${val}`);
    });

    doc.mustById("btn-inc").on("click", (_ev: UiEvent): void => {
      count.set(count.get() + 1);
    });
  });
  return 0;
}
```

### 2.1 应用入口与视图（`Document`）

| API | 说明 |
|-----|------|
| `registerApp(setup: (doc: Document) => void)` | 初始化宿主命令缓冲并绑定默认视图，退出时自动 flush |
| `getDocument(): Document` | 获取默认视图的 `Document` 句柄 |
| `getView(name: string): Document \| null` | 多 View 共享脚本引擎时按名称获取目标视图 |
| `doc.getById(id)` / `doc.mustById(id)` | 按元素 ID 查找 `Element`（`mustById` 缺失时抛出 `Error`） |
| `doc.query(sel)` / `doc.queryAll(sel)` | 完整 CSS 选择器查询（VM 与 AOT 统一直连 `dong_host_query_selector*`） |
| `doc.createElement(tag)` / `doc.createTextNode(text)` | 创建动态 DOM 元素与文本节点 |
| `doc.setTimeout(fn, ms)` / `doc.clearTimeout(id)` | 单次定时器 |
| `doc.setInterval(fn, ms)` / `doc.clearInterval(id)` | 周期定时器 |
| `doc.requestAnimationFrame(fn)` / `doc.cancelAnimationFrame(id)` | 下一帧回调 |
| `doc.onFrame(fn: (dtMs: f32) => void)` / `doc.clearFrameHandler()` | 按视图独立注册每帧更新回调 |
| `doc.measureText(text, fontSize, maxWidth): Vec2f` | 快速文本测量 |
| `doc.fetch(url, handler)` | 异步请求并回调 `FetchResponse` |
| `doc.flush()` / `hostFlushCmds()` | 立即提交当前批量命令缓冲 |

### 2.2 DOM 元素操作（`Element`）

批量写操作写入预分配二进制命令缓冲（Channel 2），在事件返回或显式 `flush()` 时批量提交至 C++：

| 分类 | API |
|------|-----|
| 文本与表单值 | `setText(text)`、`getText()`、`setValue(val)`、`getValue()`、`setChecked(b)`、`isChecked()`、`setDisabled(b)`、`isDisabled()` |
| 样式与属性 | `setStyle(prop, val)`、`getStyle(prop)`、`getComputedStyle(prop)`、`setAttr(k, v)`、`getAttr(k)`、`removeAttr(k)`、`hasAttr(k)` |
| 类名 | `addClass(cls)`、`removeClass(cls)`、`toggleClass(cls)`、`hasClass(cls)`、`className()` |
| 树操作 | `appendChild(child)`、`insertBefore(node, ref)`、`remove()`、`setInnerHTML(html)`、`clone(deep)`、`query(sel)`、`queryAll(sel)` |
| 交互与弹窗 | `focus()`、`blur()`、`click()`、`setScroll(top, left)`、`showDialog()`、`showModal()`、`closeDialog()`、`isDialogOpen()` |
| 布局度量 | `getRect(): DomRect`、`offsetWidth/Height/Top/Left()`、`clientWidth/Height()`、`scrollWidth/Height/Top/Left()` |
| 事件监听 | `el.on(eventType, (ev: UiEvent) => void): () => void`（返回取消监听函数） |

### 2.3 事件（`UiEvent`）

`UiEvent` 采用可重入事件栈隔离嵌套同步触发（如点击处理内同步调用 `otherBtn.click()`），提供：
- 字段：`targetId`、`currentTargetId`、`relatedId`、`type`、`x`、`y`、`offsetX`、`offsetY`、`button`、`deltaX`、`deltaY`、`keyCode`、`key`、`code`、`inputType`、`data`
- 控制：`preventDefault()`、`stopPropagation()`、`stopImmediatePropagation()`（同步回传至 C++ DOM 事件系统）
- 修饰键：`shiftKey()`、`ctrlKey()`、`altKey()`、`metaKey()`、`repeat()`、`isTrusted()`

### 2.4 响应式信号（`Signal<T>` / `Computed<T>`）

| API | 说明 |
|-----|------|
| `new Signal<T>(initial)` | 创建细粒度响应式状态；提供 `get()`、`peek()`、`set(v)`、`forceSet(v)`、`update(fn)`、`subscribe(cb)`、`subscribeLazy(cb)`、`subscriberCount()`；取消订阅时原地压缩释放闭包 |
| `computedFrom(src, fn)` / `computedFrom2(a, b, fn)` | 创建派生 `Computed<R>`，支持 `dispose()` 清理依赖 |

### 2.5 Scene Graph 与零 GC Direct Draw

- **Scene Graph**：`getSceneGraph()`、`addBox/addText/addImage(parentId, name)`、`SceneNode.setTransform/setTransformVec/setColor/setVisible/remove()`，以及 `@no_alloc @no_gc @no_host_io` 的 `sceneWriteTransform/Color/Visible/Remove/Clear`。
- **Direct Draw**：`getDirectDraw()`、`clear()`、`rect/rectVec()`、`circle/circleVec()`、`text()`；以及面向每帧零拷贝零堆分配热循环的 `packRgba`、`ddWriteClear`、`ddWriteRect/Vec`、`ddWriteCircle/Vec`、`ddWriteText`（内置 `w.writeUtf8()`，支持 `@no_alloc @no_gc @no_host_io`）、`ddWriteTextBytes`、`ddWriteTextInt`、`ddFlushScratch` / `hostFlushScratch` 配合 `withScratch` / `ScratchSpan<u8>` / `ScratchByteWriter`（`scratchByteWriter(span)`、`writeUtf8`、`reset`）与无状态 `scratchWriteU8`/`U16LE`/`U32LE`/`U64LE`/`F32LE`/`F64LE`/`Utf8` 内建原语（直接通过 `tsfg_rt_scratch_span_bytes` 零拷贝提交至 C++，VM 与 AOT 均 0 次 `GenGc` 分配）。

## 3. 公共 C API v3（`include/dong.h`）

`DONG_API_VERSION` 为 `3u`，宿主通过以下接口驱动 tsfg 脚本与多视图：

```c
// 加载 .tbc 字节码或 AOT .dll/.so 模块（支持按 DONG_TSFG_PREFER_AOT 自动解析）
dong_result_t dong_engine_load_tsfg_module(dong_engine_t* engine, const char* module_path);

// 直接从内存加载 .tbc 字节码
dong_result_t dong_engine_load_tsfg_bytecode(
    dong_engine_t* engine, const char* module_name,
    const uint8_t* bytecode_ptr, size_t bytecode_len);

// 调用导出函数（支持 I32 / I64 / F64 / BOOL / UTF8 参数及可选 i64 返回值）
dong_result_t dong_engine_call_tsfg(
    dong_engine_t* engine, const char* export_name,
    const dong_script_arg_t* args, uint32_t argc, int64_t* out_i64_result);

// 查询 tsfg 运行时累计 GC 分配次数（零 GC 验证）
uint64_t dong_engine_get_gc_alloc_count(dong_engine_t* engine);

// 查询最近一次脚本调用的精确 Trap 码（0=NONE, 1=FUEL, 4=BOUNDS 等，VM 与 AOT 一致）
int32_t dong_engine_get_last_tsfg_trap(dong_engine_t* engine);

// 查询最近一次脚本 Trap 的完整结构化诊断（trap_name / function_name / pc / line / column / message）
int dong_engine_get_last_tsfg_trap_info(
    dong_engine_t* engine, dong_tsfg_trap_info_t* out_info);

// 查询最近一次脚本 Trap 或未捕获托管异常的格式化 UTF-8 文本（支持 out_buf=NULL 仅查询长度）
dong_result_t dong_engine_get_last_tsfg_error(
    dong_engine_t* engine, char* out_buf, size_t out_cap, size_t* out_len);

// 在 DONG_PROFILER=1 时导出 tsfg Chrome Trace JSON（支持 out_buf=NULL 仅查询长度）
dong_result_t dong_engine_export_tsfg_profile_json(
    dong_engine_t* engine, char* out_buf, size_t out_cap, size_t* out_len);

// 创建共享同一 tsfg ScriptEngine 的附加视图
dong_result_t dong_engine_create_shared_script(
    const dong_engine_desc_t* desc, dong_engine_t* script_source,
    const char* view_name, dong_engine_t** out_engine);
```

AppCore 同步提供 `dong_overlay_call_tsfg(overlay, export_name, args, argc)` 用于驱动 3D HUD 叠加层。

## 4. HTML 自定义元素与扩展属性

| 特性 | 说明 |
|------|------|
| `<host-view data-host-view-id="N">` | 宿主引擎渲染区域占位（详见 [Dong 扩展](./extensions.md)） |
| `nav-up/down/left/right` | 空间导航显式覆盖 |
| `--dong-hdr-boost` | HDR 亮度增益 |
| `data-nav-trap` / `data-dong-native-tooltip` | 空间导航容器限定 / 原生 tooltip hint |

## 5. 示例与回归测试

| 领域 | 路径 / 命令 |
|------|-------------|
| 计数器 / Todo / 零 GC 游戏 HUD | `examples/tsfg-counter`、`examples/tsfg-todo`、`examples/tsfg-game-hud` |
| C++ 单元回归（VM + AOT 双模） | `zig build run-tsfg-unit-tests`（`examples/tsfg_unit_tests.cpp`） |
| 核心 tsfg 测试页 | `examples/data/tests/tsfg/test_{dom_mutation,closure_events,signals,timers_raf,fuel_trap,exception_isolation,zero_gc_direct_draw,multiview,reentrant_unicode}.html` |
| 表单与空间导航 | `tests/test_select_keyboard.html`、`tests/test_spatial_nav_grid.html`、`tests/test_host_view.html` |

完整 Case 索引见 [features-index.md](./features-index.md)。

## 相关文档

- [CSS 子集](./css-subset.md)
- [渲染模式](../guide/render-modes.md)
- [Dong 扩展](./extensions.md)
- [环境变量](./env-vars.md)
- [tsfg 脚本引擎重构设计](../developer/design/tsfg-script-engine-refactor.md)
