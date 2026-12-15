# Dong × tsfg 演进方案设计（优先级 1 / 2 / 3）

- **状态**：Completed（P1–P3 里程碑基于 `dong` `dev` `c89268e` 落地；ECP-0013/0014 `tsfg` SDK 升级与验收见 §5）
- **关联仓**：`dong`（本仓）与 `tsfg`（`tcfg/docs/plans/active/2026-12-v1-p2-p3-roadmap/plan.md`）
- **外部引擎范围**：本阶段外部引擎集成仅面向 **Godot 4（4.3+ GDExtension）**。

---

## 0. 总体目标与执行顺序

`dong` 与 `tsfg v1.0.0-rc.3` 已完成统一加载、原生 `.tpkg`、`tsfgc bindgen` 与 0-GC `ScratchByteWriter` 落地。下一阶段按严格顺序分三期推进，每一期均有独立可验收的工程产物与性能门禁：

```mermaid
flowchart LR
    P1["Priority 1: Dong 自举体验与旗舰样板\nDevTools Overlay + VirtualList + tsfg-rpg-hud"]
    P2["Priority 2: tsfg v1.0.0 生产化收口\ntsfg.json/--watch + SDK瘦身/多平台 + 行号栈回溯"]
    P3["Priority 3: 零拷贝 FFI 与 Godot 4 集成\n双向 bindgen + 紧凑 u8[] + dong-godot GDExtension"]
    P1 --> P2 --> P3
```

| 优先级 | 主题 | 主负责仓 | 核心验收标尺 |
|---|---|---|---|
| **Priority 1** | 内置 DevTools Overlay + `@dong/ui` VirtualList + 旗舰游戏 UI Demo | `dong` | `F12` 实时检视 0 崩溃；10,000 项列表 O(viewport) 节点；1,000 帧战斗 HUD `gcDelta == 0` 且 VM === AOT |
| **Priority 2** | `tsfg` P2 生产收口（增量构建/`--watch`、SDK 瘦身与多平台矩阵、源码行号与可观测性） | `tsfg`（`tcfg` + `typescript`） | 轻量 SDK `< 30 MB`；`linux-x64` / `windows-x64` / 移动静态库矩阵；`TsfgTrapInfo` 带真实 `line`/`column`；`v1.0.0` 发布 |
| **Priority 3** | 双向 `tsfgc bindgen` + 紧凑字节数组 + Godot 4 GDExtension 集成 | `tsfg` + `dong` | 导出桩全自动生成；`tsfg_rt_byte_array_data` 真零拷贝；Godot 4.3+ 2D HUD 与 3D 展板可运行插件 |

---

## 1. Priority 1：内置 DevTools Overlay + 虚拟滚动 + 旗舰游戏 UI Demo

### 1.1 目标

用真实高频游戏 UI 场景验证 `dong`（GPU 加速渲染 + Yoga + Slug/MSDF + Overlay）与 `tsfg`（静态 TypeScript + 0-GC Direct Draw + VM/AOT 双模）的端到端能力，同时通过自举 DevTools Overlay 建立引擎内建可视化诊断闭环。

### 1.2 内置 DevTools Overlay（自举 `@dong/ui` + `tsfg`）

