# AGENTS.md

This file is the single source of truth for AI coding agents working in this repository.

> **Documentation**: User-facing docs live in [`docs/`](./docs/). Maintainer docs in [`docs/developer/`](./docs/developer/). Human contributors see [`CONTRIBUTING.md`](./CONTRIBUTING.md).

## Project Overview

**Dong** is a GPU-accelerated HTML/CSS rendering engine written in C++20, designed for embedding in games and interactive applications. It provides a complete web-like UI system with DOM, CSS styling, layout (Yoga), TypeScript scripting (**tsfg v1.0.0-rc.8** VM `.tbc` + AOT native `hot-dll`/`hot-so` + multi-module static AOT `.o`), and hardware-accelerated rendering via **`in-dreaming/gpu` + Slang** (Desktop) or WebGL2 DrawList reactor (`zig build web`, Browser & WeChat/Douyin Minigames).

## Build System

All commands must be run from the `dong/` subdirectory. The project uses **Zig** as the primary build system with **pure Zig builds** for third-party dependencies and CMake for the unified `dong` + `dong_gpu_backend` (`in-dreaming/gpu`) + `dong_appcore` + examples graph.

```bash
cd dong

# Build commands (default backend: -Dbackend=gpu)
zig build                    # Build everything (tsfg SDK + deps + dong + dong_gpu_backend + appcore + examples + tsfg-ui)
zig build examples           # Build all examples & tsfg UI apps to zig-out/bin
zig build deps               # Build only third-party dependencies
zig build tsfg-sdk           # Ensure/verify tsfg Binary SDK under third_party/tsfg_sdk (add -Dtsfg-aot=true for companion AOT toolchain, -Dwith-runtime-targets=true for wasm32/mobile matrix)
zig build tsfg-bindgen       # Regenerate src/script/tsfg_host_bindings_gen.hpp from packages/dong-ui/src/host.ts
zig build tsfg-ui            # Compile @dong/ui (dong_ui.tpkg), tsfg examples & tests (.tbc; works with -Dbackend=none)
zig build -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable  # Also emit AOT hot-dll / hot-so (dev-hotreload | release-patchable | release-lto)
zig build dong-core -Dbackend=none  # Platform-agnostic core library only (headless / libs-only)

# WebAssembly single-`.wasm` reactor builds (Browser + WeChat/Douyin Minigames)
zig build web                # Pure-.tbc reactor -> zig-out/web/dong.{wasm,wasm.br,wasm.debug} (-Dweb-threading=single|shared, -Dweb-msdf=false|true)
zig build web -Dtsfg-aot=true -Dtsfg-aot-profile=release-patchable  # Link static multi-module AOT `.o` apps (default: counter,rpg_hud,test_mixed_tier_tpak; override via -Dweb-static-apps=<csv>)

# Individual dependency builds (pure Zig)
zig build lexbor             # Build Lexbor only
zig build yoga               # Build Yoga only
zig build freetype           # Build FreeType only
zig build harfbuzz           # Build HarfBuzz only
zig build msdfgen            # Build msdfgen only

# Run examples (AppCore + in-dreaming/gpu)
# After build, run from zig-out/bin:
./minimal_dong_demo          # Minimal demo (~50 lines)
./interactive_demo_new       # Interactive demo (AppCore + tsfg)
./3d_screens_simple          # 3D HTML screens demo + tsfg HUD overlay
./multiview_1js              # Multi-view shared tsfg ScriptEngine demo
./dock_demo                  # Dock layout demo
./gpu_ui_inject              # Tier-2 UI Graph injection demo

# Run tsfg TypeScript UI examples (VM .tbc default; set DONG_TSFG_PREFER_AOT=1 for AOT DLL)
./dong_app --html data/tsfg-counter/index.html
./dong_app --html data/tsfg-todo/index.html
./dong_app --html data/tsfg-game-hud/index.html

# Development tools
zig build run-html-test -- <html_file> [output.bmp] [width] [height] [--call-after-frame0 <export>[:args]]
zig build run-core-unit-tests # Run all core C++ unit tests (CSS/Anim 11, Layout/Render 13, Core/HitTester 19 = 43/43; supports -Dbackend=none)
zig build run-tsfg-unit-tests -Dtsfg-aot=true # Run standalone C++ tsfg VM + AOT release-patchable unit tests (34/34; supports -Dbackend=none)
zig build run-feature-tests   # Run feature tests (284/284)
zig build precompile-shaders  # Precompile backends/gpu/shaders/*.slang via scripts/precompile_slang_shaders.py
zig build render-all-tests    # Renders all HTML files in examples/data/tests/
```

