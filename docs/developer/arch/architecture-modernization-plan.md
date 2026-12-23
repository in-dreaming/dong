# Dong 底层架构现代化与极致瘦身执行方案

> **状态**：Completed (Linux `x86_64` End-to-End) — Dong v2 核心渲染引擎（`libdong.so` 全链路 Vulkan 渲染 + 118 个 C ABI 导出）、无 SDL3 `appcore` v2 与 3D Vulkan 世界渲染、全部 4 个旗舰示例/CLI（`3d_screens_simple`、`dong_app`、`minimal_dong_demo`、`html_render_test`）、纯 Zig `0.16.0` 单一构建、遗留死代码清理及 279/279 批量渲染 + 实时 X11/Vulkan 3D Demo 视觉与校验层审计均已验收通过；仅剩跨平台/外部仓库项见 §2 末尾与 §3。  
> **定位对齐**：见 [`docs/overview/positioning.md`](../../overview/positioning.md)（面向游戏 Runtime / Editor 的 Ultralight 路线受控 HTML/CSS UI 引擎）、[`docs/developer/design/gpu-backend-design.md`](../design/gpu-backend-design.md)（`in-dreaming/gpu` + Slang 渲染后端）及同工作区 `tsfg`（TypeScript for Game 静态 AOT/字节码语言与运行时）。

---

## 1. 核心架构决策总览（Before vs. After）

### 1.1 关键疑问澄清记录

#### Q1：既然已经确定使用 Slang（`in-dreaming/gpu`），为什么当前构建还会依赖并分发 DXC（`dxcompiler` / `dxil`）？
经源码级排查，存在**两层原因**：
1. **工程遗留污染（主因，立即可清）**：
   - `build.zig` 与 `CMakeLists.txt` 默认后端仍停留在 `sdl`（`backends/sdl` + `SDL_shadercross` + `.hlsl` + `DXC` + `spirv-cross`）。
   - 即便显式开启 `-Dbackend=gpu`（走 Slang），根 ``CMakeLists.txt`` (removed legacy reference `../../../dong/CMakeLists.txt`) 定义的静态库 `dong_render` 仍**无条件编入了 `SDL_shadercross.c`（带 `SDL_SHADERCROSS_DXC`）和 `DongGtc.cmake`（依赖 `SDL_GPU` 的 HLSL 编译器）**，而 `dong_gpu_backend`、`dong_appcore` 及所有 GPU 示例都链接了 `dong_render`，迫使 `CMakeLists.txt:820-946` 在纯 Slang GPU 构建中也强行链接 `dxcompiler` / `spirv-cross-c-shared` 并拷贝 `dxcompiler.dll` + `dxil.dll`。
2. **Slang 在 D3D12 下的运行时编译机制（需靠构建期离线预编译根除）**：
   - Slang 编译器针对 **Vulkan (`SPIR-V`)、Metal (`MSL`)、WebGPU (`WGSL`)** 拥有原生代码生成器，**完全不需要 DXC**。
   - 但在 **Windows D3D12 (`DXIL` SM 6.x)** 目标下，若在**运行时**调用 Slang 编译 `.slang` 源码（当前 ``gpu_pipeline_registry.cpp`` (removed legacy reference `../../../dong/backends/gpu/gpu_pipeline_registry.cpp`) 的做法），Slang 内部仍需动态加载 `dxcompiler.dll` + `dxil.dll` 完成 HLSL→DXIL 生成与容器签名；且运行时携带 `slang-compiler` 动态库本身也高达 ~30 MB。
   - **根治方案**：彻底退役 `backends/sdl` 与 `SDL_shadercross`；将 Dong 固定的 UI/3D/GTC `.slang` 着色器改为**构建期离线预编译（`slangc` 产出 `SPIR-V` / 已签名 `DXIL` / `MSL` / `WGSL` 字节码包）**，运行时直接加载预编译字节码——**发布包内编译器体积降至 `0 KB`（零 `dxcompiler.dll`、零 `dxil.dll`、零 `spirv-cross`、零运行时 `slang-compiler`）**。

#### Q2：既然业务与 UI 脚本统一采用 `tsfg`，为什么完全不需要 `QuickJS`？
- `tsfg` 是具备固定内存布局、编译期泛型特化、`.tbc` 类型化寄存器字节码（支持 `FunctionCell` 函数级热更）与 MLIR/LLVM 原生机器码双后端的静态语言，明确不兼容动态 JS 对象字典、原型链和 `.js` 生态。
- Dong 此前引入 `QuickJS` 及 1.2 万行 `src/script/*` 绑定层，纯粹是为了在运行时动态包装 DOM 对象去跑通用 JS / React bundle——这不仅带来 ~1 MB 引擎体积，更引发了“无原型共享导致单节点耗费 20 KB JS 堆”、“`js_element_cache_` 强引用永久泄漏”以及“C++/JS 双重事件冒泡”等顽疾。
- 移除 `QuickJS` 后，Dong 将 DOM 节点全面句柄化为 `DongNodeHandle { uint32_t index; uint32_t generation; }`，与 `tsfg` 的 `Handle<T> { index: u32, generation: u32 }`、`StringView { ptr, len }`、`Span<T>` 通过 **`@abi` / `.tsfgabi` C ABI 零封送、零拷贝直连**：既有 AOT 原生函数调用性能，又天然继承 `tsfg` 的字节码热更新能力。

---

### 1.2 三方依赖与子系统演进对照表

