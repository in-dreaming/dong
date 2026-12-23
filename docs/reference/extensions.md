# Dong v2 扩展与原生音视频 ABI

本文档汇总 Dong v2 在标准 HTML/CSS 子集之上提供的私有扩展与公开 C11/C++20 媒体/渲染接口。

## 1. 原生 `<video>` v2 与 `DongAudioSinkV2`

Dong v2 提供零 FFmpeg、零 SDL3 的原生音视频管线：

### 1.1 `include/dong_video_provider.h`（ABI v2）

- **向后兼容**：`DONG_VIDEO_PROVIDER_API_VERSION = 2u`，同时接受 v1（`api_version == 1u`）前缀布局（`DONG_VIDEO_DECODER_VTABLE_V1_SIZE`）。
- **核心结构尺寸（64 位）**：`DongVideoDecoderVTable` 为 `168 B`、`DongVideoFrameDesc` 为 `176 B`、`DongVideoPlane` 为 `32 B`、`DongVideoStreamInfo` 为 `40 B`、`DongVideoAudioInfo` 为 `16 B`、`DongVideoStats` 为 `32 B`。
- **v2 增量音频回调**：在 `reserved[4]` 之后追加 `get_audio_info`（偏移 `136`）与 `acquire_audio_frames`（偏移 `144`），提取交错 `f32` PCM 音频帧（通过 `dong_video_vtable_has_get_audio_info` 与 `dong_video_vtable_has_acquire_audio` 守卫读取）。
- **`open_memory` VFS 沙箱契约**：`VideoControllerV2` 通过严格 VFS 沙箱解析本地或 `vfs://` 媒体字节后调用 `open_memory`，解码器必须在返回前拷贝或持有字节，调用方可立即释放源缓冲。
- **像素格式与色彩空间**：支持 `RGBA8`、`BGRA8`、`NV12`、`NV21`、`I420` 与零拷贝 `EXTERNAL_TEXTURE`，以及 `BT601`/`BT709`/`BT2020`/`SRGB`、`LIMITED`/`FULL` 量程。
- **内置平台原生解码器（`dong/src/media/`）**：
  - **Windows**：`video_provider_mf.cpp`（Media Foundation 异步硬解 + `MemoryByteStream` `open_memory` + 音频提取）
  - **macOS / iOS**：`video_provider_apple.mm`（`AVAssetReader` / `CoreMedia` / `CoreVideo` / `AudioToolbox`）
  - **Android**：`video_provider_android.cpp`（零编译期依赖，`dlopen` `AMediaCodec`）
  - **Linux**：`video_provider_linux.cpp`（零编译期依赖，`dlopen` GStreamer 1.0）

### 1.2 `include/dong_audio_sink_v2.h`（C11/C++20）

跨平台低延迟交错 `f32` PCM 输出与 **Audio Master Clock** A/V 同步（`DongAudioSinkConfigV2` 16 B）：

| 平台 | 后端 | 依赖策略 |
|------|------|----------|
| Windows | `WASAPI` 共享模式 | 动态加载 `ole32.dll` + 本地 GUID |
| macOS / iOS | `CoreAudio` `AudioQueue` | 系统 `AudioToolbox` framework |
| Linux（非 Android） | `libpulse-simple.so.0` → `libasound.so.2` | 运行期 `dlopen`，零硬链接 |
| Android | `libaaudio.so` | 运行期 `dlopen`，零硬链接 |
| WebAssembly | 宿主回调 / 虚拟时钟 | 单线程，零线程开销 |
| 全部平台回退 | `DONG_AUDIO_BACKEND_VIRTUAL` / `HOST_CALLBACK` | `steady_clock` 虚拟时钟或引擎混音总线 |

- **宿主混音总线钩子**：`dong_audio_sink_v2_set_host_callback()` 支持推模式（回调返回 `frame_count` 立即推进主时钟）与拉模式（返回 `0` 留存环形缓冲，由宿主实时音频线程调用 `dong_audio_sink_v2_pull_pcm()` 拉取）。
- **自动重采样与声道适配**：`dong_audio_sink_v2_write_pcm()` 在源采样率或声道数不同时自动执行线性重采样与单/双/多声道转换。
- **Audio Master Clock**：`dong_audio_sink_v2_get_clock_us()` 返回 `base_pts_us + played_samples * 1_000_000 / sample_rate`，驱动 `VideoControllerV2` 音画同步。

## 2. 公开 C ABI 扩展头文件（`dong/include/`）

| 头文件 | 用途 |
|--------|------|
| `dong_gpu_ops_v2.h` | 独立 C11 GPU HAL（192 B `DongGpuOpsV2`、56 B `DongGpuSurfaceOpsV2`、72 B `DongGpuExternalTextureDescV2`） |
| `dong_drawlist_v2.h` | 宿主无关 `DongDrawListV2` ABI v3（288 B `DongDrawCmdV2`、CPU 二次贝塞尔字形栅格化器） |
| `dong_tsfg_abi.h` | 零封送 DOM / Style / 32 B `DongDomMutation` / 64 B `DongUiEvent` / SceneGraph / 64 B `DongQuadInstance` |
| `dong_script_v2.h` | `DongScriptEngineV2`（VM / `AOT_DYNAMIC` / `AOT_STATIC` / `.tpak` / 热重载 / 诊断） |
| `dong_video_provider.h` | `<video>` 解码插件与宿主外部纹理/音频提取 ABI v2 |
| `dong_audio_sink_v2.h` | 跨平台 PCM 音频输出、宿主混音回调与主时钟 |
| `dong_platform.h` / `dong_file_system.h` / `dong_clipboard.h` / `dong_http_client.h` / `dong_logger.h` | VFS、剪贴板、HTTP、日志与平台钩子 |

## 3. HTML / CSS / 属性扩展

| 类型 | 名称 | 用途 |
|------|------|------|
| HTML 元素 | `<host-view data-host-view-id="N">` | 宿主引擎渲染区域占位（在 `DongDrawListV2` 中产出 `DONG_DRAW_V2_HOST_VIEW`） |
| HTML 脚本 | `<script type="application/tsfg" src="app.tbc" data-aot="app.dll">` | 声明预编译 `tsfg` 模块 |
| CSS 属性 | `nav-up` / `nav-down` / `nav-left` / `nav-right` | 手柄空间导航显式覆盖 |
| 属性 | `data-host-view-id` / `data-nav-trap` / `data-dong-native-tooltip` | 宿主视图 ID / 导航陷阱容器 / 原生提示 |

## 4. 命名约定与兼容性

- 自定义属性与前缀：`dong-*`、`--dong-*`、`data-dong-*`、`dong_*`（C API）、`DONG_*`（环境变量）。
- 所有扩展为纯加法，不影响标准 HTML/CSS 子集的解析与渲染。

## 相关文档

- [架构概览](../architecture/overview.md)
- [渲染管线与 GPU HAL](../architecture/render-pipeline.md)
- [脚本 API 参考](./js-api.md)
- [Godot 4.3+ 集成指南](../guide/integrations/godot.md)