#### 架构设计
- **宿主挂载**：复用 `dong_appcore` 的 `dong_overlay_t`（`appcore/include/dong_overlay.h`），通过 `dong_app_config_t::enable_devtools` 或环境变量 `DONG_DEVTOOLS=1` 开启，默认按 `F12` 呼出/收起，并与主 View 共享同一 `dong_context_t`（复用 MSDF/Slug 字体图集，不产生额外图集显存）。
- **只读诊断桥接 API（`include/dong.h` + `dong/src/core/devtools_inspector.{hpp,cpp}`）**：
  ```c
  typedef struct dong_devtools_frame_stats_t {
      float    frame_ms;
      float    layout_ms;
      float    paint_ms;
      float    script_ms;
      uint32_t dom_node_count;
      uint32_t layout_dirty_nodes;
      uint32_t gpu_draw_calls;
      uint32_t gpu_uber_instances;
      uint32_t atlas_pages;
      float    atlas_occupancy;
      uint64_t tsfg_gc_alloc_total;
      uint32_t tsfg_gc_alloc_frame_delta;
      uint64_t tsfg_fuel_used_frame;
      int32_t  tsfg_last_trap_code;
  } dong_devtools_frame_stats_t;

  DONG_API dong_result_t dong_engine_get_devtools_stats(
      const dong_engine_t* engine,
      dong_devtools_frame_stats_t* out_stats);

  // 按坐标拾取目标 View 节点并返回结构化 JSON 树/盒模型/计算样式快照
  DONG_API dong_result_t dong_engine_inspect_node_json(
      dong_engine_t* engine,
      uint64_t node_id,
      char* out_buf,
      size_t out_cap,
      size_t* out_len);

  // 运行期在线覆盖单个内联样式属性（立即触发局部样式与增量布局重算）
  DONG_API dong_result_t dong_engine_devtools_set_inline_style(
      dong_engine_t* engine,
      uint64_t node_id,
      const char* prop,
      const char* value);
  ```
- **前端面板实现（`dong/packages/dong-devtools/`，编译为 `dong_devtools.tbc` 内置或随 `data/devtools/` 分发）**：
  1. **Elements 面板**：鼠标拾取高亮目标 View 的 content / padding / border / margin 盒模型（通过 `DirectDraw` Overlay 零 GC 绘制半透明选框），树视图展开 DOM 节点，右侧实时查看并修改 `ComputedStyle` / 内联样式。
  2. **Perf & GPU 面板**：用 `ScratchByteWriter` Direct Draw 绘制 120 帧滚动折线图（Frame ms、Layout/Paint/Script 耗时、GPU DrawCall / Uber Instance 数、Atlas 占用率）。
  3. **tsfg Script 面板**：实时显示当前模式（VM `.tbc` / AOT `hot-dll`）、每帧 GC 分配增量、累计分配、燃料消耗、最近一次 `dong_tsfg_trap_info_t` 与 `dong_engine_get_last_tsfg_error`，支持一键导出 Chrome Trace JSON。

### 1.3 `@dong/ui` 虚拟滚动列表（`VirtualList`）

#### 设计要点（`dong/packages/dong-ui/src/virtual_list.ts`）
- **核心不变量**：DOM 节点池大小恒定为 `ceil(viewportHeight / minRowHeight) + 2 * overscan`（典型 16–32 个槽位），数据量从 100 扩展至 100,000 时 DOM 节点数与 Yoga 树规模保持常数级 `O(viewport)`。
- **双模式支持**：
  - **固定行高模式（O(1) 定位）**：`firstIndex = floor(scrollTop / rowHeight)`，仅通过 `transform: translateY(y)` 复用池内槽位并执行增量文本/样式 patch，避免反复 `createElement` / `remove`。
  - **变高行模式（Fenwick / 前缀和缓存）**：按估计高度首次布局，测量真实 `offsetHeight` 后增量修正前缀和表，支持聊天气泡与多行战斗日志。
- **类型签名（严格兼容 `tsfg` 静态类型与 `@no_alloc` 热路径）**：
  ```ts
  export interface VirtualListConfig<T> {
    container: DongElement;
    rowHeight: f32;
    overscan: u32;
    createRow: (slotIndex: u32) => DongElement;
    bindRow: (rowEl: DongElement, item: T, itemIndex: u32) => void;
  }

  export class VirtualList<T> {
    setItems(items: T[]): void;
    scrollToIndex(index: u32): void;
    onScroll(scrollTop: f32): void;
    refreshVisible(): void;
    getPoolSize(): u32;
  }
  ```
- **交互细节**：支持鼠标滚轮（遵守 `delta_y > 0` 向下滚动约定）、键盘 `ArrowUp`/`ArrowDown`/`PageUp`/`PageDown`/`Home`/`End` 与焦点保持。