### Cross-Compilation

The build system supports cross-compilation to multiple platforms from Windows:

```bash
# Linux x64 (glibc 2.36, matches tsfg-runtime-targets GLIBC 2.36 baseline)
zig build -Dtarget=x86_64-linux-gnu.2.36 -Dlibs-only=true -p zig-out-linux-x64 deps

# Linux ARM64 (glibc 2.36, matches tsfg-runtime-targets GLIBC 2.36 baseline)
zig build -Dtarget=aarch64-linux-gnu.2.36 -Dlibs-only=true -p zig-out-linux-arm64 deps

# Linux x64 (musl, fully static)
zig build -Dtarget=x86_64-linux-musl -Dlibs-only=true -p zig-out-linux-musl-x64 deps

# Linux ARM64 (musl, fully static)
zig build -Dtarget=aarch64-linux-musl -Dlibs-only=true -p zig-out-linux-musl-arm64 deps
```

Cross-compilation helper script:
```bash
python scripts/cross_compile.py all         # Build all Linux targets
python scripts/cross_compile.py linux-arm64 # Build specific target
python scripts/cross_compile.py list        # List available targets
```

**Note**: macOS/iOS cross-compilation requires macOS SDK (only available on macOS host).

Mobile targets automatically enter `libs-only` mode (`-Dbackend=none`), building static libraries for integration into native apps.

### Build Configuration

Copy `build.env.example` to `build.env` and configure paths (e.g. `VULKAN_SDK_PATH`). Platform-specific examples:
- `build.env.windows.example` - Windows configuration
- `build.env.macos.example` - macOS configuration
- `build.env.android.example` - Android cross-compilation
- `build.env.ios.example` - iOS cross-compilation
- `build.env.ohos.example` - HarmonyOS cross-compilation

### Windows Notes
- Uses `clang-cl` + Ninja for CMake builds
- If using WSL bash, use `cmd.exe /c zig build` to avoid zig missing
- Always builds in Release mode to avoid `_ITERATOR_DEBUG_LEVEL` mismatches
- Requires Vulkan SDK (`VULKAN_SDK`) for `in-dreaming/gpu` + Slang

### Dependency Build System

| Dependency | Build Method | Notes |
|------------|--------------|-------|
| tsfg_runtime | Binary SDK (`download_tsfg_sdk.py`) | Static `tsfg_runtime.lib` / `libtsfg_runtime.a` + native `tsfgc` compiler |
| Lexbor | Pure Zig | Platform-specific ports |
| Yoga | Pure Zig | C++20, `-fno-exceptions` |
| FreeType | Pure Zig | Module-based compilation |
| HarfBuzz | Pure Zig | Amalgamation build |
| msdfgen | Pure Zig | Core + ext modules |
| Dong Core | Pure Zig (`dong-core`) / CMake (`dong`) | Single-compilation platform-agnostic C++20 core |
| GPU Backend (`in-dreaming/gpu`) | CMake (`dong_gpu_backend`) | Sole GPU backend (`slang-rhi` + Slang shaders) |

### Pure Zig Build Steps

```bash
# Build platform-agnostic Dong Core with pure Zig
zig build dong-core -Dbackend=none

# Cross-compile Dong Core to Linux ARM64 (glibc 2.36)
zig build -Dtarget=aarch64-linux-gnu.2.36 -Dbackend=none dong-core
```

## Architecture

### Core Design Principle

