# 开发者文档

维护者、Phase 实现者与 AI 编排使用的文档。使用者请从 [docs/README.md](../README.md) 开始。

## 路线图与规格

| 文档 | 说明 |
|------|------|
| [roadmap-full.md](./roadmap-full.md) | 完整路线图 + DoD |
| [phase0/](./phase0/) · [phase1/](./phase1/) · [phase2/](./phase2/) | Milestone 规格 |
| [perf-budget.md](./perf-budget.md) | 各场景性能预算 |
| [gap-analysis.md](./gap-analysis.md) | Web 标准缺口（维护者） |

## 架构深度规格

| 文档 | 说明 |
|------|------|
| [arch/architecture-modernization-plan.md](./arch/architecture-modernization-plan.md) | 底层架构现代化与极致瘦身执行方案（Slang 离线预编译 / tsfg 直连 / Taffy / HarfBuzz+Slug） |
| [arch/react-reconciler-spec.md](./arch/react-reconciler-spec.md) | React Host Config 完整映射 |
| [arch/text-rendering-spec.md](./arch/text-rendering-spec.md) | MSDF/Slug 实现细节 |
| [arch/libraries-and-legacy.md](./arch/libraries-and-legacy.md) | 库分层与 legacy API |
| [design/tsfg-script-engine-refactor.md](./design/tsfg-script-engine-refactor.md) | 脚本引擎全面切换至 tsfg 重构设计 |
| [design/dong-tsfg-roadmap-p1-p3.md](./design/dong-tsfg-roadmap-p1-p3.md) | Dong × tsfg P1/P2/P3 演进方案（DevTools、tsfg v1.0.0、Godot 4 集成） |
| [design/](./design/) | RT-free DrawList、HDR 等方向设计 |

## 工程与测试

| 文档 | 说明 |
|------|------|
| [orchestration/](./orchestration/) | 多 CLI 编排 |
| [test-catalog.md](./test-catalog.md) | 测试用例目录 |
| [manual-test-checklist.md](./manual-test-checklist.md) | 人工自测清单 |
| [build-sdk-examples.md](./build-sdk-examples.md) | SDK 示例构建 |
| [optimization/profile-loop.md](./optimization/profile-loop.md) | Profile 闭环方法论 |

## 调试笔记

| 文档 | 说明 |
|------|------|
| [debug/font-troubleshooting.md](./debug/font-troubleshooting.md) | 字体问题索引 |
| [debug/profiler.md](./debug/profiler.md) | Profiler 使用 |
| [debug/multi_frame_render_debug.md](./debug/multi_frame_render_debug.md) | 多帧渲染调试 |

## WIP

[wip/backlog.md](./wip/backlog.md) · [wip/video.md](./wip/video.md)