### 1.4 旗舰游戏 UI Demo（`dong/examples/tsfg-rpg-hud/`）

同屏融合 HTML/CSS 复杂交互面板与高帧率 0-GC Direct Draw，作为 `dong` × `tsfg` 的标准展示与性能基准工程：
1. **静态/交互 HTML+CSS 层（`@dong/ui` Signals + `VirtualList`）**：
   - **万格背包面板**：10,000 件物品（品质过滤、关键词搜索、槽位点击高亮、Tooltip 详情），底层由 `VirtualList` 驱动（常驻 `< 40` 个 DOM 槽位）；
   - **聊天 / 战斗日志**：可切换频道的变高虚拟列表；
   - **技能热键栏 & 设置弹窗**：快捷键绑定、主题切换、实时开关 DevTools Overlay。
2. **高频动态层（`@no_alloc @no_gc` `ScratchByteWriter` + `dong_host_flush_scratch`）**：
   - 200+ 同时活跃的屏幕空间伤害飘字、单位头顶血条、技能冷却扇形/进度遮罩、实时小地图与单位点阵；
   - 全部状态存于预分配定长结构数组，每帧只向 `ScratchSpan<u8>` 顺序编码命令并一次零拷贝刷新到宿主渲染器。

### 1.5 Priority 1 验收门禁（DoD）

| 验收项 | 目标门槛 |
|---|---|
| DevTools Overlay | `F12` 呼出/关闭正常，DOM 拾取高亮准确，实时样式修改即刻生效，开启状态下无额外内存泄漏 |
| `VirtualList` 单测 | 10,000 条数据下 `getPoolSize() <= 40`，滚动全区间绑定数据 100% 准确（VM & AOT 双通过） |
| `tsfg-rpg-hud` 0-GC 门禁 | 连续 1,000 帧战斗 HUD 更新 `gcDelta == 0`（VM & AOT） |
| 800×600 渲染一致性 | `tsfg-rpg-hud` 静态帧与动画关键帧 VM `.tbc` === AOT `hot-dll`（`max_rgb_diff == 0`） |
| 性能基线报告 | 输出 1080p 下的 Frame/Layout/Paint/Script P50 & P99 耗时与 DrawCall 统计，归档至 `docs/developer/perf-budget.md` |

---

## 2. Priority 2：`tsfg` P2 生产化收口（迈向 `v1.0.0`）

> 详细跨仓阶段执行单维护在 `tcfg/docs/plans/active/2026-12-v1-p2-p3-roadmap/phases/phase-1-p2-build-sdk-diag.md`，本节锁定 `dong` 消费侧关心的核心能力与接口契约。

### 2.1 项目级增量构建、单次双产物输出与 `--watch`

- **问题**：当前 `dong/packages/dong-ui/tools/compile_tsfg_apps.py` 需由 Python 手动遍历 16 个目标、分别调用两次 `tsfgc` 生成 `.tbc` 与 `hot-dll`、手动比较 mtime。
- **方案**：
  - `tsfgc build --project <tsfg.project.json>` 原生支持多目标 workspace 清单、基于内容哈希的增量编译缓存（`.tsfg-cache/`）与 `.tpkg` 拓扑依赖排序；
  - 新增 `--emit tbc,hot-dll`（或 `tbc,hot-so`），前端与 Core IR 仅解析校验一次，同时产出 VM 字节码与 AOT 原生库，缩短构建时间 40%+；
  - 新增 `tsfgc build --watch --json-events`，增量重编后在 stdout 输出一行 JSON 事件（`{"event":"rebuilt","target":"...","tbc":"...","ms":42}`），`dong` 的 `LiveReloader` 可直接订阅实现无感热更。

### 2.2 SDK 拆包瘦身、多平台矩阵与构建系统原生描述