**Core 层完全平台无关**：`dong.dll` (Core) 编译一次即包含全部核心模块（DOM/CSS/Layout/Script/Render/GlobalShared/UI Graph/GTC），无任何平台图形 API 依赖。所有 GPU 与平台能力通过 `DongPlugin` / `DongGPUDriver` vtable 注入到 Platform 单例。

```
Applications (dong_app / dong_appcore / 游戏引擎)
         │
    dong.dll (Core: DOM/CSS/Layout/Script/Render IR/GlobalShared, 平台无关)
         │ Platform Singleton (接口注入点)
         │  - DongGPUDriver*    (由 backend 注入)
         │  - DongImageDecoder* (由 backend 注入)
         │  - DongFileSystem*   (由 backend 注入)
         │
    backends/gpu/ (in-dreaming/gpu 实现: gpu_gpu_driver, dong_gpu_app_platform, shaders/*.slang)
```

### Library Architecture

| Library | Purpose | Dependencies |
|---------|---------|--------------|
| **dong.dll** | Platform-agnostic core (DOM/CSS/Layout/Script/Render IR/GlobalShared/Animation) | tsfg_runtime (static), Lexbor, Yoga, FreeType, HarfBuzz, msdfgen |
| **dong_gpu_backend.dll** | Sole GPU backend (rendering, Slang shaders, window/input platform) | `dong.dll`, `in-dreaming/gpu` (`slang-rhi` + Slang) |
| **dong_appcore.dll** | High-level C application framework (`dong_app`, `dong_scene3d`, `dong_overlay`, `dong_dock`) | `dong.dll`, `dong_gpu_backend.dll` |

### Key Directories

- `src/core/` - Modular Core: `engine_view` (lifecycle/tick), `dong_context` (`dong_context_t` shared atlas/caches), `hit_tester`, `input_controller`, `media_controller`, `live_reloader`, `global_shared`
- `src/dom/` - DOM tree, compact CSS declaration lists (`CSSRule` 112B), precompiled right-to-left Selector AST, zero-alloc CoW `ComputedStyle` (1,400B + `StyleRareData`), `DocumentContext`
- `src/animation/` - Per-view `AnimationController` (CSS transitions & `@keyframes`, non-destructive overrides)
- `src/layout/` - Decomposed persistent incremental Yoga layout engine (`layout_engine`, `layout_text_measure` + shared shaped paragraph cache, `layout_yoga_sync`, `layout_style_map`, `layout_bfc_ifc`, `layout_positioned`, `aspect_ratio_resolver`, `sticky_positioning`, `grid_layout`, `table_layout`)
- `src/script/` - tsfg `ScriptEngine`, `ScriptHostBridge`, `TsfgModuleSlot`, `TsfgCmdDecoder`
- `src/render/` - Compact 24B `GPUCommand` IR + `FrameArena` + interned `FontId`/`ImageId`, Painter, `DrawListEmitter`, GlyphAtlas, Slug, UI Graph, GTC (platform-agnostic)
- `packages/dong-ui/` - Official `@dong/ui` TypeScript UI library (`dong_ui.tpkg`)
- `backends/gpu/` - `in-dreaming/gpu` GPU driver, Slang shaders (`shaders/*.slang`), offline precompilation (`scripts/precompile_slang_shaders.py` with automatic runtime `.slang` fallback), platform/window bridge
- `appcore/` - High-level C API (`dong_app`, `dong_scene3d`, `dong_overlay`, `dong_dock`; shares explicit `dong_context_t` across multi-view screens/overlays/panes)
- `include/` - Public C API headers (`dong.h`, `dong_drawlist.h`, `dong_global_shared.h`, `dong_ui_graph.h`, `dong_gtc.h`)
- `tests/` - Standalone headless C++ unit test suites (`css_anim_unit_tests.cpp`, `layout_render_unit_tests.cpp`, `core_hit_test_unit_tests.cpp`)

### Rendering Pipeline

