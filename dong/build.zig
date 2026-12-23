const std = @import("std");

// Pure Zig 0.16.0 single-source build for Dong v2.
//
// Core library (`libdong.so` / `libdong.a`) dependencies:
//   1. HarfBuzz-lean (`third_party/harfbuzz/src/harfbuzz.cc` + `hb_config_override.h`)
//   2. Taffy 0.17 C-ABI staticlib (`deps/taffy_ffi/target/release/libdong_taffy.a`)
//   3. Precompiled Slang bytecode (`backends/gpu/generated_shaders/dong_shaders_embedded.hpp`)
//
// Zero FreeType, zero msdfgen, zero Lexbor, zero Yoga, zero QuickJS, zero FFmpeg,
// zero SDL3, zero SDL_shadercross, zero runtime DXC/SPIRV-Cross/slang-compiler.

const core_cpp_sources = [_][]const u8{
    // Core runtime, integrated v2 render context & tsfg C ABI
    "src/core/dong_runtime_v2.cpp",
    "src/core/dong_layout_taffy_v2.cpp",
    "src/core/dong_forms_events_v2.cpp",
    "src/core/dong_hit_test_v2.cpp",
    "src/core/dong_render_context_v2.cpp",
    "src/core/dong_tsfg_abi.cpp",
    "src/core/live_reloader_v2.cpp",
    "src/core/profiler.cpp",
    // DOM, HTML5 subset parser & CSS v2 + animations
    "src/dom/atom_table.cpp",
    "src/dom/dom_arena.cpp",
    "src/dom/html/mini_html_parser.cpp",
    "src/dom/html/mini_html_sink.cpp",
    "src/dom/css/style_v2.cpp",
    "src/dom/css/style_parser_v2.cpp",
    "src/dom/css/style_selectors_v2.cpp",
    "src/dom/css/animation_v2.cpp",
    // Native <video> controller, audio sink & platform hardware decoders (Win32 MF / Apple / Android / Linux)
    "src/media/video_controller_v2.cpp",
    "src/media/video_provider_mf.cpp",
    "src/media/audio_sink_v2.cpp",
    // Zero-FreeType font/text/atlas/render IR/painter/stacking/host-drawlist
    "src/render/embedded_fallback_font.cpp",
    "src/render/stb_image_impl.cpp",
    "src/render/font_face_registry.cpp",
    "src/render/font_resolver_v2.cpp",
    "src/render/color_emoji_atlas_v2.cpp",
    "src/render/image_atlas_v2.cpp",
    "src/render/text_layout_core_v2.cpp",
    "src/render/render_ir_v2.cpp",
    "src/render/painter_v2.cpp",
    "src/render/shared_paint_frontend_v2.cpp",
    "src/render/stacking_context_v2.cpp",
    "src/render/bezier_glyph_rasterizer.cpp",
    "src/render/host_drawlist_v2.cpp",
    // Slug curve/band/cache/text system
    "src/render/slug/slug_curve_encoder.cpp",
    "src/render/slug/slug_band_builder.cpp",
    "src/render/slug/slug_cache_v2.cpp",
    "src/render/slug/slug_text_system_v2.cpp",
    // Backend-agnostic GPU executor (embedded Slang bytecode) & portable WebGPU adapter
    "backends/gpu/gpu_driver_v2.cpp",
    "backends/gpu/dong_gpu_wgpu_ops_v2.cpp",
};

const web_core_cpp_sources = [_][]const u8{
    // Lean WebAssembly core (DOM/CSS/Layout/Text/Painter/Stacking/BezierRasterizer/HostDrawList)
    "src/core/dong_runtime_v2.cpp",
    "src/core/dong_layout_taffy_v2.cpp",
    "src/core/dong_forms_events_v2.cpp",
    "src/core/dong_hit_test_v2.cpp",
    "src/core/dong_tsfg_abi.cpp",
    "src/core/live_reloader_v2.cpp",
    "src/core/profiler.cpp",
    "src/dom/atom_table.cpp",
    "src/dom/dom_arena.cpp",
    "src/dom/html/mini_html_parser.cpp",
    "src/dom/html/mini_html_sink.cpp",
    "src/dom/css/style_v2.cpp",
    "src/dom/css/style_parser_v2.cpp",
    "src/dom/css/style_selectors_v2.cpp",
    "src/dom/css/animation_v2.cpp",
    "src/media/video_controller_v2.cpp",
    "src/media/video_provider_mf.cpp",
    "src/media/audio_sink_v2.cpp",
    "src/render/embedded_fallback_font.cpp",
    "src/render/stb_image_impl.cpp",
    "src/render/font_face_registry.cpp",
    "src/render/font_resolver_v2.cpp",
    "src/render/text_layout_core_v2.cpp",
    "src/render/render_ir_v2.cpp",
    "src/render/painter_v2.cpp",
    "src/render/shared_paint_frontend_v2.cpp",
    "src/render/stacking_context_v2.cpp",
    "src/render/bezier_glyph_rasterizer.cpp",
    "src/render/host_drawlist_v2.cpp",
    "src/web/dong_web_exports_v2.cpp",
};

const tsfg_core_cpp_sources = [_][]const u8{
    "src/script/tsfg_module_slot.cpp",
    "src/script/tsfg_script_engine_v2.cpp",
};

const tsfg_static_registry_default_source = [_][]const u8{
    "src/script/tsfg_static_registry_default.cpp",
};

const tsfg_stub_cpp_sources = [_][]const u8{
    "src/script/tsfg_script_stub_v2.cpp",
};

const core_c_sources = [_][]const u8{
    "src/core/platform.c",
};

const appcore_cpp_sources = [_][]const u8{
    "appcore/src/app_v2.cpp",
    "appcore/src/overlay_v2.cpp",
    "appcore/src/scene3d_v2.cpp",
};

const v2_unit_tests = [_][]const u8{
    "test_mini_html_parser",
    "test_dom_style_v2",
    "test_render_ir_v2",
    "test_stacking_context_v2",
    "test_text_layout_core_v2",
    "test_slug_cache_v2",
    "test_painter_v2",
    "test_gpu_driver_v2",
    "test_hb_slug",
    "test_font_resolver_v2",
    "test_color_emoji_atlas_v2",
    "test_image_atlas_v2",
    "test_slug_text_system_v2",
    "test_v2_text_stack",
    "test_dong_runtime_v2",
    "test_host_drawlist_v2",
    "test_media_av_v2",
    "test_fuzz_resilience_v2",
};

const v2_vulkan_tests = [_][]const u8{
    "test_vulkan_spirv_smoke",
    "test_gpu_driver_v2_vk",
    "test_dong_v2_e2e_vk",
    "test_render_context_v2",
    "test_v2_restored_pillars",
};

fn shaderTargetDefine(target: std.Build.ResolvedTarget, enable_vulkan: bool) []const u8 {
    if (enable_vulkan) return "-DDONG_SHADER_TARGET_SPIRV=1";
    return switch (target.result.os.tag) {
        .macos, .ios, .tvos, .watchos => "-DDONG_SHADER_TARGET_MSL=1",
        else => "-DDONG_SHADER_TARGET_SPIRV=1",
    };
}

fn resolvePythonExe(b: *std.Build) []const u8 {
    if (b.graph.environ_map.get("PYTHON")) |py| {
        if (py.len > 0) return py;
    }
    return if (b.graph.host.result.os.tag == .windows) "python" else "python3";
}

fn tsfgTargetSlug(target: std.Target) []const u8 {
    if (target.cpu.arch == .wasm32) {
        return if (std.Target.wasm.featureSetHas(target.cpu.features, .atomics))
            "wasm32-web-shared"
        else
            "wasm32-web-single";
    }
    return switch (target.os.tag) {
        .windows => if (target.cpu.arch == .aarch64) "windows-arm64" else "windows-x64",
        .macos => if (target.cpu.arch == .aarch64) "macos-arm64" else "macos-x64",
        .ios => if (target.abi == .simulator) "ios-arm64-sim" else "ios-arm64",
        .linux => blk: {
            if (target.abi.isAndroid()) break :blk "android-arm64";
            if (target.abi.isOpenHarmony()) break :blk "ohos-arm64";
            if (target.cpu.arch == .aarch64) break :blk "linux-arm64";
            break :blk "linux-x64";
        },
        else => "linux-x64",
    };
}

fn tsfgStaticLibPath(b: *std.Build, target: std.Build.ResolvedTarget) []const u8 {
    const t = target.result;
    const host = b.graph.host.result;
    const lib_name = if (t.os.tag == .windows) "tsfg_runtime.lib" else "libtsfg_runtime.a";
    if (t.os.tag == host.os.tag and t.cpu.arch == host.cpu.arch and t.cpu.arch != .wasm32) {
        return b.fmt("third_party/tsfg_sdk/lib/{s}", .{lib_name});
    }
    return b.fmt("third_party/tsfg_sdk/runtime-targets/lib/{s}/{s}", .{ tsfgTargetSlug(t), lib_name });
}