- **拆包策略**：
  - **`tsfg-sdk-<os>-<arch>`（轻量主包，目标 `< 30 MB`）**：`include/`、`lib/tsfg_runtime.{lib,a}`、`bin/tsfgc`、`bin/tsfg-frontend`、`cmake/tsfgConfig.cmake`、`lib/pkgconfig/tsfg.pc`、`zig/tsfg_sdk.zig`、`sdk-manifest.json`。纯 VM 宿主与普通 CI 只需下载该包。
  - **`tsfg-aot-toolchain-<os>-<arch>`（可选 AOT 扩展包）**：LLVM/LLD 链接器与平台 CRT/SDK 支撑组件；`tsfgc` 在 `--mode hot-dll/hot-so` 时自动探测同级或 `TSFG_AOT_TOOLCHAIN_DIR`。
- **多平台产出矩阵**：
  - 宿主机工具链 + 运行时：`windows-x64`、`linux-x64`、`linux-arm64`、`macos-arm64`；
  - 交叉运行时静态库包（`tsfg-runtime-targets-<ver>.tar.gz`）：`android-arm64`、`ios-arm64`、`ohos-arm64`、`wasm32`（可选）对应的自包含 `libtsfg_runtime.a`；
  - 每次 GitHub Release 自动附带标准 `SHA256SUMS.txt`；`dong/scripts/download_tsfg_sdk.py` 补全 `linux-x64`/`linux-arm64`/`macos-arm64` 锁定校验和并支持 `--with-aot-toolchain`。

### 2.3 调试、源码行号与可观测性闭环

- **`.tbc` 源码行表 & `TsfgTrapInfo` 完备化**：
  - `TSFGR05B` v4（向后兼容 v3）可选附加紧凑调试段（文件名表 + PC→`line:col` 游程编码），`tsfg_engine_get_last_trap_info` 填充真实 `file`、`line`、`column` 与最多 8 层调用栈帧（`TsfgStackFrame`），同时为 AOT 注入轻量帧记录宏/元数据，保证 VM 与 AOT 报错均具备源码定位。
- **可注入日志与统一指标快照**：
  ```c
  typedef void (*TsfgLogCallback)(
      TsfgEngineHandle eng, int32_t level,
      const uint8_t* msg, uint32_t byte_len, void* user_data);

  void tsfg_engine_set_log_callback(
      TsfgEngineHandle eng, TsfgLogCallback cb, void* user_data);

  typedef struct TsfgEngineStats {
      uint64_t gc_alloc_count;
      uint64_t gc_heap_bytes;
      uint64_t gc_collection_count;
      uint64_t scratch_peak_bytes;
      uint32_t loaded_module_count;
      uint64_t total_fuel_consumed;
  } TsfgEngineStats;

  bool tsfg_engine_get_stats(TsfgEngineHandle eng, TsfgEngineStats* out_stats);
  ```
  - `dong` 接入 `tsfg_engine_set_log_callback` 后，脚本内 `console.log/warn/error` 直接汇入 `DONG_LOG_INFO/WARN/ERROR` 并同步进入 Priority 1 的 DevTools Overlay。

### 2.4 Priority 2 验收门禁（DoD）

- `tcfg` 发布 `v1.0.0`（或先发 `v1.0.0-rc.4` 收纳 `88c6114` 修复，再发 `v1.0.0`）；
- `tsfg-sdk-windows-x64` 与 `tsfg-sdk-linux-x64` 均通过 `tsfgc audit --sdk` 与 `sdk-acceptance.test.mjs`；
- `dong` 升级至新 SDK 后，用 `tsfgc build --emit tbc,hot-dll` 替换自定义多遍编译逻辑，脚本 trap 单元测试断言 `line > 0` 与 `column > 0`。

---

## 3. Priority 3：双向 `tsfgc bindgen` + 紧凑字节数组 + Godot 4 集成

### 3.1 双向 `tsfgc bindgen`（Host Imports + Script Exports）

