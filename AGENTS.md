# AGENTS.md

This file is the single source of truth for AI coding agents working in this repository.

> **Documentation**: User-facing docs live in [`docs/`](./docs/). Maintainer docs in [`docs/developer/`](./docs/developer/). Human contributors see [`CONTRIBUTING.md`](./CONTRIBUTING.md).

## Project Overview

**Dong v2** is a GPU-accelerated HTML/CSS/TypeScript UI rendering engine written in C++20 and built directly with **Zig 0.16** (zero CMake, zero FreeType, zero Lexbor, zero Yoga). It combines:

- **MiniHTML + DOMArena + StyleV2 + AnimationV2** (`src/dom/`): Compact generational-handle DOM arena (32 B `NodeHeader`, 48 B `ElementData`), 144 B Copy-on-Write `ComputedStyleCore` + `StyleRareData`, right-to-left Bloom-filtered CSS selector engine, `@font-face`, `@media`, `@keyframes`, `animation*`/`transition*`, `::before`/`::after`, scoped `var(--*)`, `calc()`, multi-layer gradients (`linear`/`radial`/`conic`) & multi `box-shadow`, GPU `filter`/`backdrop-filter`, typography (`letter-spacing`, `word-spacing`, `text-transform`, `overflow-wrap`, `text-indent`, `text-decoration`), elliptical `%` `border-radius`, `dashed`/`dotted` borders & outlines, list markers, and interactive controls (`<select>` popup, `<dialog>` modal + `::backdrop`, `<details>`/`<summary>`, caret/selection/clipboard).
- **Taffy 0.17 Rust FFI Layout** (`deps/taffy_ffi/`): Native Flexbox, CSS Grid, `grid-template-areas`/`grid-area`, native `<table>`/`<thead>`/`<tbody>`/`<tfoot>`/`colspan`/`rowspan` 2D Grid mapping, `aspect-ratio`, `display: contents`, `position: sticky`, and alphabetic `baseline` alignment (pre-built native + `wasm32-wasip1` stripped static archives).
- **Native `<video>` Pipeline** (`src/media/`): Pluggable `DongVideoProvider` + Win32 Media Foundation async hardware NV12/BGRA8 decoder (`video_provider_mf.cpp`, zero FFmpeg), per-view `VideoControllerV2`, display-aperture cropping, `poster` fallback, built-in `controls` bar, and GPU planar YUV rendering (`video_yuv_v2.slang`).
- **HarfBuzz + Slug GPU Vector Text** (`src/render/`): Resolution-independent GPU curve rendering with dynamic multi-script (Latin/CJK/Symbol) + COLR/PNG color emoji fallback, process-cached font scanning, plus a pure-C++ quadratic Bezier glyph rasterizer (`bezier_glyph_rasterizer.cpp`) for Web/Minigame/Godot hosts.
- **tsfg v1.0.0-rc.8 Scripting** (`src/script/`): Static TypeScript VM `.tbc`, AOT native `hot-dll`/`hot-so`, static multi-module AOT `.o`, signed `.tpak` live patching & rollback, quiescent frame-end hot-reload, and zero-marshal C ABI (`dong_tsfg_abi.h`, `dong_script_v2.h`).
- **Dual Delivery Backends**:
  1. **Native Vulkan + Offline-Precompiled Slang Shaders** (`backends/gpu/`): `GpuDriverV2` + `dong_gpu_vk_ops_v2.cpp` executing embedded SPIR-V/MSL/WGSL bytecode compiled from `backends/gpu/shaders/*.slang` (zero runtime shader compiler dependency).
  2. **Host-Agnostic `DongDrawListV2` + Single-`.wasm` Reactor** (`src/render/host_drawlist_v2.cpp`, `src/web/dong_web_exports_v2.cpp`): Powers `@dong/web`, `@dong/minigame` (`< 20 KB`), and **Godot 4.3+ GDExtension** (`integrations/godot/`).

## Build System

All build commands run from `dong/` using **Zig 0.16**.

```bash
cd dong

# Native build & examples (default: Vulkan GPU enabled)
zig build -Doptimize=ReleaseFast
zig build examples -Doptimize=ReleaseFast

# Build tsfg UI library (@dong/ui -> dong_ui.tpkg) & example/test scripts (.tbc + optional AOT hot-dll/.so)
zig build tsfg-ui
zig build tsfg-ui -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable

# Test suites
zig build test-v2 -Doptimize=ReleaseFast             # 20/20 Dong v2 core/layout/text/painter/Vulkan/restored-pillar tests
zig build run-tsfg-unit-tests -Doptimize=ReleaseFast # 36/36 tsfg VM + AOT unit tests

# WebAssembly single-.wasm reactor (Browser + WeChat/Douyin Minigames)
zig build web                                        # -> zig-out/web/dong.{wasm,wasm.br}

# Offline Slang shader precompilation (regenerates backends/gpu/generated_shaders/dong_shaders_embedded.hpp)
python scripts/precompile_slang_shaders.py --slangc <path/to/slangc>

# Rebuild Taffy Rust FFI archives (only needed when editing deps/taffy_ffi/src/lib.rs)
cd deps/taffy_ffi
cargo build --release --target x86_64-pc-windows-gnu
python strip_builtins.py -i target/x86_64-pc-windows-gnu/release/libdong_taffy.a -o target/release/libdong_taffy.stripped.a
cargo build --release --target wasm32-wasip1
python strip_builtins.py -i target/wasm32-wasip1/release/libdong_taffy.a -o target/wasm32-wasip1/release/libdong_taffy.stripped.a
```

