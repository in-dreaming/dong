# 环境变量

Dong 通过 `DONG_*` 环境变量配置运行时行为。

## 日志

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_LOG_LEVEL` | `ERROR` / `WARN` / `INFO` / `DEBUG` | `INFO` |
| `DONG_LOG_TO_STDOUT` | `1` 输出到 stdout | stderr |

## 脚本引擎（tsfg）

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_TSFG_PREFER_AOT` | `1` 优先加载当前平台 AOT 原生库（`.dll`/`.so`/`.dylib`），未找到时回退 `.tbc` | `0`（VM `.tbc`） |
| `DONG_TSFG_FUEL` | 单次 tsfg 脚本调用的 Semantic Fuel 预算上限（防死循环） | `100000` |
| `DONG_TSFG_MAX_DEPTH` | 单次 tsfg 脚本调用的最大调用栈深度 | `64` |
| `DONG_LIVE_RELOAD` | `1` 开启开发期 HTML 与 `.tbc` 模块热重载（等价 `DONG_HOT_RELOAD=1`） | 关 |

## 文本渲染

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_TEXT_RENDERER` | `slug` / `msdf` / `auto` | `auto` |

## GPU / 渲染

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_GPU_STATS` | `1` 每帧输出 GPU 统计 | 关 |
| `DONG_FORCE_FULL_REPAINT` | `1` 强制全量重绘 | 关 |
| `DONG_ATLAS_FORMAT` | `BC7` / `ASTC` 压缩纹理图集 | RGBA8 |

## Profiler

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_PROFILER` | `1` 启用 Chrome Trace（并同步开启 `tsfg_engine_enable_profiling`） | 关 |
| `DONG_PROFILER_OUTPUT` | Trace 输出路径 | `trace.json` |

## 3D Scene

| 变量 | 说明 | 默认 |
|------|------|------|
| `DONG_SCENE3D_OVERLAY_TICK_HZ` | 使用 overlay API 的 screen 刷新率 | `30` |

## 调试

| 变量 | 说明 |
|------|------|
| `DONG_DEBUG_EVENT_BRIDGE` | 事件桥调试日志 |
| `DONG_DEBUG_VIDEO` | 视频播放调试日志 |

Windows 设置示例：

```cmd
set DONG_LOG_LEVEL=DEBUG
set DONG_GPU_STATS=1
set DONG_TSFG_PREFER_AOT=1
set DONG_LIVE_RELOAD=1
```

Linux / macOS：

```bash
export DONG_LOG_LEVEL=DEBUG
export DONG_GPU_STATS=1
export DONG_TSFG_PREFER_AOT=1
export DONG_LIVE_RELOAD=1
```

## 相关文档

- [脚本 API 参考](./js-api.md)
- [快速开始](../getting-started/quickstart.md)
- [贡献指南](../../CONTRIBUTING.md) § 日志与调试
