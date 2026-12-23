# CODEBUDDY.md

This repository uses **[AGENTS.md](./AGENTS.md)** as the single source of truth for AI coding agents and tooling instructions.

Please read [`AGENTS.md`](./AGENTS.md) before making changes.

Quick reminders:
- Run all `zig build` commands from `dong/` using **Zig 0.16** (`zig build test-v2`, `zig build run-tsfg-unit-tests -Dtsfg-aot=true`, `zig build examples`, `zig build web`, `zig build -Dtsfg=false dong-core`, `python scripts/verify_build_matrix.py`).
- Core architecture: MiniHTML + `DOMArena` + `StyleV2` (251 `DONG_PROP_*`, CoW `<= 160 B`) + **Taffy 0.17** (persistent `DongTaffyNode` Flexbox/Grid/`<table>`) + **HarfBuzz + Slug GPU Vector Text** (UAX #9 Bidi, variable fonts, COLRv1, `SlugCacheV2` frame pinning) + **`tsfg v1.0.0-rc.8`** (zero-marshal `dong_tsfg_abi.h`, `dong_script_v2.h`).
- Media & GPU HAL: **`dong_video_provider.h`** ABI v2 + **`dong_audio_sink_v2.h`** (Audio Master Clock A/V sync) + **`SharedPaintFrontendV2`** + public C11 **`dong_gpu_ops_v2.h`** (Vulkan 2-frames-in-flight single-submit, Native Metal, WebGPU) + **`DongDrawListV2`** ABI v3 (`288 B`) for `@dong/web`, `@dong/minigame` (`< 16 KB brotli`, `< 35.5 KB raw`), and Godot 4.3+ GDExtension ([`docs/guide/integrations/godot.md`](./docs/guide/integrations/godot.md)).
- Only `dong/third_party/harfbuzz` is tracked as a Git submodule; zero FreeType, Yoga, Lexbor, QuickJS, FFmpeg, SDL3, or CMake dependencies.
- User-facing docs live in [`docs/`](./docs/); contributor guide in [`CONTRIBUTING.md`](./CONTRIBUTING.md).