### Running Examples & Headless Tools

```bash
# From dong/ (3d_screens_simple automatically prefers exe-adjacent zig-out/bin/data)
./zig-out/bin/3d_screens_simple
./zig-out/bin/3d_screens_simple --headless --frames 2 --dump preview.png
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-rpg-hud/index.html
./zig-out/bin/html_render_test examples/data/gamelikeui/game_ui_offline.html out.png 1280 860
```

### Windows Environment Notes

- **Zig 0.16** defaults to `x86_64-windows-gnu` and compiles `libdong` + `HarfBuzz` + `appcore` + examples + tests directly with zero Visual Studio / CMake dependency.
- **Vulkan SDK** (`VULKAN_SDK`) supplies Vulkan headers and `slangc` for offline shader precompilation; headless software Vulkan testing uses Mesa Lavapipe (`VK_ICD_FILENAMES=.../lvp_icd.x86_64.json`).
- **Python 3** is required on `PATH` (or via `$env:PYTHON`) for `scripts/precompile_slang_shaders.py` and `zig build web` brotli compression.
- **PowerShell 5.1**: Do not use `&&` / `||`; chain commands with `;` and check `$LASTEXITCODE`.

## Architecture

### Key Directories

- `include/` — Public Dong v2 C API headers:
  - `dong_dom_abi.h` — Generational handles, atoms, CSS property IDs, enums, result codes
  - `dong_tsfg_abi.h` — Zero-marshal DOM / Style / SceneGraph / DirectDraw / Events C ABI
  - `dong_view_v2.h` — `DongView` lifecycle, HTML loading, layout, hit-testing, input events, scrolling
  - `dong_render_v2.h` — `DongRenderContextV2` multi-view Vulkan offscreen rendering, BMP/PNG export, stats
  - `dong_drawlist_v2.h` — Host-agnostic `DongDrawListV2` C ABI + CPU Bezier glyph rasterizer (`dong_host_ctx_v2_*`)
  - `dong_script_v2.h` — `DongScriptEngineV2` (`tsfg` VM `.tbc`, AOT, static `.o`, signed `.tpak`, quiescent hot-reload)
  - `dong_platform.h` — FileSystem / Platform hooks
