# 调试指南

## Debug 与 Release 构建

```bash
cd dong
zig build examples -Doptimize=Debug
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-rpg-hud/index.html
```

性能优化与回归构建：

```bash
zig build examples -Doptimize=ReleaseFast
zig build test-v2 -Doptimize=ReleaseFast
zig build run-tsfg-unit-tests -Dtsfg-aot=true -Doptimize=ReleaseFast
```

## 日志与运行环境

PowerShell 5.1 示例：

```powershell
$env:DONG_LOG_LEVEL = "DEBUG"
$env:DONG_LOG_TO_STDOUT = "1"
$env:DONG_PREFER_SOFTWARE = "1"
$env:VK_ICD_FILENAMES = "<path>\lvp_icd.x86_64.json"
```

Linux / macOS 示例：

```bash
export DONG_LOG_LEVEL=DEBUG
export DONG_LOG_TO_STDOUT=1
export DONG_PREFER_SOFTWARE=1
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json
```

完整变量清单见 [环境变量参考](../reference/env-vars.md)。

## Chrome Trace Profiler

```powershell
$env:DONG_PROFILER = "1"
$env:DONG_PROFILER_OUTPUT = "trace.json"
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-rpg-hud/index.html
```

在 Chrome `chrome://tracing` 或 Perfetto 中打开生成的 `trace.json`。同时启用 `tsfg` 脚本耗时追踪时，可通过 `dong_script_v2_export_profile_json` 导出独立 JSON。

## 无头渲染与回归验证

```bash
# 单页无头 PNG/BMP 截图
./zig-out/bin/html_render_test examples/data/gamelikeui/game_ui_offline.html out.png 1280 860

# 3D 多屏展廊无头截帧
./zig-out/bin/3d_screens_simple --headless --frames 2 --dump preview.png

# 批量渲染与矩阵校验
zig build render-all-tests
python scripts/verify_build_matrix.py
```

Web / 小游戏回归：

```bash
node packages/dong-web/test/run_tests.mjs
node packages/dong-minigame/test/run_tests.mjs
node tests/wasm_e2e_test.mjs
node --test tests/web/*.test.mjs
```

维护者调试笔记：[developer/debug/](../developer/debug/)。
