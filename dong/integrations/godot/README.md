# Dong v2 UI — Godot 4.3+ GDExtension

Platform-agnostic HTML/CSS/TypeScript (`tsfg`) UI integration for **Godot 4.3+** built directly on Dong v2 (`dong-core` with `-Dvulkan=false`, `DONG_STATIC`) and `include/dong_drawlist_v2.h` — with **zero** Vulkan, SDL3, FreeType, Yoga, or Lexbor dependencies.

## Features

- **`DongViewControl` (`Control`)**: 2D UI canvas powered by `DongDrawListV2` -> Godot `RenderingServer` / `CanvasItem`, supporting 4-corner SDF rounded rectangles, dashed/dotted borders, outer & inset blurred box shadows, linear/radial/conic gradients, zero-redecode RGBA8 & `res://` cached textures, `TextServer` glyph runs + HarfBuzz-lean analytical Bezier / COLRv0 / CBDT glyph fallback, 2D affine transforms, clips/opacity layers, transparent hit-test passthrough (`dong_view_v2_hit_test`), and live DevTools inspection.
- **`DongScreen3D` (`Node3D`)**: 3D spatial UI panel owning a transparent `SubViewport` -> `DongViewControl`, `QuadMesh` + `ViewportTexture`, and `Area3D` raycast-to-2D input projection.
- **Process-wide `DongHostContextV2` (`DongContextSingleton`)**: Shares HarfBuzz fonts, decoded images, and Bezier rasterizer caches across all 2D and 3D views in the Godot process.
- **`DongFileSystem` `res://` / `user://` Bridge**: Reads HTML, CSS, images, fonts, and `.tbc`/`.tpak` assets directly from Godot `.pck` archives via `godot::FileAccess`.
- **Multi-View Shared `tsfg` ScriptEngine**: Call `share_script_from()` / `share_script_from_screen()` to share one `DongScriptEngineV2` heap across multiple `DongViewControl` / `DongScreen3D` instances, with signed `.tpak` live-patching (`mount_tpak_file`, `rollback_tpak`).
- **ABI Guards**: `register_types.cpp` verifies `dong_tsfg_verify_abi` and `dong_drawlist_v2_layout_info` at initialization time.

## Prerequisites

1. **Zig 0.16+** and **Rust** (for Taffy layout) to build `dong-core` static libraries (`-Dvulkan=false`).
2. **tsfg Binary SDK** under `dong/third_party/tsfg_sdk/` (installed automatically via `zig build tsfg-sdk`).
3. **`godot-cpp` 4.3+**:
   ```bash
   git clone --depth 1 -b 4.3 https://github.com/godotengine/godot-cpp.git integrations/godot/godot-cpp
   ```
4. **CMake >= 3.20** (or **SCons**).

## Step 1: Build Dong v2 Static Libraries

From `dong/`:

```bash
zig build dong-core -Dvulkan=false -Doptimize=ReleaseFast
```

This produces `dong/zig-out/lib/`:
- `libdong.a` (`dong.lib`)
- `libharfbuzz_lean.a` (`harfbuzz_lean.lib`)
- `libdong_taffy.a` (`dong_taffy.lib`)

## Step 2: Build the GDExtension (`libdong_godot`)

### Option A: CMake (Recommended)

```bash
cd dong/integrations/godot
cmake -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DDONG_GODOT_TARGET=template_release \
  -DGODOT_CPP_DIR=/path/to/godot-cpp
cmake --build build-release
```

### Option B: SCons

```bash
cd dong/integrations/godot
scons platform=linux target=template_release arch=x86_64 godot_cpp_dir=godot-cpp
```

The shared library is automatically staged to:
```
demo_project/addons/dong_ui/bin/libdong_godot.<platform>.<target>.<arch>.<ext>
```
