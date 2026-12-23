> [!NOTE]
> **Historical Design Record**: This pre-Wave-2 design document references `tsfg_cmd_protocol.h`, which has been deleted and replaced by the zero-marshal C11/C++20 contract [dong_tsfg_abi.h](../../../dong/include/dong_tsfg_abi.h) and [js-api.md](../../reference/js-api.md).

# 脚本引擎重构设计：全面切换至 tsfg（单一引擎架构）

> 状态：Design v3 (RC3 Upgrade) / 2026-12-10
> 目标基线：`main` (`fd9e324`) → 新分支 `feature/tsfg`
> 目标 SDK：[tsfg v1.0.0-rc.3](https://github.com/xuelongling/tsfg/releases/tag/v1.0.0-rc.3)（Zero-Node Native Binary SDK，`ABI v1`）

---

## 1. 背景与终态目标

Dong 定位为面向游戏编辑器、2D/3D HUD 与世界空间 UI 的嵌入式 GPU 渲染引擎（见 [`docs/overview/positioning.md`](../../overview/positioning.md)）。此前仓库在两个阶段分别尝试过两类脚本方案：

1. **QuickJS（`main` 分支 `fd9e324`）**：解释执行动态 JS，易嵌入但运行期吞吐低（大型 UI diff 易掉帧）、无静态类型与零分配门禁，且绑定层与 `JSValue` 深度耦合（约 9,800 行 C++）。
2. **Porffor（`origin/release/v2` 分支 `f311880`）**：实验性 JS→C AOT 编译，消除了运行期 `eval`，但缺失词法闭包、类继承与容器标准库，构建链路强依赖 Node.js 生成并修补 C 源码，缺乏字节码快速热更新与源码级 DAP 调试。

本次重构将 Dong 脚本层一步收敛为 **仅支持 `tsfg` 一套静态 TypeScript 游戏脚本引擎**，终态达成以下目标：

- **单一脚本底座**：彻底移除 QuickJS 源码、CMake/Zig 构建目标、`JSValue` 绑定层及 React/Preact Node 构建链；不保留双引擎宏开关，不维护运行时 JS 字符串 `eval` 兼容层。
- **构建期自动拉取 Binary SDK**：对标现有 DXC 自动拉取机制，新增 `dong/scripts/download_tsfg_sdk.py`，在 `zig build` 阶段按平台自动从 `xuelongling/tsfg` GitHub Releases 下载预编译 Binary SDK、校验 SHA-256 与 `sdk-manifest.json` 并落盘至 `dong/third_party/tsfg_sdk/`。
- **单文件自包含运行时链接**：`dong.dll` / `libdong.so` 静态链接 `tsfg_runtime.lib` / `libtsfg_runtime.a`（纯 Zig 运行时，零编译器/LLVM/Node 依赖），宿主接入方无需额外部署脚本引擎动态库。
- **VM 开发热更与 AOT 原生发布同源等价**：同一份 `.ts` UI 代码在开发态编译为 `.tbc` 字节码（支持 `tsfgc service --watch` 函数级热更新、VS Code `tsfgc lsp` 与 `tsfgc dap` 源码调试），在发布态可编译为 `-O2` 原生 AOT 动态库（`VM === AOT` 逐位语义一致）。
- **零 GC 高频渲染通道**：利用 `tsfg` 的 `withScratch` / `ScratchSpan<T>`、`Vec2f..Mat4f` 与 `ByteWriter` 二进制游标，打通 DOM 批量变更、Scene Graph 与 Direct Draw 的帧内零 `GenGc` 分配通道。

---

## 2. 分支选择与资产复用策略

### 2.1 分支拓扑现状

```text
dev-next (c0432f3) ──► dev_next (530ff3b) ──► main / release/v1 (fd9e324)
                                                      │
                                                 54 commits
                                                      ▼
                                             release/v2 (f311880) ──► feature/porffor (42527f4)
```

- `main` (`fd9e324`) 已包含全部最新渲染与构建底座：Zig 0.16、`in-dreaming/gpu` 后端、Slug 矢量字体管线与共享 GTC 压缩管线。
- `origin/release/v2` (`f311880`) 基于 `main` (`fd9e324`) 推进，非脚本层代码与 `main` 完全一致；其核心工程沉淀是将原本耦合在 QuickJS `JSValue` 上的 DOM / CSS / Layout / Event / Timer / Dialog / SceneGraph / TextLayout / DirectDraw 操作提炼成了约 2,500 行基于 `uint64_t node_id` 的纯 C++ 扁平宿主层（`js_bindings_porffor.{hpp,cpp}`、`js_scene_porffor.{hpp,cpp}`、`js_text_layout_porffor.{hpp,cpp}`），同时也混入了 Porffor 子模块、`.porf` 模板编译器及受限于“无闭包”而改写的测试文件。

### 2.2 切分支动作

**以 `main` (`fd9e324`) 为起点新建 `feature/tsfg` 分支**，保持仓库树、示例与回归集干净（零 Porffor 子模块与 `.porf` 遗留物），同时定向提取 `origin/release/v2` 中与具体脚本引擎无关的 `uint64_t node_id` C++ 宿主实现作为 `ScriptHostBridge` 初始骨架：

```bash
git checkout -b feature/tsfg main
```

提取复用的纯 C++ 资产映射如下：

| `origin/release/v2` 源文件 | `feature/tsfg` 目标文件 | 复用与改造内容 |
| :--- | :--- | :--- |
| `dong/src/script/porffor/js_bindings_porffor.{hpp,cpp}` | `dong/src/script/script_host_bridge.{hpp,cpp}` | 保留 `node_by_id_` / `id_by_node_ptr_` 双向表、DOM 查询与增删改、样式与 `classList`、几何测量、表单/选区/剪贴板/Dialog 接口；将基于字符串导出名的 `NamedListener` 升级为面向 `tsfg` 闭包表的整型 `listener_id` 路由 |
| `dong/src/script/porffor/js_scene_porffor.{hpp,cpp}` | `dong/src/script/script_host_scene.{hpp,cpp}` | 保留 Scene Graph 节点增删改查；新增二进制批处理入口，免除高频属性更新时的 JSON 字符串拼接 |
| `dong/src/script/porffor/js_text_layout_porffor.{hpp,cpp}` | `dong/src/script/script_host_overlay.{hpp,cpp}` | 保留 `textLayout` 排版测量与 `OverlayDraw` Direct Draw（`drawRect` / `drawCircle` / `renderText` / `clearOverlay`），补充结构化定宽参数直传接口 |

---

## 3. 构建系统与 `download_tsfg_sdk.py` 设计

### 3.1 SDK 版本与目录约定

默认锁定 `tsfg` Release 版本与校验常量，统一配置于 `dong/scripts/download_tsfg_sdk.py` 与 `dong/build.zig`：

| 配置项 | 值 | 说明 |
| :--- | :--- | :--- |
| GitHub 仓库 | `xuelongling/tsfg` | 官方 Binary SDK 发布源 |
| 默认 Tag | `v1.0.0-rc.1` | 可通过 `--version` 或 `build.env` 中 `TSFG_SDK_VERSION` 升级 |
| Windows x64 资产名 | `tsfg-windows-x64-sdk.zip` | 大小 `197,792,020` 字节，SHA-256: `ff8d9acad53e1ef5a09a4172134c156905fb626c1828d0794b36e4279e86cb1f` |
| Windows x64 清单摘要 | `76b6c7040f7f0357899c775be740b78ade274641e244a552d7a73439af7150ea` | 解压后 `sdk-manifest.json` 的规范化 SHA-256 |
| Linux x64 资产名 | `tsfg-linux-x64-sdk.tar.gz` | `x86-64-v2` / `GLIBC <= 2.36` 自包含发行包 |
| 本地默认安装目录 | `dong/third_party/tsfg_sdk` | 列入 `.gitignore`；也可由 `build.env` 的 `TSFG_SDK_PATH` 指向外部已解压目录 |

解压后的标准目录布局（由 `download_tsfg_sdk.py` 归一化顶层目录后落盘）：

```text
dong/third_party/tsfg_sdk/
├── .installed.stamp             # 记录已校验通过的 tag + archive_sha256 + manifest_sha256
├── sdk-manifest.json            # SDK 全文件 SHA-256 清单
├── bin/
│   ├── tsfgc(.exe)              # 原生 Zig 0.16 主控编译器 CLI（零 Node.js）
│   ├── tsfg-frontend(.exe)      # Go TypeScript 7.0.2 前端守护进程
│   ├── tsfg_core_ir.dll / libtsfg_core_ir.so
│   ├── tsfg-runtime(.exe)       # 独立运行时 CLI
│   └── tsfg_runtime.dll         # 动态库（仅动态链接模式或调试工具使用）
├── lib/
│   ├── tsfg_runtime.lib / libtsfg_runtime.a   # Dong 核心静态链接目标
│   └── tsfg_runtime.dll.lib
├── include/
│   └── tsfg_runtime.h           # 唯一公开运行时 C-ABI 头文件（TSFG_RUNTIME_ABI_VERSION = 1u）
└── stdlib/
    └── tsfg-prelude.d.ts        # 内置标量、ScratchArena、Vec2f..Mat4f、ByteReader/Writer 声明
```

### 3.2 `dong/scripts/download_tsfg_sdk.py` 规格

脚本对标 ``dong/scripts/download_dxc.py`` (removed legacy reference `../../../dong/scripts/download_dxc.py`)，使用 Python 3 标准库实现（零第三方 pip 依赖）：

```bash
python scripts/download_tsfg_sdk.py \
  [--version v1.0.0-rc.1] \
  [--platform windows-x64|linux-x64] \
  [--output third_party/tsfg_sdk] \
  [--sha256 <expected_hex>] \
  [--verify-only] \
  [--force]
```

**执行与校验状态机**：
1. **快速幂等检查**：若 `<output>/.installed.stamp` 存在，读取其中的 `version` 与 `archive_sha256` 匹配目标版本，且关键文件（`bin/tsfgc(.exe)`、`include/tsfg_runtime.h`、`lib/tsfg_runtime.lib` 或 `lib/libtsfg_runtime.a`、`stdlib/tsfg-prelude.d.ts`）齐全，直接以退出码 `0` 返回（耗时 < 10 ms）。
2. **下载与归档校验**：按 `https://github.com/xuelongling/tsfg/releases/download/<version>/<asset>` 流式下载至系统临时目录（支持 `GITHUB_TOKEN` 请求头与 `TSFG_SDK_MIRROR_BASE` 内网镜像前缀），计算整个压缩包 SHA-256 并与锁定字典比对；不匹配立即删除临时文件并以非零退出码终止。
3. **原子解压与目录展平**：先解压至同卷临时目录 `<output>.tmp.<pid>`；若压缩包内含单层根目录（如 `tsfg-windows-x64-sdk/`），自动将其子节点提升至根目录；根据 `sdk-manifest.json` 校验核心二进制与静态库文件哈希（Linux 下恢复 `bin/*` 可执行权限 `0755`）。
4. **原子激活**：移除旧 `<output>`，将 `<output>.tmp.<pid>` 原子重命名为 `<output>`，最后写入 `.installed.stamp`。

### 3.3 `dong/build.zig` 与 `dong/CMakeLists.txt` 改造

#### 1. `build.env` 配置扩展
在 `build.env.example` / `BuildConfig` 中新增：
- `TSFG_SDK_PATH=`（可选；留空时默认使用 `third_party/tsfg_sdk` 并触发自动下载）
- `TSFG_SDK_VERSION=v1.0.0-rc.1`（可选；覆盖默认 SDK 标签）

#### 2. `dong/build.zig` 依赖图替换
- **新增 `ensureTsfgSdk(b, platform, &config)`**：
  - 检查 `<tsfg_sdk_path>/.installed.stamp` 与 `<tsfg_sdk_path>/include/tsfg_runtime.h`；
  - 若缺失且未显式锁定离线外部 `TSFG_SDK_PATH`，创建 `b.addSystemCommand(&.{ python_cmd, "scripts/download_tsfg_sdk.py", "--version", config.tsfg_sdk_version, "--output", tsfg_sdk_dir })`；
  - 将 `cmake_config.step`、`dong_core.step` 与 `tsfg_modules_step` 挂载至该下载 step 之后。
- **彻底移除旧脚本构建链路**：
  - 删除 `buildQuickJS()`、`quickjs` step、`buildReactBundles()`、`react` step、`buildPreactBundles()`、`preact` step；
  - 删除 `dong_core` 与 `sdl_backend` 中的 `third_party/quickjs` include 路径。
- **新增 `zig build tsfg-ui`（构建 `@dong/ui` 标准包与示例脚本）**：
  - 调用 `<tsfg_sdk_path>/bin/tsfgc(.exe) build packages/dong-ui --out zig-out/share/dong` 生成 `dong_ui.tpkg` + `dong_ui.d.ts`；
  - 编译 `examples/tsfg-*` 及测试脚本目录至 `zig-out/bin/data/` 下的 `.tbc` + `.tmeta`（传入 `-Dtsfg-aot=true` 时追加 `--aot --mode dll` 生成原生动态库）。

#### 3. CRT 兼容性与静态链接规则（`dong/CMakeLists.txt` & `buildDongCore`）
`tsfg` Windows 运行时静态库 `tsfg_runtime.lib` 在构建时设置 `link_libc = null`，仅直接调用 Win32 `kernel32.lib` 与 `ntdll.lib` 原语，不携带 `/MT` 或 `/MD` MSVC CRT 符号，因此与 `dong/CMakeLists.txt` 的 `MultiThreadedDLL (/MD)` 完全兼容，零链接冲突：

```cmake
# dong/CMakeLists.txt — 替换原 quickjs IMPORTED 目标
set(TSFG_SDK_PATH "${CMAKE_SOURCE_DIR}/third_party/tsfg_sdk" CACHE PATH "Path to unpacked tsfg Binary SDK")

add_library(tsfg_runtime STATIC IMPORTED GLOBAL)
if(WIN32)
    set_target_properties(tsfg_runtime PROPERTIES
        IMPORTED_LOCATION "${TSFG_SDK_PATH}/lib/tsfg_runtime.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${TSFG_SDK_PATH}/include"
        INTERFACE_LINK_LIBRARIES "kernel32;ntdll;bcrypt"
    )
else()
    set_target_properties(tsfg_runtime PROPERTIES
        IMPORTED_LOCATION "${TSFG_SDK_PATH}/lib/libtsfg_runtime.a"
        INTERFACE_INCLUDE_DIRECTORIES "${TSFG_SDK_PATH}/include"
        INTERFACE_LINK_LIBRARIES "pthread;m;dl"
    )
endif()
```

#### 4. 跨平台（macOS / 移动端 ARM64）构建边界
- **Windows x64 / Linux x64**：开发编译（`tsfgc`）与运行期（`tsfg_runtime` VM + AOT DLL）全功能由 `download_tsfg_sdk.py` 拉取的 Binary SDK 直接提供。
- **macOS / Android / iOS / HarmonyOS（`libs-only` 交叉编译模式）**：UI `.ts` 源码在 Win/Linux 构建机由 `tsfgc` 预编译为平台无关 `.tbc` 字节码；目标平台的 `libtsfg_runtime.a` 由 Zig 0.16 直接交叉编译 `tsfg` 纯 Zig 运行时源码产出，加载同一份 `.tbc` 在预解码 + 超级指令融合 VM 中运行。

---

## 4. 代码树重构清单

### 4.1 待删除的旧模块与目录

| 路径 | 处置 | 说明 |
| :--- | :--- | :--- |
| `dong/third_party/quickjs/` | 删除 | QuickJS C 源码与测试集（~109,000 行） |
| `dong/third_party/quickjs_make/` | 删除 | QuickJS CMake 包装与 Windows 兼容头 |
| `dong/src/script/quickjs_compat.h` | 删除 | QuickJS C++20 头文件兼容包装 |
| `dong/src/script/module_loader.{hpp,cpp}` | 删除 | QuickJS 运行时 ES Module 文件加载器 |
| `dong/src/script/js_bindings.cpp` | 删除 | QuickJS 全局/Document/Event/Timer `JSValue` 绑定（5,597 行） |
| `dong/src/script/js_node_bindings.{hpp,cpp}` | 删除 | QuickJS Element/Node 原型链绑定（2,073 行） |
| `dong/src/script/js_observer_bindings.{hpp,cpp}` | 删除 | QuickJS Mutation/Resize/IntersectionObserver 绑定 |
| `dong/src/script/js_clipboard_bindings.{hpp,cpp}` | 删除 | QuickJS `navigator.clipboard` Promise 绑定 |
| `dong/src/script/js_selection_bindings.{hpp,cpp}` | 删除 | QuickJS Selection / Range 绑定 |
| `dong/src/script/js_fetch_bindings.{hpp,cpp}` | 删除 | QuickJS `fetch()` Promise 绑定 |
| `dong/src/script/js_scene_bindings.cpp` | 删除 | QuickJS Scene Graph 绑定 |
| `dong/src/script/js_text_layout_bindings.cpp` | 删除 | QuickJS TextLayout / DirectDraw 绑定 |
| `dong/examples/react-*` / `dong/examples/preact-*` | 删除 | 旧动态 JS 框架示例与 Node 打包产物（由 `examples/tsfg-*` 替代） |

### 4.2 新增与重构后的目录结构

```text
dong/
├── scripts/
│   └── download_tsfg_sdk.py              # 自动下载、校验、解压 tsfg Binary SDK
├── packages/
│   └── dong-ui/                          # 官方 TypeScript UI 标准包（构建产出 dong_ui.tpkg）
│       ├── tsfg.project.json
│       ├── tsconfig.json
│       └── src/
│           ├── index.ts                  # 统一导出入口
│           ├── host.ts                   # 底层宿主桥接句柄与二进制命令编码器
│           ├── dom.ts                    # NodeHandle / Element / Style / ClassList 强类型封装
│           ├── events.ts                 # 闭包监听器注册表（listenerId -> (ev: UiEvent) => void）
│           ├── signals.ts                # Signal<T> / Computed<T> 细粒度 DOM 响应式绑定
│           ├── scene.ts                  # Scene Graph 高密度 HUD API
│           └── direct_draw.ts            # Vec2f/Vec4f + ByteWriter 零 GC Direct Draw 批处理 API
├── src/
│   └── script/
│       ├── script_engine.hpp             # 唯一脚本引擎类（持有 TsfgEngineHandle）
│       ├── script_engine.cpp             # 引擎生命周期、Fuel 预算重置、Trap/异常捕获、模块调度
│       ├── script_host_bridge.hpp        # 纯 C++ nodeId 宿主服务层（供 EngineView 与回调调用）
│       ├── script_host_bridge.cpp        # DOM / CSS / Event / Timer / rAF / Platform 实现
│       ├── script_host_scene.hpp         # Scene Graph 纯 C++ 服务接口
│       ├── script_host_scene.cpp
│       ├── script_host_overlay.hpp       # TextLayout 与 Direct Draw 纯 C++ 服务接口
│       ├── script_host_overlay.cpp
│       ├── tsfg_module_slot.hpp          # .tbc 字节码模块与 AOT .dll/.so 模块统一封装
│       ├── tsfg_module_slot.cpp
│       ├── tsfg_host_callbacks.hpp       # TsfgHotNativeFn 宿主闭包注册与 UTF-8 StringView 转换
│       ├── tsfg_host_callbacks.cpp
│       ├── tsfg_cmd_protocol.h           # TS <-> C++ 共享二进制批处理操作码与字节布局常量
│       ├── tsfg_cmd_decoder.hpp          # ByteWriter 批量命令流解码执行器
│       └── tsfg_cmd_decoder.cpp
└── examples/
    ├── tsfg-counter/                     # 对标原 counter 示例（Signal + 闭包事件）
    ├── tsfg-todo/                        # 对标原 todo-classic 示例（组件化列表 + 过滤 + 键盘输入）
    └── tsfg-game-hud/                    # 对标原 game-ui + Direct Draw 零 GC 伤害飘字/小地图示例
```

---

## 5. 运行时架构与双向互操作协议

### 5.1 整体分层与多 View 模型

```mermaid
flowchart TD
    EV1["EngineView A (Main HUD)"] --> HB1["ScriptHostBridge (view_id = 1)"]
    EV2["EngineView B (Inventory Panel)"] --> HB2["ScriptHostBridge (view_id = 2)"]
    HB1 --> SE["dong::script::ScriptEngine (共享或独立 TsfgEngineHandle)"]
    HB2 --> SE
    SE -->|"Host -> TS (导出闭包 / AOT tsfg_hot_export_*)"| MOD["TsfgModuleSlot (.tbc VM 或 AOT .dll)"]
    MOD -->|"TS -> Host 通道 1: TsfgHotNativeFn 原生闭包"| CB["tsfg_host_callbacks (同步查询 / 测量 / 监听注册)"]
    MOD -->|"TS -> Host 通道 2: Span<u8> + ByteWriter"| DEC["tsfg_cmd_decoder (零 GC 批量 DOM / Scene / DirectDraw)"]
    CB --> HB1
    CB --> HB2
    DEC --> HB1
    DEC --> HB2
```

- **单 View 模式**：`EngineView` 独占一个 `ScriptEngine`（内部调用 `tsfg_engine_create(heap_bytes, arena_bytes, 1)`，默认 `16 MiB` 受管堆 + `1 MiB` `ValueArena`）。
- **多 View 共享模式（`dong_engine_create_shared_script`）**：多个 `EngineView` 共用同一个 `ScriptEngine*`（同一 `TsfgEngineHandle`），每个 `EngineView` 在 `ScriptEngine` 内注册唯一 `uint32_t view_id` 与对应的 `ScriptHostBridge*`。TS 侧可通过 `dong.getView(name)` 获取目标 `viewId` 并跨屏操作 DOM 或共享业务状态。

### 5.2 燃料预算（Semantic Fuel）、Trap 与异常隔离

每次从 C++ 进入 TS 模块执行前，统一重置确定性预算并在退出时按严格顺序排障，杜绝脚本异常污染宿主渲染帧：

```cpp
bool ScriptEngine::invokeClosure(const TsfgVal& closure_val,
                                 const TsfgVal* argv,
                                 uint32_t argc,
                                 TsfgVal* out_ret) {
    if (!engine_ || closure_val.tag != TSFG_TAG_CLOSURE || closure_val.payload == 0) {
        return false;
    }
    tsfg_rt_reset_call(engine_, call_fuel_budget_, call_max_depth_);

    TsfgVal ret = {TSFG_TAG_UNDEFINED, 0, 0, 0};
    int32_t rc = tsfg_rt_call_hot(engine_, closure_val.aux,
                                  reinterpret_cast<void*>(closure_val.payload),
                                  argv, argc, &ret);

    int32_t trap = tsfg_rt_get_trap(engine_);
    if (trap != TSFG_TRAP_NONE) {
        DONG_LOG_ERROR("[tsfg] Runtime trap code=%d during script dispatch (rc=%d)", trap, rc);
        return false;
    }
    if (tsfg_rt_has_exc(engine_)) {
        TsfgVal exc = tsfg_rt_take_exc(engine_);
        std::string msg = valToUtf8String(exc);
        DONG_LOG_ERROR("[tsfg] Uncaught managed exception: %s", msg.c_str());
        return false;
    }
    if (out_ret) {
        *out_ret = ret;
    }
    return rc == 0;
}
```

- 默认单次调用预算：`call_fuel_budget_ = 500,000`、`call_max_depth_ = 64`（可通过环境变量 `DONG_TSFG_FUEL` 与 `DONG_TSFG_MAX_DEPTH` 覆盖；旧 `DONG_SCRIPT_TIMEOUT_MS` 废弃）。
- **移动 GC 安全铁律**：C++ 侧持久数据结构（`ScriptHostBridge`、事件表、定时器表）**仅存储无指针整数句柄**（`view_id`、`node_id`、`listener_id`、`timer_id`、`module_id`）。在单次 `TsfgHotNativeFn` 回调内部若需连续分配多个受管对象（如构造 `TsfgVal` 数组或字符串），必须压入栈上 `TsfgAotShadowFrame` 注册根指针，并在返回前成对弹出。

### 5.3 `Host ↔ TS` 双向绑定协议（基于 `tsfg v1.0.0-rc.1` `ABI v1`）

#### 1. 模块引导握手（消除 `eval_i32` 参数限制，兼容 VM 与 AOT）
在 `tsfg v1.0.0-rc.1` 中：
- **VM（`.tbc`）模式**：宿主通过 `tsfg_engine_load_module` 加载字节码模块，或挂载至引擎 `HotReloadRuntime`（支持运行期热替换 `FunctionCell`）；
- **AOT（`.dll` / `.so`）模式**：宿主动态加载模块，调用 `tsfg_hot_bind_host_api` 绑定宿主函数表，通过导出的 `tsfg_hot_export_<name>(eng, nullptr, args, argc, &out)` 直接执行原生机器码。

模块统一通过 `@dong/ui` 提供的 `registerApp()` 接入宿主：
1. 宿主在模块加载后注入一个包含原生闭包的宿主句柄数组（由 `tsfg_rt_register_dynamic_hot_fn` + `tsfg_rt_alloc_closure` 创建，VM 与 AOT 均通过统一闭包调用指令直达 C++ `TsfgHotNativeFn`）；
2. TS 模块完成顶层状态初始化，并向宿主注册生命周期分发闭包（`onEvent`、`onFrame`、`onTimer`、`onFetchDone`）及共享命令缓冲区 ` cmdBuf: u8[]`。

#### 2. 通道一：同步查询与控制回调（`TsfgHotNativeFn`）
用于需要即时返回值的低频/按需操作，字符串跨越边界时统一使用 `tsfg_rt_string_to_strict_view` 读取零拷贝 UTF-8 `TsfgStringView`：

| 类别 | 宿主原生函数 | 参数签名（TS 视角） | 返回值 |
| :--- | :--- | :--- | :--- |
| **视图与查询** | `host_get_view` | `(name: string)` | `u32` (`viewId`, 0 表示不存在) |
| | `host_get_by_id` | `(viewId: u32, id: string)` | `u64` (`nodeId`, 0 表示未命中) |
| | `host_query_selector` | `(viewId: u32, rootId: u64, sel: string)` | `u64` (`nodeId`) |
| | `host_query_selector_all` | `(viewId: u32, rootId: u64, sel: string, outIds: u64[])` | `u32` (命中数量) |
| **树结构创建** | `host_create_element` | `(viewId: u32, tag: string)` | `u64` (`nodeId`) |
| | `host_create_text` | `(viewId: u32, text: string)` | `u64` (`nodeId`) |
| | `host_clone_node` | `(viewId: u32, nodeId: u64, deep: bool)` | `u64` (`nodeId`) |
| **属性与状态读取** | `host_get_str_prop` | `(viewId: u32, nodeId: u64, propKind: u32, key: string)` | `string` (`textContent`/`value`/`attr`/`style`/`computedStyle`) |
| | `host_get_bool_prop` | `(viewId: u32, nodeId: u64, propKind: u32, key: string)` | `bool` (`checked`/`disabled`/`classContains`/`matches`/`dialogOpen`) |
| | `host_get_metric` | `(viewId: u32, nodeId: u64, metricId: u32)` | `f64` (`rect.x/y/w/h`、`clientWidth`、`scrollTop` 等) |
| **事件与定时器** | `host_listen` | `(viewId: u32, nodeId: u64, eventType: string, listenerId: u32)` | `void` |
| | `host_unlisten` | `(viewId: u32, nodeId: u64, eventType: string, listenerId: u32)` | `void` |
| | `host_timer_set` | `(viewId: u32, timerId: u32, delayMs: f64, repeat: bool)` | `void` |
| | `host_timer_clear` | `(viewId: u32, timerId: u32)` | `void` |
| | `host_raf_request` | `(viewId: u32, rafId: u32)` | `void` |
| **排版与平台** | `host_measure_text` | `(viewId: u32, text: string, fontSize: f32, maxWidth: f32)` | `Vec2f` (`width`, `height`) |
| | `host_scene_add` | `(viewId: u32, kind: u32, parentId: u32, name: string)` | `u32` (`sceneNodeId`) |
| | `host_fetch_start` | `(viewId: u32, reqId: u32, url: string)` | `void` |
| | `host_flush_cmds` | `(viewId: u32, buf: ReadSpan<u8>, byteLen: u32)` | `u32` (执行的指令条数) |

#### 3. 通道二：零 GC 二进制批处理指令流（`ByteWriter` → `tsfg_cmd_decoder`）
所有仅写不读的 DOM 变更、Scene Graph 属性更新与 Direct Draw 图元绘制，均在 TS 侧通过 `ByteWriter` 写入预分配缓冲（小端序），在事件回调或 `onFrame` 结束时一次 `host_flush_cmds` 提交 C++ 顺序解码执行：

| Opcode (`u8`) | 指令名 | 二进制负载布局（Little-Endian） | 对应 C++ 宿主动作 |
| :--- | :--- | :--- | :--- |
| `0x01` | `CMD_DOM_SET_TEXT` | `nodeId:u64`, `strLen:u32`, `utf8Bytes[strLen]` | `bridge->setNodeTextContent(...)` |
| `0x02` | `CMD_DOM_SET_VALUE` | `nodeId:u64`, `strLen:u32`, `utf8Bytes[strLen]` | `bridge->setNodeValue(...)` |
| `0x03` | `CMD_DOM_SET_STYLE` | `nodeId:u64`, `propLen:u16`, `valLen:u16`, `propBytes`, `valBytes` | `bridge->styleSet(...)` |
| `0x04` | `CMD_DOM_SET_ATTR` | `nodeId:u64`, `nameLen:u16`, `valLen:u16`, `nameBytes`, `valBytes` | `bridge->setNodeAttribute(...)` |
| `0x05` | `CMD_DOM_REMOVE_ATTR` | `nodeId:u64`, `nameLen:u16`, `nameBytes` | `bridge->removeNodeAttribute(...)` |
| `0x06` | `CMD_DOM_CLASS_OP` | `nodeId:u64`, `op:u8` (`0=add,1=remove,2=toggle`), `clsLen:u16`, `clsBytes` | `bridge->classAdd/Remove/Toggle(...)` |
| `0x07` | `CMD_DOM_SET_BOOL` | `nodeId:u64`, `prop:u8` (`0=checked,1=disabled`), `val:u8` | `bridge->setNodeChecked/Disabled(...)` |
| `0x08` | `CMD_DOM_APPEND` | `parentId:u64`, `childId:u64` | `bridge->appendChild(...)` |
| `0x09` | `CMD_DOM_INSERT_BEFORE` | `parentId:u64`, `newId:u64`, `refId:u64` | `bridge->insertBefore(...)` |
| `0x0A` | `CMD_DOM_REMOVE` | `nodeId:u64` | `bridge->removeNode(...)` |
| `0x0B` | `CMD_DOM_SCROLL` | `nodeId:u64`, `scrollTop:f32`, `scrollLeft:f32` | `bridge->setScrollTop/Left(...)` |
| `0x10` | `CMD_SCENE_SET_TRANSFORM` | `sceneId:u32`, `x:f32`, `y:f32`, `w:f32`, `h:f32`, `rot:f32`, `opacity:f32` | `scene->setTransform(...)` |
| `0x11` | `CMD_SCENE_SET_COLOR` | `sceneId:u32`, `rgba:u32` | `scene->setColor(...)` |
| `0x20` | `CMD_OVERLAY_CLEAR` | *(无附加字节)* | `overlay->clearOverlay()` |
| `0x21` | `CMD_OVERLAY_RECT` | `x:f32`, `y:f32`, `w:f32`, `h:f32`, `radius:f32`, `rgba:u32` | `overlay->drawRectFast(...)` |
| `0x22` | `CMD_OVERLAY_CIRCLE` | `cx:f32`, `cy:f32`, `r:f32`, `rgba:u32` | `overlay->drawCircleFast(...)` |
| `0x23` | `CMD_OVERLAY_TEXT` | `x:f32`, `y:f32`, `size:f32`, `rgba:u32`, `len:u16`, `utf8Bytes[len]` | `overlay->renderTextFast(...)` |

> **零 GC Direct Draw 热路径优势**：对于固定数字或 ASCII HUD 文本与几何图元，TS 侧可在 `@no_alloc @no_gc` 函数内直接调用 `ByteWriter` 编码 `0x20..0x23` 指令，整帧 `tsfg_rt_gc_alloc_count` 增量为 `0`。

### 5.4 HTML 挂载契约与 `@dong/ui` 编程体验

#### 1. HTML 关联方式
HTML 页面通过 `<script type="application/tsfg">` 声明关联的预编译模块（路径相对于当前 HTML 的 `resource_root` 解析）：

```html
<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8" />
  <script type="application/tsfg" src="counter.tbc" data-aot="counter.dll"></script>
</head>
<body>
  <div class="card">
    <h1 id="count-label">0</h1>
    <button id="btn-dec">-</button>
    <button id="btn-reset">Reset</button>
    <button id="btn-inc">+</button>
  </div>
</body>
</html>
```

加载规则：
- 默认优先加载 `src` 指向的 `.tbc` 字节码模块（开发期配合热更新服务实时生效）；
- 当设置环境变量 `DONG_TSFG_PREFER_AOT=1`（或发布构建配置）且 `data-aot` 指向的原生动态库存在时，直接加载 AOT 原生模块；
- 页面中若出现未指定 `type="application/tsfg"` 的传统内联 `<script>`，HTML 解析器输出明确 `DONG_LOG_WARN` 并忽略，不再执行任何动态 JS 字符串。

#### 2. `@dong/ui` 用户侧 TypeScript 示例
得益于 `tsfg` 完整的词法闭包、泛型类与 `Signal<T>` 封装，业务代码无需任何特殊模板 DSL：

```ts
import { Document, Signal, registerApp, UiEvent } from '@dong/ui';

export function main(): i32 {
  registerApp((doc: Document): void => {
    const count = new Signal<i32>(0);
    const label = doc.mustById('count-label');

    count.subscribe((val: i32): void => {
      label.setText(`${val}`);
      label.setStyle('color', val >= 0 ? '#27ae60' : '#e74c3c');
    });

    doc.mustById('btn-inc').on('click', (_ev: UiEvent): void => {
      count.set(count.get() + 1);
    });
    doc.mustById('btn-dec').on('click', (_ev: UiEvent): void => {
      count.set(count.get() - 1);
    });
    doc.mustById('btn-reset').on('click', (_ev: UiEvent): void => {
      count.set(0);
    });
  });
  return 0;
}
```

---

## 6. 公开 C API 与调试工具链变更

### 6.1 `dong/include/dong.h` 与 `dong_overlay.h` 更新

将 `DONG_API_VERSION` 升级至 `3`，移除动态字符串求值接口，替换为强类型 `tsfg` 模块加载与导出调用接口：

```c
#define DONG_API_VERSION 3

// 从文件系统（相对 resource_root 或绝对路径）加载预编译 .tbc 或 AOT .dll/.so 模块
DONG_API dong_result_t dong_engine_load_tsfg_module(
    dong_engine_t* engine,
    const char* module_path);

// 从内存缓冲区（例如 .dpkg 资源包解出的字节流）直接加载预编译 .tbc 字节码模块
DONG_API dong_result_t dong_engine_load_tsfg_bytecode(
    dong_engine_t* engine,
    const char* module_name,
    const uint8_t* bytecode_ptr,
    size_t bytecode_len);

// 调用已加载 tsfg 模块中的导出函数（支持传入 i64/f64 标量参数并读取 i64 返回值）
typedef enum dong_script_arg_kind_t {
    DONG_SCRIPT_ARG_I32  = 0,
    DONG_SCRIPT_ARG_I64  = 1,
    DONG_SCRIPT_ARG_F64  = 2,
    DONG_SCRIPT_ARG_BOOL = 3,
    DONG_SCRIPT_ARG_UTF8 = 4,
} dong_script_arg_kind_t;

typedef struct dong_script_arg_t {
    dong_script_arg_kind_t kind;
    union {
        int32_t     i32_val;
        int64_t     i64_val;
        double      f64_val;
        int         bool_val;
        const char* utf8_str;
    };
} dong_script_arg_t;

DONG_API dong_result_t dong_engine_call_tsfg(
    dong_engine_t* engine,
    const char* export_name,
    const dong_script_arg_t* args,
    uint32_t argc,
    int64_t* out_i64_result);
```

对应更新 AppCore `dong/appcore/include/dong_overlay.h`：
- 移除 `dong_overlay_eval_script`；
- 新增 `dong_overlay_call_tsfg(dong_overlay_t* overlay, const char* export_name, const dong_script_arg_t* args, uint32_t argc)`，同步更新 `examples/3d_screens_simple/main.c` 中的 HUD 调用点。

### 6.2 `html_render_test`、热更新与 Profiler 对接

1. **无头回归工具 `html_render_test`**：
   - 将原 `--eval-after-frame0 <js_code>` 替换为 `--call-after-frame0 <export_name>[:arg0,arg1]`，多帧交互回归测试在构建期随 `zig build tsfg-ui` 编译为 `.tbc`，第 0 帧渲染完毕后确定性调用导出函数驱动后续帧截图比对。
2. **开发期毫秒级热重载**：
   - 开发者运行 `<TSFG_SDK>/bin/tsfgc service --watch <ui-project>/src/main.ts --tier bytecode`，`dong_app` 在开启 `DONG_LIVE_RELOAD=1` 时监听输出 `.tbc` 更新并热替换 `FunctionCell`，无需重启窗口或重建 GPU 图集即可刷新 UI 逻辑。
3. **统一 Chrome Trace 性能剖析**：
   - 当设置 `DONG_PROFILER=1` 时，`ScriptEngine` 自动调用 `tsfg_engine_enable_profiling(engine_, 1)`，退出时将 `tsfg` 的 `exec` / `gc` / `ecs` 时间跨度合并进 Dong 的 Chrome Trace 输出文件。

### 6.3 后续与上游 `tsfg` 协同的两项轻量增强（非阻塞）

上述架构在 `tsfg v1.0.0-rc.1` 现成二进制上已可 100% 闭环落地。后续 `tsfg` 迭代 `v1.0.0-rc.2` 时可顺带合入两项精简优化：
1. 在 `tsfg_runtime.h` 增补 `tsfg_module_call(TsfgModuleHandle mod, const char* export_name, const TsfgVal* args, uint32_t argc, TsfgVal* out_val)`，省去字节码模式下首次引导返回导出闭包表的握手样板；
2. 在 `tsfg` Core IR 后端为 `declare function`（`"extern:<file>:<name>"`）发射外部原生槽位调用，使 `@dong/ui` 的 `host.ts` 可直接通过 `.d.ts` 静态声明绑定至 C++ `TsfgHotNativeFn`。

---

## 7. 分阶段实施计划与验收标准（DoD）

### 7.1 任务拆解

| 编号 | 阶段任务 | 核心产出物 | 依赖 |
| :--- | :--- | :--- | :--- |
| **T01** | 分支初始化与 SDK 自动拉取脚本 | 新建 `feature/tsfg`；落地 `dong/scripts/download_tsfg_sdk.py`、`.gitignore` 更新与 `build.env.example` 配置项 | 无 |
| **T02** | 构建系统切换与 QuickJS 清理 | 改造 `dong/build.zig`（`ensureTsfgSdk`、链接 `tsfg_runtime`、移除 `quickjs`/`react`/`preact` 构建步骤）与 `dong/CMakeLists.txt`；删除 `third_party/quickjs*` 及旧 `src/script/*` | T01 |
| **T03** | C++ 宿主桥与 `ScriptEngine` 核心 | 提取改造 `script_host_bridge.{hpp,cpp}`、`script_host_scene.{hpp,cpp}`、`script_host_overlay.{hpp,cpp}`；实现 `ScriptEngine`、`TsfgModuleSlot`、`tsfg_host_callbacks` 与 `tsfg_cmd_decoder` | T02 |
| **T04** | `EngineView` 与公开 C API 对接 | 更新 `dong/include/dong.h`（API v3）、`api_bindings.cpp`、`engine_view.{hpp,cpp}`（HTML `<script type="application/tsfg">` 解析加载、多 View 共享、每帧 Timer/`rAF` tick）与 `dong_overlay.h` | T03 |
| **T05** | `@dong/ui` 标准包（`dong_ui.tpkg`） | 实现 `dong/packages/dong-ui/`（DOM 句柄、闭包事件分发、`Signal<T>`、SceneGraph、`ByteWriter` DirectDraw），接入 `zig build tsfg-ui` | T03 |
| **T06** | 示例应用与 3D 屏幕场景迁移 | 落地 `examples/tsfg-counter`、`examples/tsfg-todo`、`examples/tsfg-game-hud`，更新 `minimal_dong_demo`、`interactive_demo_new`、`3d_screens_simple` | T04, T05 |
| **T07** | 测试集迁移与回归工具适配 | 更新 `html_render_test`（`--call-after-frame0`）；保留全部纯 HTML/CSS 渲染回归用例，将核心交互测试迁移为 `tsfg` 模块并补齐 C++ 单测（Fuel 超限 Trap、异常隔离、零 GC DirectDraw 校验） | T04, T05 |
| **T08** | 文档刷新与收口验证 | 刷新根目录 `AGENTS.md`、`README.md`、`docs/architecture/overview.md`、`docs/reference/js-api.md`（更名为脚本 API 参考），执行全量构建与多帧一致性回归 | T06, T07 |

### 7.2 完成定义（Definition of Done）

1. **构建零手工前置**：在干净的 `third_party/`（不含 `tsfg_sdk`）下执行 `cd dong && zig build`，自动触发 `scripts/download_tsfg_sdk.py` 下载 `tsfg v1.0.0-rc.1`、通过 SHA-256 校验并一次性完成 `dong.dll`、`dong_appcore.dll`、`dong_ui.tpkg` 与全部示例构建。
2. **零旧引擎残留**：代码仓内 `third_party/quickjs*` 完全移除，`git grep -i quickjs dong/` 与 `dong.dll` 导入表均无任何 QuickJS 或 Node.js 运行时依赖。
3. **VM 与 AOT 双模等价通过**：`tsfg-counter`、`tsfg-todo`、`tsfg-game-hud` 在 `.tbc` 字节码模式与 `DONG_TSFG_PREFER_AOT=1` 原生 DLL 模式下的多帧渲染输出 BMP 逐像素一致（max diff = 0）。
4. **安全与零 GC 预算达标**：
   - 故意构造死循环与未捕获 `throw new Error(...)` 测试用例时，`ScriptEngine` 分别在单帧 Fuel 上限内触发 `TSFG_TRAP_FUEL` 拦截并安全记录日志，宿主进程连续渲染不崩溃；
   - `tsfg-game-hud` Direct Draw 每帧更新循环运行 1,000 帧期间，`tsfg_rt_gc_alloc_count` 增量为 `0`。

---

## 8. 实施落地与 `tsfg v1.0.0-rc.2` 升级说明

### 8.1 初版落地记录（`tsfg v1.0.0-rc.1`）

`feature/tsfg` 初版基于 `tsfg v1.0.0-rc.1` Binary SDK 完成 QuickJS 全量移除与端到端闭环验证，受限于 `rc.1` C ABI（仅暴露 `tsfg_module_eval_i32`、无统一宿主命名注册与 `.tpkg` 源码打包），临时引入了 AOT 固定槽位闭包绑定（`0x10000001..0x10000013` / `__dong_bind_*`）、VM 双向字流镜像协议（`VmWordReader` / `DongVmInKind` / `__dong_vm_*`）、手写 `.tbc` 导出表解析以及 `compile_tsfg_apps.py` 源码复制与正则重写。

### 8.2 `tsfg v1.0.0-rc.2` 统一单通道架构升级

升级至 **`tsfg v1.0.0-rc.2`**（Windows x64 `tsfg-windows-x64-sdk.zip`，SHA-256 `72215c5d1205d5b7b3bc32423fea7cdadac7afdf5d886d0d3e06db520faaa4e9`，manifest `d1fe36e5faa2b9b83676753a398b9063fca06dfcae762e67cfa1322d79f201da`）后，所有 `rc.1` 过渡兼容层已彻底删除，VM `.tbc` 与 AOT `hot-dll`/`hot-so` 收敛为完全一致的单一宿主通道：

1. **统一 `declare function dong_host_*` FFI 与 `tsfg_module_call`**：
   - C++ `ScriptEngine` 启动时通过 `tsfg_rt_register_host_fn` 在 `TsfgEngineHandle` 上一次性注册 20 个 `dong_host_*` 原生函数（含 `dong_host_flush_cmds` 与 `dong_host_flush_scratch`），在 VM `OP_CALL_HOST` 与 AOT `TsfgHostApi.call_host_fn`（98 槽、`sizeof(TsfgHostApi) == 792`）中同路径直达。
   - 彻底移除 `host.ts` 中约千行 VM 镜像与字流编解码（`VmWordReader`、`gVmNodesById`、`__dong_vm_*`、`__dong_bind_*`）、`tsfg_module_slot.cpp` 手写 `.tbc` 导出解析（改用 `tsfg_module_find_export` / `tsfg_module_call`）以及 `script_engine.cpp` VM 快照同步逻辑；`tsfgStringObjToUtf8` 收敛为 `tsfg_rt_string_copy_utf8_lossy`。
   - 公开生命周期导出收敛为 9 个统一符号（VM 与 AOT 签名完全一致）：`__dong_init`、`__dong_set_event_info`、`__dong_on_event`、`__dong_on_timer`、`__dong_on_raf(rafId: i32, timestampMs: f64)`、`__dong_on_frame(viewId: i32, dtMs: f32)`、`__dong_on_fetch(reqId: u32, status: i32, ok: bool, body: string, err: string)`、`__dong_flush_cmds`、`__dong_clear_cmds`。
   - `dong/CMakeLists.txt` 移除所有 `clang_rt.builtins-x86_64.lib` 探测逻辑，`tsfg_runtime.lib` 自包含全部 compiler-rt 内建符号（Windows 仅链接 `kernel32;ntdll;bcrypt`）。
2. **原生 `.tpkg` 依赖链接（零源码复制）**：
   - `tsfgc build packages/dong-ui` 产出的 `zig-out/share/dong/dong_ui.tpkg` 内嵌规范 `sourceModules` 与 `entryModule`。
   - `compile_tsfg_apps.py` 删除 `packages/dong-ui/src/` 复制与正则 `import` 重写，直接通过 `tsfg.project.json` 的 `"dependencies": [{"name": "@dong/ui", "path": ".../dong_ui.tpkg"}]` 完成原生依赖解析与编译，仅在入口文件末尾自动补齐 9 个统一 `__dong_*` 导出。
3. **零拷贝 `ScratchSpan<u8>` Direct Draw**：
   - `@dong/ui` 提供 `@no_alloc @no_gc` 的 `hostFlushScratch` / `ddFlushScratch(viewId, span, byteLen)`，在 `withScratch` 作用域内将 `ByteWriter` 写入的 `ScratchSpan<u8>` 直接以 `ReadScratchSpan<u8>` 传入 C++ `cbHostFlushCmds`（零 `u8[]` 拷贝），在 `tsfg-game-hud` 与 `test_zero_gc_direct_draw` 中达成 VM 与 AOT 双模 1,000 帧 `gcAllocDelta == 0`。
4. **完整 VM === AOT 回归与 Chrome Trace 剖析导出**：
   - `include/dong.h` 增补 `dong_engine_get_last_tsfg_trap` 与 `dong_engine_export_tsfg_profile_json`（基于 `tsfg_engine_export_profile_json` + `tsfg_engine_free_buffer`，支持 `DONG_PROFILER=1` 导出 Chrome Trace JSON 与 `DONG_TSFG_PROFILE_OUTPUT` 自动落盘）。
   - `examples/tsfg_unit_tests.cpp` 扩展至全量 RC2 双模断言：精确区分 `TSFG_TRAP_FUEL (1)` 与 `TSFG_TRAP_BOUNDS (4)`、真实 `querySelector(".class")` / 布局 `getMetric` (`RECT_W > 0`) / `measureText` (`width > 0`) / `computedStyle` / `cloneNode` 且 VM 与 AOT 返回一致非零值、多类型 `(i32, i64, f64, bool, utf8)` 导出调用、1,000 帧零拷贝 `ScratchSpan<u8>` Direct Draw 以及 Chrome Trace JSON 导出校验。

### 8.3 `tsfg v1.0.0-rc.3` 宿主胶水清零与零 GC 升级（当前终态）

升级至 **`tsfg v1.0.0-rc.3`**（Windows x64 `tsfg-windows-x64-sdk.zip`，SHA-256 `72eb9d1fb818dccf4004487e2fd16689b24252596b81520d813adc037de0b89c`，规范化 manifest `ce7800d89ed63f6c0f88b5a3fb0e3eb4c447286ee30893797e88d754cf1429c1`）后，将 RC2 中所有手工宿主胶水全部下沉至 `tsfg_runtime` 与 `tsfgc bindgen`，形成极简终态：

1. **`tsfgc bindgen --lang cpp` 单一事实源（`host.ts` → `tsfg_host_bindings_gen.hpp`）**：
   - 新增 `zig build tsfg-bindgen` 步骤，直接从 `packages/dong-ui/src/host.ts` 生成 `dong/src/script/tsfg_host_bindings_gen.hpp`（73 个协议常量 + 20 个 `dong_host_*` 强类型 C++ 绑定模板 `dong::script::gen::DongHostBindings<Host>`），消除手写 `TsfgVal` 拆装箱跳板及 `tsfg_cmd_protocol.h` 重复常量。
   - `tsfg_host_callbacks.cpp` 删除全局互斥锁与反向查找表（`g_owner_mutex` / `g_engine_owners`），全面切换为无锁 `tsfg_engine_set_user_data` / `tsfg_engine_get_user_data`；批处理缓冲读取切换为零拷贝 `tsfg_rt_scratch_span_bytes` 与批量 `tsfg_rt_array_copy_u8`。
2. **统一 VM / AOT 模块加载器与自动 `$moduleInit`（`TSFG_LOAD_AUTO_INIT`）**：
   - `tsfg_module_slot.{hpp,cpp}` 彻底删除手工 98 槽 `getDongTsfgHostApi()`、`LoadLibraryA`/`dlopen`、`g_native_lib_refs`、90 行 `collectTbcInitFnIndices`（`TSFGR05B` 二进制解析）以及手工 `ScopedTsfgCallBudget`、`utf8ToUtf16`、`tsfgTrapCodeName`。
   - VM 统一调用 `tsfg_engine_load_module_ex(eng, bytes, len, TSFG_LOAD_AUTO_INIT)`，AOT 统一调用 `tsfg_engine_load_hot_library_ex(eng, path, TSFG_LOAD_AUTO_INIT)`（由运行时通过 `tsfg_hot_module_desc` 自动绑定 `tsfg_runtime_get_host_api()` 并按 `initOrder` 执行 `$moduleInit`）。
   - `ScriptEngine` 通过 `tsfg_engine_set_call_budget(eng, fuel, max_depth)` 声明默认预算，由 `tsfg_module_call()` 自动维护顶层重置与可重入嵌套预算保护，并通过 `tsfg_val_helpers.h`（`tsfg::ScopedShadowFrame` / `tsfg_val_*`）与 `tsfg_rt_alloc_string_utf8` 完成零胶水值转换。
3. **内置零 GC `ScratchByteWriter` 与无状态 `scratchWrite*` 原语**：
   - `@dong/ui` `direct_draw.ts` 全面迁移至 RC3 内置 `ScratchByteWriter`（`scratchByteWriter(span)`），`ddWriteText` 采用 `w.writeUtf8(text)` 替代逐字节 `sv.byteAt(i)` 循环并全量通过 `@no_alloc @no_gc @no_host_io` 静态验证；`tsfg-game-hud` 与 `test_zero_gc_direct_draw` 全面启用 `scratchByteWriter`、`w.reset()` 与无状态 `scratchWriteU8/U16LE/U32LE/F32LE/Utf8`，经 `tsfg_rt_scratch_span_bytes` 零拷贝提交，双模 1,000 帧 `GenGc` 分配恒为 `0`。
4. **结构化 Trap 诊断与完整双模测试矩阵（20/20 PASS）**：
   - `include/dong.h` 增补 `dong_engine_get_last_tsfg_trap_info`（封装 `tsfg_engine_get_last_trap_info`：`trap_code`/`trap_name`/`function_name`/`pc`/`line`/`column`/`message`）与 `dong_engine_get_last_tsfg_error`（封装格式化 Trap 及 `tsfg_rt_format_exception_utf8`）。
   - `examples/tsfg_unit_tests.cpp` 扩展至 20 项 VM + AOT 双模单测，覆盖结构化 Trap/异常诊断、1,000 帧 `ScratchByteWriter`/`scratchWrite*` 零 GC Direct Draw、自动预算可重入 `click()` 及 `TSFG_LOAD_AUTO_INIT` 一致性。