fn linkTsfgRuntime(b: *std.Build, mod: *std.Build.Module, target: std.Build.ResolvedTarget, link_archive: bool) void {
    mod.addIncludePath(b.path("third_party/tsfg_sdk/include"));
    if (link_archive) {
        mod.addObjectFile(b.path(tsfgStaticLibPath(b, target)));
        const t = target.result;
        if (t.cpu.arch != .wasm32) {
            if (t.os.tag == .windows) {
                mod.linkSystemLibrary("kernel32", .{});
                mod.linkSystemLibrary("advapi32", .{});
                mod.linkSystemLibrary("bcrypt", .{});
                mod.linkSystemLibrary("ntdll", .{});
                mod.linkSystemLibrary("ws2_32", .{});
            } else if (t.os.tag == .linux) {
                mod.linkSystemLibrary("m", .{});
                mod.linkSystemLibrary("dl", .{});
                if (t.abi.isAndroid()) {
                    mod.linkSystemLibrary("log", .{});
                } else {
                    mod.linkSystemLibrary("pthread", .{});
                }
            }
        }
    }
}

fn rustTargetTriple(target: std.Target) ?[]const u8 {
    if (target.cpu.arch == .wasm32) return "wasm32-wasip1";
    return switch (target.os.tag) {
        .windows => switch (target.cpu.arch) {
            .x86_64 => if (target.abi == .msvc) "x86_64-pc-windows-msvc" else "x86_64-pc-windows-gnu",
            .aarch64 => if (target.abi == .msvc) "aarch64-pc-windows-msvc" else "aarch64-pc-windows-gnullvm",
            else => null,
        },
        .linux => switch (target.cpu.arch) {
            .x86_64 => if (target.abi.isAndroid())
                "x86_64-linux-android"
            else if (target.abi.isMusl())
                "x86_64-unknown-linux-musl"
            else
                "x86_64-unknown-linux-gnu",
            .aarch64 => if (target.abi.isAndroid())
                "aarch64-linux-android"
            else if (target.abi.isOpenHarmony())
                "aarch64-linux-ohos"
            else if (target.abi.isMusl())
                "aarch64-unknown-linux-musl"
            else
                "aarch64-unknown-linux-gnu",
            .arm, .thumb => if (target.abi.isAndroid()) "armv7-linux-androideabi" else null,
            else => null,
        },
        .macos => switch (target.cpu.arch) {
            .aarch64 => "aarch64-apple-darwin",
            .x86_64 => "x86_64-apple-darwin",
            else => null,
        },
        .ios => switch (target.cpu.arch) {
            .aarch64 => if (target.abi == .simulator) "aarch64-apple-ios-sim" else "aarch64-apple-ios",
            .x86_64 => "x86_64-apple-ios",
            else => null,
        },
        else => null,
    };
}

fn commonCppFlags(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    is_shared: bool,
    is_static_def: bool,
    enable_vulkan: bool,
) []const []const u8 {
    var flags = std.ArrayList([]const u8).empty;
    flags.appendSlice(b.allocator, &.{
        "-std=c++20",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
        shaderTargetDefine(target, enable_vulkan),
    }) catch @panic("OOM");
    if (enable_vulkan) {
        flags.append(b.allocator, "-DDONG_ENABLE_VULKAN=1") catch @panic("OOM");
    }
    if (target.result.cpu.arch != .wasm32 and !std.mem.eql(u8, shaderTargetDefine(target, enable_vulkan), "-DDONG_SHADER_TARGET_WGSL=1")) {
        flags.append(b.allocator, "-DDONG_SHADER_TARGET_WGSL=1") catch @panic("OOM");
    }
    switch (target.result.os.tag) {
        .macos, .ios, .tvos, .watchos => {
            flags.append(b.allocator, "-DDONG_ENABLE_METAL=1") catch @panic("OOM");
            if (enable_vulkan) {
                flags.append(b.allocator, "-DDONG_SHADER_TARGET_MSL=1") catch @panic("OOM");
            }
        },
        else => {},
    }
    if (optimize != .Debug) {
        flags.appendSlice(b.allocator, &.{
            "-fno-asynchronous-unwind-tables",
            "-fno-unwind-tables",
        }) catch @panic("OOM");
    }
    switch (optimize) {
        .ReleaseSmall => flags.append(b.allocator, "-Oz") catch @panic("OOM"),
        .ReleaseFast => flags.append(b.allocator, "-O3") catch @panic("OOM"),
        .ReleaseSafe => flags.append(b.allocator, "-O2") catch @panic("OOM"),
        .Debug => {},
    }
    if (is_shared) {
        flags.append(b.allocator, "-DDONG_BUILDING_DLL=1") catch @panic("OOM");
    } else if (is_static_def) {
        flags.append(b.allocator, "-DDONG_STATIC=1") catch @panic("OOM");
    }
    return flags.toOwnedSlice(b.allocator) catch @panic("OOM");
}

fn commonCFlags(
    b: *std.Build,
    optimize: std.builtin.OptimizeMode,
    is_shared: bool,
    is_static_def: bool,
) []const []const u8 {
    var flags = std.ArrayList([]const u8).empty;
    flags.appendSlice(b.allocator, &.{
        "-std=c11",
        "-fvisibility=hidden",
        "-ffunction-sections",
        "-fdata-sections",
    }) catch @panic("OOM");
    if (optimize != .Debug) {
        flags.appendSlice(b.allocator, &.{
            "-fno-asynchronous-unwind-tables",
            "-fno-unwind-tables",
        }) catch @panic("OOM");
    }
    switch (optimize) {
        .ReleaseSmall => flags.append(b.allocator, "-Oz") catch @panic("OOM"),
        .ReleaseFast => flags.append(b.allocator, "-O3") catch @panic("OOM"),
        .ReleaseSafe => flags.append(b.allocator, "-O2") catch @panic("OOM"),
        .Debug => {},
    }
    if (is_shared) {
        flags.append(b.allocator, "-DDONG_BUILDING_DLL=1") catch @panic("OOM");
    } else if (is_static_def) {
        flags.append(b.allocator, "-DDONG_STATIC=1") catch @panic("OOM");
    }
    return flags.toOwnedSlice(b.allocator) catch @panic("OOM");
}

fn buildHarfBuzzLean(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
) *std.Build.Step.Compile {
    const mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
        .pic = true,
        .strip = false,
    });
    mod.addIncludePath(b.path("third_party/harfbuzz/src"));
    mod.addIncludePath(b.path("src/render"));

    var flags = std.ArrayList([]const u8).empty;
    flags.appendSlice(b.allocator, &.{
        "-std=c++17",
        "-DHB_LEAN",
        "-DHB_CONFIG_OVERRIDE_H=\"hb_config_override.h\"",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
    }) catch @panic("OOM");
    if (optimize != .Debug) {
        flags.appendSlice(b.allocator, &.{
            "-fno-asynchronous-unwind-tables",
            "-fno-unwind-tables",
        }) catch @panic("OOM");
    }
    switch (optimize) {
        .ReleaseSmall => flags.append(b.allocator, "-Os") catch @panic("OOM"),
        .ReleaseFast, .ReleaseSafe => flags.append(b.allocator, "-O2") catch @panic("OOM"),
        .Debug => flags.append(b.allocator, "-O0") catch @panic("OOM"),
    }

    const os = target.result.os.tag;
    const is_wasm = target.result.cpu.arch == .wasm32;
    if (is_wasm) {
        flags.append(b.allocator, "-DHB_NO_MT") catch @panic("OOM");
    } else if (os != .windows) {
        flags.appendSlice(b.allocator, &.{
            "-DHAVE_SYS_MMAN_H=1",
            "-DHAVE_UNISTD_H=1",
            "-DHAVE_MMAP=1",
            "-DHAVE_PTHREAD=1",
        }) catch @panic("OOM");
    }

    mod.addCSourceFiles(.{
        .root = b.path("third_party/harfbuzz/src"),
        .files = &.{"harfbuzz.cc"},
        .flags = flags.toOwnedSlice(b.allocator) catch @panic("OOM"),
    });
    if (!is_wasm and os != .windows and !target.result.abi.isAndroid()) {
        mod.linkSystemLibrary("pthread", .{});
    }

    return b.addLibrary(.{
        .name = "harfbuzz_lean",
        .linkage = .static,
        .root_module = mod,
    });
}