- **现状缺口**：当前 `tsfgc bindgen` 已消灭 `dong` 侧 20 个 `declare function` 导入桩，但 `dong/src/script/script_engine.cpp` 仍手写 `callExport` / `dispatchEvent` / `dispatchTimer` / `dispatchRaf` / `dispatchFrame` / `dispatchFetchComplete` 的 `TsfgVal` 参数数组组装、rooting 和导出名查找。
- **扩展设计**：
  - `tsfgc bindgen --lang cpp --input <contract.ts> --output <gen.hpp> --exports` 同时解析 `export function __dong_*(...)` 签名，生成强类型 C++ 调用器 `ScriptExports`：
    ```cpp
    struct DongScriptExports {
        TsfgEngineHandle eng = nullptr;
        TsfgModuleHandle mod = nullptr;
        uint32_t fn___dong_init = UINT32_MAX;
        uint32_t fn___dong_on_frame = UINT32_MAX;
        // ...

        bool bind(TsfgEngineHandle e, TsfgModuleHandle m);
        int32_t __dong_init(uint32_t defaultViewId);
        void    __dong_on_frame(int32_t viewId, float dtMs);
        void    __dong_on_fetch(uint32_t reqId, int32_t status, bool ok,
                                std::string_view body, std::string_view err);
    };
    ```
  - 内部自动完成 `tsfg::ScopedShadowFrame` 根保护、`tsfg_rt_alloc_string_utf8` 字符串分配、`tsfg_module_call` 派发与返回值解包，彻底消除 `ScriptEngine` 中手写 `TsfgVal args[N]` 样板。
  - 同步支持值类型 `struct` 视图传参（例如 `DongEventInfo` 扁平标量字段），减少多次往返调用（可将 `__dong_set_event_info` + `__dong_on_event` 合并为单次调用）。

### 3.2 `tsfg` 紧凑字节数组（真零拷贝 `tsfg_rt_byte_array_data`）与 `@dong/ui` 批命令升级

- **`tsfg` 运行时改造**：
  - 为 `Array<u8>`（`elem_kind == U8`）提供紧凑连续 `[]u8` 后备存储（替代 16B/元素的 tagged `TsfgVal` 槽位），使 `tsfg_rt_byte_array_data(void* arr_obj, uint32_t* out_len)` 返回有效只读连续 `const uint8_t*` 指针；
  - 内存占用降低 **16×**，宿主侧 `dong_host_flush_cmds` 与 `bindgen` 解码彻底零拷贝（`tsfg_rt_array_copy_u8` 降级为兼容回退）。
- **`@dong/ui` `host.ts` 升级**：
  - 将 `host.ts` 的 DOM/Scene 批命令缓冲迁移为基于紧凑字节缓冲 + 内建 `ByteWriter`（`writeU16LE`/`writeU32LE`/`writeU64LE`/`writeF32LE`/`writeUtf8`），删除 `host.ts` 中 16 路展开 `push(0)` 扩容与逐字节 `sv.byteAt(i)` 循环。

### 3.3 Godot 4 GDExtension 集成（`dong-godot`）

> 外部引擎本阶段聚焦 **Godot 4.3+**，不引入 Unity / Unreal 适配层，确保架构克制、单点打穿。

#### 3.3.1 仓库布局与依赖边界

```text
dong/integrations/godot/
├── SConstruct / CMakeLists.txt      # 构建 libdong_godot.{dll,so,dylib}
├── gdextension/
│   ├── register_types.{hpp,cpp}     # GDExtension 入口注册
│   ├── dong_context_singleton.{hpp,cpp} # 进程级共享 dong_context_t (图集/Slug)
│   ├── dong_filesystem_bridge.{hpp,cpp} # DongFileSystem -> Godot FileAccess (res://, user://)
│   ├── dong_drawlist_renderer.{hpp,cpp} # 消费 DongDrawList -> Godot RenderingServer / CanvasItem
│   ├── dong_rd_renderer.{hpp,cpp}       # (阶段 B) RenderingDevice + SPIR-V Uber 管线
│   ├── dong_view_control.{hpp,cpp}      # Godot 2D Control 节点 (DongViewControl)
│   └── dong_screen_3d.{hpp,cpp}         # Godot 3D 空间展板节点 (DongScreen3D)
└── demo_project/                    # 可直接用 Godot 4.3+ 打开的示例工程
    ├── project.godot
    ├── addons/dong_ui/dong_ui.gdextension
    ├── scenes/hud_2d.tscn           # 2D RPG HUD + tsfg 交互示例
    └── scenes/gallery_3d.tscn       # 3D 空间 HTML 展板 + 射线点击交互示例
```

