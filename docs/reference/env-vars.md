# 环境变量（Dong v2）

以下列出 Dong v2 源码（`src/`、`backends/`、`appcore/`、`examples/`）实际读取的全部 `DONG_*` 环境变量。

## 日志

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_LOG_LEVEL` | `ERROR` / `WARN` / `INFO` / `DEBUG`（`src/core/log.h`） | `INFO` |
| `DONG_LOG_TO_STDOUT` | `1` 时输出至 stdout（`src/core/log.h`、`src/core/platform.c`） | stderr |

## 脚本引擎与热重载

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_TSFG_PREFER_AOT` | `1` 时优先加载当前平台 AOT 动态库（`.dll`/`.so`/`.dylib`），未找到时回退至 `.tbc`（`src/script/tsfg_script_engine_v2.cpp`） | `0`（VM `.tbc`） |
| `DONG_LIVE_RELOAD` | `1` 时启用 AppCore 开发期实时重载（`appcore/src/app_v2.cpp`） | 关 |

## AppCore、无头运行与调试转储

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_HEADLESS` | `1` 时无窗口无头运行（`appcore/src/app_v2.cpp`） | 关 |
| `DONG_PREFER_SOFTWARE` | `1` 时优先选用软件 Vulkan 设备，如 Mesa Lavapipe（`appcore/src/app_v2.cpp`） | 关 |
| `DONG_AUTO_QUIT` | 达到指定帧数或条件后自动退出（`appcore/src/app_v2.cpp`、`examples/3d_screens_simple/main.c`、`examples/dong_app_gpu/main.c`） | 关 |
| `DONG_DUMP_FRAME` | 指定退出前截帧输出路径（`appcore/src/app_v2.cpp`） | 关 |
| `DONG_DATA_ROOT` | 覆盖 `3d_screens_simple` 数据目录路径（`examples/3d_screens_simple/main.c`） | 自动探测 exe 相邻 `data/` |
| `DONG_GPU_DUMP_WORLD_DIR` | 3D 屏幕纹理定期转储输出目录（`appcore/src/scene3d_v2.cpp`） | 关 |
| `DONG_GPU_DUMP_WORLD_EVERY` | 3D 屏幕纹理转储间隔帧数（`appcore/src/scene3d_v2.cpp`） | 关 |

## Profiler

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_PROFILER` | `1` 时启用 Chrome Trace 并同步启用 `tsfg` 性能追踪（`src/core/profiler.cpp`、`src/script/tsfg_script_engine_v2.cpp`） | 关 |
| `DONG_PROFILER_OUTPUT` | Chrome Trace JSON 输出路径（`src/core/profiler.cpp`） | `trace.json` |

## 常用构建与图形环境

| 变量 | 说明 |
|------|------|
| `VULKAN_SDK` / `VK_SDK_PATH` | Vulkan 头文件、`vulkan-1.lib` 与 `slangc` 查找根目录 |
| `VK_ICD_FILENAMES` | 指定软件或目标 Vulkan ICD JSON（如 Mesa Lavapipe） |
| `PYTHON` | 覆盖 `zig build` 与 `scripts/verify_build_matrix.py` 使用的 Python 3 解释器路径 |
| `SLANGC` | 覆盖 `scripts/precompile_slang_shaders.py` 使用的 `slangc` 路径 |
| `TSFG_SDK_CACHE_DIR` | 离线缓存目录，供 `scripts/download_tsfg_sdk.py` 复用 |

## 设置示例

PowerShell 5.1：

```powershell
$env:DONG_LOG_LEVEL = "DEBUG"
$env:DONG_PREFER_SOFTWARE = "1"
$env:DONG_TSFG_PREFER_AOT = "1"
$env:DONG_LIVE_RELOAD = "1"
```

Linux / macOS：

```bash
export DONG_LOG_LEVEL=DEBUG
export DONG_PREFER_SOFTWARE=1
export DONG_TSFG_PREFER_AOT=1
export DONG_LIVE_RELOAD=1
```

## 相关文档

- [脚本 API 参考](./js-api.md)
- [调试指南](../guide/debugging.md)
- [快速开始](../getting-started/quickstart.md)