1. **HTML Parsing** (`src/dom/html/html_parser.cpp`): Parses HTML into DOM tree using lexbor
2. **CSS Processing** (`src/dom/css/`): Parses compact 112B `CSSRule` declaration lists & precompiled right-to-left Selector ASTs, resolves `var(--*)` & `@media`, computes zero-alloc CoW `ComputedStyle` (1,400B + lazy `StyleRareData`)
3. **Layout** (`src/layout/`): Computes element positions/sizes using persistent incremental Yoga tree (`layout_engine`, `layout_yoga_sync`, `layout_style_map`, `layout_text_measure` sharing cached shaped paragraphs with `Painter`)
4. **Display List & Compact GPU IR** (`src/render/painter.cpp`, `src/render/frame_arena.hpp`, `src/render/gpu_ir.hpp`): Traverses DOM/layout read-only to emit 24B `GPUCommand` headers + arena-backed payloads + interned `FontId`/`ImageId` tables (or public C `DongDrawList` via `drawlist_emitter.cpp`)
5. **GPU Rendering** (`backends/gpu/gpu_gpu_driver_execute.cpp`): Executes compact IR via `in-dreaming/gpu` (`slang-rhi`) using offline-precompiled Slang bytecode (auto-generated by `scripts/precompile_slang_shaders.py`, with automatic runtime `.slang` fallback; override via `DONG_GPU_DISABLE_PRECOMPILED_SHADERS=1`)

### Multi-View Context & Resource Sharing (`dong_context_t` / `GlobalShared`)

同进程多 View 推荐使用显式 **`dong_context_t`**（`dong_context_create` / `dong_context_destroy` / `dong_context_get_stats`，通过 `dong_engine_desc_t::context` 传入；为 `NULL` 时自动回退到进程默认上下文），统一持有跨 View 共享的 MSDF `GlyphAtlas` 分层图集与 `SlugFontCache`。`dong_app`、`dong_scene3d`、`dong_overlay` 与 `dong_dock` 均自动创建并共享上下文。`GlobalShared` 单例继续归属 `dong.dll`（导出 `DONG_API`）作为兼容层。

- C API: `include/dong.h` (`dong_context_*`), `include/dong_global_shared.h`
- Implementation: `src/core/dong_context.{hpp,cpp}`, `src/core/global_shared.{hpp,cpp}`

### AppCore Framework (Recommended API)

**Simple Application** (`dong_app.h`):
```c
dong_app_config_t cfg = {0};
cfg.title = "Demo";
cfg.width = 800;
cfg.height = 600;
cfg.enable_dong = 1;

dong_app_t* app = dong_app_create(&cfg);
dong_app_load_html(app, "<html><body><h1>Hello!</h1></body></html>");
dong_app_run(app, NULL, NULL);  // Blocking main loop
dong_app_destroy(app);
```

**3D Scene with HTML Screens** (`dong_scene3d.h`):
```c
dong_scene3d_t* scene = dong_scene3d_create(app);

dong_screen3d_config_t scfg = {0};
scfg.html_content = "<html>...</html>";
scfg.width = 800; scfg.height = 600;
scfg.pos_x = 0; scfg.pos_y = 2; scfg.pos_z = -5;
dong_scene3d_add_screen(scene, &scfg);

while (dong_app_is_running(app)) {
    dong_app_poll_events(app);
    dong_scene3d_update(scene, dong_app_get_delta_time(app));
    dong_scene3d_render(scene);
    dong_app_present(app);
}
```

### Public C API (`include/dong.h`, `include/dong_drawlist.h`)

