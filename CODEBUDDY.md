# CODEBUDDY.md

This repository uses **[AGENTS.md](./AGENTS.md)** as the single source of truth for AI coding agents and tooling instructions.

Please read [`AGENTS.md`](./AGENTS.md) before making changes.

Quick reminders:
- Run all `zig build` commands from `dong/` using **Zig 0.16** (`zig build test-v2`, `zig build run-tsfg-unit-tests`, `zig build examples`, `zig build web`, `zig build -Dtsfg=false dong-core`).
- Core architecture: MiniHTML + `DOMArena` + `StyleV2` (144 B CoW) + **Taffy 0.17** (Rust FFI Flexbox/Grid) + **HarfBuzz + Slug GPU Vector Text** + **`tsfg v1.0.0-rc.8`** (`dong_tsfg_abi.h`, `dong_script_v2.h`).
- Graphics backends: Native **Vulkan + offline-precompiled Slang shaders** (`backends/gpu/shaders/*.slang` -> SPIR-V/MSL/WGSL via `scripts/precompile_slang_shaders.py`) and host-agnostic **`DongDrawListV2`** (`dong_drawlist_v2.h`) for Web/Minigame Wasm (`@dong/web`, `@dong/minigame`) and Godot 4.3+ GDExtension.
- Only `dong/third_party/harfbuzz` is tracked as a Git submodule; zero FreeType, Yoga, Lexbor, QuickJS, SDL3, or CMake dependencies.
- User-facing docs live in [`docs/`](./docs/); contributor guide in [`CONTRIBUTING.md`](./CONTRIBUTING.md).