fn addVulkanInclude(b: *std.Build, mod: *std.Build.Module, target: std.Build.ResolvedTarget) void {
    if (target.result.os.tag == .windows) {
        if (b.graph.environ_map.get("VULKAN_SDK") orelse b.graph.environ_map.get("VK_SDK_PATH")) |sdk| {
            mod.addSystemIncludePath(.{ .cwd_relative = b.fmt("{s}/Include", .{sdk}) });
        }
    }
}

fn linkVulkan(b: *std.Build, mod: *std.Build.Module, target: std.Build.ResolvedTarget) void {
    if (target.result.os.tag == .windows) {
        if (b.graph.environ_map.get("VULKAN_SDK") orelse b.graph.environ_map.get("VK_SDK_PATH")) |sdk| {
            mod.addLibraryPath(.{ .cwd_relative = b.fmt("{s}/Lib", .{sdk}) });
        }
        mod.linkSystemLibrary("vulkan-1", .{});
    } else {
        mod.linkSystemLibrary("vulkan", .{});
    }
}

fn configureCoreModule(
    b: *std.Build,
    mod: *std.Build.Module,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    hb_lib: *std.Build.Step.Compile,
    enable_vulkan: bool,
    enable_tsfg: bool,
    include_default_static_registry: bool,
    is_shared: bool,
    include_external_archives: bool,
    taffy_archive_path: []const u8,
) void {
    mod.addIncludePath(b.path("include"));
    mod.addIncludePath(b.path("src"));
    mod.addIncludePath(b.path("deps/taffy_ffi/include"));
    mod.addIncludePath(b.path("third_party/harfbuzz/src"));
    mod.addIncludePath(b.path("backends/gpu"));

    const cpp_flags = commonCppFlags(b, target, optimize, is_shared, !is_shared, enable_vulkan);
    const c_flags = commonCFlags(b, optimize, is_shared, !is_shared);

    mod.addCSourceFiles(.{
        .files = &core_cpp_sources,
        .flags = cpp_flags,
    });
    if (enable_tsfg) {
        linkTsfgRuntime(b, mod, target, include_external_archives);
        mod.addCSourceFiles(.{
            .files = &tsfg_core_cpp_sources,
            .flags = cpp_flags,
        });
        if (include_default_static_registry) {
            mod.addCSourceFiles(.{
                .files = &tsfg_static_registry_default_source,
                .flags = cpp_flags,
            });
        }
    } else {
        mod.addCSourceFiles(.{
            .files = &tsfg_stub_cpp_sources,
            .flags = cpp_flags,
        });
    }
    mod.addCSourceFiles(.{
        .files = &core_c_sources,
        .flags = c_flags,
    });
    if (enable_vulkan) {
        addVulkanInclude(b, mod, target);
        mod.addCSourceFiles(.{
            .files = &.{"backends/gpu/dong_gpu_vk_ops_v2.cpp"},
            .flags = cpp_flags,
        });
        if (include_external_archives) {
            linkVulkan(b, mod, target);
        }
    }

    const os = target.result.os.tag;
    switch (os) {
        .macos, .ios, .tvos, .watchos => {
            mod.addCSourceFiles(.{
                .files = &.{
                    "backends/gpu/dong_gpu_mtl_ops_v2.mm",
                    "src/media/video_provider_apple.mm",
                },
                .flags = cpp_flags,
            });
            if (include_external_archives) {
                mod.linkFramework("Metal", .{});
                mod.linkFramework("QuartzCore", .{});
                mod.linkFramework("IOSurface", .{});
                mod.linkFramework("Foundation", .{});
                mod.linkFramework("AVFoundation", .{});
                mod.linkFramework("CoreMedia", .{});
                mod.linkFramework("CoreVideo", .{});
                mod.linkFramework("AudioToolbox", .{});
            }
        },
        .linux => {
            if (target.result.abi.isAndroid()) {
                mod.addCSourceFiles(.{
                    .files = &.{"src/media/video_provider_android.cpp"},
                    .flags = cpp_flags,
                });
            } else {
                mod.addCSourceFiles(.{
                    .files = &.{"src/media/video_provider_linux.cpp"},
                    .flags = cpp_flags,
                });
            }
            if (include_external_archives) {
                mod.linkSystemLibrary("dl", .{});
            }
        },
        else => {},
    }

    mod.linkLibrary(hb_lib);
    if (include_external_archives) {
        mod.addObjectFile(b.path(taffy_archive_path));
    }

    if (os == .windows) {
        mod.linkSystemLibrary("winhttp", .{});
    } else if (target.result.cpu.arch != .wasm32) {
        mod.linkSystemLibrary("m", .{});
        if (!target.result.abi.isAndroid()) {
            mod.linkSystemLibrary("pthread", .{});
        }
    }
}

fn taffyArchivePaths(b: *std.Build, target: std.Build.ResolvedTarget, prefer_prestaged: bool) struct { raw: []const u8, stripped: []const u8, triple: ?[]const u8 } {
    const t = target.result;
    const host = b.graph.host.result;
    const is_msvc = (t.os.tag == .windows and t.abi == .msvc);
    const lib_name = if (is_msvc) "dong_taffy.lib" else "libdong_taffy.a";
    const stripped_name = if (is_msvc) "dong_taffy.stripped.lib" else "libdong_taffy.stripped.a";
    // On Windows always pass an explicit Rust --target triple so GNU Zig builds never
    // collide with a host MSVC default producing dong_taffy.lib.
    const is_native_default = (t.os.tag == host.os.tag and
        t.cpu.arch == host.cpu.arch and
        t.abi == host.abi and
        t.cpu.arch != .wasm32 and
        t.os.tag != .windows);
    if (is_native_default) {
        return .{
            .raw = b.fmt("deps/taffy_ffi/target/release/{s}", .{lib_name}),
            .stripped = b.fmt("deps/taffy_ffi/target/release/{s}", .{stripped_name}),
            .triple = null,
        };
    }
    const triple = rustTargetTriple(t);
    if (triple) |tr| {
        const raw_triple = b.fmt("deps/taffy_ffi/target/{s}/release/{s}", .{ tr, lib_name });
        const stripped_triple = b.fmt("deps/taffy_ffi/target/{s}/release/{s}", .{ tr, stripped_name });
        if (prefer_prestaged and t.os.tag == .windows and t.abi != .msvc and
            t.os.tag == host.os.tag and t.cpu.arch == host.cpu.arch)
        {
            const has_triple = blk: {
                std.Io.Dir.cwd().access(b.graph.io, stripped_triple, .{}) catch break :blk false;
                break :blk true;
            };
            if (!has_triple) {
                const stripped_prestaged = b.fmt("deps/taffy_ffi/target/release/{s}", .{stripped_name});
                const has_prestaged = blk: {
                    std.Io.Dir.cwd().access(b.graph.io, stripped_prestaged, .{}) catch break :blk false;
                    break :blk true;
                };
                if (has_prestaged) {
                    return .{
                        .raw = raw_triple,
                        .stripped = stripped_prestaged,
                        .triple = tr,
                    };
                }
            }
        }
        return .{
            .raw = raw_triple,
            .stripped = stripped_triple,
            .triple = tr,
        };
    }
    return .{
        .raw = b.fmt("deps/taffy_ffi/target/release/{s}", .{lib_name}),
        .stripped = b.fmt("deps/taffy_ffi/target/release/{s}", .{stripped_name}),
        .triple = null,
    };
}

fn buildTaffyStepFor(b: *std.Build, target: std.Build.ResolvedTarget, step_name: ?[]const u8, prefer_prestaged: bool) struct { step: *std.Build.Step, stripped: []const u8 } {
    const py = resolvePythonExe(b);
    const paths = taffyArchivePaths(b, target, prefer_prestaged);
    const cargo = b.addSystemCommand(&.{
        "cargo",
        "build",
        "--release",
        "--manifest-path",
        "deps/taffy_ffi/Cargo.toml",
    });
    if (paths.triple) |tr| {
        cargo.addArgs(&.{ "--target", tr });
    }
    cargo.setCwd(b.path("."));

    const strip_builtins = b.addSystemCommand(&.{
        py,
        "deps/taffy_ffi/strip_builtins.py",
        "-i",
        paths.raw,
        "-o",
        paths.stripped,
    });
    strip_builtins.setCwd(b.path("."));
    strip_builtins.step.dependOn(&cargo.step);

    const s = if (step_name) |nm|
        b.step(nm, "Rebuild Rust taffy_ffi static library and strip compiler_builtins")
    else
        b.allocator.create(std.Build.Step) catch @panic("OOM");
    if (step_name == null) {
        s.* = std.Build.Step.init(.{
            .id = .custom,
            .name = "taffy-target",
            .owner = b,
        });
    }
    s.dependOn(&strip_builtins.step);
    return .{ .step = s, .stripped = paths.stripped };
}

