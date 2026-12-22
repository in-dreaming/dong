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
    "src/core/dong_render_context_v2.cpp",
    "src/core/dong_tsfg_abi.cpp",
    "src/core/profiler.cpp",
    "src/core/resource_loader.cpp",
    // DOM, HTML5 subset parser & CSS v2
    "src/dom/atom_table.cpp",
    "src/dom/dom_arena.cpp",
    "src/dom/html/mini_html_parser.cpp",
    "src/dom/html/mini_html_sink.cpp",
    "src/dom/css/style_v2.cpp",
    // Zero-FreeType font/text/atlas/render IR/painter/stacking
    "src/render/font_face_registry.cpp",
    "src/render/font_resolver_v2.cpp",
    "src/render/color_emoji_atlas_v2.cpp",
    "src/render/image_atlas_v2.cpp",
    "src/render/text_layout_core_v2.cpp",
    "src/render/render_ir_v2.cpp",
    "src/render/painter_v2.cpp",
    "src/render/stacking_context_v2.cpp",
    // Slug curve/band/cache/text system
    "src/render/slug/slug_curve_encoder.cpp",
    "src/render/slug/slug_band_builder.cpp",
    "src/render/slug/slug_cache_v2.cpp",
    "src/render/slug/slug_text_system_v2.cpp",
    // Backend-agnostic GPU executor (embedded Slang bytecode)
    "backends/gpu/gpu_driver_v2.cpp",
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
};

const v2_vulkan_tests = [_][]const u8{
    "test_vulkan_spirv_smoke",
    "test_gpu_driver_v2_vk",
    "test_dong_v2_e2e_vk",
    "test_render_context_v2",
};

