# React / Preact 集成（已退役）

> [!NOTE]
> QuickJS 运行时以及基于 `react-reconciler` / Preact 的 JS Bundle 方案已从 Dong 主干正式退役移除。

Dong 现已全面切换至 **`tsfg v1.0.0-rc.1` 静态 TypeScript 引擎** 与官方 **`@dong/ui`** 标准库（`dong_ui.tpkg`）：

- **零 JS 引擎与 Node.js 构建链依赖**：不再需要 `esbuild`、`node_modules` 或外部打包器，由 `zig build tsfg-ui` 直接调用 `tsfgc` 编译 `.tbc` 字节码与 AOT 原生动态库（`.dll` / `.so`）。
- **细粒度响应式 UI**：使用 `@dong/ui` 提供的 `Signal<T>`、`Computed<T>` 与词法闭包事件（`el.on("click", ...)`），直接批量更新 DOM，无需虚拟 DOM Diff。
- **游戏热路径零 GC**：支持 `@no_alloc @no_gc @no_host_io`、`withScratch` 与 `ByteWriter` 驱动的零 GC Direct Draw 渲染循环。

## 迁移与参考文档

- [脚本 API 参考（`@dong/ui` & C API v3）](../reference/js-api.md)
- [快速开始](../getting-started/quickstart.md) — 运行 `tsfg-counter`、`tsfg-todo`、`tsfg-game-hud`
- [tsfg 脚本引擎重构设计](../developer/design/tsfg-script-engine-refactor.md)