fn ensureTaffyAvailablePath(b: *std.Build, stripped_path: []const u8, taffy_step: *std.Build.Step, target_step: *std.Build.Step) void {
    std.Io.Dir.cwd().access(b.graph.io, stripped_path, .{}) catch {
        target_step.dependOn(taffy_step);
    };
}

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});

    const default_vulkan = (target.result.os.tag == .linux or target.result.os.tag == .windows) and
        !target.result.abi.isAndroid() and !target.result.abi.isOpenHarmony();
    const enable_vulkan = b.option(
        bool,
        "vulkan",
        "Include Vulkan backend ops (dong_gpu_vk_ops_v2.cpp + -lvulkan) and build AppCore/examples",
    ) orelse default_vulkan;
    const enable_tsfg = b.option(
        bool,
        "tsfg",
        "Include tsfg v1.0.0-rc.8 TypeScript script engine (DongScriptEngineV2 + tsfg_runtime)",
    ) orelse true;
    const enable_tsfg_aot = b.option(
        bool,
        "tsfg-aot",
        "Compile tsfg UI apps/tests with AOT hot-dll/hot-so (or static AOT .o for wasm)",
    ) orelse false;
    const tsfg_aot_profile = b.option(
        []const u8,
        "tsfg-aot-profile",
        "tsfg AOT profile (dev-hotreload | release-patchable | release-lto)",
    ) orelse "release-patchable";
    const tsfg_static_modules = b.option(
        []const u8,
        "tsfg-static-modules",
        "Optional comma-separated tsfg app names to compile as static AOT .o and register explicitly",
    );
    const include_gtc = b.option(
        bool,
        "include-gtc",
        "When running 'zig build shaders', also emit wired LDR GTC compute shaders",
    ) orelse false;
    const build_taffy = b.option(
        bool,
        "rebuild-taffy",
        "Force rebuilding deps/taffy_ffi before linking libdong",
    ) orelse false;

    const py = resolvePythonExe(b);
    const tsfgc_bin = if (b.graph.host.result.os.tag == .windows)
        "third_party/tsfg_sdk/bin/tsfgc.exe"
    else
        "third_party/tsfg_sdk/bin/tsfgc";

    const is_debug = (optimize == .Debug);
    const taffy_info = buildTaffyStepFor(b, target, "taffy", !build_taffy);
    const taffy_step = taffy_info.step;
    const taffy_archive = taffy_info.stripped;

    // =========================================================================
    // tsfg SDK, Bindgen & UI Compilation Steps
    // =========================================================================
    const tsfg_sdk_cmd = b.addSystemCommand(&.{ py, "scripts/download_tsfg_sdk.py" });
    tsfg_sdk_cmd.setCwd(b.path("."));
    if (enable_tsfg_aot) tsfg_sdk_cmd.addArg("--with-aot-toolchain");
    tsfg_sdk_cmd.addArg("--with-runtime-targets");
    const tsfg_sdk_step = b.step("tsfg-sdk", "Ensure/verify tsfg Binary SDK under third_party/tsfg_sdk");
    tsfg_sdk_step.dependOn(&tsfg_sdk_cmd.step);

    const tsfg_bindgen_cmd = b.addSystemCommand(&.{
        tsfgc_bin,
        "bindgen",
        "--lang",
        "cpp",
        "--input",
        "packages/dong-ui/src/dong_host_abi.d.ts",
        "--output",
        "src/script/tsfg_host_bindings_gen.hpp",
        "--namespace",
        "dong::script::gen",
        "--class",
        "DongHostBindings",
        "--exports",
        "--exports-class",
        "DongScriptExports",
    });
    tsfg_bindgen_cmd.setCwd(b.path("."));
    const tsfg_bindgen_step = b.step("tsfg-bindgen", "Regenerate src/script/tsfg_host_bindings_gen.hpp from packages/dong-ui/src/dong_host_abi.d.ts");
    tsfg_bindgen_step.dependOn(&tsfg_bindgen_cmd.step);

    const tsfg_ui_cmd = b.addSystemCommand(&.{
        py,
        "packages/dong-ui/tools/compile_tsfg_apps.py",
        "--tsfgc",
        tsfgc_bin,
        "--dong-root",
        ".",
        "--out-prefix",
        b.install_prefix,
        "--aot-profile",
        tsfg_aot_profile,
    });
    tsfg_ui_cmd.setCwd(b.path("."));
    if (enable_tsfg_aot) tsfg_ui_cmd.addArg("--aot");
    if (tsfg_static_modules) |mods| {
        if (mods.len > 0) {
            tsfg_ui_cmd.addArg("--static-aot");
            tsfg_ui_cmd.addArg("--only");
            tsfg_ui_cmd.addArg(mods);
        }
    }
    const tsfg_ui_step = b.step("tsfg-ui", "Compile @dong/ui (dong_ui.tpkg) and all tsfg examples/tests");
    tsfg_ui_step.dependOn(&tsfg_ui_cmd.step);

    // =========================================================================
    // HarfBuzz-lean (pure Zig build, zero FreeType)
    // =========================================================================
    const hb_lib = buildHarfBuzzLean(b, target, optimize);
    const hb_step = b.step("harfbuzz", "Build HarfBuzz-lean static library");
    hb_step.dependOn(&hb_lib.step);

    // =========================================================================
    // Offline Slang Shader Precompilation (`zig build shaders`)
    // =========================================================================
    const shader_cmd = b.addSystemCommand(&.{
        py,
        "scripts/precompile_slang_shaders.py",
    });
    shader_cmd.setCwd(b.path("."));
    if (include_gtc) {
        shader_cmd.addArg("--include-gtc");
    }
    const shaders_step = b.step("shaders", "Precompile .slang shaders to embedded C++ bytecode");
    shaders_step.dependOn(&shader_cmd.step);

    // =========================================================================
    // Single Core Library: libdong.so + libdong.a / dong_static.lib (+ companion static archives)
    // =========================================================================
    // iOS targets embed libdong.a statically; cross-compiling Darwin .dylib without a
    // macOS SDK sysroot cannot link host libSystem stubs.
    const build_shared = target.result.os.tag != .ios and
        target.result.cpu.arch != .wasm32 and
        !(target.result.os.tag.isDarwin() and b.graph.host.result.os.tag != .macos);

    var install_shared_step: ?*std.Build.Step = null;
    if (build_shared) {
        const shared_mod = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
            .link_libcpp = true,
            .pic = true,
            .strip = !is_debug,
        });
        configureCoreModule(b, shared_mod, target, optimize, hb_lib, enable_vulkan, enable_tsfg, true, true, true, taffy_archive);

        const dong_shared = b.addLibrary(.{
            .name = "dong",
            .linkage = .dynamic,
            .root_module = shared_mod,
        });
        dong_shared.link_gc_sections = true;
        if (target.result.os.tag == .linux or target.result.os.tag == .freebsd) {
            dong_shared.link_z_defs = true;
            dong_shared.linker_allow_shlib_undefined = false;
            dong_shared.setVersionScript(b.path("exports.map"));
        }
        if (build_taffy) {
            dong_shared.step.dependOn(taffy_step);
        } else {
            ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &dong_shared.step);
        }
        const install_shared = b.addInstallArtifact(dong_shared, .{});
        install_shared_step = &install_shared.step;
        b.getInstallStep().dependOn(&install_shared.step);
    }

    const static_mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
        .pic = true,
        .strip = false,
    });
    configureCoreModule(b, static_mod, target, optimize, hb_lib, enable_vulkan, enable_tsfg, true, false, false, taffy_archive);

    const dong_static = b.addLibrary(.{
        // Avoid colliding with dong.dll's import library (zig-out/lib/dong.lib) on Windows.
        .name = if (target.result.os.tag == .windows) "dong_static" else "dong",
        .linkage = .static,
        .root_module = static_mod,
    });
    if (build_taffy) {
        dong_static.step.dependOn(taffy_step);
    } else {
        ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &dong_static.step);
    }
    const install_static = b.addInstallArtifact(dong_static, .{});
    const install_hb = b.addInstallArtifact(hb_lib, .{});
    const taffy_install_name = if (target.result.os.tag == .windows and target.result.abi == .msvc)
        "lib/dong_taffy.lib"
    else
        "lib/libdong_taffy.a";
    const install_taffy = b.addInstallFile(b.path(taffy_archive), taffy_install_name);
    if (build_taffy) {
        install_taffy.step.dependOn(taffy_step);
    } else {
        ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &install_taffy.step);
    }

    b.getInstallStep().dependOn(&install_static.step);
    b.getInstallStep().dependOn(&install_hb.step);
    b.getInstallStep().dependOn(&install_taffy.step);

    const core_step = b.step("dong-core", "Build and install shared/static Dong core library (dong_static.lib on Windows), companion archives, and headers");
    if (install_shared_step) |step| {
        core_step.dependOn(step);
    }
    core_step.dependOn(&install_static.step);
    core_step.dependOn(&install_hb.step);
    core_step.dependOn(&install_taffy.step);

    // =========================================================================
    // Public Headers (`zig-out/include/`)
    // =========================================================================
    const public_headers = [_]struct { src: []const u8, dst: []const u8 }{
        .{ .src = "include/dong_dom_abi.h", .dst = "include/dong_dom_abi.h" },
        .{ .src = "include/dong_tsfg_abi.h", .dst = "include/dong_tsfg_abi.h" },
        .{ .src = "include/dong_script_v2.h", .dst = "include/dong_script_v2.h" },
        .{ .src = "include/dong_view_v2.h", .dst = "include/dong_view_v2.h" },
        .{ .src = "include/dong_render_v2.h", .dst = "include/dong_render_v2.h" },
        .{ .src = "include/dong_gpu_ops_v2.h", .dst = "include/dong_gpu_ops_v2.h" },
        .{ .src = "include/dong_gpu_wgpu_ops_v2.h", .dst = "include/dong_gpu_wgpu_ops_v2.h" },
        .{ .src = "include/dong_drawlist_v2.h", .dst = "include/dong_drawlist_v2.h" },
        .{ .src = "include/dong_platform.h", .dst = "include/dong_platform.h" },
        .{ .src = "include/dong_file_system.h", .dst = "include/dong_file_system.h" },
        .{ .src = "include/dong_logger.h", .dst = "include/dong_logger.h" },
        .{ .src = "include/dong_clipboard.h", .dst = "include/dong_clipboard.h" },
        .{ .src = "include/dong_http_client.h", .dst = "include/dong_http_client.h" },
        .{ .src = "include/dong_video_provider.h", .dst = "include/dong_video_provider.h" },
        .{ .src = "include/dong_audio_sink_v2.h", .dst = "include/dong_audio_sink_v2.h" },
        .{ .src = "include/dong.tsfgabi", .dst = "include/dong.tsfgabi" },
        .{ .src = "deps/taffy_ffi/include/dong_taffy.h", .dst = "include/dong_taffy.h" },
        .{ .src = "backends/gpu/shaders/dong_shader_types_v2.h", .dst = "include/dong_shader_types_v2.h" },
        .{ .src = "appcore/include/dong_app.h", .dst = "include/dong_app.h" },
        .{ .src = "appcore/include/dong_scene3d.h", .dst = "include/dong_scene3d.h" },
        .{ .src = "appcore/include/dong_overlay.h", .dst = "include/dong_overlay.h" },
        .{ .src = "appcore/include/dong_math.h", .dst = "include/dong_math.h" },
    };
    for (public_headers) |hdr| {
        const inst = b.addInstallFile(b.path(hdr.src), hdr.dst);
        b.getInstallStep().dependOn(&inst.step);
        core_step.dependOn(&inst.step);
    }

    // =========================================================================
    // AppCore v2 + Flagship Examples & CLI (`zig build examples`)
    // Zero SDL3, zero QuickJS, zero runtime Slang/DXC.
    // =========================================================================
    const examples_step = b.step("examples", "Build and install AppCore v2 and all flagship examples to zig-out/bin");
    const appcore_step = b.step("appcore", "Build and install libdong_appcore.a");

    var appcore_lib_opt: ?*std.Build.Step.Compile = null;
    if (enable_vulkan or target.result.os.tag == .macos) {
        const static_cpp_flags = commonCppFlags(b, target, optimize, false, true, enable_vulkan);
        const static_c_flags = commonCFlags(b, optimize, false, true);

        const appcore_mod = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
            .link_libcpp = true,
            .pic = true,
            .strip = false,
        });
        appcore_mod.addIncludePath(b.path("appcore/include"));
        appcore_mod.addIncludePath(b.path("include"));
        appcore_mod.addIncludePath(b.path("deps/taffy_ffi/include"));
        appcore_mod.addIncludePath(b.path("backends/gpu"));
        appcore_mod.addIncludePath(b.path("src"));
        appcore_mod.addCSourceFiles(.{
            .files = &appcore_cpp_sources,
            .flags = static_cpp_flags,
        });
        if (target.result.os.tag == .macos) {
            appcore_mod.addCSourceFiles(.{
                .files = &.{"appcore/src/app_macos_v2.mm"},
                .flags = static_cpp_flags,
            });
            appcore_mod.linkFramework("Cocoa", .{});
            appcore_mod.linkFramework("QuartzCore", .{});
            appcore_mod.linkFramework("Carbon", .{});
        }

        const appcore_lib = b.addLibrary(.{
            .name = "dong_appcore",
            .linkage = .static,
            .root_module = appcore_mod,
        });
        appcore_lib_opt = appcore_lib;
        const install_appcore = b.addInstallArtifact(appcore_lib, .{});
        appcore_step.dependOn(&install_appcore.step);
        b.getInstallStep().dependOn(&install_appcore.step);

        const c_examples = [_]struct { name: []const u8, src: []const u8 }{
            .{ .name = "3d_screens_simple", .src = "examples/3d_screens_simple/main.c" },
            .{ .name = "dong_app", .src = "examples/dong_app_gpu/main.c" },
            .{ .name = "minimal_dong_demo", .src = "examples/minimal_gpu/main.c" },
        };

        var exe_3d: ?*std.Build.Step.Compile = null;
        var exe_dong_app: ?*std.Build.Step.Compile = null;
        var exe_minimal: ?*std.Build.Step.Compile = null;

        for (c_examples) |ex| {
            const emod = b.createModule(.{
                .target = target,
                .optimize = optimize,
                .link_libc = true,
                .link_libcpp = true,
                .strip = !is_debug,
            });
            emod.addIncludePath(b.path("appcore/include"));
            emod.addIncludePath(b.path("include"));
            emod.addIncludePath(b.path("deps/taffy_ffi/include"));
            emod.addCSourceFiles(.{
                .files = &.{ex.src},
                .flags = static_c_flags,
            });
            emod.linkLibrary(appcore_lib);
            emod.linkLibrary(dong_static);
            emod.addObjectFile(b.path(taffy_archive));
            if (enable_tsfg) {
                linkTsfgRuntime(b, emod, target, true);
            }
            if (enable_vulkan) {
                linkVulkan(b, emod, target);
            }
            if (target.result.os.tag == .macos) {
                emod.linkFramework("Cocoa", .{});
                emod.linkFramework("QuartzCore", .{});
                emod.linkFramework("Carbon", .{});
                emod.linkFramework("Metal", .{});
                emod.linkFramework("IOSurface", .{});
                emod.linkFramework("Foundation", .{});
                emod.linkFramework("AVFoundation", .{});
                emod.linkFramework("CoreMedia", .{});
                emod.linkFramework("CoreVideo", .{});
                emod.linkFramework("AudioToolbox", .{});
            }
            if (target.result.os.tag == .windows) {
                emod.linkSystemLibrary("user32", .{});
                emod.linkSystemLibrary("gdi32", .{});
                emod.linkSystemLibrary("winhttp", .{});
            } else if (target.result.os.tag == .linux or target.result.os.tag == .freebsd) {
                if (!target.result.abi.isAndroid()) {
                    emod.linkSystemLibrary("X11", .{});
                }
                emod.linkSystemLibrary("m", .{});
                if (!target.result.abi.isAndroid()) {
                    emod.linkSystemLibrary("pthread", .{});
                }
            } else {
                emod.linkSystemLibrary("m", .{});
                if (!target.result.abi.isAndroid()) {
                    emod.linkSystemLibrary("pthread", .{});
                }
            }

            const exe = b.addExecutable(.{
                .name = ex.name,
                .root_module = emod,
            });
            exe.link_gc_sections = true;
            if (build_taffy) {
                exe.step.dependOn(taffy_step);
            } else {
                ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &exe.step);
            }

            const inst = b.addInstallArtifact(exe, .{});
            examples_step.dependOn(&inst.step);
            b.getInstallStep().dependOn(&inst.step);

            if (std.mem.eql(u8, ex.name, "3d_screens_simple")) exe_3d = exe;
            if (std.mem.eql(u8, ex.name, "dong_app")) exe_dong_app = exe;
            if (std.mem.eql(u8, ex.name, "minimal_dong_demo")) exe_minimal = exe;
        }

        // Headless HTML render CLI tool (`html_render_test`, zero X11 dependency)
        const hrt_mod = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
            .link_libcpp = true,
            .strip = !is_debug,
        });
        hrt_mod.addIncludePath(b.path("include"));
        hrt_mod.addIncludePath(b.path("deps/taffy_ffi/include"));
        hrt_mod.addCSourceFiles(.{
            .files = &.{"examples/html_render_test_gpu.cpp"},
            .flags = static_cpp_flags,
        });
        hrt_mod.linkLibrary(dong_static);
        hrt_mod.addObjectFile(b.path(taffy_archive));
        if (enable_tsfg) {
            linkTsfgRuntime(b, hrt_mod, target, true);
        }
        if (enable_vulkan) {
            linkVulkan(b, hrt_mod, target);
        }
        if (target.result.os.tag == .macos) {
            hrt_mod.linkFramework("Metal", .{});
            hrt_mod.linkFramework("QuartzCore", .{});
            hrt_mod.linkFramework("IOSurface", .{});
            hrt_mod.linkFramework("Foundation", .{});
            hrt_mod.linkFramework("AVFoundation", .{});
            hrt_mod.linkFramework("CoreMedia", .{});
            hrt_mod.linkFramework("CoreVideo", .{});
            hrt_mod.linkFramework("AudioToolbox", .{});
        }
        if (target.result.os.tag == .windows) {
            hrt_mod.linkSystemLibrary("winhttp", .{});
        } else {
            hrt_mod.linkSystemLibrary("m", .{});
            if (!target.result.abi.isAndroid()) {
                hrt_mod.linkSystemLibrary("pthread", .{});
            }
        }

        const hrt_exe = b.addExecutable(.{
            .name = "html_render_test",
            .root_module = hrt_mod,
        });
        hrt_exe.link_gc_sections = true;
        if (build_taffy) {
            hrt_exe.step.dependOn(taffy_step);
        } else {
            ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &hrt_exe.step);
        }
        const install_hrt = b.addInstallArtifact(hrt_exe, .{});
        examples_step.dependOn(&install_hrt.step);
        b.getInstallStep().dependOn(&install_hrt.step);

        // Convenience run steps
        if (exe_3d) |exe| {
            const run_3d = b.addRunArtifact(exe);
            run_3d.setCwd(b.path("."));
            if (b.args) |args| run_3d.addArgs(args);
            const run_3d_step = b.step("run-3d-simple", "Run 3d_screens_simple 3D HTML Gallery demo");
            run_3d_step.dependOn(&run_3d.step);
        }
        if (exe_dong_app) |exe| {
            const run_app = b.addRunArtifact(exe);
            run_app.setCwd(b.path("."));
            if (b.args) |args| run_app.addArgs(args);
            const run_app_step = b.step("run-dong-app", "Run dong_app HTML viewer");
            run_app_step.dependOn(&run_app.step);
        }
        if (exe_minimal) |exe| {
            const run_min = b.addRunArtifact(exe);
            run_min.setCwd(b.path("."));
            if (b.args) |args| run_min.addArgs(args);
            const run_min_step = b.step("run-minimal", "Run minimal_dong_demo");
            run_min_step.dependOn(&run_min.step);
        }

        const run_hrt = b.addRunArtifact(hrt_exe);
        run_hrt.setCwd(b.path("."));
        if (b.args) |args| run_hrt.addArgs(args);
        const run_hrt_step = b.step("run-html-test", "Render an HTML file to PNG/BMP via html_render_test");
        run_hrt_step.dependOn(&run_hrt.step);

        const render_all = b.addRunArtifact(hrt_exe);
        render_all.setCwd(b.path("."));
        render_all.addArgs(&.{ "--batch", "examples/data/tests", "zig-out/test-renders", "800", "600", "--ext", "png" });
        const render_all_step = b.step("render-all-tests", "Batch-render all HTML files in examples/data/tests/");
        render_all_step.dependOn(&render_all.step);
    }

    // =========================================================================
    // Standalone v2 Test Suite (`zig build test-v2`)
    // =========================================================================
    const test_step = b.step("test-v2", "Build and run standalone v2 unit/integration tests");
    var test_flags_list = std.ArrayList([]const u8).empty;
    test_flags_list.appendSlice(b.allocator, commonCppFlags(b, target, optimize, false, true, enable_vulkan)) catch @panic("OOM");
    // Keep C assert() checks enabled even under ReleaseSmall / ReleaseFast.
    test_flags_list.append(b.allocator, "-UNDEBUG") catch @panic("OOM");
    const test_flags = test_flags_list.toOwnedSlice(b.allocator) catch @panic("OOM");

    // Rust Taffy FFI C-ABI test (`deps/taffy_ffi/tests/test_dong_taffy.c`)
    {
        var taffy_test_c_flags_list = std.ArrayList([]const u8).empty;
        taffy_test_c_flags_list.appendSlice(b.allocator, commonCFlags(b, optimize, false, true)) catch @panic("OOM");
        taffy_test_c_flags_list.append(b.allocator, "-UNDEBUG") catch @panic("OOM");
        const taffy_test_c_flags = taffy_test_c_flags_list.toOwnedSlice(b.allocator) catch @panic("OOM");

        const taffy_tmod = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
            .strip = !is_debug,
        });
        taffy_tmod.addIncludePath(b.path("deps/taffy_ffi/include"));
        taffy_tmod.addCSourceFiles(.{
            .files = &.{"deps/taffy_ffi/tests/test_dong_taffy.c"},
            .flags = taffy_test_c_flags,
        });
        taffy_tmod.addObjectFile(b.path(taffy_archive));
        if (target.result.os.tag != .windows and target.result.cpu.arch != .wasm32) {
            taffy_tmod.linkSystemLibrary("m", .{});
        }

        const taffy_texe = b.addExecutable(.{
            .name = "test_dong_taffy",
            .root_module = taffy_tmod,
        });
        taffy_texe.link_gc_sections = true;
        if (build_taffy) {
            taffy_texe.step.dependOn(taffy_step);
        } else {
            ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &taffy_texe.step);
        }

        const taffy_trun = b.addRunArtifact(taffy_texe);
        taffy_trun.setCwd(b.path("."));
        test_step.dependOn(&taffy_trun.step);
    }

    for (v2_unit_tests) |name| {
        const tmod = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
            .link_libcpp = true,
            .strip = !is_debug,
        });
        tmod.addIncludePath(b.path("include"));
        tmod.addIncludePath(b.path("src"));
        tmod.addIncludePath(b.path("src/render"));
        tmod.addIncludePath(b.path("src/render/slug"));
        tmod.addIncludePath(b.path("deps/taffy_ffi/include"));
        tmod.addIncludePath(b.path("third_party/harfbuzz/src"));
        tmod.addIncludePath(b.path("backends/gpu"));
        tmod.addCSourceFiles(.{
            .files = &.{b.fmt("tests/{s}.cpp", .{name})},
            .flags = test_flags,
        });
        tmod.linkLibrary(dong_static);
        tmod.addObjectFile(b.path(taffy_archive));
        if (enable_tsfg) {
            linkTsfgRuntime(b, tmod, target, true);
        }
        if (target.result.os.tag == .windows) {
            tmod.linkSystemLibrary("winhttp", .{});
        } else {
            tmod.linkSystemLibrary("m", .{});
            if (!target.result.abi.isAndroid()) {
                tmod.linkSystemLibrary("pthread", .{});
            }
        }

        const texe = b.addExecutable(.{
            .name = name,
            .root_module = tmod,
        });
        texe.link_gc_sections = true;
        if (build_taffy) {
            texe.step.dependOn(taffy_step);
        } else {
            ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &texe.step);
        }

        const trun = b.addRunArtifact(texe);
        trun.setCwd(b.path("."));
        test_step.dependOn(&trun.step);
    }

    if (enable_vulkan) {
        for (v2_vulkan_tests) |name| {
            const tmod = b.createModule(.{
                .target = target,
                .optimize = optimize,
                .link_libc = true,
                .link_libcpp = true,
                .strip = !is_debug,
            });
            tmod.addIncludePath(b.path("include"));
            tmod.addIncludePath(b.path("src"));
            tmod.addIncludePath(b.path("src/render"));
            tmod.addIncludePath(b.path("src/render/slug"));
            tmod.addIncludePath(b.path("deps/taffy_ffi/include"));
            tmod.addIncludePath(b.path("third_party/harfbuzz/src"));
            tmod.addIncludePath(b.path("backends/gpu"));
            addVulkanInclude(b, tmod, target);
            tmod.addCSourceFiles(.{
                .files = &.{b.fmt("tests/{s}.cpp", .{name})},
                .flags = test_flags,
            });
            tmod.linkLibrary(dong_static);
            tmod.addObjectFile(b.path(taffy_archive));
            if (enable_tsfg) {
                linkTsfgRuntime(b, tmod, target, true);
            }
            linkVulkan(b, tmod, target);
            if (target.result.os.tag == .windows) {
                tmod.linkSystemLibrary("winhttp", .{});
            } else {
                tmod.linkSystemLibrary("m", .{});
                if (!target.result.abi.isAndroid()) {
                    tmod.linkSystemLibrary("pthread", .{});
                }
            }

            const texe = b.addExecutable(.{
                .name = name,
                .root_module = tmod,
            });
            texe.link_gc_sections = true;
            if (build_taffy) {
                texe.step.dependOn(taffy_step);
            } else {
                ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &texe.step);
            }

            const trun = b.addRunArtifact(texe);
            trun.setCwd(b.path("."));
            test_step.dependOn(&trun.step);
        }
    }

    if (appcore_lib_opt) |appcore_lib| {
        const appcore_tmod = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
            .link_libcpp = true,
            .strip = !is_debug,
        });
        appcore_tmod.addIncludePath(b.path("appcore/include"));
        appcore_tmod.addIncludePath(b.path("include"));
        appcore_tmod.addIncludePath(b.path("deps/taffy_ffi/include"));
        appcore_tmod.addCSourceFiles(.{
            .files = &.{"tests/test_appcore_v2.cpp"},
            .flags = test_flags,
        });
        appcore_tmod.linkLibrary(appcore_lib);
        appcore_tmod.linkLibrary(dong_static);
        appcore_tmod.addObjectFile(b.path(taffy_archive));
        if (enable_tsfg) {
            linkTsfgRuntime(b, appcore_tmod, target, true);
        }
        if (enable_vulkan) {
            linkVulkan(b, appcore_tmod, target);
        }
        if (target.result.os.tag == .macos) {
            appcore_tmod.linkFramework("Cocoa", .{});
            appcore_tmod.linkFramework("QuartzCore", .{});
            appcore_tmod.linkFramework("Carbon", .{});
            appcore_tmod.linkFramework("Metal", .{});
            appcore_tmod.linkFramework("IOSurface", .{});
            appcore_tmod.linkFramework("Foundation", .{});
            appcore_tmod.linkFramework("AVFoundation", .{});
            appcore_tmod.linkFramework("CoreMedia", .{});
            appcore_tmod.linkFramework("CoreVideo", .{});
            appcore_tmod.linkFramework("AudioToolbox", .{});
        }
        if (target.result.os.tag == .windows) {
            appcore_tmod.linkSystemLibrary("user32", .{});
            appcore_tmod.linkSystemLibrary("gdi32", .{});
            appcore_tmod.linkSystemLibrary("winhttp", .{});
        } else if (target.result.os.tag == .linux or target.result.os.tag == .freebsd) {
            if (!target.result.abi.isAndroid()) {
                appcore_tmod.linkSystemLibrary("X11", .{});
            }
            appcore_tmod.linkSystemLibrary("m", .{});
            if (!target.result.abi.isAndroid()) {
                appcore_tmod.linkSystemLibrary("pthread", .{});
            }
        } else {
            appcore_tmod.linkSystemLibrary("m", .{});
            if (!target.result.abi.isAndroid()) {
                appcore_tmod.linkSystemLibrary("pthread", .{});
            }
        }

        const appcore_texe = b.addExecutable(.{
            .name = "test_appcore_v2",
            .root_module = appcore_tmod,
        });
        appcore_texe.link_gc_sections = true;
        if (build_taffy) {
            appcore_texe.step.dependOn(taffy_step);
        } else {
            ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &appcore_texe.step);
        }

        const appcore_trun = b.addRunArtifact(appcore_texe);
        appcore_trun.setCwd(b.path("."));
        test_step.dependOn(&appcore_trun.step);
    }

    // =========================================================================
    // Standalone Dong v2 tsfg Unit Tests (`zig build run-tsfg-unit-tests`)
    // =========================================================================
    if (enable_tsfg) {
        const tsfg_test_mod = b.createModule(.{
            .target = target,
            .optimize = optimize,
            .link_libc = true,
            .link_libcpp = true,
            .strip = !is_debug,
        });
        tsfg_test_mod.addIncludePath(b.path("include"));
        tsfg_test_mod.addIncludePath(b.path("deps/taffy_ffi/include"));
        tsfg_test_mod.addCSourceFiles(.{
            .files = &.{"examples/tsfg_unit_tests.cpp"},
            .flags = test_flags,
        });
        tsfg_test_mod.linkLibrary(dong_static);
        tsfg_test_mod.addObjectFile(b.path(taffy_archive));
        linkTsfgRuntime(b, tsfg_test_mod, target, true);
        if (enable_vulkan) {
            linkVulkan(b, tsfg_test_mod, target);
        }
        if (target.result.os.tag == .windows) {
            tsfg_test_mod.linkSystemLibrary("winhttp", .{});
        } else {
            tsfg_test_mod.linkSystemLibrary("m", .{});
            if (!target.result.abi.isAndroid()) {
                tsfg_test_mod.linkSystemLibrary("pthread", .{});
            }
        }

        const tsfg_test_exe = b.addExecutable(.{
            .name = "tsfg_unit_tests",
            .root_module = tsfg_test_mod,
        });
        tsfg_test_exe.link_gc_sections = true;
        if (build_taffy) {
            tsfg_test_exe.step.dependOn(taffy_step);
        } else {
            ensureTaffyAvailablePath(b, taffy_archive, taffy_step, &tsfg_test_exe.step);
        }
        const install_tsfg_test = b.addInstallArtifact(tsfg_test_exe, .{});

        const run_tsfg_tests = b.addRunArtifact(tsfg_test_exe);
        run_tsfg_tests.setCwd(b.path("."));
        const desktop_aot_supported =
            target.result.os.tag != .ios and
            target.result.cpu.arch != .wasm32 and
            !target.result.abi.isAndroid();
        if (!enable_tsfg_aot and desktop_aot_supported and tsfg_static_modules == null) {
            const tsfg_ui_aot_cmd = b.addSystemCommand(&.{
                py,
                "packages/dong-ui/tools/compile_tsfg_apps.py",
                "--tsfgc",
                tsfgc_bin,
                "--dong-root",
                ".",
                "--out-prefix",
                b.install_prefix,
                "--aot-profile",
                tsfg_aot_profile,
                "--aot",
            });
            tsfg_ui_aot_cmd.setCwd(b.path("."));
            run_tsfg_tests.step.dependOn(&tsfg_ui_aot_cmd.step);
        } else {
            run_tsfg_tests.step.dependOn(tsfg_ui_step);
        }
        if (b.args) |args| run_tsfg_tests.addArgs(args);

        const tsfg_test_step = b.step("run-tsfg-unit-tests", "Build & run Dong v2 tsfg VM + AOT unit tests");
        tsfg_test_step.dependOn(&install_tsfg_test.step);
        tsfg_test_step.dependOn(&run_tsfg_tests.step);
    }

    // =========================================================================
    // WebAssembly Single-.wasm Reactor Build (`zig build web`)
    // Targets Browser WebGL2 (`@dong/web`) & WeChat/Douyin Minigames (`@dong/minigame`)
    // Zero Vulkan, zero FreeType, zero SDL3 — pure HarfBuzz-lean + Taffy + tsfg + DrawList v2.
    // =========================================================================
    {
        const web_opt: std.builtin.OptimizeMode = if (optimize == .Debug) .ReleaseSmall else optimize;
        const web_target = b.resolveTargetQuery(.{
            .cpu_arch = .wasm32,
            .os_tag = .wasi,
        });
        const web_taffy = buildTaffyStepFor(b, web_target, null, !build_taffy);
        const web_hb = buildHarfBuzzLean(b, web_target, web_opt);

        const web_mod = b.createModule(.{
            .target = web_target,
            .optimize = web_opt,
            .link_libc = true,
            .link_libcpp = true,
            .strip = true,
        });
        const web_cpp_flags = commonCppFlags(b, web_target, web_opt, false, true, false);
        const web_c_flags = commonCFlags(b, web_opt, false, true);
        web_mod.addIncludePath(b.path("include"));
        web_mod.addIncludePath(b.path("src"));
        web_mod.addIncludePath(b.path("deps/taffy_ffi/include"));
        web_mod.addIncludePath(b.path("third_party/harfbuzz/src"));
        web_mod.addIncludePath(b.path("backends/gpu"));
        web_mod.addCSourceFiles(.{
            .files = &web_core_cpp_sources,
            .flags = web_cpp_flags,
        });
        if (enable_tsfg) {
            linkTsfgRuntime(b, web_mod, web_target, true);
            web_mod.addCSourceFiles(.{
                .files = &tsfg_core_cpp_sources,
                .flags = web_cpp_flags,
            });
            web_mod.addCSourceFiles(.{
                .files = &tsfg_static_registry_default_source,
                .flags = web_cpp_flags,
            });
        } else {
            web_mod.addCSourceFiles(.{
                .files = &tsfg_stub_cpp_sources,
                .flags = web_cpp_flags,
            });
        }
        web_mod.addCSourceFiles(.{
            .files = &core_c_sources,
            .flags = web_c_flags,
        });
        web_mod.linkLibrary(web_hb);
        web_mod.addObjectFile(b.path(web_taffy.stripped));

        const web_exe = b.addExecutable(.{
            .name = "dong",
            .root_module = web_mod,
        });
        web_exe.entry = .disabled;
        web_exe.rdynamic = true;
        web_exe.link_gc_sections = true;
        if (build_taffy) {
            web_exe.step.dependOn(web_taffy.step);
        } else {
            ensureTaffyAvailablePath(b, web_taffy.stripped, web_taffy.step, &web_exe.step);
        }

        const install_wasm = b.addInstallArtifact(web_exe, .{
            .dest_dir = .{ .override = .{ .custom = "web" } },
        });

        const brotli_cmd = b.addSystemCommand(&.{
            py,
            "-c",
            "import sys, pathlib; src = pathlib.Path(sys.argv[1]); dst = pathlib.Path(sys.argv[2]); " ++
                "data = src.read_bytes(); " ++
                "exec('try:\\n import brotli\\n dst.write_bytes(brotli.compress(data, quality=11))\\nexcept ImportError:\\n import subprocess\\n subprocess.run([\"node\", \"-e\", \"const fs=require(\\\\\"fs\\\\\"),z=require(\\\\\"zlib\\\\\");fs.writeFileSync(process.argv[2],z.brotliCompressSync(fs.readFileSync(process.argv[1]),{params:{[z.constants.BROTLI_PARAM_QUALITY]:11}}))\", str(src), str(dst)], check=True)')",
            b.pathJoin(&.{ b.install_prefix, "web/dong.wasm" }),
            b.pathJoin(&.{ b.install_prefix, "web/dong.wasm.br" }),
        });
        brotli_cmd.step.dependOn(&install_wasm.step);

        const web_step = b.step("web", "Build WebAssembly single-.wasm reactor (zig-out/web/dong.wasm + .wasm.br; + dong.aot.wasm with -Dtsfg-aot=true -Dtsfg-static-modules=<list>)");
        web_step.dependOn(&install_wasm.step);
        web_step.dependOn(&brotli_cmd.step);

        // Optional static-AOT WebAssembly reactor (`dong.aot.wasm` + `.wasm.br`).
        // Left off the default `zig build web` graph so default builds stay fast; requires a
        // tsfgc build with the `wasm32-unknown-unknown` LLVM target enabled.
        if (enable_tsfg and enable_tsfg_aot) {
            if (tsfg_static_modules) |mods_csv| {
                var slug_list = std.ArrayList([]const u8).empty;
                var mod_it = std.mem.splitScalar(u8, mods_csv, ',');
                while (mod_it.next()) |raw_name| {
                    const trimmed = std.mem.trim(u8, raw_name, " \t\r\n");
                    if (trimmed.len == 0) continue;
                    var slug_buf = std.ArrayList(u8).empty;
                    for (trimmed, 0..) |ch, idx| {
                        const is_alnum = (ch >= 'a' and ch <= 'z') or (ch >= 'A' and ch <= 'Z') or (ch >= '0' and ch <= '9');
                        if (idx == 0 and ch >= '0' and ch <= '9') {
                            slug_buf.appendSlice(b.allocator, "m_") catch @panic("OOM");
                        }
                        slug_buf.append(b.allocator, if (is_alnum or ch == '_') ch else '_') catch @panic("OOM");
                    }
                    slug_list.append(b.allocator, slug_buf.toOwnedSlice(b.allocator) catch @panic("OOM")) catch @panic("OOM");
                }
                if (slug_list.items.len > 0) {
                    const wasm_aot_cmd = b.addSystemCommand(&.{
                        py,
                        "packages/dong-ui/tools/compile_tsfg_apps.py",
                        "--tsfgc",
                        tsfgc_bin,
                        "--dong-root",
                        ".",
                        "--out-prefix",
                        b.install_prefix,
                        "--target",
                        "wasm32-web",
                        "--web-threading",
                        "single",
                        "--static-aot",
                        "--aot-profile",
                        tsfg_aot_profile,
                        "--only",
                        mods_csv,
                    });
                    wasm_aot_cmd.setCwd(b.path("."));
                    wasm_aot_cmd.addArg("--static-gen-cpp");
                    const gen_cpp_lp = wasm_aot_cmd.addOutputFileArg("tsfg_static_modules_gen.cpp");

                    const web_aot_mod = b.createModule(.{
                        .target = web_target,
                        .optimize = web_opt,
                        .link_libc = true,
                        .link_libcpp = true,
                        .strip = true,
                    });
                    web_aot_mod.addIncludePath(b.path("include"));
                    web_aot_mod.addIncludePath(b.path("src"));
                    web_aot_mod.addIncludePath(b.path("src/script"));
                    web_aot_mod.addIncludePath(b.path("deps/taffy_ffi/include"));
                    web_aot_mod.addIncludePath(b.path("third_party/harfbuzz/src"));
                    web_aot_mod.addIncludePath(b.path("backends/gpu"));
                    web_aot_mod.addCSourceFiles(.{
                        .files = &web_core_cpp_sources,
                        .flags = web_cpp_flags,
                    });
                    linkTsfgRuntime(b, web_aot_mod, web_target, true);
                    web_aot_mod.addCSourceFiles(.{
                        .files = &tsfg_core_cpp_sources,
                        .flags = web_cpp_flags,
                    });
                    web_aot_mod.addCSourceFiles(.{
                        .files = &tsfg_static_registry_default_source,
                        .flags = web_cpp_flags,
                    });
                    web_aot_mod.addCSourceFile(.{
                        .file = gen_cpp_lp,
                        .flags = web_cpp_flags,
                    });
                    web_aot_mod.addCSourceFiles(.{
                        .files = &core_c_sources,
                        .flags = web_c_flags,
                    });
                    for (slug_list.items) |slug| {
                        const obj_lp = wasm_aot_cmd.addPrefixedOutputFileArg(
                            b.fmt("--static-obj-out={s}=", .{slug}),
                            b.fmt("{s}.o", .{slug}),
                        );
                        web_aot_mod.addObjectFile(obj_lp);
                    }
                    web_aot_mod.linkLibrary(web_hb);
                    web_aot_mod.addObjectFile(b.path(web_taffy.stripped));

                    const web_aot_exe = b.addExecutable(.{
                        .name = "dong.aot",
                        .root_module = web_aot_mod,
                    });
                    web_aot_exe.entry = .disabled;
                    web_aot_exe.rdynamic = true;
                    web_aot_exe.link_gc_sections = true;
                    if (build_taffy) {
                        web_aot_exe.step.dependOn(web_taffy.step);
                    } else {
                        ensureTaffyAvailablePath(b, web_taffy.stripped, web_taffy.step, &web_aot_exe.step);
                    }

                    const install_aot_wasm = b.addInstallArtifact(web_aot_exe, .{
                        .dest_dir = .{ .override = .{ .custom = "web" } },
                    });
                    const brotli_aot_cmd = b.addSystemCommand(&.{
                        py,
                        "-c",
                        "import sys, pathlib; src = pathlib.Path(sys.argv[1]); dst = pathlib.Path(sys.argv[2]); " ++
                            "data = src.read_bytes(); " ++
                            "exec('try:\\n import brotli\\n dst.write_bytes(brotli.compress(data, quality=11))\\nexcept ImportError:\\n import subprocess\\n subprocess.run([\"node\", \"-e\", \"const fs=require(\\\\\"fs\\\\\"),z=require(\\\\\"zlib\\\\\");fs.writeFileSync(process.argv[2],z.brotliCompressSync(fs.readFileSync(process.argv[1]),{params:{[z.constants.BROTLI_PARAM_QUALITY]:11}}))\", str(src), str(dst)], check=True)')",
                        b.pathJoin(&.{ b.install_prefix, "web/dong.aot.wasm" }),
                        b.pathJoin(&.{ b.install_prefix, "web/dong.aot.wasm.br" }),
                    });
                    brotli_aot_cmd.step.dependOn(&install_aot_wasm.step);
                    web_step.dependOn(&install_aot_wasm.step);
                    web_step.dependOn(&brotli_aot_cmd.step);
                }
            }
        }
    }
}