| 维度 | 现状实现 | 目标终态方案 | 预期收益 |
|---|---|---|---|
| **构建系统与链接拓扑** | Zig + CMake 双重构建；`dong` + `dong_render` 跨 3–4 个 DLL 重复编译静态链接 83 个核心 `.cpp`；退出阶段静态析构 double-free 崩溃 | **纯 Zig 单一构建源 (`build.zig`)**；唯一核心库 `dong`（严格符号可见性与所有权边界），彻底删除 `dong_render` | 消除 3× 代码膨胀与跨 DLL 全局变量分裂，根治 GPU 示例退出 `0xC0000005` 堆损坏崩溃 |
| **GPU 后端与着色器** | `backends/sdl` (`SDL_shadercross` + 运行时 DXC/SPIRV-Cross) 与 `backends/gpu` (`in-dreaming/gpu` + 运行时 Slang) 双轨并存 | **唯一后端 `backends/gpu`（预编译 Slang 字节码 + 原生 Vulkan/GPU 管线）**；构建期 `slangc` 离线预编译 `SPIR-V`/`DXIL`/`MSL`/`WGSL` 字节码 | **砍掉运行时 `DXC` + `SPIRV-Cross` + `slang-compiler`（立减 ~45–75 MB）**，冷启动编译耗时降至 `0 ms` |
| **脚本与宿主绑定** | `QuickJS` + 10 个 `src/script/*.cpp` 动态 JS 字典包装层 | **完全移除 `QuickJS`**；导出 `@abi` / `.tsfgabi` 规范 C ABI（`DongNodeHandle` + `DongStringView` + 批量变更/事件流）直连 **`tsfg`** | 砍掉 ~1 MB JS 引擎与 1.2 万行胶水代码；单节点绑定开销从 ~20 KB 降至 `0 B`；零 GC 循环泄漏 |
| **HTML 解析器** | `Lexbor` 全量 204 个 `.c`（含 11 MB CJK 编码表、6.1 MB Unicode 表、1.2 MB 死 CSS 模块），建两棵树再拷贝 | **完全移除 `Lexbor`**；自研 **~1,000 行受控 UTF-8 HTML5 子集流式 Tokenizer + Arena TreeBuilder** 直接写入 `DOMArena` | 源码从 22 MB 降至 `< 30 KB`，省去中间 DOM 树双倍内存分配与深拷贝 |
| **布局引擎** | `Yoga`（仅 Flexbox）+ 5,337 行 `layout_engine.cpp` + 事后硬改坐标的 `grid_layout.cpp` / `table_layout.cpp` | **完全移除 `Yoga` 及其事后补丁**；引入 **[Taffy](https://github.com/DioxusLabs/taffy)**（C ABI 桥接），统一单遍约束求解 **Flexbox + CSS Grid + Block + Table** | 原生支持完整 CSS Grid / Block / Flex 嵌套与 `aspect-ratio`/`gap`，彻底根除 Grid/Table 子树失配和 3 套重复折行 |
| **字体解析、塑形与渲染** | `FreeType`（全 42 模块）+ `HarfBuzz`（全量）+ `msdfgen`（4 档 64–256 MB 图集）+ `Slug` 四库并存且每帧双跑 MSDF+Slug | **完全移除 `FreeType` 与 `msdfgen`**；保留 **裁剪版 `HarfBuzz-lean`（`hb-ot` 读表 + `hb_font_draw_glyph` 提轮廓）直驱 `Slug` 解析式 GPU 曲线渲染**（辅以 `hb-ot-color` 极小彩色 Emoji 图集） | 砍掉两个重型库与 64–256 MB MSDF 图集；字体+塑形总体积压至 **~350–410 KB**；任意缩放无限清晰且无 CJK 爆图集卡顿 |
| **视频与窗口依赖** | 源码树内 `BUILD_IN_SOURCE` 编译 `FFmpeg` 4 个 DLL；Core/GPU 后端混入两份 `SDL3` | **移除内置 `FFmpeg` 构建**（改走宿主外部纹理注入 + 独立端平台原生硬解 API / 可选 `pl_mpeg`）；Core、GPU 后端与 `appcore` v2 均 **0 `SDL3` 依赖** | 消除 4 个 FFmpeg DLL 与 LGPL 风险；宿主嵌入与原生 X11/Win32 桌面端完全无 SDL3 耦合 |
| **DOM / CSS / Render IR** | 3 KB+ `DOMNode`（全 `std::string` 颜色/属性 + 全局 `static` 指针）+ 1 KB 非 union 胖 `DisplayItem`/`GPUCommand` 每帧深拷贝 3 遍 | **Arena 多态节点 + 代数句柄 + `AtomId` 驻留 + `RGBA8`/位图 `ComputedStyle` (Core + CoW `RareData`) + 32–48B POD 渲染命令流** | 节点内存降 **85%+**，多 View 100% 隔离，帧内动态堆分配趋近 `0` |

**最终核心发布包目标体积**：`dong` 核心库（含 HTML 解析 + CSS 引擎 + Taffy 布局 + HarfBuzz-lean 塑形 + Slug 曲线编码 + Slang 预编译 UI/3D 字节码 + Vulkan 渲染器 + `tsfg` ABI 层）整体压缩至 **1.8 MB – 2.5 MB**，外部运行时编译器 DLL 数量为 **0**（**实测达成：`libdong.so` 含完整 Vulkan 渲染器仅 `1.59 MiB` / 不含 Vulkan 仅 `1.47 MiB`**）。

---

## 2. 分阶段实施与核对清单（Execution Checklist）

> 使用说明：按 **Phase M0 → M7** 顺序或并行无依赖分支推进。每完成一项，在对应 `[ ]` 打钩，并补充实测指标（包体大小 / FPS / 显存 / 回归测试通过率）。

---

### Phase M0：仓库卫生清理、单一 Zig 构建收敛与退出崩溃止血

**目标**：消除跨 DLL 重复静态链接与 ODR 违规，修复 GPU 后端退出崩溃，默认开启尺寸与符号收敛编译选项。

- [x] **M0-1 清理仓库历史垃圾、误跟踪大文件、遗留 v1 死代码与孤儿 gitlink**
  - **涉及路径**：`.codebuddy/`（26 MB AI 聊天记录）、历史 `.backup`/`.working`/`.fixed` 备份文件、`dong/scripts/**/__pycache__/*.pyc`、`dong/scripts/*skia*`、`dong/backends/sdl/`、`dong/plugins/sdl/`、`dong/include/` 与 `dong/src/` 及 `dong/backends/gpu/` 与 `dong/appcore/` 与 `dong/examples/` 与 `dong/tests/` 全部未接入 v2 的遗留 v1 文件、`dong/zig/dong.zig`、`.gitmodules` 及孤儿 gitlink `dong/third_party/{ffmpeg,freetype,msdfgen}`。
  - **实测结果**：
    - 彻底移除所有历史垃圾、遗留 v1 死代码与 `dong/CMakeLists.txt`，并清理 `dong/third_party/{ffmpeg,freetype,msdfgen}` 孤儿 gitlink；`git submodule status` 退出码 `0` 无报错。
    - `dong/include/`、`dong/src/`、`dong/backends/gpu/`、`dong/appcore/`、`dong/examples/` 内 `SDL3`/`SDL_shadercross`/`dxcompiler`/`spirv_cross`/`lexbor`/`yoga`/`quickjs`/`freetype`/`ft2build`/`msdfgen`/`libav`/`ffmpeg` 引用数均为 **0**。

- [x] **M0-2 消除 `dong_render` 跨 DLL 三重编译与双份 `SDL3` 链接，收敛纯 Zig `0.16.0` 单一构建（核心库 + AppCore v2 + 4 个旗舰示例/CLI）**
  - **涉及路径**：`dong/CMakeLists.txt`（已删除）、[`dong/build.zig`](../../../dong/build.zig)、[`dong/build.zig.zon`](../../../dong/build.zig.zon)。
  - **实测结果**：
    - 构建权威入口完全收敛至纯 Zig `0.16.0` 单一 [`dong/build.zig`](../../../dong/build.zig)，默认一步编出并安装：
      - `zig-out/lib/libdong.so`：**`1,663,784 B`（`1.59 MiB`）**（含完整 Vulkan 渲染器 + 118 个 C ABI 导出；`-Dvulkan=false` 仅 **`1,540,296 B` / `1.47 MiB`**）；
      - `zig-out/lib/libdong.a` + `libharfbuzz_lean.a` + `libdong_taffy.a` + `libdong_appcore.a`（`588,676 B`）+ 17 个公共 `.h` 与 `dong.tsfgabi`（全部 17 个 `.h` 通过严格 `gcc -std=c11 -Wall -Wextra -Werror` 与 `g++ -std=c++20 -Wall -Wextra -Werror` 检查）；
      - 4 个独立 ReleaseSmall stripped 可执行文件：`3d_screens_simple`（`1,607,360 B` / `1.53 MiB`）、`dong_app`（`1,574,240 B` / `1.50 MiB`）、`minimal_dong_demo`（`1,571,920 B` / `1.50 MiB`）、`html_render_test`（`1,573,696 B` / `1.50 MiB`）。
    - 提供完整构建与运行步骤：`zig build`、`examples`、`appcore`、`dong-core`、`test-v2`、`run-3d-simple`、`run-dong-app`、`run-minimal`、`run-html-test`、`render-all-tests`。

- [x] **M0-3 全局开启 `-fno-exceptions -fno-rtti -fvisibility=hidden` 与 Release 死代码剥离**
  - **涉及路径**：``dong/src/vector/vector_animation.hpp`` (removed legacy reference `../../../dong/src/vector/vector_animation.hpp`)、``dong/src/vector/vector_api.cpp`` (removed legacy reference `../../../dong/src/vector/vector_api.cpp`)、[`dong/src/core/num_parse.hpp`](../../../dong/src/core/num_parse.hpp)、[`dong/exports.map`](../../../dong/exports.map)、[`dong/build.zig`](../../../dong/build.zig)。
  - **实测结果**：
    - `dong/src/` 内 `dynamic_cast`/`try`/`catch`/`throw`/`std::sto*`/`<regex>` 命中数为 **0**；`-std=c++20 -fno-exceptions -fno-rtti` 零警告通过。
    - `dong/exports.map` 与 `build.zig` 开启 `-fvisibility=hidden -fvisibility-inlines-hidden -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables`、`link_gc_sections`、`link_z_defs`、`strip`；`nm -D --defined-only zig-out/lib/libdong.so` 精确导出 **118 个** C ABI 符号（零 `dong_taffy_*`/`hb_*`/`stbi_*`/C++ 符号）。

---

### Phase M1：全面收敛至 Slang GPU 后端 + 离线字节码预编译（彻底零 DXC）

**目标**：退役 `backends/sdl` 与 `SDL_shadercross`，构建期离线编译全部 UI + 3D `.slang` 着色器，实现运行时 `0 KB` 编译器依赖。

- [x] **M1-1 退役 `backends/sdl` 与 `SDL_shadercross`，将 `backends/gpu` 设为唯一图形后端**
  - **涉及路径**：`dong/backends/sdl/`（已删）、`dong/cmake/DongGtc.cmake`（已删）、`dong/src/render/gtc/dong_gtc.cpp`（已删）、[`dong/scripts/precompile_slang_shaders.py`](../../../dong/scripts/precompile_slang_shaders.py)。
  - **实测结果**：
    - `dong/include/`、`dong/src/`、`dong/backends/gpu/`、`dong/appcore/` 中 `SDL_shadercross`/`dxcompiler`/`spirv_cross`/`SDL3` `#include` 残留均为 **0**。
    - `precompile_slang_shaders.py` 支持按需 `--include-gtc` 输出独立 `dong_gtc_shaders_embedded.hpp`（20/20 LDR BC/ASTC 计算着色器均可通过 `slangc` 零修改编出 `spirv_1_5`）。

- [x] **M1-2 实现 `.slang` 构建期离线预编译管线与运行时字节码直载（覆盖 2D UI + Slug 文字 + 3D 场景世界；Linux `SPIR-V`/`MSL`/`WGSL` 已全量验收）**
  - **涉及路径**：[`dong/backends/gpu/shaders/uber_quad_v2.slang`](../../../dong/backends/gpu/shaders/uber_quad_v2.slang)、[`dong/backends/gpu/shaders/slug_text_v2.slang`](../../../dong/backends/gpu/shaders/slug_text_v2.slang)、[`dong/backends/gpu/shaders/scene3d_textured_v2.slang`](../../../dong/backends/gpu/shaders/scene3d_textured_v2.slang)、[`dong/backends/gpu/generated_shaders/dong_shaders_embedded.hpp`](../../../dong/backends/gpu/generated_shaders/dong_shaders_embedded.hpp)、[`dong/backends/gpu/gpu_driver_v2.cpp`](../../../dong/backends/gpu/gpu_driver_v2.cpp)、[`dong/backends/gpu/dong_gpu_vk_ops_v2.cpp`](../../../dong/backends/gpu/dong_gpu_vk_ops_v2.cpp)。
  - **实测结果**：
    - `slangc 2026.24.2`（`-matrix-layout-column-major`）离线预编译全部 3 个 v2 着色器（`uber_quad_v2.slang`、`slug_text_v2.slang`、`scene3d_textured_v2.slang`）至 `dong_shaders_embedded.hpp`（`1,056,437 B`，`SPIR-V=60,700 B` / `MSL=57,813 B` / `WGSL=48,832 B`）。
    - `GpuDriverV2` + `VulkanOpsV2` 完整支持离屏渲染、多 View 共享 `DongRenderContextV2`、原生 Xlib/Win32 `VkSwapchainKHR` 呈现（通过 `vkGetInstanceProcAddr` 动态加载，**`libdong.so` 零 `libX11` 链接**）、`VK_FORMAT_D32_SFLOAT` 深度 3D 透视屏幕与程序化抗锯齿网格地面、OpenGL→Vulkan 裁剪空间修正及预乘 Alpha 2D HUD 叠层；在 `VK_LAYER_KHRONOS_validation` 下实跑实时 X11 3D Demo 与测试均 **0 errors / 0 warnings**。
    - 剩余外部项见下方 `[ ]` 清单：上游 `in-dreaming/gpu` 侧无 `slang::ISession` 管线布局直建 + Windows 构建期 `DXIL` 签名预编译。

---

### Phase M2：移除 QuickJS，建立面向 `tsfg` 的零封送原生 ABI

**目标**：彻底删除 `QuickJS` 与 `src/script/*` 动态 JS 包装层，通过代数句柄与 `.tsfgabi` 让 `tsfg` 静态代码（AOT + `.tbc` 热更）零开销操控 Dong。

- [x] **M2-1 引入 `DOMArena` 与代数句柄 `DongNodeHandle`（对齐 `tsfg` `Handle<T>`）**
  - **涉及路径**：[`dong/include/dong_dom_abi.h`](../../../dong/include/dong_dom_abi.h)、[`dong/src/dom/dom_arena.hpp`](../../../dong/src/dom/dom_arena.hpp)、[`dong/src/dom/dom_arena.cpp`](../../../dong/src/dom/dom_arena.cpp)。
  - **实测结果**：
    - `DongNodeHandle`（8 B / align 4，`index@0`、`generation@4`，`0xFFFFFFFF` 留作批处理临时句柄）、`DongSceneNodeHandle`（8 B / align 4）、`DongStringView` / `Dong*Span_*`（64 位 16 B / align 8），C11 `_Static_assert` 与 C++20 `static_assert` `-Wpedantic -Werror` 零警告通过。
    - `DOMArena` 实现 $O(1)$ 代数失效校验与槽位回收（跳过 `0` 与 `0xFFFFFFFF`）、$O(1)$ 双向链表树操作、环检测、迭代销毁及幂次池回收，零 `std::shared_ptr`。

- [x] **M2-2 设计并导出 `.tsfgabi` UI 契约（DOM / Style / Event / Scene / DirectDraw）与完整 `dong_render_ctx_v2_*` 渲染 C ABI**
  - **涉及路径**：[`dong/include/dong_tsfg_abi.h`](../../../dong/include/dong_tsfg_abi.h)、[`dong/include/dong.tsfgabi`](../../../dong/include/dong.tsfgabi)（draft）、[`dong/include/dong_view_v2.h`](../../../dong/include/dong_view_v2.h)、[`dong/include/dong_render_v2.h`](../../../dong/include/dong_render_v2.h)、[`dong/src/core/dong_runtime_v2.cpp`](../../../dong/src/core/dong_runtime_v2.cpp)、[`dong/src/core/dong_tsfg_abi.cpp`](../../../dong/src/core/dong_tsfg_abi.cpp)、[`dong/src/core/dong_render_context_v2.cpp`](../../../dong/src/core/dong_render_context_v2.cpp)。
  - **实测结果**：
    - `libdong.so` 完整实现并导出全部 **118 个 `DONG_API` 符号**：含全部 **55/55** `tsfg` 契约函数、**22 个** `dong_view_v2_*` 生命周期/资源/交互/命中测试/脏标记函数、**12 个** `dong_render_ctx_v2_*` 共享渲染上下文/离屏渲染/像素回读/PNG·BMP 导出函数、16 个 `dong_platform_*` 与 13 个 `dong_profiler_*`。
    - `dong.tsfgabi` 含 71 个枚举（250/250 CSS 属性 + 56/56 CSS 值枚举 1:1 对齐）、31 个结构体/联合体、55 个函数；FNV-1a-64 Schema Hash `0x5573A77C6A2F3493` 与 `DONG_TSFG_ABI_SCHEMA_HASH` 完全一致；`3d_screens_simple` HUD 实时更新已直接验证通过 `dong_dom_*`/`dong_style_*` 零封送 C ABI 驱动。
    - （注：`tsfg` 编译器真实 AOT/`.tbc` 联调待外部 `tsfg` R04 ABI 产出。）

- [x] **M2-3 彻底移除 `QuickJS` 依赖与 `src/script/*` 遗留绑定**
  - **涉及路径**：`dong/third_party/quickjs`、`dong/third_party/quickjs_make`、`dong/src/script/`（19 文件）、`dong/react/`、`dong/preact/`（50 文件）。
  - **实测结果**：已全部从工作树与 `.gitmodules` 移除；全仓库活跃源码中 `quickjs` 引用为 **0**，单节点脚本绑定开销降至 **0 B**。

---

### Phase M3：多 View 状态隔离与 DOM / CSS 核心数据结构重塑

**目标**：彻底清除进程级全局可变静态变量，将单节点内存占用降低 85% 以上，消灭渲染期 CSS 字符串重解析。

- [x] **M3-1 拔除全部进程级全局单例，实现严格的 `EngineContext` / `EngineView` 隔离**（`#25`, `#63`）
  - **实测结果**：
    - `platform.c` 全原子化 + 自旋锁，`global_shared.cpp` 加锁消除 UAF 竞态，`CPUBufferSurface` 改为懒分配（23×1080p GPU View 分配 **0 B**，节省 ~191 MB RAM）；`g++` ASan/UBSan 与 TSan 均通过（`#25`）。
    - 新运行时 `DongViewV2` **零进程级可变全局状态**；并发双 View 测试验证独立 `<dialog>` 模态 `inert`、焦点切换、SceneGraph、DirectDraw 与事件队列 100% 隔离（`#63`）。

- [x] **M3-2 自研流式 HTML5 子集解析器，彻底移除 `Lexbor`**（`#18`, `#63`, `#68`, `#71`）
  - **涉及路径**：`dong/src/dom/html/mini_html_parser.{hpp,cpp}`、`dong/src/dom/html/mini_html_sink.{hpp,cpp}`、`dong/third_party/lexbor`（已删）。
  - **实测结果**：
    - 零外部依赖流式 HTML5 子集状态机 + `MiniHtmlToArenaSink` 直写 `DOMArena`（零中间树拷贝），`.o` 仅 **62,571 B**（Lexbor 22 MB 源码的 **0.37%**）；支持 241 个命名实体、14 种插入模式、rawtext/RCDATA、表格自动闭合、`parseFragment`（`#18`）。
    - `dong/examples/data/tests/` 全量 **279 个 HTML 文件（911,431 B）100% 通过结构不变量**，吞吐 **62.6–101.3 MB/s**，**69,051/69,051** 检查项通过且 ASan/UBSan 零错误（`#18`）。

- [x] **M3-3 字符串驻留 (`AtomTable`) + `ComputedStyle` 全数值化与 CoW `RareData` 拆分**
  - **涉及路径**：[`dong/src/dom/atom_table.{hpp,cpp}`](../../../dong/src/dom/atom_table.hpp)、[`dong/src/dom/dom_arena.{hpp,cpp}`](../../../dong/src/dom/dom_arena.hpp)、[`dong/src/dom/css/style_v2.{hpp,cpp}`](../../../dong/src/dom/css/style_v2.hpp)。
  - **实测结果**：
    - `NodeHeader` = **32 B**、`ElementData` = **48 B**、`TextData` = **16 B**（无样式/无属性）、`CommentData` = **12 B**、`AttrEntry` = **16 B**。
    - `AtomTable` 预驻留 130 个 HTML/属性内置原子（**0 B** 堆分配），动态字符串 4 KB 分页块保持 `string_view` 稳定。
    - `PropertyBitset` = **32 B**（覆盖 251 属性）、`StyleColor` = **4 B**（`0xRRGGBBAA`）、`CompactLength` = **4 B**（28-bit 1/64 定点）、`ComputedStyleCore` = **144 B**（`<= 160 B`）、CoW `StyleRareData` = **560 B**（默认共享静态不可变 `defaultInstance()`）、`CSSDeclaration` = **12 B**。
    - 完整支持 CSS Color 4（148 种命名色 + `hsl`/`hsla`）、`:root` 与 `--*`/`var()` 自定义属性、线性/径向/锥形/重复多停点渐变、`background-clip: text`、多层/`inset` `box-shadow`、`text-shadow`、`%` `border-radius` 与 `transform`、逻辑边距与 `<link rel="stylesheet">` 外部样式表。
    - **1,000 元素 DOM + 1,000 `ComputedStyleCore` 实测**：DOM 已用 **109,377 B** + 样式 **144,000 B** = **253,377 B（247.4 KB，容量 248.1 KB）**，平均 **253.4 B/元素**（红线 `< 300 KB` / `<= 300 B`）。
    - 引号/转义/`url()`/注释安全 CSS 分词器、右到左 `CompiledSelector`、64-bit 祖先 `AncestorBloomFilter`（验证 `bloom_pruned=2/5`）与 `StyleSheetV2` 右键索引均通过 `g++ 13.3` ASan/UBSan/LSan 零错误零泄漏。

---

### Phase M4：使用 `Taffy` 替换 `Yoga` 并打通单遍文字排版流水线

**目标**：彻底解决 Yoga 无法原生承载 CSS Grid / Block / Table 的结构性失配，消灭事后硬改坐标 Bug 与 Layout/Paint 三套重复折行。

- [x] **M4-1 集成 `Taffy` 布局内核，替换 `Yoga` 与事后 Grid/Table 补丁**（`#15`, `#60`, `#63`, `#68`, `#71`）
  - **涉及路径**：`dong/deps/taffy_ffi/`、`dong/deps/taffy_ffi/strip_builtins.py`、`dong/src/core/dong_runtime_v2.cpp`、`dong/third_party/yoga`（已删）。
  - **实测结果**：
    - `taffy =0.17.0`（`no_std + alloc`，仅 5 个 crates）经 `strip_builtins.py` 裁剪后 `libdong_taffy.a` 由 `5,555,820 B` 压至 **511,166 B（499.2 KiB，-90.8%）**，仅依赖 9 个 libc/libm 符号（无 `rust_eh_personality`，`#60`）；Zig 动态库实测增量 **275,328 B**，C 测试增量 **284.3 KiB**（`#15`, `#60`）。
    - 完整映射 Flex/Grid/Block/FlowRoot/`gap`/`aspect-ratio`/`repeat(N|auto-fill|auto-fit)`/`minmax()`/`fr`/`span`/border/margin/padding/position/overflow；`test_dong_runtime_v2` 验证 Grid 内嵌套换行文本精确撑高并推开下方兄弟节点（`c1=100`, `span2=290`, `wrapped=250×40`, `grid.h=90`, `flex.y=110`, `sib.y=170`，`#63`），端到端 stripped 测试二进制仅 **559,568 B（546.5 KiB）**。

- [x] **M4-2 统一 Inline Formatting Context（IFC）：Layout 一次性产出 `PositionedGlyphRun`，Paint 零重算**（`#32`, `#49`, `#64`, `#73`）
  - **涉及路径**：`dong/src/render/text_layout_core_v2.{hpp,cpp}`（`.o` **30,226 B**）、`dong/src/render/painter_v2.{hpp,cpp}`（`.o` **12,654 B**）。
  - **实测结果**：
    - 完整支持多 `<span>` 跨边界折行、6 种 `white-space`、`text-transform`、`word-break`/`overflow-wrap` + 中日韩禁则、`justify`、`ellipsis`/`line-clamp`、`letter/word-spacing`、`tab-size`、`line-height`、`text-indent`、`vertical-align`、原子 inline-block；`test_text_layout_core_v2` **114/114** 通过（`#32`）。
    - `ParagraphLayoutCache` 严格验证 `measureIntrinsic → getOrLayout → const findLayout → SlugTextSystemV2::emitGlyphInstances` 全程 **`shaping_passes == 1`**，干净第 2 帧 **`0` 次新增 shaping**（`#32`, `#43`, `#64`, `#73`）；`PainterV2` 对 `DOMArena` 与 `ParagraphLayoutCache` 严格 `const` 只读（**65/65** 通过，`#49`）。

---

### Phase M5：字体与文字渲染栈极简化（`HarfBuzz-lean` 直驱 `Slug`，移除 `FreeType` + `msdfgen`）

**目标**：利用 HarfBuzz 原生 OpenType 解析与轮廓提取能力直接驱动 Slug GPU 矢量文字管线，彻底砍掉 `FreeType`、`msdfgen` 以及 64–256 MB 的 MSDF 图集。

- [x] **M5-1 用 `HarfBuzz` 原生 `hb-ot` + `hb_font_draw_glyph` 替代 `FreeType`**（`#26`, `#39`, `#68`, `#71`）
  - **涉及路径**：`dong/src/render/hb_config_override.h`、`dong/src/render/font_face_registry.{hpp,cpp}`、`dong/src/render/font_resolver_v2.{hpp,cpp}`、`dong/third_party/freetype`（已删）。
  - **实测结果**：
    - `HarfBuzz 12.3.2` 通过 `hb_config_override.h` 覆盖 `HB_LEAN`（保留 `OT`/`DRAW`/`CFF`/`METRICS`/`STYLE`/`OPEN`/`MMAP`/`COLOR`/`BITMAP`/`MT` 及 HB 12.3.2 耦合所需的 `VAR`/`LAYOUT_FEATURE_PARAMS`，禁用 `AAT`/`MATH`/`META`/`NAME`/`PAINT`/`SUBSET`/`HINTING`/`VERTICAL`），`-Oz -fno-asynchronous-unwind-tables` 链接净增量约 **408 KiB**（较全量 `754.5 KiB` 降低 **46%**，`#26`）。
    - `FontFaceRegistry` 单 mmap 共享 10 面 TTC、支持 OTF CFF、CBDT PNG Emoji 提取、`hb_font_draw_glyph` C¹ 双二次拟合与多线程并发（`#26`）。
    - `FontResolverV2`（`.o` **27.4 KiB**）一次扫描 `/usr/share/fonts` **52 文件 / 80 面**耗时 **12.278 ms**，缓存命中 **126.9 ns/次**，直接解析 `name`/`OS/2` 修复自定义字体误映射 bug（`#39`）。

- [x] **M5-2 彻底移除 `msdfgen` 与 4 档 MSDF `GlyphAtlas`**（`#44`, `#52`, `#64`, `#68`, `#71`）
  - **涉及路径**：`dong/third_party/msdfgen`（已删）、`dong/src/render/color_emoji_atlas_v2.{hpp,cpp}`（`.o` **17.95 KiB**）、`dong/src/render/image_atlas_v2.{hpp,cpp}`（`.o` **44.7 KiB**）。
  - **实测结果**：
    - `ColorEmojiAtlasV2`（`STBI_ONLY_PNG`）与 `ImageAtlasV2` 均采用 **0 B 懒分配**（无 Emoji/图片时不分配任何 staging 缓冲），按需 shelf-pack + 预乘 RGBA8 + 1 px gutter + 脏行增量上传 + 满页纪元重置（`#44`, `#52`）。
    - 全 5 模块文字栈（`HarfBuzz-lean` + `FontFaceRegistry` + `FontResolverV2` + `TextLayoutCoreV2` + `SlugCacheV2` + `SlugTextSystemV2` + `ColorEmojiAtlasV2`）stripped 净增量仅 **510.3 KiB（522,528 B）**（`#64`）。

- [x] **M5-3 `Slug` GPU 管线升级：Instanced Quad + 半精度/整型纹理 + 脏行增量上传**（`#21`, `#30`, `#43`, `#48`, `#58`, `#73`）
  - **涉及路径**：`dong/backends/gpu/shaders/slug_text_v2.slang`、`dong/backends/gpu/shaders/dong_shader_types_v2.h`、`dong/src/render/slug/slug_cache_v2.{hpp,cpp}`、`dong/src/render/slug/slug_text_system_v2.{hpp,cpp}`。
  - **实测结果**：
    - Curve 纹理：`RGBA32_FLOAT`（16 B）→ **`RGBA16_FLOAT`（8 B，-50%）**，`[0,1]` 最大误差 **`2.44e-4 < 1e-3`**；Band 纹理：`RGBA32_FLOAT`（16 B）→ **`RG16_UINT`（4 B，-75%，0 采样器 `.Load()`）**；组合上限 **640 MiB → 192 MiB（-70%）**（`#21`, `#30`）。
    - 字形实例：`480 B/glyph` 展开三角网 → **`64 B/glyph` `DongSlugGlyphInstanceV2`（-86.7%，`SV_VertexID` 0..3，0 索引缓冲）**（`#21`）。
    - 支持 `[dirty_row_begin, dirty_row_end)` 脏行增量上传与 LRU 块淘汰（`epoch_` 递增）；实测首帧仅上传 **49,152 B（48 KiB，1 行 curve + 1 行 band）**，干净第 2 帧上传 **`0 B`**，全段中英文字形合为 **1 次 Instanced Draw**（`#48`, `#58`, `#73`）。

---

### Phase M6：渲染管线收敛、紧凑 POD 命令流与 CSS 视觉正确性修复

**目标**：清理 6 层重叠渲染抽象，消灭每帧胖结构体深拷贝，把常规 HUD Draw Call 压至个位数并修复视觉缺陷。

- [x] **M6-1 收敛渲染中间层 + 32–48B POD 命令流与帧线性 Arena**（`#23`, `#49`, `#68`）
  - **涉及路径**：`dong/src/render/render_ir_v2.{hpp,cpp}`（旧 `display_list.hpp`/`gpu_ir.hpp`/`painter.*`/`ui_pass_compiler.*` 已于 `#68` 退役）。
  - **实测结果**：`DisplayItemV2` = **48 B**（`is_trivially_copyable_v == true`），`GPUCommandV2` = **32 B**（`is_trivially_copyable_v == true`），外部 `ScrollSlot` 实时注入重平移，稳态 10 帧复用 `operator new` 堆分配次数 **`0`**（`#23`）。

- [x] **M6-2 非重叠图元跨类型重排合批（Draw Call 压降 80%+）**（`#23`, `#48`, `#58`, `#73`）
  - **实测结果**：`RenderBatchCompilerV2` 2D AABB 空间不相交分桶 + `ImageAtlas` 并入 `UberQuad` 材质分支；`game_ui2` 模拟（72 图元 / 28 文字 run / 4 重叠弹窗徽章）从 `57` 压至 **`3` draws（-94.7%）**（`#23`）；真实 Vulkan `llvmpipe` `GpuDriverV2` 实测 `test_gpu_driver_v2_vk` 与 `test_dong_v2_e2e_vk` 均为 **`1` 个 `UIMain` Pass、`2` 次 Instanced Draw（`uber=1, slug=1`）**（`#48`, `#58`, `#73`）。

- [x] **M6-3 修复 CSS 渲染正确性缺陷（预乘 Alpha、四角独立圆角、抗锯齿圆角裁剪、堆叠上下文）**（`#21`, `#37`, `#41`, `#49`, `#58`, `#73`）
  - **实测结果**：
    - `uber_quad_v2.slang` + `slug_text_v2.slang` 全管线统一预乘 Alpha（`One, InvSrcAlpha`）、四角独立 `float4 radii` 解析式 SDF、`inset` Box Shadow、线性/径向/锥形多停点渐变、抗锯齿圆角裁剪（`clamp(0.5 - d, 0, 1)`）；`llvmpipe` 像素回读全部精准通过（`cell_span` TL/BR 裁剪、TR 锐角阴影、`span_edge_g=77<166`、`aa_px=26..120`，`#41`, `#58`, `#73`）。
    - `StackingContextBuilderV2`（迭代 CSS 2.2 Appendix E）修复跨包装层 `z-index` 逃逸、静态定位忽略 `z-index`、`opacity < 1` 多子元素自动隔离合成层及嵌套隔离层 `parent.layer_origin` 局部变换合成（`#37`, `#73`）。

---

### Phase M7：视频硬解插件化与宿主无 SDL 嵌入收口

**目标**：剥离源码内编译的 `FFmpeg` 与核心对 `SDL3` 的隐式耦合，完成轻量化宿主嵌入闭环。

- [x] **M7-1 移除内置 `FFmpeg` in-source 构建，固化外部纹理/硬解插件 ABI**（`#35`, `#68`）
  - **涉及路径**：`dong/include/dong_video_provider.h`（新增）、`dong/third_party/ffmpeg`（已删）、`dong/plugins/sdl/`（已删）。
  - **实测结果**：零 `FFmpeg`/`SDL3` 依赖的纯 C11/C++20 `dong_video_provider.h` 完成（支持 `RGBA8`/`BGRA8`/`NV12`/`NV21`/`I420`/`EXTERNAL_TEXTURE`、`BT601`/`BT709`/`BT2020`/`SRGB`、`DongVideoDecoderVTable` + 布局静态断言，`#35`）；内置 `FFmpeg` 源码与 `plugins/sdl/` 已彻底移除（`#68`）。平台原生硬解实现见下方剩余项。

- [x] **M7-2 全面脱离 `SDL3`：完成零 SDL 核心库、零 SDL 原生 `appcore` v2 与 4 个旗舰应用/CLI**
  - **涉及路径**：[`dong/appcore/include/dong_app.h`](../../../dong/appcore/include/dong_app.h)、[`dong/appcore/include/dong_overlay.h`](../../../dong/appcore/include/dong_overlay.h)、[`dong/appcore/include/dong_scene3d.h`](../../../dong/appcore/include/dong_scene3d.h)、[`dong/appcore/src/app_v2.cpp`](../../../dong/appcore/src/app_v2.cpp)、[`dong/appcore/src/overlay_v2.cpp`](../../../dong/appcore/src/overlay_v2.cpp)、[`dong/appcore/src/scene3d_v2.cpp`](../../../dong/appcore/src/scene3d_v2.cpp)、[`dong/examples/3d_screens_simple/main.c`](../../../dong/examples/3d_screens_simple/main.c)、[`dong/examples/dong_app_gpu/main.c`](../../../dong/examples/dong_app_gpu/main.c)、[`dong/examples/minimal_gpu/main.c`](../../../dong/examples/minimal_gpu/main.c)、[`dong/examples/html_render_test_gpu.cpp`](../../../dong/examples/html_render_test_gpu.cpp)。
  - **实测结果**：
    - `libdong.so`（含完整 Vulkan 渲染器：`ldd` 仅 `libvulkan.so.1`, `libm.so.6`, `libc.so.6`，零 `libX11` / 零 `SDL3`；`-Dvulkan=false` 仅 `libm.so.6`, `libc.so.6`）与 `html_render_test`（`ldd` 仅 `libvulkan`, `libm`, `libc`）均 **0 `SDL3`、0 `libX11` 依赖**。
    - `appcore` v2 直接以原生 X11 Xlib / Win32 + 优雅无头回退 + `CLOCK_MONOTONIC` 驱动 `VulkanOpsV2` 交换链与共享 `DongRenderContextV2`（**0 `SDL3`、0 运行时 Slang、0 QuickJS**），支持 3D 透视屏幕射线拾取、HUD 优先输入路由及 `DONG_GPU_DUMP_WORLD_DIR` `.png`/`.bmp` 抓帧。
    - 全部 4 个旗舰示例/CLI 均已迁移并通过实时 `xvfb-run` + `VK_LAYER_KHRONOS_validation`（0 errors / 0 warnings）与视觉人工核验：`3d_screens_simple`（20 块 3D HTML 屏幕 + 4 块发光区域标题牌 + 程序化抗锯齿网格地面 + C ABI 实时 HUD）、`dong_app`、`minimal_dong_demo`、`html_render_test`（`--batch examples/data/tests` **279/279** 零失败，耗时 `7.99 s`）。

---

### 剩余外部 / 后续收口项（Remaining External & Follow-up `[ ]` Items）

> 说明：本仓库 Linux `x86_64` 范围内的核心架构现代化、全链路 Vulkan 渲染导出、无 SDL3 `appcore` v2、全部 4 个示例/CLI 与遗留死代码清理均已完成；以下仅余**跨仓库外部依赖 / 非本机平台**项：

- [ ] 上游 `in-dreaming/gpu` 侧直接从 `BindingDesc[]` 构建管线布局（消除 `slang::ISession`）；同时注记 `dong/third_party/gpu` 当前 pinned commit `a2f909e0` 在远端不可达（本地检查使用 `origin/main` = `e1e14d92`）。
- [ ] Windows 构建期 `DXIL` 离线预编译与签名（Linux 已验证 `SPIR-V`/`MSL`/`WGSL`；`dxil` 需构建机携带 `dxcompiler`）。
- [ ] 与 `tsfg` 编译器真实联调（阻塞于外部 `tsfg` R04 ABI 产出；Dong 侧 `dong/include/dong.tsfgabi` 与 55/55 `DONG_API` 导出已就绪并在 `3d_screens_simple` HUD 实时驱动中验证通过）。
- [ ] 各平台原生硬件视频解码后端实现（Windows MediaFoundation / macOS·iOS VideoToolbox / Android MediaCodec），接入 `dong_video_provider.h`。
- [ ] 跨平台 Windows / macOS 实机 CI 验证（Linux `x86_64` 已完成全部验证：`zig build -Doptimize=ReleaseSmall` 与 `Debug` 通过、`test-v2` **19/19** 全绿、`html_render_test --batch` **279/279** 通过、`g++ 13.3` ASan/UBSan/LSan **11/11** 零错误零泄漏、全部 **17/17** 公共 `.h` 严格 C11/C++20 零警告、实时 X11+Vulkan `3d_screens_simple`/`minimal_dong_demo`/`dong_app` 在 `VK_LAYER_KHRONOS_validation` 下 **0 errors / 0 warnings** 且 PNG 视觉核验通过）。

---

## 3. 全局里程碑验收红线（Final DoD）

| 指标项 | 改造前基线 | 终态验收红线 | 实测值与证据 | 核对状态 |
|---|---|---|---|---|
| **核心引擎动态库体积**（Release stripped） | 多 DLL 重复链接 + 运行时编译器共 **50–80+ MB** | **`<= 2.5 MB`** | **`libdong.so`（含完整 Vulkan 渲染器）= `1,663,784 B`（`1.59 MiB`）**，**118 个** C ABI 导出；`-Dvulkan=false` = **`1,540,296 B`（`1.47 MiB`）**；`dong_shaders_embedded.hpp` 嵌入 3 个 v2 shader（`uber_quad_v2`/`slug_text_v2`/`scene3d_textured_v2`）= `1,056,437 B`；独立旗舰可执行文件 `3d_screens_simple` = `1.53 MiB`、`dong_app`/`minimal_dong_demo`/`html_render_test` = `1.50 MiB` | [x] |
| **运行时外部着色器编译器 DLL**（`dxcompiler`/`dxil`/`spirv-cross`/`slang`） | 必需携带（~45–75 MB） | **`0 个（0 KB）`** | **`0 个（0 KB）`**；`ldd libdong.so` 仅 `libvulkan`/`libm`/`libc`（无 Vulkan 时仅 `libm`/`libc`），`ldd html_render_test` 仅 `libvulkan`/`libm`/`libc`，全部核心与 3D Demo 均 **0 `SDL3`、0 运行时 Slang、0 DXC** | [x] |
| **核心三方源码依赖数量** | 9+ 个 | **仅精简内核**（`Taffy` + `HarfBuzz-lean` + `in-dreaming/gpu`）+ 外部 `tsfg` | 全部 7 个淘汰依赖与孤儿 gitlink 已清除（`git submodule status` 退出码 `0`）；`Taffy` = `518,390 B` `.a`，`HarfBuzz-lean` ≈ `408 KiB`；上游 `in-dreaming/gpu` 无 `slang::ISession` 对接见剩余外部项 | [~] |
| **`game_ui2`（80 节点 / 28 文字 Run）GPU Draw Call** | 68 draws（GPU 耗时 ~6.5 ms） | **`<= 6 draws`（Reference 机 GPU 耗时 `<= 0.5 ms`）** | 模拟场景 **`57 → 3 draws`（-94.7%）**；真实 Vulkan `llvmpipe` `test_gpu_driver_v2_vk` & `test_dong_v2_e2e_vk` = **`1` Pass、`2` Instanced Draws（`uber=1, slug=1`）**（Reference 独立显卡实机 GPU 耗时待实机测量） | [~] |
| **单 View 基础字体/图集初始显存** | ~64 MB（4 档 MSDF 2048² 预建）+ Slug 纹理 | **`<= 8 MB`** | MSDF 图集已退役；`ColorEmojiAtlasV2` / `ImageAtlasV2` 均 **`0 B` 懒分配** + 帧钉住保护；Slug `RGBA16_FLOAT`+`RG16_UINT` 首帧脏行上传仅 **`49,152 B`（48 KiB）**、干净帧 **`0 B`**；多 View 共享单一 `DongRenderContextV2` | [x] |
| **23 屏 1080p 3D 场景无用 CPU 帧缓冲内存** | ~191 MB（`CPUBufferSurface` 空分配） | **`0 MB`** | **`0 B`**；多屏共享单 `VulkanOpsV2`/`DongRenderContextV2` 直接渲染至 GPU 纹理，3D Demo 20 屏无多余 CPU 帧缓冲 | [x] |
| **单 DOM 元素平均内存占用**（含 `ComputedStyle`） | ~3.5 – 6 KB + ~20 KB QuickJS 包装 | **`<= 300 Bytes`（`0 B` 脚本包装开销）** | **`253.4 B/元素`**（1,000 元素 + 样式 = `253,377 B` / `247.4 KB` used、`254,030 B` / `248.1 KB` cap），`QuickJS` 包装 = **`0 B`** | [x] |
| **端到端渲染、交互、批量回归与退出稳定性** | GPU 示例退出触发 `0xC0000005` 堆损坏 | **零崩溃、零泄漏、视觉与校验层全绿** | **Linux `x86_64` 全量通过**：`test-v2` **19/19**（含 `test_render_context_v2` 179/179）、`html_render_test --batch` **279/279**（`7.99 s`）、`g++ 13.3` ASan/UBSan/LSan **11/11** 零泄漏零错误、**17/17** 公共 `.h` 严格 C11/C++20 零警告、实时 X11+Vulkan `3d_screens_simple`/`dong_app`/`minimal_dong_demo` 在 `VK_LAYER_KHRONOS_validation` 下 **0 errors / 0 warnings** 且视觉 PNG 审计通过；Windows/macOS 实机 CI 待验 | [~] |
