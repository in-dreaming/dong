# 从源码构建

所有命令在 `dong/` 子目录执行（纯 **Zig 0.16** 构建根目录，零 CMake / 零 FreeType / 零 Lexbor / 零 Yoga / 零 SDL3）。

## 基本命令

```bash
cd dong

# 全量构建（libdong.so/.a + libdong_appcore.a + 旗舰示例 + 公开头文件）
zig build -Doptimize=ReleaseFast

# 仅构建核心库与头文件（适合引擎嵌入或无头环境）
zig build dong-core -Doptimize=ReleaseFast
zig build dong-core -Dvulkan=false -Doptimize=ReleaseFast
zig build dong-core -Dtsfg=false -Dvulkan=false -Doptimize=ReleaseFast

# 构建 AppCore v2 与全部示例
zig build examples -Doptimize=ReleaseFast

# 拉取 / 校验 tsfg v1.0.0-rc.8 SDK（含 runtime-targets）
zig build tsfg-sdk
zig build tsfg-sdk -Dtsfg-aot=true

# 编译 @dong/ui (dong_ui.tpkg) 与所有 tsfg 示例/测试脚本
zig build tsfg-ui
zig build tsfg-ui -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable

# 构建 WebAssembly 单 .wasm Reactor（Browser + 微信/抖音小游戏）
zig build web

# 运行全部 21 项 v2 测试（15 核心 + 5 Vulkan + 1 Taffy C-ABI）
zig build test-v2 -Doptimize=ReleaseFast

# 运行全部 36 项 tsfg VM + AOT 单元测试
zig build run-tsfg-unit-tests -Doptimize=ReleaseFast
```

## 构建选项

| 选项 | 默认值 | 说明 |
|------|--------|------|
| `-Doptimize=<mode>` | `Debug` | `Debug` / `ReleaseSafe` / `ReleaseFast` / `ReleaseSmall` |
| `-Dtarget=<triple>` | 宿主 | 交叉编译目标（Android/OpenHarmony 自动禁用 Vulkan，iOS 仅生成静态库） |
| `-Dvulkan=<bool>` | Linux/Windows 非移动目标为 `true` | 编译 `dong_gpu_vk_ops_v2.cpp`、AppCore v2 与旗舰示例 |
| `-Dtsfg=<bool>` | `true` | `false` 时链接 `src/script/tsfg_script_stub_v2.cpp` 安全桩实现 |
| `-Dtsfg-aot=<bool>` | `false` | `tsfg-sdk` 拉取 AOT 工具链，`tsfg-ui` 输出 `hot-dll` / `hot-so` |
| `-Dtsfg-aot-profile=<p>` | `release-patchable` | `dev-hotreload` \| `release-patchable` \| `release-lto` |
| `-Drebuild-taffy=<bool>` | `false` | 强制重新运行 Cargo 构建并裁剪 `deps/taffy_ffi` 静态库 |

## Git 子模块

Dong v2 仅保留一个 Git 子模块 `dong/third_party/harfbuzz`：

```bash
git submodule update --init --recursive
```

## 依赖构建方式

| 依赖 | 构建方式 |
|------|----------|
| **HarfBuzz-lean** (`third_party/harfbuzz`) | 纯 Zig 0.16 (`zig build harfbuzz`) |
| **Taffy 0.17** (`deps/taffy_ffi`) | Cargo Rust FFI 静态库 + `strip_builtins.py`（自动使用 `llvm-ar` / `ar` / `zig ar`） |
| **stb_image** (`src/render/stb_image_impl.cpp`) | 单 TU 纯 C/C++ 编译 |
| **DejaVu Sans 兜底字体** (`src/render/embedded_fallback_font.cpp`) | 内嵌只读字节数组，零运行时依赖 |
| **tsfg v1.0.0-rc.8** (`third_party/tsfg_sdk`) | `scripts/download_tsfg_sdk.py`（支持 `--from-dir` / `TSFG_SDK_CACHE_DIR` 离线缓存与固定 SHA-256 校验） |
| **Slang 着色器字节码** (`backends/gpu/generated_shaders/dong_shaders_embedded.hpp`) | 离线预编译脚本 `scripts/precompile_slang_shaders.py` |

## 手动重建 Taffy Rust FFI 静态库

仅在修改 `deps/taffy_ffi/src/lib.rs` 后需要手动执行（或在 `zig build` 时加 `-Drebuild-taffy=true`）：

```bash
cd dong/deps/taffy_ffi

# Windows GNU（与 Zig 默认目标一致，显式指定 --target 避免 MSVC .lib 混用）
cargo build --release --target x86_64-pc-windows-gnu
python strip_builtins.py -i target/x86_64-pc-windows-gnu/release/libdong_taffy.a -o target/x86_64-pc-windows-gnu/release/libdong_taffy.stripped.a

# WebAssembly (wasm32-wasip1)
cargo build --release --target wasm32-wasip1
python strip_builtins.py -i target/wasm32-wasip1/release/libdong_taffy.a -o target/wasm32-wasip1/release/libdong_taffy.stripped.a
```

`strip_builtins.py` 不含任何硬编码本机路径；按 `--ar` → `$AR` → `llvm-ar` → `ar` → `zig ar` 顺序解析归档工具。

## 离线 Slang 着色器预编译

`scripts/precompile_slang_shaders.py` 按 `--slangc` → `$SLANGC` → `PATH` → `$VULKAN_SDK/Bin/slangc(.exe)` → `$VK_SDK_PATH/Bin/slangc(.exe)` 顺序查找编译器，生成嵌入 SPIR-V、MSL 与 WGSL 的单头文件：

```bash
cd dong
python scripts/precompile_slang_shaders.py
# 或通过 Zig 步骤调用
zig build shaders
```

## tsfg SDK 离线镜像与校验

`scripts/download_tsfg_sdk.py` 内置 `v1.0.0-rc.8` 的 `linux-x64`、`linux-arm64` 与 `windows-x64` SHA-256 校验和，支持离线目录回退：

```bash
# 使用本地缓存目录
python scripts/download_tsfg_sdk.py --with-runtime-targets --from-dir /path/to/tsfg-cache

# 或通过环境变量
TSFG_SDK_CACHE_DIR=/path/to/tsfg-cache zig build tsfg-sdk
```

## 交叉编译

```bash
# Linux 目标
zig build -Dtarget=x86_64-linux-gnu -Dvulkan=false dong-core
zig build -Dtarget=aarch64-linux-gnu -Dvulkan=false dong-core

# Android / OpenHarmony（自动禁用 Vulkan，Android 自动跳过 -lpthread）
zig build -Dtarget=aarch64-linux-android dong-core
zig build -Dtarget=aarch64-linux-ohos dong-core

# iOS（仅构建静态 libdong.a）
zig build -Dtarget=aarch64-ios dong-core
```

macOS 动态库（`libdong.dylib`）仅在 macOS 宿主上链接；非 macOS 宿主交叉编译 Darwin 目标时自动跳过共享库步骤。
