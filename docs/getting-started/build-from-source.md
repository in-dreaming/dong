# 从源码构建

所有命令在 `dong/` 子目录执行（纯 **Zig 0.16** 构建根目录，零 CMake、零 FreeType、零 Lexbor、零 Yoga、零 QuickJS、零 FFmpeg、零 SDL3）。

## 基本命令

```bash
cd dong

# 全量构建（libdong.so/.a + libdong_appcore.a + 旗舰示例 + 公开头文件）
zig build -Doptimize=ReleaseFast

# 仅构建核心库与头文件（适合引擎嵌入或无头环境）
zig build dong-core -Doptimize=ReleaseFast
zig build dong-core -Dvulkan=false -Doptimize=ReleaseFast
zig build dong-core -Dtsfg=false -Doptimize=ReleaseFast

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
zig build web -Dtsfg=false

# 自动化构建矩阵验证脚本
python scripts/verify_build_matrix.py
```

## 测试套件

```bash
cd dong

# Dong v2 C++ / C-ABI / Vulkan 单元测试
# 当前 dong/build.zig 已注册 22 项（1 Taffy + 16 单元测试 + 5 Vulkan 测试）；
# Wave 4 合入 test_appcore_v2 / test_media_av_v2 / test_fuzz_resilience_v2 后共 25 项
zig build test-v2 -Doptimize=ReleaseFast

# tsfg 单元测试（48 项：24 VM + 24 AOT_DYNAMIC）
zig build run-tsfg-unit-tests -Dtsfg-aot=true -Doptimize=ReleaseFast

# Web / 小游戏 Node 单元测试、Wasm E2E 与黄金像素回归
node packages/dong-web/test/run_tests.mjs        # 10/10
node packages/dong-minigame/test/run_tests.mjs   # 11/11 (< 18,500 B brotli, < 35,500 B raw)
node tests/wasm_e2e_test.mjs                     # 7/7
python scripts/run_golden_regression.py          # 5/5 (Lavapipe RMSE <= 2.0)
```

### `test-v2` 注册测试清单（25 项）

- **Taffy C-ABI（1 项）**：`test_dong_taffy`
- **无 Vulkan 单元测试（18 项）**：`test_mini_html_parser`、`test_dom_style_v2`、`test_render_ir_v2`、`test_stacking_context_v2`、`test_text_layout_core_v2`、`test_slug_cache_v2`、`test_painter_v2`、`test_gpu_driver_v2`、`test_hb_slug`、`test_font_resolver_v2`、`test_color_emoji_atlas_v2`、`test_image_atlas_v2`、`test_slug_text_system_v2`、`test_v2_text_stack`、`test_dong_runtime_v2`、`test_host_drawlist_v2`、`test_media_av_v2`、`test_fuzz_resilience_v2`
- **Vulkan / AppCore 集成测试（6 项）**：`test_vulkan_spirv_smoke`、`test_gpu_driver_v2_vk`、`test_dong_v2_e2e_vk`、`test_render_context_v2`、`test_v2_restored_pillars`、`test_appcore_v2`

## 构建选项

| 选项 | 默认值 | 说明 |
|------|--------|------|
| `-Doptimize=<mode>` | `Debug` | `Debug` / `ReleaseSafe` / `ReleaseFast` / `ReleaseSmall` |
| `-Dtarget=<triple>` | 宿主 | 交叉编译目标（Android/OpenHarmony 自动禁用 Vulkan，iOS 仅生成静态库） |
| `-Dvulkan=<bool>` | 桌面 Linux/Windows 为 `true` | 编译 `dong_gpu_vk_ops_v2.cpp`、AppCore v2 与旗舰示例 |
| `-Dtsfg=<bool>` | `true` | `false` 时链接 `src/script/tsfg_script_stub_v2.cpp` 安全桩实现 |
| `-Dtsfg-aot=<bool>` | `false` | `tsfg-sdk` 拉取 AOT 工具链，`tsfg-ui` 输出 `hot-dll` / `hot-so` |
| `-Dtsfg-aot-profile=<p>` | `release-patchable` | `dev-hotreload` \| `release-patchable` \| `release-lto` |
| `-Dtsfg-static-modules=<list>` | 未设置 | 逗号分隔的 `tsfg` 应用名列表，编译为静态 AOT `.o` |
| `-Dinclude-gtc=<bool>` | `false` | 运行 `zig build shaders` 时一并输出 GTC compute shader |
| `-Drebuild-taffy=<bool>` | `false` | 强制重新运行 Cargo 构建并裁剪 `deps/taffy_ffi` 静态库 |

## Git 子模块与依赖构建

Dong v2 仅保留一个 Git 子模块 `dong/third_party/harfbuzz`：

```bash
git submodule update --init --recursive
```

| 依赖 | 构建方式 |
|------|----------|
| **HarfBuzz-lean** (`third_party/harfbuzz`) | 纯 Zig 0.16 (`zig build harfbuzz`) |
| **Taffy 0.17** (`deps/taffy_ffi`) | Cargo Rust FFI 静态库 + `strip_builtins.py` |
| **stb_image** (`src/render/stb_image_impl.cpp`) | 单 TU 纯 C/C++ 编译 |
| **DejaVu Sans 兜底字体** (`src/render/embedded_fallback_font.cpp`) | 内嵌 14,672 B 只读字节数组 |
| **tsfg v1.0.0-rc.8** (`third_party/tsfg_sdk`) | `scripts/download_tsfg_sdk.py`（支持 `--from-dir` / `TSFG_SDK_CACHE_DIR` 与 SHA-256 校验） |
| **Slang 着色器字节码** (`backends/gpu/generated_shaders/dong_shaders_embedded.hpp`) | `scripts/precompile_slang_shaders.py`（SPIR-V / MSL / WGSL） |

## 离线 Slang 着色器预编译与 Taffy 重建

```bash
cd dong
python scripts/precompile_slang_shaders.py
# 或
zig build shaders
```

仅在修改 `deps/taffy_ffi/src/lib.rs` 或缺少目标平台静态库时重建 Taffy：

```bash
cd dong/deps/taffy_ffi
cargo build --release --target x86_64-pc-windows-gnu
python strip_builtins.py -i target/x86_64-pc-windows-gnu/release/libdong_taffy.a -o target/release/libdong_taffy.stripped.a
cargo build --release --target wasm32-wasip1
python strip_builtins.py -i target/wasm32-wasip1/release/libdong_taffy.a -o target/wasm32-wasip1/release/libdong_taffy.stripped.a
```

## 交叉编译

```bash
# 需要对应目标的预置 libdong_taffy.stripped.a 或本机已安装 cargo + Rust target
zig build -Dtarget=x86_64-linux-gnu -Dvulkan=false -Dtsfg=false dong-core
zig build -Dtarget=aarch64-linux-gnu -Dvulkan=false -Dtsfg=false dong-core
zig build -Dtarget=aarch64-linux-android -Dtsfg=false dong-core
zig build -Dtarget=aarch64-linux-ohos -Dtsfg=false dong-core
zig build -Dtarget=aarch64-ios -Dtsfg=false dong-core
```

macOS 动态库（`libdong.dylib`）仅在 macOS 宿主上链接；非 macOS 宿主交叉编译 Darwin 目标时自动跳过共享库步骤。PowerShell 5.1 传参时请对含变量的选项加双引号（如 `"-Dtarget=$tgt"`）。
