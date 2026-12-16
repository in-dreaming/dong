# GEMINI.md

This repository uses **[AGENTS.md](./AGENTS.md)** as the single source of truth for AI coding agents and tooling instructions.

Please read [`AGENTS.md`](./AGENTS.md) before making changes.

Quick reminders:
- Run all `zig build` commands from `dong/`.
- Sole graphics backend: `in-dreaming/gpu` + Slang (`dong/backends/gpu/`, default `-Dbackend=gpu`; headless/libs-only `-Dbackend=none`; WebAssembly reactor `zig build web`).
- Scripting engine: `tsfg v1.0.0-rc.7` (`.tbc` VM bytecode, AOT native `hot-dll`/`hot-so`, and multi-module static AOT `.o`, `@dong/ui` package).
- Core library (`dong.dll`) is 100% platform-agnostic; backend capabilities are injected through `DongPlugin` / `DongGPUDriver`.
- User-facing docs live in [`docs/`](./docs/); contributor guide in [`CONTRIBUTING.md`](./CONTRIBUTING.md).