```c
// Explicit shared context lifecycle (optional; desc.context == NULL uses process default)
dong_context_create(const dong_context_desc_t* desc, dong_context_t** out_context);
dong_context_destroy(dong_context_t* context);
dong_context_get_stats(const dong_context_t* context, dong_context_stats_t* out_stats);

// Engine lifecycle (API version: 3)
dong_engine_create(const dong_engine_desc_t* desc, dong_engine_t** out_engine);
dong_engine_create_shared_script(const dong_engine_desc_t* desc, dong_engine_t* script_source, const char* view_name, dong_engine_t** out_engine);
dong_engine_destroy(dong_engine_t* engine);
dong_engine_tick(dong_engine_t* engine);

// DrawList C ABI (custom renderers / game engines, include/dong_drawlist.h)
dong_engine_get_drawlist(dong_engine_t* engine, dong_drawlist_t* out_list);
dong_engine_get_drawlist_texture_info(dong_engine_t* engine, uint32_t image_id, dong_drawlist_texture_info_t* out_info);
dong_draw_cmd_get_glyphs(const dong_draw_cmd_t* cmd, uint32_t* out_count);
dong_draw_cmd_get_gradient_stops(const dong_draw_cmd_t* cmd, uint32_t* out_count);

// Content loading
dong_engine_load_html(dong_engine_t* engine, const char* html);
dong_engine_resize(dong_engine_t* engine, uint32_t width, uint32_t height);
dong_engine_set_gpu(dong_engine_t* engine, void* device, void* window);

// Input events (platform-neutral dong_key_code_t)
dong_engine_send_mouse_move(dong_engine_t* engine, int32_t x, int32_t y);
dong_engine_send_mouse_button(dong_engine_t* engine, int32_t button, int pressed);
dong_engine_send_mouse_wheel(dong_engine_t* engine, float delta_x, float delta_y);
dong_engine_send_key(dong_engine_t* engine, uint32_t key_code, int pressed);
dong_engine_send_text(dong_engine_t* engine, const char* text);

// tsfg Script Engine (VM .tbc, AOT release-patchable .dll/.so, & static multi-module AOT .o, @interpreted mixed-tier)
dong_engine_load_tsfg_module(dong_engine_t* engine, const char* module_path);
dong_engine_load_tsfg_bytecode(dong_engine_t* engine, const char* module_name, const uint8_t* ptr, size_t len);
dong_engine_load_tsfg_static_module(dong_engine_t* engine, const char* module_slug);
dong_engine_hot_reload_tsfg_bytecode(dong_engine_t* engine, const char* module_name, const uint8_t* ptr, size_t len);
dong_engine_set_tsfg_default_heap_quota(size_t heap_bytes, size_t arena_bytes);
dong_engine_call_tsfg(dong_engine_t* engine, const char* export_name, const dong_script_arg_t* args, uint32_t argc, int64_t* out_i64_result);
dong_engine_get_gc_alloc_count(dong_engine_t* engine);
dong_engine_get_last_tsfg_trap(dong_engine_t* engine);
dong_engine_get_last_tsfg_trap_info(dong_engine_t* engine, dong_tsfg_trap_info_t* out_info);
dong_engine_get_last_tsfg_error(dong_engine_t* engine, char* out_buf, size_t out_cap, size_t* out_len);
dong_engine_export_tsfg_profile_json(dong_engine_t* engine, char* out_buf, size_t out_cap, size_t* out_len);

// tsfg ECP-0013/0014: signed .tpak live-patching, quiescent frame-end hot-reload, host allocator delegation
dong_engine_set_tsfg_tpak_public_key(dong_engine_t* engine, const uint8_t pubkey32[32]);
dong_engine_set_tsfg_tpak_base_hash(dong_engine_t* engine, const uint8_t base_hash32[32]);
dong_engine_mount_tsfg_tpak(dong_engine_t* engine, const uint8_t* tpak_ptr, size_t tpak_len, uint64_t* out_epoch);
dong_engine_mount_tsfg_tpak_file(dong_engine_t* engine, const char* tpak_path, uint64_t* out_epoch);
dong_engine_rollback_tsfg_tpak(dong_engine_t* engine, uint64_t* out_epoch);
dong_engine_get_tsfg_tpak_status(const dong_engine_t* engine, dong_tsfg_tpak_status_t* out_status);
dong_engine_has_pending_tsfg_hot_reload(const dong_engine_t* engine);
dong_engine_commit_pending_tsfg_hot_reload(dong_engine_t* engine, dong_tsfg_hot_reload_stats_t* out_stats);
dong_engine_discard_pending_tsfg_hot_reload(dong_engine_t* engine);
dong_engine_set_tsfg_allocator(dong_engine_t* engine, const dong_tsfg_allocator_t* allocator);
```

