# Dong UI — Godot 4.3+ GDExtension

Platform-agnostic HTML/CSS/TypeScript (`tsfg`) UI integration for **Godot 4.3+** built directly on `dong-core` (`-Dbackend=none`, `DONG_STATIC`) and `include/dong_drawlist.h` — with **zero** SDL3, `dong_gpu_backend`, or `dong_appcore` dependencies.

## Features

- **`DongViewControl` (`Control`)**: 2D UI canvas powered by `DongDrawList` -> Godot `RenderingServer` / `CanvasItem` (Stage A backend), supporting rectangles, SDF rounded rectangles + borders, blurred box shadows, linear/conic gradients, cached image textures, `TextServer` glyph runs, clips/opacity layers, HiDPI scaling, transparent hit-test passthrough (`dong_engine_hit_test_node`), and live DevTools inspection (`get_devtools_stats`, `inspect_node_json`, `set_node_inline_style`).
- **`DongScreen3D` (`Node3D`)**: 3D spatial UI panel owning a transparent `SubViewport` -> `DongViewControl`, `QuadMesh` + `ViewportTexture`, and `Area3D` raycast-to-2D input projection.
- **Process-wide `dong_context_t` (`DongContextSingleton`)**: Shares glyph/font caches across all 2D and 3D views in the Godot process.
- **`DongFileSystem` `res://` / `user://` Bridge**: Reads HTML, CSS, images, fonts, and `.tbc` tsfg bytecode directly from Godot `.pck` archives via `godot::FileAccess`.
- **Multi-View Shared `tsfg` ScriptEngine**: Call `share_script_from()` / `share_script_from_screen()` to share one `tsfg` VM/AOT heap across multiple `DongViewControl` / `DongScreen3D` instances.
- **ABI Guards**: `register_types.cpp` enforces `DONG_API_VERSION >= 3` and `DONG_DRAWLIST_ABI_VERSION == 1` at compile time.

## Prerequisites

1. **Zig** (matching `dong/build.zig`) to build `dong-core` static libraries (`-Dbackend=none`).
2. **tsfg Binary SDK** under `dong/third_party/tsfg_sdk/` (installed automatically via `zig build tsfg-sdk` or `python3 scripts/download_tsfg_sdk.py`).
3. **`godot-cpp` 4.3+**:
   ```bash
   git clone --depth 1 -b 4.3 https://github.com/godotengine/godot-cpp.git integrations/godot/godot-cpp
   ```
4. **CMake >= 3.20** (or **SCons**).

## Step 1: Build `dong-core` Static Libraries

From `dong/`:

```bash
zig build dong-core -Dbackend=none -Doptimize=ReleaseFast
```

This produces `dong/zig-out/lib/`:
- `libdong_core.a` (`dong_core.lib` on Windows)
- `libyogacore.a`, `liblexbor_static.a`, `libharfbuzz.a`, `libfreetype.a`, `libmsdfgen.a`

## Step 2: Build the GDExtension (`libdong_godot`)

### Option A: CMake (Recommended)

On Linux, when `libdong_core.a` is built with `zig build`, compile `dong_godot` with `zig cc` / `zig c++` so both `godot-cpp` and `libdong_core.a` share the exact same C++ standard library (`libc++`):

```bash
cd dong/integrations/godot
cmake -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DDONG_GODOT_TARGET=template_release \
  -DGODOT_CPP_DIR=/path/to/godot-cpp
cmake --build build-release
```

The shared library is automatically staged to:
```
demo_project/addons/dong_ui/bin/libdong_godot.<platform>.<target>.<arch>.<ext>
```

### Option B: SCons

```bash
cd dong/integrations/godot
scons platform=linux target=template_release arch=x86_64 godot_cpp_dir=godot-cpp
```

## Step 3: Run the Demo Project in Godot 4.3+

1. Open `dong/integrations/godot/demo_project/project.godot` in **Godot 4.3+**.
2. Press **F5** to launch `res://scenes/hud_2d.tscn` (`DongViewControl` 2D HUD).
3. Press **F12** to print live `dong_engine_get_devtools_stats` telemetry in the Godot Output console.
4. Press **Tab** to switch to `res://scenes/gallery_3d.tscn` (dual `DongScreen3D` panels with 3D raycast interaction and shared `tsfg` ScriptEngine).

## Rendering Architecture Roadmap

- **Stage A (Implemented)**: `DongDrawList` -> Godot `RenderingServer` / `CanvasItem` + `ShaderMaterial` + `TextServer` — compatible with Forward+, Mobile, and Compatibility renderers across all desktop/mobile targets.
- **Stage B (Planned)**: Direct `RenderingDevice` compute/render-pass backend reusing Dong's GPU uber-instancing and MSDF/Slug shaders for high-density 10k-item HUDs.
