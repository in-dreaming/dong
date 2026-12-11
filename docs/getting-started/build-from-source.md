# 从源码构建

所有命令在 `dong/` 子目录执行（Zig 构建根目录）。

## 基本命令

```bash
cd dong

zig build                    # 构建全部（tsfg SDK + deps + dong + dong_gpu_backend + appcore + examples + tsfg-ui）
zig build examples           # 构建示例到 zig-out/bin
zig build deps               # 仅第三方依赖
zig build tsfg-sdk           # 拉取/校验 tsfg v1.0.0-rc.2 Binary SDK
zig build tsfg-ui            # 编译 @dong/ui (dong_ui.tpkg) 与 tsfg 示例/测试 (.tbc)
zig build -Dtsfg-aot=true    # 额外编译 AOT 原生 hot-dll / hot-so
```

### 图形后端（`-Dbackend`）

| 值 | 说明 |
|----|------|
| `gpu`（桌面默认） | 唯一官方 GPU 后端：`in-dreaming/gpu` + Slang（`dong_gpu_backend` + `dong_appcore` + 全部 examples） |
| `none` | 仅平台无关 `dong_core` 与第三方静态库（移动目标 / `libs-only` / 自定义游戏引擎嵌入） |

```bash
zig build examples -Dbackend=gpu          # 默认
zig build dong-core -Dbackend=none        # 无头/纯 Core
```

外部 Zig 项目集成见 [Zig Package 集成](../guide/integrations/zig-package.md)。

## 子模块

```bash
git submodule update --init --recursive
```

- GPU：`dong/third_party/gpu` 跟踪分支 **`main`**（`in-dreaming/gpu` 含嵌套子模块，必须 `--recursive`）。

优化级别：

```bash
zig build examples -Doptimize=Debug
zig build examples -Doptimize=ReleaseSmall
zig build examples -Doptimize-size=true   # 二进制体积优化
```

## 单独构建依赖

| 命令 | 说明 |
|------|------|
| `zig build tsfg-sdk` | `tsfg v1.0.0-rc.2` Binary SDK（静态 `tsfg_runtime` + `tsfgc`） |
| `zig build lexbor` | HTML 解析 |
| `zig build yoga` | Flexbox 布局 |
| `zig build freetype` | 字体 |
| `zig build harfbuzz` | 文本整形 |
| `zig build msdfgen` | MSDF 字体 |
| `zig build dong-core` | Dong Core 库（纯 Zig） |
| `zig build tsfg-ui` | 编译 `@dong/ui` 与 TypeScript 示例 |

## 配置文件

复制 `build.env.example` 为 `build.env`，配置平台路径：

| 文件 | 平台 |
|------|------|
| `build.env.windows.example` | Windows |
| `build.env.macos.example` | macOS |
| `build.env.android.example` | Android 交叉编译 |
| `build.env.ios.example` | iOS |
| `build.env.ohos.example` | HarmonyOS |

常用变量：`VULKAN_SDK_PATH`（供 `in-dreaming/gpu` 与 Slang 使用）。

## Windows 注意事项

- 使用 `clang-cl` + Ninja 进行 CMake 构建
- WSL 中若找不到 zig，使用 `cmd.exe /c zig build`
- 默认 Release 模式构建以避免 `_ITERATOR_DEBUG_LEVEL` 不匹配
- 需要安装 Vulkan SDK 并配置 `VULKAN_SDK` 环境变量

## 交叉编译

从 Windows 交叉编译 Linux：

```bash
zig build -Dtarget=x86_64-linux-gnu -Dlibs-only=true -p zig-out-linux-x64 deps
zig build -Dtarget=aarch64-linux-gnu -Dlibs-only=true -p zig-out-linux-arm64 deps
zig build -Dtarget=x86_64-linux-musl -Dlibs-only=true -p zig-out-linux-musl-x64 deps
```

辅助脚本：

```bash
python scripts/cross_compile.py all
python scripts/cross_compile.py linux-arm64
python scripts/cross_compile.py list
```

macOS/iOS 交叉编译需要 macOS SDK（仅在 macOS 主机可用）。

移动目标自动进入 `libs-only` 模式（`-Dbackend=none`），输出静态库供原生 App 集成。

## 着色器管线（Slang）

Dong 统一使用 Slang（`dong/backends/gpu/shaders/*.slang`）作为唯一着色器源码，由 `in-dreaming/gpu`（`slang-rhi`）按活跃后端编译到 SPIR-V / DXIL / Metal MSL，并支持加载预编译着色器字节码。

## 开发工具与测试

```bash
zig build run-tsfg-unit-tests   # tsfg C++ VM + AOT 单元测试
zig build run-feature-tests     # 功能测试套件
zig build render-all-tests      # 批量渲染 examples/data/tests/
zig build run-html-test -- <html> [out.bmp] [w] [h] [--frames N] [--call-after-frame0 <export>[:args]]
```

## 依赖构建方式

| 依赖 | 构建方式 |
|------|----------|
| Lexbor, Yoga, FreeType, HarfBuzz, msdfgen | Pure Zig |
| tsfg_runtime (`v1.0.0-rc.2`) | Binary SDK (`scripts/download_tsfg_sdk.py`) |
| Dong Core (`dong.dll`) | Pure Zig (`dong-core`) 或 CMake（单次编译） |
| GPU Backend (`dong_gpu_backend.dll`) & `in-dreaming/gpu` | CMake (`slang-rhi` + Slang) |
| AppCore (`dong_appcore.dll`) | CMake |

## 输出路径

使用绝对路径指定输出目录，避免嵌套 `zig-out/zig-out/` 路径。