- **底层链接模型**：链接平台无关的 `dong-core`（`zig build dong-core -Dbackend=none`，内含静态自包含 `tsfg_runtime`、Yoga、Lexbor、FreeType、HarfBuzz、msdfgen）+ `godot-cpp`（4.3+），**零 SDL3 / 零外部 `tsfg_runtime.dll` 依赖**。
- **ABI 版本守卫**：启动时校验 `DONG_API_VERSION` 与 `dong_drawlist_get_abi_version() == DONG_DRAWLIST_ABI_VERSION`（`include/dong_drawlist.h`），不匹配则通过 `UtilityFunctions::push_error` 安全拒绝加载。

#### 3.3.2 渲染管线设计（双阶段递进）

```mermaid
flowchart TD
    G["Godot Main Loop (_process / _draw)"] --> T["dong_engine_tick(engine)"]
    T --> DL["dong_engine_get_drawlist() -> DongDrawList"]
    DL --> A["阶段 A: CanvasItem / RenderingServer 路径\n(立即支持 2D Control 与 3D SubViewport)"]
    DL --> B["阶段 B: RenderingDevice + Slang SPIR-V 路径\n(高密度 Uber Instancing / 零额外 CPU 转换)"]
    A --> Tex["GlyphAtlas / ImageId -> Godot ImageTexture 缓存\n(按 generation 增量脏矩形上传)"]
    B --> RD["RDTexture2D + RDUniformSet -> Direct RenderPass"]
```

- **阶段 A（MVP 优先打通，`CanvasItem` / `RenderingServer`）**：
  - 遍历 `dong_draw_cmd_t`（`include/dong_drawlist.h`）：
    - `DONG_DRAW_CMD_RECT` / `ROUNDED_RECT` → `RenderingServer::canvas_item_add_rect` / 轻量 Godot `ShaderMaterial`（圆角 SDF + 描边）；
    - `DONG_DRAW_CMD_IMAGE` / `TEXT` → 通过 `dong_engine_get_drawlist_texture_info` 同步 MSDF/RGBA 图集页到 Godot `ImageTexture`（仅在图集脏区更新时调用 `ImageTexture::update`），文本使用单段 MSDF `ShaderMaterial` 批量提交字形 quad；
    - `DONG_DRAW_CMD_CLIP_PUSH/POP` → `RenderingServer::canvas_item_set_clip` 子 `RID` 栈；
    - `DONG_DRAW_CMD_LAYER_PUSH/POP` / `GRADIENT` / `SHADOW` → 映射到 Godot `CanvasGroup` / 渐变 & 模糊 Shader。
  - **2D 节点（`DongViewControl : Control`）**：直接挂在任意 `CanvasLayer` 或 `Control` 容器下，自动响应 `NOTIFICATION_RESIZED`（调用 `dong_engine_resize`）与 HiDPI `content_scale_factor`。
  - **3D 节点（`DongScreen3D : Node3D`）**：内部管理 `SubViewport`（挂载 `DongViewControl`）+ `MeshInstance3D`（`QuadMesh` + `StandardMaterial3D` 采样 `ViewportTexture`）+ `Area3D` 碰撞体，支持 3D 射线 UV 坐标换算为 2D 像素坐标并注入 `dong_engine_send_mouse_*`。
- **阶段 B（可选高性能 GPU 路径，`RenderingDevice`）**：
  - 在 Vulkan / D3D12 渲染后端（Forward+ / Mobile）下，利用 `RenderingServer::get_rendering_device()` 直接加载 `dong` 离线预编译的 Slang SPIR-V 字节码，将 `DongDrawList` / 紧凑实例缓冲上传至 `RDStorageBuffer`，以单一 Uber Instancing Pass 绘制到 `Texture2DRD`，实现与 `dong` 原生 GPU 后端一致的高密度吞吐。