## Key Conventions

### Input Event Convention
**Scroll wheel semantics**: `delta_y` positive = scroll down (content moves up). Callers must translate platform values to this semantic before passing to API.

### Logging
- Use `DONG_LOG_ERROR/WARN/INFO/DEBUG` macros (defined in `src/core/log.h`)
- Environment variable `DONG_LOG_LEVEL` to set level (default: INFO)
- Environment variable `DONG_LOG_TO_STDOUT=1` to output to stdout instead of stderr

### GPU / frame stats（轻量）
- `DONG_GPU_STATS=1`：每帧 `[GPUStats]` 行（uber instancing 批次数、instance 数、uniform draw、`uber_gpu_draws_total` 等）。
- Chrome Trace：`DONG_PROFILER=1`，GPU scope 多为 `category="gpu"`；可用 `dong_profiler_dump` 导出（`profiler.h`）。

### GPU Compressed Textures
- Environment variable `DONG_ATLAS_FORMAT=BC7` or `DONG_ATLAS_FORMAT=ASTC` to enable compressed atlas
- GPU decompression is automatic (hardware supported)

### Output Paths
Use absolute paths for output directories to avoid nested `zig-out/zig-out/` paths.

## CSS Layout Features

Dong supports modern CSS layout features with standards compliance:

### position: sticky

- **Layout-time space reservation + render-time visual adjustment**: Sticky elements participate in normal flow during layout (siblings are aware of their space), then visually adjust position during rendering based on scroll offset
- **Sticky positioning containing block creation**: Proper containing block hierarchy for descendants
- **Clamped to containing block's padding box**: Not content box
- **Nested sticky support**: Multiple sticky elements stack correctly
- **Implementation**: `src/layout/sticky_positioning.cpp`
- **Test cases**: `test_sticky_scroll_top.html`, `test_sticky_scroll_bottom.html`, `test_sticky_parent_clamp.html`, `test_sticky_nested.html`

### aspect-ratio

- **Yoga-native aspect ratio**: Resolves and delegates `aspect-ratio` to Yoga (`YGNodeStyleSetAspectRatio`) with unit-aware handling
- **CSS Box Sizing Module Level 4 compliant**: Transferred size suggestions, min/max constraint interaction
- **Replaced elements support**: Uses natural width/height of images/videos
- **Implementation**: `src/layout/aspect_ratio_resolver.cpp`
- **Test cases**: `test_aspect_ratio_width_auto_height.html`, `test_aspect_ratio_min_max.html`, `test_aspect_ratio_flex.html`

### display: contents

- **Yoga tree surgery (skip node creation)**: Contents elements don't create Yoga nodes
- **Children attached to grandparent**: Direct children become children of grandparent in layout
- **Pseudo-elements still render**: `::before` and `::after` render correctly
- **Event bubbling & hit testing through contents elements**: Events and hit tests traverse through contents parents
- **Implementation**: `src/layout/display_contents.cpp`
- **Test cases**: `test_display_contents_layout.html`, `test_display_contents_pseudo.html`, `test_display_contents_events.html`

### display: flow-root

- **BFC margin collapse prevention**: Blocks margin collapse between parent and children
- **Implementation**: `src/layout/margin_collapse.cpp`
- **Test cases**: `test_flow_root_margin_collapse.html`

See `docs/reference/css-subset.md` for detailed specifications and implementation notes.

## List Styling

Dong supports CSS list styling properties and `::marker` pseudo-element for customizable list markers:

- **list-style-type**: `disc`, `circle`, `square`, `decimal`, `lower-alpha`, `upper-alpha`, `lower-roman`, `upper-roman`, `none`
- **list-style-position**: `outside` (margin area), `inside` (content flow)
- **list-style**: Shorthand property (e.g., `list-style: circle inside`)
- **::marker**: Automatic generation for `<li>`, independent styling, scoped counters for nested lists, `<ol start="N">`

