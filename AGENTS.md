# AGENTS.md

This file is the single source of truth for AI coding agents working in this repository.

> **Documentation**: User-facing docs live in [`docs/`](./docs/). Maintainer docs live in [`docs/developer/`](./docs/developer/). Human contributors see [`CONTRIBUTING.md`](./CONTRIBUTING.md).

## Project Overview

**Dong v2** is a GPU-accelerated HTML/CSS/TypeScript UI rendering engine written in C++20 and built directly with **Zig 0.16** (zero CMake, zero FreeType, zero Lexbor, zero Yoga, zero QuickJS, zero FFmpeg, zero SDL3). It combines:

- **MiniHTML + DOMArena + StyleV2 + AnimationV2** (`src/dom/`): Compact generational-handle DOM arena (32 B `NodeHeader`, 48 B `ElementData`, 16 B `AttrEntry`, 16 B `TextData`), Copy-on-Write `ComputedStyleCore` (`<= 160 B`) + `StyleRareData`, incremental `kNodeFlagDirtyStyle`/`Layout`/`Paint` cascade, 251 `DONG_PROP_*` properties (including 65+ newly wired properties and 9-slice `border-image*`), global keywords (`initial`/`inherit`/`unset`/`revert`), right-to-left Bloom-filtered CSS selector engine (`:not()`/`:is()`/`:where()`/`:nth-child()`/`:nth-of-type()`/`:empty`/`:focus-visible`), `@font-face`, `@media` (including `not`, `prefers-color-scheme`, `prefers-reduced-motion`), `@keyframes`, `animation*`/`transition*`, `::before`/`::after`, scoped `var(--*)`, `calc()`, multi-layer gradients (`linear`/`radial`/`conic`), multi `box-shadow`, GPU `filter`/`backdrop-filter` (Dual-Kawase blur), `position: fixed` viewport attachment with scroll/clip exemption, elliptical `border-radius`, `dashed`/`dotted` borders and outlines, list markers, and interactive controls (`<select>` popup with `<optgroup>`, `<dialog>` modal + `::backdrop`, `<details>`/`<summary>`, radio exclusivity, `<label>` forwarding, Tab/D-pad focus navigation, IME composition, caret/selection/clipboard).
- **Taffy 0.17 Rust FFI Layout** (`deps/taffy_ffi/`): Persistent `DongTaffyNode` tree per DOM slot with incremental dirty sync, native Flexbox, CSS Grid (`rem`/`em`/`vw`/`vh`/`var()`), `grid-template-areas`/`grid-area`, native `<table>`/`<thead>`/`<tbody>`/`<tfoot>`/`<caption>`/`<col>`/`colspan`/`rowspan`/`border-collapse: collapse`, `aspect-ratio`, `display: contents`, `position: sticky`, and alphabetic `baseline` alignment (pre-staged native Windows GNU + `wasm32-wasip1` stripped static archives).
- **Native `<video>` & `<audio>` Pipeline v2** (`src/media/`): Pluggable `DongVideoProvider` ABI v2 (`include/dong_video_provider.h`, backward compatible with v1, 168 B `DongVideoDecoderVTable` with `get_audio_info` and `acquire_audio_frames`), `open_memory` VFS sandbox ownership contract, platform-native decoders (`video_provider_mf.cpp` Win32 Media Foundation, `video_provider_apple.mm` Apple `AVAssetReader`, `video_provider_android.cpp` `dlopen` `AMediaCodec`, `video_provider_linux.cpp` `dlopen` GStreamer 1.0), per-view `VideoControllerV2`, display-aperture cropping, `poster` fallback, built-in `controls` bar, GPU planar YUV rendering (`video_yuv_v2.slang`), and pure C11/C++20 `DongAudioSinkV2` (`include/dong_audio_sink_v2.h`: WASAPI via `ole32.dll`, CoreAudio `AudioQueue`, Linux `dlopen` `libpulse-simple.so.0` to `libasound.so.2`, Android `dlopen` `libaaudio.so`, Wasm host-callback/virtual clock, host mixer callback, Audio Master Clock A/V sync).
- **HarfBuzz + Slug GPU Vector Text** (`src/render/`): Multi-span IFC layout, Unicode UAX #9 Bidi (embedding depth 0 to 125), HarfBuzz variable font variation axes, process-cached font scanning with 68x64-bit `cmap_pages` coverage bitset across `U+0000` to `U+10FFFF`, embedded 14,672 B DejaVu Sans 2.37 ASCII/Latin fallback font (`embedded_fallback_font.cpp`), software COLRv1 `hb_paint_funcs_t` + COLRv0 + CBDT/sbix color emoji atlas, `SlugCacheV2` frame pinning (`beginFrame(frame_id)`) and dynamic pool growth, plus pure-C++ quadratic Bezier glyph rasterizer (`bezier_glyph_rasterizer.cpp`) for Web/Minigame/Godot hosts.
- **tsfg v1.0.0-rc.8 Scripting** (`src/script/`): Zero-marshal C11/C++20 contract (`include/dong_tsfg_abi.h`, schema hash `0x19099AE5896FD006`, 32 B `DongDomMutation` batch records, 64 B `DongUiEvent`, 64 B `DongQuadInstance`; legacy `tsfg_cmd_protocol.h` deleted), `DongScriptEngineV2` (`include/dong_script_v2.h`: VM `.tbc`, AOT `hot-dll`/`hot-so`, static multi-module AOT `.o`, signed `.tpak` live patching and rollback, quiescent frame-end hot-reload, per-slot isolation via `tsfg_module_slot.cpp`, `register_static_modules`, `get_loaded_tier`, `clear_last_error`).
- **Unified Frontend & Multi-Backend GPU HAL**:
  1. **Unified Paint Frontend** (`src/render/shared_paint_frontend_v2.{hpp,cpp}`): Shared UI, control, marker, popup, text, SceneGraph, and DirectDraw emission across both native GPU (`DongRenderContextV2`) and host DrawList (`HostDrawListContextV2`).
  2. **Public C11 GPU HAL** (`include/dong_gpu_ops_v2.h`): 192 B `DongGpuOpsV2` + 56 B `DongGpuSurfaceOpsV2` + zero-copy `DongGpuExternalTextureDescV2` (72 B), driving **Vulkan 1.2+** (`dong_gpu_vk_ops_v2.cpp`, `kVulkanFramesInFlightV2 = 2u` single-submit), **Native Metal** (`dong_gpu_mtl_ops_v2.mm`, `CAMetalLayer`/`IOSurface`, zero MoltenVK), and **WebGPU** (`dong_gpu_wgpu_ops_v2.cpp`) with offline-precompiled Slang bytecode (SPIR-V/MSL/WGSL) and Dual-Kawase blur (`filter_blur_v2.slang`).
  3. **Host-Agnostic `DongDrawListV2` ABI v3 & Single-`.wasm` Reactor** (`include/dong_drawlist_v2.h`, `sizeof(DongDrawCmdV2) == 288`, `src/render/host_drawlist_v2.cpp`, `src/web/dong_web_exports_v2.cpp`): Powers `@dong/web`, `@dong/minigame` (modular `src-mod/*` bundled by `tools/build.mjs`, **`< 16 KB brotli` (`15,552 B` measured, CI gate `< 18,500 B`) and `< 35.5 KB raw` (`34,486 B` measured, CI gate `< 35,500 B`)**), and **Godot 4.3+ GDExtension** (`integrations/godot/`).