#### 3.3.3 输入、资源与 GDScript / tsfg 双向互操作

- **输入桥接**：
  - `_gui_input(Ref<InputEvent>)` 精准转换：
    - `InputEventMouseMotion` → `dong_engine_send_mouse_move`；
    - `InputEventMouseButton`（左/中/右与滚轮 `MOUSE_BUTTON_WHEEL_UP/DOWN`）→ `dong_engine_send_mouse_button` / `dong_engine_send_mouse_wheel`（注意转换滚轮方向：`WHEEL_DOWN` 为正 `delta_y > 0`）；
    - `InputEventKey` → 映射 `godot::Key` 到平台无关 `dong_key_code_t` 调用 `dong_engine_send_key`，可打印字符调用 `dong_engine_send_text`。
  - **事件消费判定**：先调用 Dong 命中测试（透明区域放行给下层 Godot 3D 场景/UI），非透明命中时调用 `accept_event()`。
- **文件系统与资源桥接**：
  - 实现 `DongFileSystem` 注入接口，直接通过 `godot::FileAccess::open()` 读取 `res://`（含打包 `.pck` 资源！）与 `user://` 下的 HTML、CSS、字体、图片与 `.tbc` 模块，无需将 UI 资源散落在 `.pck` 外部。
- **GDScript API（暴露在 `DongViewControl` 与 `DongScreen3D`）**：
  ```gdscript
  @onready var hud: DongViewControl = $DongViewControl

  func _ready() -> void:
      hud.load_html_file("res://ui/tsfg-rpg-hud/index.html")
      hud.load_tsfg_module("res://ui/tsfg-rpg-hud/rpg_hud.tbc") # 或 AOT .dll/.so
      hud.tsfg_event.connect(_on_ui_event)

  func on_player_damaged(hp: int, max_hp: int) -> void:
      hud.call_tsfg("setPlayerHealth", [hp, max_hp])

  func _on_ui_event(event_name: String, payload: Variant) -> void:
      if event_name == "use_skill":
          cast_skill(int(payload))
  ```
  - 同时支持**多 View 共享脚本**：`DongViewControl.share_script_from(other_view, "minimap")` 底层调用 `dong_engine_create_shared_script`，让 Godot 中的 2D HUD 与多个 3D 终端屏幕共享同一份 `tsfg` 响应式状态。

### 3.4 Priority 3 验收门禁（DoD）

| 验收项 | 目标门槛 |
|---|---|
| 双向 `tsfgc bindgen` | `dong` 所有 `__dong_*` 导出调用改为生成代码，无手写 `TsfgVal args[]` 组装；C++/C 单测全绿 |
| 紧凑字节数组零拷贝 | `tsfg_rt_byte_array_data` 返回非空指针；`dong_host_flush_cmds` 零二次拷贝；`host.ts` 无 16 路 `push(0)` 与 `byteAt` 循环 |
| Godot 4.3+ 编译与加载 | Windows x64（及 Linux x64）成功编译 `libdong_godot`，在 Godot 4.3+ 编辑器与导出 `.pck` 运行时无错误加载 |
| Godot 2D + 3D 交互验收 | `hud_2d.tscn`（点击、输入、滚轮、GDScript↔tsfg 双向调用）与 `gallery_3d.tscn`（3D 射线点击交互、多屏共享脚本）实测通过，无内存/纹理句柄泄漏 |

---

## 4. 风险与边界控制

1. **核心与引擎解耦**：Godot 集成严禁反向污染 `dong-core` 或 `tsfg_runtime`；所有 Godot 类型与 `godot-cpp` 头文件严格隔离在 `dong/integrations/godot/` 内。
2. **ABI 演进兼容**：`tsfg` 的 `TSFGR05B` 行号调试段必须设计为向后兼容的可选段（v3 字节码可继续加载运行）；`DongDrawList` 若新增字段需遵循 `dong_drawlist.h` 的 `DONG_DRAWLIST_ABI_VERSION` 门禁。
3. **验证先于优化**：Godot 集成先打通阶段 A（`CanvasItem`/`RenderingServer`）完成全功能交互与 `.pck` 打包闭环，再依据实测 Profile 决定阶段 B（`RenderingDevice` SPIR-V Uber Pass）的投入范围。

