# Dong 文档

> **单一文档入口** — 所有用户与维护者资料位于 `docs/` 目录。

---

## Getting Started

| 文档 | 说明 |
|------|------|
| [快速开始](./getting-started/quickstart.md) | 5 分钟跑起第一个 Dong v2 示例 |
| [从源码构建](./getting-started/build-from-source.md) | 纯 Zig 0.16 构建选项、测试矩阵与交叉编译 |
| [调试指南](./guide/debugging.md) | 日志、Profiler、无头渲染与回归验证 |

## Overview

| 文档 | 说明 |
|------|------|
| [定位与边界](./overview/positioning.md) | Dong 的目标场景与能力边界 |
| [路线图](./roadmap.md) | 历史路线图摘要 |
| [完整路线图](./developer/roadmap-full.md) | 维护者 Phase DoD 与决策记录 |

## Guide

| 文档 | 说明 |
|------|------|
| [渲染模式](./guide/render-modes.md) | DOM / Scene Graph / Direct Draw 三轨与增量机制 |
| [Godot 4.3+ GDExtension 集成](./guide/integrations/godot.md) | `DongContextSingleton`、`DongViewControl`、`DongScreen3D` 与 DrawList ABI v3 |
| [在 Zig 项目中依赖 Dong v2](./guide/integrations/zig-package.md) | Zig 包、构建选项、链接依赖与预编译 Taffy 说明 |
| [React / Preact（已退役）](./guide/react-preact.md) | QuickJS / Preact 退役说明与 `tsfg` 迁移入口 |
| [Unreal Engine 集成（草案）](./guide/integrations/unreal-engine.md) | UE adapter 方向草案 |
| [Unity 集成（草案）](./guide/integrations/unity.md) | Unity adapter 方向草案 |

## Architecture

| 文档 | 说明 |
|------|------|
| [架构概览](./architecture/overview.md) | 库分层、公开 C ABI 与模块职责 |
| [渲染管线与 GPU HAL](./architecture/render-pipeline.md) | `SharedPaintFrontendV2`、`dong_gpu_ops_v2.h`、Vulkan/Metal/WebGPU、Dual-Kawase 与 DrawList ABI v3 |
| [文本渲染](./architecture/text-rendering.md) | Multi-span IFC、UAX #9 Bidi、可变字体、COLRv1、`SlugCacheV2` 帧锁定与 `cmap` 位图 |

## Reference

| 文档 | 说明 |
|------|------|
| [特性索引](./reference/features-index.md) | Wave 1–4 统一架构能力索引与测试套件 |
| [CSS 子集](./reference/css-subset.md) | 251 项 `DONG_PROP_*`、9-slice、选择器、`@media` 与布局矩阵 |
| [脚本 API 参考](./reference/js-api.md) | `tsfg v1.0.0-rc.8`、零封送 `dong_tsfg_abi.h` 与 48 项测试 |
| [Dong 扩展与音视频 ABI](./reference/extensions.md) | `dong_video_provider.h` v2、`dong_audio_sink_v2.h` 与私有扩展 |
| [环境变量](./reference/env-vars.md) | 源码实际读取的 `DONG_*` 与构建变量 |
| [第三方许可证](./reference/third-party-licenses.md) | 依赖库许可证 |

## Developer（维护者）

历史设计、性能预算与归档阶段记录：

→ [developer/README.md](./developer/README.md)

## 示例资源

HTML 测试页位于 `dong/examples/data/`，构建输出位于 `dong/zig-out/bin/data/`。