## Build System

All build commands run from `dong/` using **Zig 0.16**.

```bash
cd dong

# Native build & examples (default: Vulkan GPU enabled on desktop Linux/Windows)
zig build -Doptimize=ReleaseFast
zig build examples -Doptimize=ReleaseFast
zig build -Dtsfg=false dong-core

# Build tsfg UI library (@dong/ui -> dong_ui.tpkg) & example/test scripts (.tbc + optional AOT hot-dll/.so)
zig build tsfg-ui
zig build tsfg-ui -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable

# Test suites
zig build test-v2 -Doptimize=ReleaseFast                           # 22 registered v2 tests (25 with Wave 4 test_appcore_v2, test_media_av_v2, test_fuzz_resilience_v2)
zig build run-tsfg-unit-tests -Dtsfg-aot=true -Doptimize=ReleaseFast # 48 tsfg tests (24 VM + 24 AOT_DYNAMIC)
node packages/dong-web/test/run_tests.mjs
node packages/dong-minigame/test/run_tests.mjs
node tests/web/dong-wasm-e2e.test.mjs

# Automated build matrix verifier (native ReleaseFast, -Dtsfg=false, web, cross-targets)
python scripts/verify_build_matrix.py

# WebAssembly single-.wasm reactor (Browser + WeChat/Douyin Minigames)
zig build web                                                      # -> zig-out/web/dong.{wasm,wasm.br}
zig build web -Dtsfg=false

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
# From dong/ (3d_screens_simple prefers exe-adjacent zig-out/bin/data)
./zig-out/bin/3d_screens_simple
./zig-out/bin/3d_screens_simple --headless --frames 2 --dump preview.png
./zig-out/bin/dong_app --html zig-out/bin/data/tsfg-rpg-hud/index.html
./zig-out/bin/html_render_test examples/data/gamelikeui/game_ui_offline.html out.png 1280 860
```

### Windows Environment Notes