- `src/core/` — `dong_runtime_v2.{hpp,cpp}` (`DongViewV2`, style cascade, `::before`/`::after`, Taffy sync, native `<table>` Grid mapping, CSS 2.2 Appendix E transformed hit-test, scrolling, form/modal/selection/clipboard interaction), `dong_render_context_v2.{hpp,cpp}`, `dong_tsfg_abi.cpp`, `live_reloader_v2.{hpp,cpp}`, `profiler.{h,cpp}`, `resource_loader.{hpp,cpp}`
- `src/dom/` — `atom_table.{hpp,cpp}`, `dom_arena.{hpp,cpp}`, `html/mini_html_{parser,sink}.{hpp,cpp}`, `css/style_v2.{hpp,cpp}`, `css/animation_v2.{hpp,cpp}`
- `src/media/` — `video_controller_v2.{hpp,cpp}`, `video_provider_mf.cpp`, `video_provider_platform.hpp` (native `<video>` playback + Win32 Media Foundation NV12/BGRA8 async decoder)
- `src/render/` — `painter_v2.{hpp,cpp}` (CSS 2.2 Appendix E stacking order + 2D transforms + overlay scrollbars), `render_ir_v2.{hpp,cpp}` (48 B `DisplayItemV2`, 32 B `GPUCommandV2`, `RenderBatchCompilerV2`), `text_layout_core_v2.{hpp,cpp}`, `font_face_registry.{hpp,cpp}`, `font_resolver_v2.{hpp,cpp}`, `color_emoji_atlas_v2.{hpp,cpp}`, `image_atlas_v2.{hpp,cpp}`, `bezier_glyph_rasterizer.{hpp,cpp}`, `host_drawlist_v2.{hpp,cpp}`, `slug/` (curve encoder, band builder, `SlugCacheV2`, `SlugTextSystemV2`)
- `src/script/` — `tsfg_script_engine_v2.{hpp,cpp}`, `tsfg_module_slot.{hpp,cpp}`, `tsfg_static_registry_default.cpp`, `tsfg_host_bindings_gen.hpp`
- `src/web/` — `dong_web_exports_v2.cpp` (single-`.wasm` reactor exporting `DongView` + `HostDrawListContextV2` + `DongScriptEngineV2`)
- `backends/gpu/` — `gpu_driver_v2.{hpp,cpp}`, `dong_gpu_vk_ops_v2.{hpp,cpp}`, `shaders/{uber_quad_v2,slug_text_v2,video_yuv_v2,filter_blur_v2,scene3d_textured_v2}.slang`, `shaders/dong_shader_types_v2.h`, `generated_shaders/dong_shaders_embedded.hpp`
- `appcore/` — `include/{dong_app.h,dong_scene3d.h}` + `src/{app_v2.cpp,scene3d_v2.cpp,overlay_v2.cpp}` (Win32/X11/headless window + DPI + Unicode/IME + Vulkan swapchain/present + 3D mipmapped/anisotropic HTML screens, ray-picking, overlay HUD)
- `deps/taffy_ffi/` — Rust FFI wrapper around Taffy 0.17 (`include/dong_taffy.h`, `src/lib.rs`, `strip_builtins.py`)
- `packages/` — `dong-ui/` (`@dong/ui`), `dong-web/` (`@dong/web`), `dong-minigame/` (`@dong/minigame`, `< 20 KB` budget)
- `integrations/godot/` — Godot 4.3+ GDExtension (`DongContextSingleton`, `DongViewControl`, `DongScreen3D`)
- `tests/` — 20 v2 unit/integration tests (`test_mini_html_parser`, `test_dom_style_v2`, `test_render_ir_v2`, `test_stacking_context_v2`, `test_text_layout_core_v2`, `test_slug_cache_v2`, `test_painter_v2`, `test_gpu_driver_v2`, `test_hb_slug`, `test_font_resolver_v2`, `test_color_emoji_atlas_v2`, `test_image_atlas_v2`, `test_slug_text_system_v2`, `test_v2_text_stack`, `test_dong_runtime_v2`, `test_vulkan_spirv_smoke`, `test_gpu_driver_v2_vk`, `test_dong_v2_e2e_vk`, `test_render_context_v2`, `test_v2_restored_pillars`) + `examples/tsfg_unit_tests.cpp` (36 VM+AOT tests)

### Rendering Pipeline

1. **HTML Parsing** (`src/dom/html/mini_html_parser.cpp`): Streaming parse directly into generational `DOMArena`.
2. **CSS Resolution** (`src/dom/css/style_v2.cpp`, `src/core/dong_runtime_v2.cpp`): Evaluates `@font-face`, `@media`, right-to-left Bloom-filtered selectors, scoped `var(--*)`, `calc()`, CoW `ComputedStyleCore` (144 B), and materializes `::before`/`::after` pseudo-elements.
3. **Layout** (`deps/taffy_ffi/`, `src/core/dong_runtime_v2.cpp`): Syncs DOM into persistent Taffy 0.17 tree (Flexbox, Grid, Named Areas, `aspect-ratio`, `display: contents`, HarfBuzz/IFC text measure & alphabetic `baseline` callbacks).
4. **Paint & Batching** (`src/render/painter_v2.cpp`, `src/render/render_ir_v2.cpp`): Read-only CSS 2.2 Appendix E stacking-order traversal emitting 48 B `DisplayItemV2` records (zero shaping in painter) -> `RenderBatchCompilerV2` spatial disjoint bucketing into `GPUCommandStreamV2` (or `HostDrawListContextV2` lowering into `DongDrawListV2`).
5. **GPU Execution** (`backends/gpu/gpu_driver_v2.cpp`, `dong_gpu_vk_ops_v2.cpp`): Uploads dirty Slug curve/band rows and atlas regions, then dispatches `uber_quad_v2` and `slug_text_v2` pipelines using embedded precompiled Slang bytecode (premultiplied RGBA blend: `One, InvSrcAlpha, Add`).

## Key Conventions

- **Scroll Wheel Semantics**: `delta_y > 0` scrolls down (content moves up). Translate platform wheel signs (e.g., Win32 `WM_MOUSEWHEEL`) at the AppCore boundary.
- **Premultiplied Alpha**: All v2 GPU shaders (`uber_quad_v2.slang`, `slug_text_v2.slang`, `video_yuv_v2.slang`, `filter_blur_v2.slang`, `scene3d_textured_v2.slang`) output premultiplied RGBA (`One, InvSrcAlpha, Add`).
- **Shader Portability**: All `.slang` shaders must precompile cleanly to `spirv`, `msl`, and `wgsl` via `scripts/precompile_slang_shaders.py` — avoid `fwidth(float2)` (use `abs(ddx(v)) + abs(ddy(v))`) and keep `fwidth(float)` calls in uniform control flow for WGSL compliance.
- **Zero Temporary Shims**: Keep v2 cleanly decoupled from legacy v1 APIs; fix root causes directly in the v2 architecture.