fn shaderTargetDefine(target: std.Build.ResolvedTarget) []const u8 {
    return switch (target.result.os.tag) {
        .macos, .ios, .tvos, .watchos => "-DDONG_SHADER_TARGET_MSL=1",
        // Default Windows builds to embedded SPIR-V (Vulkan); DXIL requires regenerating
        // dong_shaders_embedded.hpp with DXC via scripts/precompile_slang_shaders.py --targets ...,dxil.
        else => "-DDONG_SHADER_TARGET_SPIRV=1",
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
        shaderTargetDefine(target),
    }) catch @panic("OOM");
    if (enable_vulkan) {
        flags.append(b.allocator, "-DDONG_ENABLE_VULKAN=1") catch @panic("OOM");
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
    if (os != .windows) {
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
    if (os != .windows) {
        mod.linkSystemLibrary("pthread", .{});
    }

    return b.addLibrary(.{
        .name = "harfbuzz_lean",
        .linkage = .static,
        .root_module = mod,
    });
}

const taffy_raw_archive = "deps/taffy_ffi/target/release/libdong_taffy.a";
const taffy_stripped_archive = "deps/taffy_ffi/target/release/libdong_taffy.stripped.a";

fn configureCoreModule(
    b: *std.Build,
    mod: *std.Build.Module,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    hb_lib: *std.Build.Step.Compile,
    enable_vulkan: bool,
    is_shared: bool,
    include_taffy_archive: bool,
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
    mod.addCSourceFiles(.{
        .files = &core_c_sources,
        .flags = c_flags,
    });
    if (enable_vulkan) {
        mod.addCSourceFiles(.{
            .files = &.{"backends/gpu/dong_gpu_vk_ops_v2.cpp"},
            .flags = cpp_flags,
        });
        if (include_taffy_archive) {
            mod.linkSystemLibrary("vulkan", .{});
        }
    }

    mod.linkLibrary(hb_lib);
    if (include_taffy_archive) {
        mod.addObjectFile(b.path(taffy_stripped_archive));
    }

    const os = target.result.os.tag;
    if (os == .windows) {
        mod.linkSystemLibrary("winhttp", .{});
    } else {
        mod.linkSystemLibrary("m", .{});
        mod.linkSystemLibrary("pthread", .{});
    }
}

fn buildTaffyStep(b: *std.Build) *std.Build.Step {
    const cargo = b.addSystemCommand(&.{
        "cargo",
        "build",
        "--release",
        "--manifest-path",
        "deps/taffy_ffi/Cargo.toml",
    });
    cargo.setCwd(b.path("."));

    const strip_builtins = b.addSystemCommand(&.{
        "python3",
        "deps/taffy_ffi/strip_builtins.py",
        "-i",
        taffy_raw_archive,
        "-o",
        taffy_stripped_archive,
    });
    strip_builtins.setCwd(b.path("."));
    strip_builtins.step.dependOn(&cargo.step);

    const taffy_step = b.step("taffy", "Rebuild Rust taffy_ffi static library and strip compiler_builtins");
    taffy_step.dependOn(&strip_builtins.step);
    return taffy_step;
}

fn ensureTaffyAvailable(b: *std.Build, taffy_step: *std.Build.Step, target_step: *std.Build.Step) void {
    // Reuse prebuilt stripped archive when present; otherwise build it automatically.
    std.Io.Dir.cwd().access(b.graph.io, taffy_stripped_archive, .{}) catch {
        target_step.dependOn(taffy_step);
    };
}

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});

    const default_vulkan = (target.result.os.tag == .linux or target.result.os.tag == .windows);
    const enable_vulkan = b.option(
        bool,
        "vulkan",
        "Include Vulkan backend ops (dong_gpu_vk_ops_v2.cpp + -lvulkan) and build AppCore/examples",
    ) orelse default_vulkan;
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

    const is_debug = (optimize == .Debug);
    const taffy_step = buildTaffyStep(b);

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
        "python3",
        "scripts/precompile_slang_shaders.py",
    });
    shader_cmd.setCwd(b.path("."));
    if (include_gtc) {
        shader_cmd.addArg("--include-gtc");
    }
    const shaders_step = b.step("shaders", "Precompile .slang shaders to embedded C++ bytecode");
    shaders_step.dependOn(&shader_cmd.step);

    // =========================================================================
    // Single Core Library: libdong.so + libdong.a (+ companion static archives)
    // =========================================================================
    const shared_mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
        .pic = true,
        .strip = !is_debug,
    });
    configureCoreModule(b, shared_mod, target, optimize, hb_lib, enable_vulkan, true, true);

    const dong_shared = b.addLibrary(.{
        .name = "dong",
        .linkage = .dynamic,
        .root_module = shared_mod,
    });
    dong_shared.link_gc_sections = true;
    dong_shared.link_z_defs = true;
    dong_shared.linker_allow_shlib_undefined = false;
    if (target.result.os.tag == .linux or target.result.os.tag == .freebsd) {
        dong_shared.setVersionScript(b.path("exports.map"));
    }
    if (build_taffy) {
        dong_shared.step.dependOn(taffy_step);
    } else {
        ensureTaffyAvailable(b, taffy_step, &dong_shared.step);
    }
    const install_shared = b.addInstallArtifact(dong_shared, .{});
    b.getInstallStep().dependOn(&install_shared.step);

    const static_mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
        .pic = true,
        .strip = false,
    });
    configureCoreModule(b, static_mod, target, optimize, hb_lib, enable_vulkan, false, false);

    const dong_static = b.addLibrary(.{
        .name = "dong",
        .linkage = .static,
        .root_module = static_mod,
    });
    if (build_taffy) {
        dong_static.step.dependOn(taffy_step);
    } else {
        ensureTaffyAvailable(b, taffy_step, &dong_static.step);
    }
    const install_static = b.addInstallArtifact(dong_static, .{});
    const install_hb = b.addInstallArtifact(hb_lib, .{});
    const install_taffy = b.addInstallFile(b.path(taffy_stripped_archive), "lib/libdong_taffy.a");
    if (build_taffy) {
        install_taffy.step.dependOn(taffy_step);
    } else {
        ensureTaffyAvailable(b, taffy_step, &install_taffy.step);
    }

    b.getInstallStep().dependOn(&install_static.step);
    b.getInstallStep().dependOn(&install_hb.step);
    b.getInstallStep().dependOn(&install_taffy.step);

    const core_step = b.step("dong-core", "Build and install libdong.so, libdong.a, companion archives, and headers");
    core_step.dependOn(&install_shared.step);
    core_step.dependOn(&install_static.step);
    core_step.dependOn(&install_hb.step);
    core_step.dependOn(&install_taffy.step);

    // =========================================================================
    // Public Headers (`zig-out/include/`)
    // =========================================================================
    const public_headers = [_]struct { src: []const u8, dst: []const u8 }{
        .{ .src = "include/dong_dom_abi.h", .dst = "include/dong_dom_abi.h" },
        .{ .src = "include/dong_tsfg_abi.h", .dst = "include/dong_tsfg_abi.h" },
        .{ .src = "include/dong_view_v2.h", .dst = "include/dong_view_v2.h" },
        .{ .src = "include/dong_render_v2.h", .dst = "include/dong_render_v2.h" },
        .{ .src = "include/dong_platform.h", .dst = "include/dong_platform.h" },
        .{ .src = "include/dong_file_system.h", .dst = "include/dong_file_system.h" },
        .{ .src = "include/dong_logger.h", .dst = "include/dong_logger.h" },
        .{ .src = "include/dong_image_decoder.h", .dst = "include/dong_image_decoder.h" },
        .{ .src = "include/dong_clipboard.h", .dst = "include/dong_clipboard.h" },
        .{ .src = "include/dong_http_client.h", .dst = "include/dong_http_client.h" },
        .{ .src = "include/dong_video_provider.h", .dst = "include/dong_video_provider.h" },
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

    if (enable_vulkan) {
        const static_cpp_flags = commonCppFlags(b, target, optimize, false, true, true);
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

        const appcore_lib = b.addLibrary(.{
            .name = "dong_appcore",
            .linkage = .static,
            .root_module = appcore_mod,
        });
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
            emod.addObjectFile(b.path(taffy_stripped_archive));
            emod.linkSystemLibrary("vulkan", .{});
            if (target.result.os.tag == .windows) {
                emod.linkSystemLibrary("user32", .{});
                emod.linkSystemLibrary("gdi32", .{});
                emod.linkSystemLibrary("winhttp", .{});
            } else if (target.result.os.tag == .linux or target.result.os.tag == .freebsd) {
                emod.linkSystemLibrary("X11", .{});
                emod.linkSystemLibrary("m", .{});
                emod.linkSystemLibrary("pthread", .{});
            } else {
                emod.linkSystemLibrary("m", .{});
                emod.linkSystemLibrary("pthread", .{});
            }

            const exe = b.addExecutable(.{
                .name = ex.name,
                .root_module = emod,
            });
            exe.link_gc_sections = true;
            if (build_taffy) {
                exe.step.dependOn(taffy_step);
            } else {
                ensureTaffyAvailable(b, taffy_step, &exe.step);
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
        hrt_mod.addObjectFile(b.path(taffy_stripped_archive));
        hrt_mod.linkSystemLibrary("vulkan", .{});
        if (target.result.os.tag == .windows) {
            hrt_mod.linkSystemLibrary("winhttp", .{});
        } else {
            hrt_mod.linkSystemLibrary("m", .{});
            hrt_mod.linkSystemLibrary("pthread", .{});
        }

        const hrt_exe = b.addExecutable(.{
            .name = "html_render_test",
            .root_module = hrt_mod,
        });
        hrt_exe.link_gc_sections = true;
        if (build_taffy) {
            hrt_exe.step.dependOn(taffy_step);
        } else {
            ensureTaffyAvailable(b, taffy_step, &hrt_exe.step);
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
        tmod.addObjectFile(b.path(taffy_stripped_archive));
        if (target.result.os.tag == .windows) {
            tmod.linkSystemLibrary("winhttp", .{});
        } else {
            tmod.linkSystemLibrary("m", .{});
            tmod.linkSystemLibrary("pthread", .{});
        }

        const texe = b.addExecutable(.{
            .name = name,
            .root_module = tmod,
        });
        texe.link_gc_sections = true;
        if (build_taffy) {
            texe.step.dependOn(taffy_step);
        } else {
            ensureTaffyAvailable(b, taffy_step, &texe.step);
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
            tmod.addCSourceFiles(.{
                .files = &.{b.fmt("tests/{s}.cpp", .{name})},
                .flags = test_flags,
            });
            tmod.linkLibrary(dong_static);
            tmod.addObjectFile(b.path(taffy_stripped_archive));
            tmod.linkSystemLibrary("vulkan", .{});
            if (target.result.os.tag == .windows) {
                tmod.linkSystemLibrary("winhttp", .{});
            } else {
                tmod.linkSystemLibrary("m", .{});
                tmod.linkSystemLibrary("pthread", .{});
            }

            const texe = b.addExecutable(.{
                .name = name,
                .root_module = tmod,
            });
            texe.link_gc_sections = true;
            if (build_taffy) {
                texe.step.dependOn(taffy_step);
            } else {
                ensureTaffyAvailable(b, taffy_step, &texe.step);
            }

            const trun = b.addRunArtifact(texe);
            trun.setCwd(b.path("."));
            test_step.dependOn(&trun.step);
        }
    }
}