- **Zig 0.16** defaults to `x86_64-windows-gnu` and compiles `libdong`, `HarfBuzz`, `appcore`, examples, and tests directly with zero Visual Studio or CMake dependency.
- **Vulkan SDK** (`VULKAN_SDK`) supplies Vulkan headers and `slangc` for offline shader precompilation; headless software Vulkan testing uses Mesa Lavapipe (`VK_ICD_FILENAMES=<path>/lvp_icd.x86_64.json`).
- **Python 3** is required on `PATH` (or via `$env:PYTHON`) for `scripts/precompile_slang_shaders.py`, `scripts/verify_build_matrix.py`, and `zig build web` brotli compression.
- **PowerShell 5.1**: Do not use `&&` or `||`; chain commands with `;` and check `$LASTEXITCODE`. Quote `-Dtarget=$tgt` when expanding PowerShell variables.

## Architecture

### Key Directories

- `include/` — Public Dong v2 C API headers:
  - `dong_dom_abi.h` — Generational handles, atoms, 251 `DONG_PROP_*` IDs, enums, result codes
  - `dong_tsfg_abi.h` — Zero-marshal DOM / Style / 32 B `DongDomMutation` / 64 B `DongUiEvent` / SceneGraph / 64 B DirectDraw C ABI
  - `dong_view_v2.h` — `DongView` lifecycle, HTML loading, layout, hit-testing, input, IME composition, color-scheme, scrolling
  - `dong_render_v2.h` — `DongRenderContextV2` multi-view offscreen rendering, BMP/PNG export, stats
  - `dong_gpu_ops_v2.h` — Public C11/C++20 GPU HAL (`DongGpuOpsV2`, `DongGpuSurfaceOpsV2`, `DongGpuExternalTextureDescV2`)
  - `dong_drawlist_v2.h` — Host-agnostic `DongDrawListV2` ABI v3 (`sizeof(DongDrawCmdV2) == 288`) + CPU Bezier glyph rasterizer
  - `dong_script_v2.h` — `DongScriptEngineV2` (`tsfg` VM `.tbc`, AOT, static `.o`, signed `.tpak`, quiescent hot-reload)
  - `dong_video_provider.h` — `DongVideoProvider` ABI v2 (`open_memory` VFS contract, audio PCM extraction callbacks)
  - `dong_audio_sink_v2.h` — `DongAudioSinkV2` cross-platform PCM output, host mixer callback, played-sample master clock
  - `dong_platform.h`, `dong_file_system.h`, `dong_clipboard.h`, `dong_http_client.h`, `dong_logger.h` — Platform hooks
- `src/core/` — `dong_runtime_v2.{hpp,cpp}`, `dong_layout_taffy_v2.cpp`, `dong_forms_events_v2.cpp`, `dong_hit_test_v2.cpp`, `dong_render_context_v2.{hpp,cpp}`, `dong_tsfg_abi.cpp`, `live_reloader_v2.{hpp,cpp}`, `profiler.{h,cpp}`, `platform.c`
- `src/dom/` — `atom_table.{hpp,cpp}`, `dom_arena.{hpp,cpp}`, `html/mini_html_{parser,sink}.{hpp,cpp}`, `css/style_v2.{hpp,cpp}`, `css/style_parser_v2.cpp`, `css/style_selectors_v2.cpp`, `css/animation_v2.{hpp,cpp}`
- `src/media/` — `video_controller_v2.{hpp,cpp}`, `video_provider_{mf,android,linux}.cpp`, `video_provider_apple.mm`, `video_provider_platform.hpp`, `audio_sink_v2.{hpp,cpp}`
- `src/render/` — `shared_paint_frontend_v2.{hpp,cpp}`, `painter_v2.{hpp,cpp}`, `stacking_context_v2.{hpp,cpp}`, `render_ir_v2.{hpp,cpp}` (48 B `DisplayItemV2`, 32 B `GPUCommandV2`), `text_layout_core_v2.{hpp,cpp}`, `font_face_registry.{hpp,cpp}`, `font_resolver_v2.{hpp,cpp}`, `embedded_fallback_font.{hpp,cpp}`, `color_emoji_atlas_v2.{hpp,cpp}`, `image_atlas_v2.{hpp,cpp}`, `stb_image_impl.cpp`, `bezier_glyph_rasterizer.{hpp,cpp}`, `host_drawlist_v2.{hpp,cpp}`, `slug/` (curve encoder, band builder, `SlugCacheV2`, `SlugTextSystemV2`)
- `src/script/` — `tsfg_script_engine_v2.{hpp,cpp}`, `tsfg_module_slot.{hpp,cpp}`, `tsfg_static_registry_default.cpp`, `tsfg_script_stub_v2.cpp`, `tsfg_host_bindings_gen.hpp`
- `src/web/` — `dong_web_exports_v2.cpp` (single-`.wasm` reactor exporting `DongView`, `HostDrawListContextV2`, and `DongScriptEngineV2`)
- `backends/gpu/` — `gpu_driver_v2.{hpp,cpp}`, `dong_gpu_vk_ops_v2.{hpp,cpp}`, `dong_gpu_mtl_ops_v2.{hpp,mm}`, `dong_gpu_wgpu_ops_v2.{hpp,cpp}`, `shaders/{uber_quad_v2,slug_text_v2,video_yuv_v2,filter_blur_v2,scene3d_textured_v2}.slang`, `shaders/dong_shader_types_v2.h`, `generated_shaders/dong_shaders_embedded.hpp`
- `appcore/` — `include/{dong_app.h,dong_scene3d.h,dong_overlay.h,dong_math.h}` + `src/{app_v2.cpp,app_macos_v2.mm,scene3d_v2.cpp,overlay_v2.cpp}` (Win32/X11/macOS/headless window, HiDPI, native IME/clipboard, fullscreen, gamepad, strict VFS, dynamic Scene3D)
- `deps/taffy_ffi/` — Rust FFI wrapper around Taffy 0.17 (`include/dong_taffy.h`, `src/lib.rs`, `strip_builtins.py`, `tests/test_dong_taffy.c`)
- `packages/` — `dong-ui/` (`@dong/ui`), `dong-web/` (`@dong/web`), `dong-minigame/` (`@dong/minigame`, modular `src-mod/*` + `tools/build.mjs`, `< 16 KB brotli` / `< 35.5 KB raw`)
- `integrations/godot/` — Godot 4.3+ GDExtension (`DongContextSingleton`, `DongViewControl`, `DongScreen3D`, `DongDrawListRenderer`, `DongFileSystemBridge`)
- `tests/` — 22 currently registered v2 tests in `build.zig` (`test_dong_taffy` + 16 unit + 5 Vulkan; 25 after Wave 4 adds `test_appcore_v2`, `test_media_av_v2`, `test_fuzz_resilience_v2`), `examples/tsfg_unit_tests.cpp` (48 tests: 24 VM + 24 `AOT_DYNAMIC`), and `tests/web/*.test.mjs`

