# 在 Zig 项目中依赖 Dong v2

Dong v2 使用纯 **Zig 0.16** 单源构建（[`dong/build.zig.zon`](../../../dong/build.zig.zon) 与 [`dong/build.zig`](../../../dong/build.zig)），零 CMake、零 FreeType、零 Yoga、零 Lexbor、零 QuickJS、零 FFmpeg 与零 SDL3 依赖。

## 克隆与子模块

Dong v2 仅保留一个 Git 子模块 `dong/third_party/harfbuzz`：

```bash
git clone --recurse-submodules <dong-repo-url>
cd dong/dong

# 若已克隆但未初始化子模块
git submodule update --init --recursive
```

## 构建核心静态/动态库

在 `dong/` 目录执行：

```bash
# 完整默认构建（含 Vulkan HAL、AppCore v2 与示例）
zig build -Doptimize=ReleaseFast

# 仅构建核心库与头文件（适合引擎嵌入或无头环境）
zig build dong-core -Doptimize=ReleaseFast
zig build dong-core -Dvulkan=false -Doptimize=ReleaseFast
zig build dong-core -Dtsfg=false -Dvulkan=false -Doptimize=ReleaseFast
```

产物位于 `dong/zig-out/`：

- `lib/libdong.a`（Windows 为 `lib/dong_static.lib`，避免与 `dong.dll` 的导入库 `lib/dong.lib` 冲突；宿主支持共享库时同时生成 `libdong.so` / `dong.dll`）
- `lib/libharfbuzz_lean.a`
- `lib/libdong_taffy.a`（Windows MSVC 为 `dong_taffy.lib`）
- `include/`：全部公开 C11/C++20 头文件（`dong_dom_abi.h`、`dong_tsfg_abi.h`、`dong_script_v2.h`、`dong_view_v2.h`、`dong_render_v2.h`、`dong_gpu_ops_v2.h`、`dong_drawlist_v2.h`、`dong_video_provider.h`、`dong_audio_sink_v2.h`、`dong_platform.h`、`dong_file_system.h`、`dong_logger.h`、`dong_clipboard.h`、`dong_http_client.h`、`dong_taffy.h`、`dong_shader_types_v2.h`、`dong_app.h`、`dong_scene3d.h`、`dong_overlay.h`、`dong_math.h`）

## 消费方 `build.zig.zon`

```zon
.{
    .name = .my_game,
    .version = "0.1.0",
    .dependencies = .{
        .dong = .{
            .path = "../vendor/dong/dong",
        },
    },
    .paths = .{ "" },
}
```

## 构建选项（`dong/build.zig`）

| 选项 | 默认值 | 说明 |
|------|--------|------|
| `-Doptimize=<mode>` | `Debug` | `Debug` / `ReleaseSafe` / `ReleaseFast` / `ReleaseSmall` |
| `-Dtarget=<triple>` | 宿主 | 交叉编译目标（Android/OpenHarmony 自动禁用 Vulkan；iOS 与非 macOS 交叉编译 Darwin 时仅生成静态库） |
| `-Dvulkan=<bool>` | 桌面 Linux/Windows 为 `true` | 编译 `dong_gpu_vk_ops_v2.cpp`、AppCore v2 与旗舰示例 |
| `-Dtsfg=<bool>` | `true` | `false` 时链接 `src/script/tsfg_script_stub_v2.cpp` 安全桩实现 |
| `-Dtsfg-aot=<bool>` | `false` | `tsfg-sdk` 拉取 AOT 工具链，`tsfg-ui` 输出 `hot-dll` / `hot-so` |
| `-Dtsfg-aot-profile=<p>` | `release-patchable` | `dev-hotreload` \| `release-patchable` \| `release-lto` |
| `-Dtsfg-static-modules=<list>` | 未设置 | 逗号分隔的 `tsfg` 应用名列表，编译为静态 AOT `.o` |
| `-Dinclude-gtc=<bool>` | `false` | 运行 `zig build shaders` 时一并输出 GTC compute shader |
| `-Drebuild-taffy=<bool>` | `false` | 强制重新运行 Cargo 构建并裁剪 `deps/taffy_ffi` 静态库 |

## 传递依赖与链接说明

链接 `libdong.a`（Windows 静态链接为 `dong_static.lib`）时按平台补链：

- **始终需要**：`libharfbuzz_lean.a`、`libdong_taffy.a`
- **启用 `-Dtsfg=true`（默认）时**：`tsfg_runtime` 静态库（来自 `third_party/tsfg_sdk/lib/` 或 `runtime-targets/lib/<slug>/`）
- **Windows**：`winhttp`（启用 `tsfg` 时另加 `kernel32`、`advapi32`、`bcrypt`、`ntdll`、`ws2_32`）
- **Linux（非 Android）**：`m`、`pthread`、`dl`（启用 Vulkan 时加 `vulkan`）
- **Android**：`m`、`dl`、`log`（无 `pthread`）
- **macOS / iOS**：`Metal`、`QuartzCore`、`IOSurface`、`Foundation`、`AVFoundation`、`CoreMedia`、`CoreVideo`、`AudioToolbox`

## 预编译 Taffy 静态库说明

仓库预置两份裁剪后的 `libdong_taffy.stripped.a`：

- `deps/taffy_ffi/target/release/libdong_taffy.stripped.a`（宿主 `x86_64-pc-windows-gnu`）
- `deps/taffy_ffi/target/wasm32-wasip1/release/libdong_taffy.stripped.a`（`wasm32-wasi` / `zig build web`）

交叉编译其他目标（如 `x86_64-linux-gnu`、`aarch64-linux-gnu`、`aarch64-linux-android`）时，环境需安装 `cargo` 与对应 Rust target，或提前放置 `deps/taffy_ffi/target/<rust-triple>/release/libdong_taffy.stripped.a`。

## 本地验证

```bash
cd dong
zig build dong-core -Dvulkan=false -Dtsfg=false
zig build web
python scripts/verify_build_matrix.py
```