**Implementation**: `src/render/list_marker.cpp`, `src/dom/css/css_parser.cpp`, `src/dom/css/style_engine.cpp`, `src/render/painter/painter_marker.cpp`

## Form Elements

- **`<select>`**: Click expand/collapse, `<optgroup>` support, keyboard navigation (Arrows, Enter, Escape), `@dong/ui` `getValue()`/`setValue()`/`on('change', ...)`
- **`<input>` / `<textarea>`**: Text editing, cursor, selection, `maxlength`, `placeholder`, `readonly`, `disabled`
- **`<button>` / Checkbox / Radio / `<label>`**: Focus management, `checked` state, `for` association

## Third-Party Dependencies

Orchestrated by Zig & CMake:
- **FreeType**: Font rasterization (pure Zig)
- **HarfBuzz**: Text shaping (pure Zig)
- **msdfgen**: Multi-channel signed distance field glyph generation (pure Zig)
- **in-dreaming/gpu**: Cross-platform GPU abstraction + Slang shader compiler (`slang-rhi`, CMake)
- **tsfg (v1.0.0-rc.8 + ECP-0013/0014)**: Static TypeScript game script engine (split precompiled Binary SDK for `linux-x64`/`linux-arm64` + optional `tsfg-aot-toolchain-<platform>` + cross-platform `tsfg-runtime-targets-1.0.0` matrix incl. `linux-arm64`, `macos-arm64`, `android-arm64`, `ios-arm64`, `ios-arm64-sim`, `ohos-arm64`, `wasm32-web-{single,shared}`: self-contained static `tsfg_runtime` with unified `TSFG_LOAD_AUTO_INIT` VM/AOT/static-AOT loader `tsfg_engine_load_static_hot_module_ex`, `-Dtsfg-aot-profile=release-patchable`, signed `.tpak` live patching & rollback, frame-end quiescent batch hot-reload, `@interpreted` mixed-tier AOT↔VM, 0-ULP deterministic math, custom host allocator delegation, `tsfg_val_helpers.h`, `ScratchByteWriter`/`scratchWrite*`, and native `tsfgc` with `.tpkg` linking, `--mode static-obj --static-module <slug>`, & `tsfgc bindgen --lang cpp`)
- **lexbor**: Fast HTML parser (pure Zig)
- **Yoga**: Flexbox layout engine (pure Zig)
- **gpu_texture_compress**: BC7/ASTC texture compression & `stb_image`

## Debugging Tools

Located in `scripts/tools/`:
- `html_baseline_render.py`: Playwright-based browser rendering baseline
- `vl_tool_multi.py`: Multi-frame diff analysis with optional LLM
- `run_multiframe_regress.py`: Automated non-determinism detection (exits non-zero on failure)
- `run_baseline_compare.py`: Automated browser comparison with configurable pixel-diff thresholds
- `compare_screenshots.py`: Pixel-level screenshot comparison

## Development Workflow

This project uses Document-Driven Development (DDD). For multi-file changes, use the `/ddd:*` slash commands:

```bash
/ddd:1-plan <feature>   # Phase 1: Planning & Design
/ddd:2-docs             # Phase 2: Update documentation
/ddd:3-code-plan        # Phase 3: Plan code changes
/ddd:4-code             # Phase 4: Implement & verify
/ddd:5-finish           # Phase 5: Cleanup & finalize
/ddd:status             # Check current progress
```

## Refactoring Progress

See [docs/developer/README.md](./docs/developer/README.md) for maintainer docs and Phase specs.

## Philosophy

- **Ruthless simplicity**: Minimize abstractions, start minimal, avoid future-proofing
- **Bricks and studs**: Each module is a self-contained "brick" with defined connectors (interfaces)
- **Regenerate over edit**: Prefer regenerating modules within bounded context over line-by-line edits
- **Fix root causes**: Do not work around issues by changing rules—fix the underlying problem
- **Plugin injection**: If Core needs to access something in backend, make it a plugin interface