### Rendering Pipeline

1. **HTML Parsing** (`src/dom/html/mini_html_parser.cpp`): Streaming parse directly into generational `DOMArena`.
2. **CSS Resolution** (`src/dom/css/style_v2.cpp`, `style_parser_v2.cpp`, `style_selectors_v2.cpp`): Evaluates `@font-face`, `@media`, right-to-left Bloom-filtered selectors, global keywords, scoped `var(--*)`, `calc()`, CoW `ComputedStyleCore` (`<= 160 B`), and materializes `::before`/`::after` pseudo-elements via incremental dirty flags.
3. **Layout** (`deps/taffy_ffi/`, `src/core/dong_layout_taffy_v2.cpp`): Incrementally syncs dirty nodes into persistent `DongTaffyNode` slots (Flexbox, Grid, Named Areas, native `<table>`, `aspect-ratio`, `display: contents`, multi-span IFC + UAX #9 Bidi text measure and alphabetic `baseline`).
4. **Paint & Batching** (`src/render/shared_paint_frontend_v2.cpp`, `painter_v2.cpp`, `render_ir_v2.cpp`): Unified frontend + read-only CSS 2.2 Appendix E stacking-order traversal emitting 48 B `DisplayItemV2` records -> `RenderBatchCompilerV2` spatial disjoint bucketing into 32 B `GPUCommandV2` records (or `HostDrawListContextV2` lowering into 288 B `DongDrawCmdV2` records under ABI v3).
5. **GPU Execution** (`backends/gpu/gpu_driver_v2.cpp`, `dong_gpu_ops_v2.h`): Uploads dirty Slug curve/band rows (frame-pinned) and atlas regions, runs Dual-Kawase blur chains when needed, and dispatches `uber_quad_v2`, `slug_text_v2`, `video_yuv_v2`, `filter_blur_v2`, and `scene3d_textured_v2` via Vulkan (2 frames in flight, single submit), Native Metal, or WebGPU (premultiplied RGBA blend: `One, InvSrcAlpha, Add`).

## Key Conventions

- **Scroll Wheel Semantics**: `delta_y > 0` scrolls down (content moves up). Translate platform wheel signs (such as Win32 `WM_MOUSEWHEEL`) at the AppCore boundary.
- **Premultiplied Alpha**: All v2 GPU shaders output premultiplied RGBA (`One, InvSrcAlpha, Add`).
- **Shader Portability**: All `.slang` shaders must precompile cleanly to `spirv`, `msl`, and `wgsl` via `scripts/precompile_slang_shaders.py`; avoid `fwidth(float2)` (use `abs(ddx(v)) + abs(ddy(v))`) and keep `fwidth(float)` calls in uniform control flow for WGSL compliance.
- **Zero Temporary Shims**: Keep v2 cleanly decoupled from legacy v1 APIs; fix root causes directly in the v2 architecture.