---

## 5. ECP-0013 / ECP-0014 `tsfg` SDK 升级与验收记录

在完成 Priority 1–3 里程碑（`c89268e`）后，已将 `dong` 集成升级至包含 **ECP-0013 / ECP-0014** 生产能力的拆包 `tsfg` Binary SDK（主包 `third_party/tsfg_sdk/` + 可选 AOT 工具链扩展包 `third_party/tsfg-aot-toolchain-<platform>/`）：

- **构建与打包管线**：
  - `dong/build.zig` 新增 `-Dtsfg-aot-profile=<dev-hotreload|release-patchable|release-lto>`（默认 `release-patchable`），并完善 `-Dbackend=none` 原生桌面无头纯 Zig `tsfg-ui`、`run-core-unit-tests` 与 `run-tsfg-unit-tests` 步骤；
  - `dong/scripts/download_tsfg_sdk.py` 支持 `--local-aot-zip` / `TSFG_SDK_LOCAL_AOT_ZIP` 拆包校验安装；
  - `dong/packages/dong-ui/tools/compile_tsfg_apps.py` 支持 `--aot-profile` 与确定性签名 `.tpak` 补丁夹具编译验签（`tsfgc keygen` / `pack-patch` / `verify-patch`，补丁模块采用外科手术式导出且不注入 `@dong/ui` 内部 `__dong_*` 桩）。
- **核心运行时与 C ABI（`include/dong.h` 保持 `DONG_API_VERSION 3` 向后兼容）**：
  - **签名 `.tpak` 生产热更与回滚**：`dong_engine_set_tsfg_tpak_public_key`、`dong_engine_set_tsfg_tpak_base_hash`、`dong_engine_mount_tsfg_tpak`、`dong_engine_mount_tsfg_tpak_file`、`dong_engine_rollback_tsfg_tpak`、`dong_engine_get_tsfg_tpak_status`，自动绑定 AOT `release-patchable` 及 VM `.tbc` `PatchRedirectTable`；
  - **帧末静默批量热更（Quiescent Batch Hot-Reload）**：`dong_engine_has_pending_tsfg_hot_reload`、`dong_engine_commit_pending_tsfg_hot_reload`、`dong_engine_discard_pending_tsfg_hot_reload`，并接入 `EngineView` 帧末 O(1) 原子快路径；
  - **混合层级与确定性数学**：端到端验证 `@interpreted` AOT↔VM 跨层调用与纯软件 0-ULP IEEE-754 `Math.*` 双模逐位一致；
  - **宿主分配器委托**：`dong_engine_set_tsfg_allocator`（延迟注册 `dong_host_*` 回调以保证脚本加载前零开销切换，全生命周期 0 泄漏）。
- **无头全量验证结果（Linux x64 `-Dbackend=none`）**：
  - `zig build tsfg-bindgen -Dbackend=none`：PASS；
  - `zig build tsfg-ui -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable -Dbackend=none`：全部 18 个 UI / 测试目标（含 `test_mixed_tier_tpak` `.tbc` / `.so` / `.pubkey` / `_v2.tpak` / `_v3.tpak`）PASS；
  - `zig build dong-core -Dbackend=none`：PASS；
  - `zig build run-core-unit-tests -Dbackend=none`：**43/43 PASS**（CSS/Anim 11、Layout/Render 13、Core/HitTester 19）；
  - `zig build run-tsfg-unit-tests -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable -Dbackend=none`：**34/34 PASS**（VM 17 + AOT `release-patchable` 17，含混合层级 `@interpreted` + 0-ULP 确定性数学、签名 `.tpak` 验签/挂载/防降级/回滚、自定义分配器 0 泄漏与帧末静默热更）。

