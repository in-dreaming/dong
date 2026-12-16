const std = @import("std");
const builtin = @import("builtin");

// Zig 0.16 migrated File System APIs to std.Io.Dir; alias for brevity.
const Io = std.Io;
const IoDir = std.Io.Dir;

// =============================================================================
// tsfg Binary SDK Configuration
// =============================================================================
const TSFG_SDK_DEFAULT_DIR = "third_party/tsfg_sdk";
const TSFG_SDK_DEFAULT_VERSION = "v1.0.0-rc.8";

// =============================================================================
// Build Configuration (loaded from build.env)
// =============================================================================
const BuildConfig = struct {
    vulkan_sdk_path: ?[]const u8 = null,
    tsfg_sdk_path: ?[]const u8 = null,
    tsfg_sdk_version: []const u8 = TSFG_SDK_DEFAULT_VERSION,
    python_exe: ?[]const u8 = null,
    android_ndk_path: ?[]const u8 = null,
    ios_sdk_path: ?[]const u8 = null,
};

fn loadBuildConfig(allocator: std.mem.Allocator, io: Io) BuildConfig {
    var config = BuildConfig{};

    if (IoDir.cwd().readFileAlloc(io, "build.env", allocator, .unlimited)) |contents| {
        defer allocator.free(contents);

        var line_iter = std.mem.splitScalar(u8, contents, '\n');
        while (line_iter.next()) |raw_line| {
            const trimmed_line = if (raw_line.len > 0 and raw_line[raw_line.len - 1] == '\r')
                raw_line[0 .. raw_line.len - 1]
            else
                raw_line;

            const stripped = std.mem.trim(u8, trimmed_line, " \t");
            if (stripped.len == 0 or stripped[0] == '#') continue;

            if (std.mem.indexOf(u8, stripped, "=")) |eq_pos| {
                const key = std.mem.trim(u8, stripped[0..eq_pos], " \t");
                const value = std.mem.trim(u8, stripped[eq_pos + 1 ..], " \t");

                if (value.len == 0) continue;

                if (std.mem.eql(u8, key, "VULKAN_SDK_PATH")) {
                    config.vulkan_sdk_path = allocator.dupe(u8, value) catch null;
                } else if (std.mem.eql(u8, key, "TSFG_SDK_PATH")) {
                    config.tsfg_sdk_path = allocator.dupe(u8, value) catch null;
                } else if (std.mem.eql(u8, key, "TSFG_SDK_VERSION")) {
                    config.tsfg_sdk_version = allocator.dupe(u8, value) catch TSFG_SDK_DEFAULT_VERSION;
                } else if (std.mem.eql(u8, key, "PYTHON_EXE")) {
                    config.python_exe = allocator.dupe(u8, value) catch null;
                } else if (std.mem.eql(u8, key, "ANDROID_NDK_PATH")) {
                    config.android_ndk_path = allocator.dupe(u8, value) catch null;
                } else if (std.mem.eql(u8, key, "IOS_SDK_PATH")) {
                    config.ios_sdk_path = allocator.dupe(u8, value) catch null;
                }
            }
        }
    } else |_| {
        std.debug.print("Note: build.env not found, using defaults. Copy build.env.example to build.env if needed.\n", .{});
    }

    return config;
}

// =============================================================================
// Platform Detection Helpers
// =============================================================================
const PlatformInfo = struct {
    is_windows: bool,
    is_macos: bool,
    is_linux: bool,
    is_ios: bool,
    is_android: bool,
    is_ohos: bool,
    is_wasm: bool,
    is_mobile: bool,
    is_desktop: bool,
    is_native: bool,
    lib_prefix: []const u8,
    static_lib_ext: []const u8,
    shared_lib_ext: []const u8,
    target_triple: []const u8,
};

fn getPlatformInfo(b: *std.Build, target: std.Build.ResolvedTarget) PlatformInfo {
    const os_tag = target.result.os.tag;
    const abi = target.result.abi;
    const cpu_arch = target.result.cpu.arch;

    const is_windows = os_tag == .windows;
    const is_macos = os_tag == .macos;
    const is_ios = os_tag == .ios;
    const is_linux = os_tag == .linux;
    const is_android = is_linux and (abi == .android or abi == .androideabi);
    const is_ohos = is_linux and (abi == .ohos or abi == .ohoseabi);
    const is_wasm = cpu_arch == .wasm32;

    const host_os = builtin.os.tag;
    const host_cpu = builtin.cpu.arch;
    const host_abi = builtin.abi;
    const abi_matches_host = (abi == host_abi) or (is_windows and host_os == .windows and abi == .msvc);
    const is_native = (os_tag == host_os) and (cpu_arch == host_cpu) and abi_matches_host;

    const arch_str = @tagName(cpu_arch);
    const os_str = @tagName(os_tag);
    const abi_str = @tagName(abi);
    const target_triple = b.fmt("{s}-{s}-{s}", .{ arch_str, os_str, abi_str });

    return .{
        .is_windows = is_windows,
        .is_macos = is_macos,
        .is_linux = is_linux and !is_android and !is_ohos,
        .is_ios = is_ios,
        .is_android = is_android,
        .is_ohos = is_ohos,
        .is_wasm = is_wasm,
        .is_mobile = is_ios or is_android or is_ohos,
        .is_desktop = is_windows or is_macos or (is_linux and !is_android and !is_ohos),
        .is_native = is_native,
        .lib_prefix = if (is_windows) "" else "lib",
        .static_lib_ext = if (is_windows) ".lib" else ".a",
        .shared_lib_ext = if (is_windows) ".dll" else if (is_macos or is_ios) ".dylib" else if (is_wasm) ".wasm" else ".so",
        .target_triple = target_triple,
    };
}

// =============================================================================
// Mobile SDK / Sysroot Wiring Helpers (ANDROID_NDK_PATH, IOS_SDK_PATH)
// =============================================================================
const MobileSdkPaths = struct {
    sysroot: ?[]const u8 = null,
    include_dir: ?[]const u8 = null,
    arch_include_dir: ?[]const u8 = null,
    framework_dir: ?[]const u8 = null,
    lib_dir: ?[]const u8 = null,
};

var g_mobile_sdk_paths: MobileSdkPaths = .{};

fn pathExistsAny(io: Io, path: []const u8) bool {
    if (std.fs.path.isAbsolute(path)) {
        IoDir.accessAbsolute(io, path, .{}) catch return false;
        return true;
    }
    IoDir.cwd().access(io, path, .{}) catch return false;
    return true;
}

fn parseMajorMinorSemver(text: []const u8) ?std.SemanticVersion {
    const trimmed = std.mem.trim(u8, text, " \t\r\n");
    if (trimmed.len == 0) return null;
    if (std.SemanticVersion.parse(trimmed)) |ver| {
        return ver;
    } else |_| {}
    var it = std.mem.splitScalar(u8, trimmed, '.');
    const major_s = it.next() orelse return null;
    const major = std.fmt.parseUnsigned(usize, major_s, 10) catch return null;
    const minor = if (it.next()) |minor_s|
        (std.fmt.parseUnsigned(usize, minor_s, 10) catch return null)
    else
        0;
    return .{ .major = major, .minor = minor, .patch = 0 };
}

fn resolveEffectiveAndroidApi(target: std.Build.ResolvedTarget, fallback_api: u32) u32 {
    const target_api = target.result.os.version_range.linux.android;
    return if (target_api > 0) target_api else fallback_api;
}

fn configureMobileSdkPaths(
    b: *std.Build,
    io: Io,
    target: std.Build.ResolvedTarget,
    platform: PlatformInfo,
    options: BuildOptions,
    config: *const BuildConfig,
) void {
    g_mobile_sdk_paths = .{};
    if (platform.is_android) {
        const effective_api = resolveEffectiveAndroidApi(target, options.android_api_level);
        const ndk_root = config.android_ndk_path orelse
            b.graph.environ_map.get("ANDROID_NDK_PATH") orelse
            b.graph.environ_map.get("ANDROID_NDK_HOME");
        if (ndk_root) |ndk| {
            const host_tags: []const []const u8 = switch (builtin.os.tag) {
                .windows => &.{ "windows-x86_64", "windows-x64" },
                .macos => &.{ "darwin-x86_64", "darwin-arm64" },
                else => &.{ "linux-x86_64", "linux-aarch64" },
            };
            var resolved_sysroot: ?[]const u8 = null;
            for (host_tags) |tag| {
                const cand = b.fmt("{s}/toolchains/llvm/prebuilt/{s}/sysroot", .{ ndk, tag });
                if (pathExistsAny(io, cand)) {
                    resolved_sysroot = cand;
                    break;
                }
            }
            if (resolved_sysroot == null) {
                const direct_inc = b.fmt("{s}/usr/include", .{ndk});
                if (pathExistsAny(io, direct_inc)) {
                    resolved_sysroot = ndk;
                }
            }
            if (resolved_sysroot) |sysroot| {
                if (b.sysroot == null) {
                    b.sysroot = sysroot;
                }
                const ndk_triple: []const u8 = switch (target.result.cpu.arch) {
                    .aarch64 => "aarch64-linux-android",
                    .arm => "arm-linux-androideabi",
                    .x86_64 => "x86_64-linux-android",
                    .x86 => "i686-linux-android",
                    else => platform.target_triple,
                };
                g_mobile_sdk_paths.sysroot = sysroot;
                g_mobile_sdk_paths.include_dir = b.fmt("{s}/usr/include", .{sysroot});
                g_mobile_sdk_paths.arch_include_dir = b.fmt("{s}/usr/include/{s}", .{ sysroot, ndk_triple });
                g_mobile_sdk_paths.lib_dir = b.fmt("{s}/usr/lib/{s}/{}", .{ sysroot, ndk_triple, effective_api });
                std.debug.print("  Android NDK sysroot: {s}\n", .{sysroot});
            } else {
                std.debug.print("Warning: ANDROID_NDK_PATH='{s}' has no toolchains/llvm/prebuilt/*/sysroot\n", .{ndk});
            }
        } else if (b.sysroot == null) {
            std.debug.print("Note: set ANDROID_NDK_PATH (in build.env or env) or pass --sysroot for Android NDK headers.\n", .{});
        }
    } else if (platform.is_ios) {
        const sdk_root = config.ios_sdk_path orelse b.graph.environ_map.get("IOS_SDK_PATH");
        if (sdk_root) |sdk| {
            if (pathExistsAny(io, sdk)) {
                if (b.sysroot == null) {
                    b.sysroot = sdk;
                }
                g_mobile_sdk_paths.sysroot = sdk;
                g_mobile_sdk_paths.include_dir = b.fmt("{s}/usr/include", .{sdk});
                g_mobile_sdk_paths.framework_dir = b.fmt("{s}/System/Library/Frameworks", .{sdk});
                g_mobile_sdk_paths.lib_dir = b.fmt("{s}/usr/lib", .{sdk});
                std.debug.print("  iOS SDK sysroot: {s}\n", .{sdk});
            } else {
                std.debug.print("Warning: IOS_SDK_PATH='{s}' not found on disk\n", .{sdk});
            }
        } else if (!builtin.os.tag.isDarwin() and b.sysroot == null) {
            std.debug.print("Note: set IOS_SDK_PATH (in build.env or env) or pass --sysroot for iOS SDK headers/frameworks.\n", .{});
        }
    }
}

// =============================================================================
// Build Options
// =============================================================================
fn createRootModule(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
) *std.Build.Module {
    const mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
    });
    if (target.result.cpu.arch != .wasm32) {
        if (g_mobile_sdk_paths.include_dir) |inc| {
            mod.addSystemIncludePath(.{ .cwd_relative = inc });
        }
        if (g_mobile_sdk_paths.arch_include_dir) |arch_inc| {
            mod.addSystemIncludePath(.{ .cwd_relative = arch_inc });
        }
        if (g_mobile_sdk_paths.framework_dir) |fw| {
            mod.addSystemFrameworkPath(.{ .cwd_relative = fw });
        }
        if (g_mobile_sdk_paths.lib_dir) |lib_dir| {
            mod.addLibraryPath(.{ .cwd_relative = lib_dir });
        }
    }
    return mod;
}

fn linkLibC(c: *std.Build.Step.Compile) void {
    c.root_module.link_libc = true;
}

fn linkLibCpp(c: *std.Build.Step.Compile) void {
    c.root_module.link_libcpp = true;
}

fn linkSystemLib(c: *std.Build.Step.Compile, name: []const u8) void {
    c.root_module.linkSystemLibrary(name, .{});
}

const Backend = enum { gpu, none };

const WebThreading = enum { single, shared };

const TsfgAotProfile = enum {
    @"dev-hotreload",
    @"release-patchable",
    @"release-lto",
};

fn tsfgAotProfileToArg(profile: TsfgAotProfile) []const u8 {
    return switch (profile) {
        .@"dev-hotreload" => "dev-hotreload",
        .@"release-patchable" => "release-patchable",
        .@"release-lto" => "release-lto",
    };
}

fn backendToCMake(backend: Backend) []const u8 {
    return switch (backend) {
        .gpu => "gpu",
        .none => "none",
    };
}

const BuildOptions = struct {
    backend: Backend,
    android_api_level: u32,
    ios_deployment_target: []const u8,
    libs_only: bool,
    optimize_size: bool,
    package_only: bool,
    tsfg_aot: bool,
    tsfg_aot_profile: TsfgAotProfile,
    web_threading: WebThreading,
    web_msdf: bool,
    web_static_apps: ?[]const u8,
    web_debug: bool,
    with_runtime_targets: bool,
    python_exe: ?[]const u8,
};

fn resolveBackend(b: *std.Build, platform: PlatformInfo, libs_only: bool) Backend {
    if (b.option(Backend, "backend", "Graphics backend: gpu (default on desktop, in-dreaming/gpu + Slang) or none")) |backend| {
        return backend;
    }
    if (libs_only or !platform.is_desktop) {
        return .none;
    }
    return .gpu;
}

fn getBuildOptions(b: *std.Build, platform: PlatformInfo) BuildOptions {
    const android_api_level = b.option(u32, "android-api", "Android API level (default: 24)") orelse 24;
    const ios_target = b.option([]const u8, "ios-target", "iOS deployment target (default: 16.0)") orelse "16.0";
    const libs_only = b.option(bool, "libs-only", "Only build static libraries") orelse (platform.is_mobile or platform.is_wasm or !platform.is_native);
    const backend = resolveBackend(b, platform, libs_only);
    const optimize_size = b.option(bool, "optimize-size", "Optimize for binary size (LTO, /O1, no RTTI, etc.)") orelse false;
    const package_only = b.option(bool, "package-only", "Skip examples/apps (for Zig package consumers)") orelse false;
    const tsfg_aot = b.option(bool, "tsfg-aot", "Also compile tsfg UI modules to native AOT hot-dll/hot-so (or static AOT on web)") orelse false;
    const tsfg_aot_profile = b.option(
        TsfgAotProfile,
        "tsfg-aot-profile",
        "tsfg AOT compilation profile: dev-hotreload | release-patchable (default) | release-lto",
    ) orelse .@"release-patchable";
    const web_threading = b.option(
        WebThreading,
        "web-threading",
        "Wasm32 Web threading mode for `zig build web`: single (default) | shared",
    ) orelse .single;
    const web_msdf = b.option(
        bool,
        "web-msdf",
        "Include msdfgen in `zig build web` (default: false to save ~200 KB)",
    ) orelse false;
    const web_static_apps = b.option(
        []const u8,
        "web-static-apps",
        "Comma-separated tsfg app slugs to statically AOT-link into dong.wasm (e.g. rpg_hud,counter)",
    );
    const web_debug = b.option(
        bool,
        "web-debug",
        "Keep Debug optimization for `zig build web` instead of defaulting to ReleaseSmall",
    ) orelse false;
    const with_runtime_targets = b.option(
        bool,
        "with-runtime-targets",
        "Download tsfg-runtime-targets-1.0.0.tar.gz when running `zig build tsfg-sdk`",
    ) orelse false;
    const python_exe = b.option([]const u8, "python", "Path to Python 3 executable (overrides PYTHON_EXE)");

    return .{
        .backend = backend,
        .android_api_level = android_api_level,
        .ios_deployment_target = ios_target,
        .libs_only = libs_only,
        .optimize_size = optimize_size,
        .package_only = package_only,
        .tsfg_aot = tsfg_aot,
        .tsfg_aot_profile = tsfg_aot_profile,
        .web_threading = web_threading,
        .web_msdf = web_msdf,
        .web_static_apps = web_static_apps,
        .web_debug = web_debug,
        .with_runtime_targets = with_runtime_targets,
        .python_exe = python_exe,
    };
}

// =============================================================================
// Main Build Function
// =============================================================================
pub fn build(b: *std.Build) void {
    var target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    const install_prefix = b.install_prefix;
    const host_is_windows = builtin.os.tag == .windows;

    // On Windows we build the CMake parts with clang-cl (MSVC ABI). Ensure Zig-built
    // static libs (Lexbor/Yoga/FreeType/etc.) use the same ABI to avoid link/runtime mismatches.
    if (target.result.os.tag == .windows and target.result.abi == .gnu) {
        target = b.resolveTargetQuery(.{
            .cpu_arch = target.result.cpu.arch,
            .os_tag = .windows,
            .abi = .msvc,
        });
    }

    var platform = getPlatformInfo(b, target);
    const options = getBuildOptions(b, platform);

    // Apply -Dandroid-api (default 24) and -Dios-target (default 16.0) when not pinned in -Dtarget.
    if (platform.is_android and target.query.android_api_level == null) {
        var q = target.query;
        q.android_api_level = options.android_api_level;
        target = b.resolveTargetQuery(q);
        platform = getPlatformInfo(b, target);
    } else if (platform.is_ios and target.query.os_version_min == null) {
        if (parseMajorMinorSemver(options.ios_deployment_target)) |ios_ver| {
            var q = target.query;
            q.os_version_min = .{ .semver = ios_ver };
            target = b.resolveTargetQuery(q);
            platform = getPlatformInfo(b, target);
        }
    }

    const io = b.graph.io;
    var config = loadBuildConfig(b.allocator, io);

    std.debug.print("Building for: {s} (native: {})\n", .{ platform.target_triple, platform.is_native });
    std.debug.print("  Backend: {s}\n", .{backendToCMake(options.backend)});
    if (platform.is_android) {
        std.debug.print("  Android API level: {}\n", .{resolveEffectiveAndroidApi(target, options.android_api_level)});
    }
    if (platform.is_ios) {
        std.debug.print("  iOS deployment target: {s}\n", .{options.ios_deployment_target});
    }
    configureMobileSdkPaths(b, io, target, platform, options, &config);

    if (platform.is_linux and !platform.is_native and target.result.abi.isGnu()) {
        if (target.result.os.versionRange().gnuLibCVersion()) |glibc_ver| {
            const min_glibc = std.SemanticVersion{ .major = 2, .minor = 36, .patch = 0 };
            if (glibc_ver.order(min_glibc) == .lt) {
                std.debug.print(
                    "Warning: cross-targeting Linux GNU with glibc {}.{}.{} (< 2.36), while prebuilt " ++
                        "tsfg-runtime-targets Linux GNU archives require GLIBC 2.36. Pass -Dtarget={s}-linux-gnu.2.36 " ++
                        "(e.g. aarch64-linux-gnu.2.36 / x86_64-linux-gnu.2.36) to avoid undefined GLIBC_2.36 link errors.\n",
                    .{ glibc_ver.major, glibc_ver.minor, glibc_ver.patch, @tagName(target.result.cpu.arch) },
                );
            }
        }
    }

    // ==========================================================================
    // tsfg Binary SDK Auto-download
    // ==========================================================================
    const tsfg_sdk_dir = config.tsfg_sdk_path orelse TSFG_SDK_DEFAULT_DIR;
    const tsfg_rt_info = resolveTsfgRuntimeLibDir(b, io, tsfg_sdk_dir, target, platform, options.web_threading);
    const need_aot_toolchain = options.tsfg_aot or (options.web_static_apps != null);
    const tsfg_sdk_step = ensureTsfgSdk(
        b,
        host_is_windows,
        platform,
        &config,
        options.python_exe,
        tsfg_sdk_dir,
        options.with_runtime_targets or tsfg_rt_info.needs_runtime_targets,
        need_aot_toolchain,
        tsfg_rt_info.lib_file,
    );

    const tsfg_sdk_explicit_cmd = makeTsfgSdkDownloadCmd(
        b,
        host_is_windows,
        options.python_exe,
        config.python_exe,
        config.tsfg_sdk_version,
        tsfg_sdk_dir,
        options.with_runtime_targets or tsfg_rt_info.needs_runtime_targets,
        need_aot_toolchain,
    );
    const tsfg_sdk_named_step = b.step("tsfg-sdk", "Ensure tsfg Binary SDK is downloaded and verified");
    tsfg_sdk_named_step.dependOn(&tsfg_sdk_explicit_cmd.step);

    const tsfg_bindgen_cmd = makeTsfgBindgenCmd(b, host_is_windows, tsfg_sdk_dir, tsfg_sdk_step);
    const tsfg_bindgen_step = b.step("tsfg-bindgen", "Regenerate src/script/tsfg_host_bindings_gen.hpp from packages/dong-ui/src/host.ts");
    tsfg_bindgen_step.dependOn(&tsfg_bindgen_cmd.step);
    const tsfg_bindgen_auto_step: ?*std.Build.Step = if (isGeneratedFileStale(
        io,
        "packages/dong-ui/src/host.ts",
        "src/script/tsfg_host_bindings_gen.hpp",
    ) or isGeneratedFileStale(
        io,
        "packages/dong-ui/src/events.ts",
        "src/script/tsfg_host_bindings_gen.hpp",
    ))
        &tsfg_bindgen_cmd.step
    else
        null;

    // ==========================================================================
    // WebAssembly Single-`.wasm` Reactor Pipeline (`zig build web`)
    // ==========================================================================
    addWebBuildStep(
        b,
        optimize,
        host_is_windows,
        install_prefix,
        &config,
        options,
        tsfg_sdk_dir,
        tsfg_sdk_step,
        tsfg_bindgen_auto_step,
    );

    const cmake_build_type = if (platform.is_windows) "Release" else switch (optimize) {
        .Debug => "Debug",
        .ReleaseSafe, .ReleaseFast, .ReleaseSmall => "Release",
    };

    const deps_optimize: std.builtin.OptimizeMode = if (options.optimize_size)
        .ReleaseSmall
    else if (platform.is_windows)
        .ReleaseFast
    else
        optimize;

    // ==========================================================================
    // Third-party Dependencies (Pure Zig / Native CMake where needed)
    // ==========================================================================
    const lexbor = buildLexbor(b, target, deps_optimize, platform);
    const yoga = buildYoga(b, target, deps_optimize);
    const freetype = buildFreeType(b, target, deps_optimize, platform);
    const harfbuzz = buildHarfBuzz(b, target, deps_optimize, platform, freetype);
    const msdfgen = buildMsdfgen(b, target, deps_optimize, platform, freetype);

    const core_only = options.libs_only or options.backend == .none or options.package_only;
    const disable_msdf = platform.is_wasm and !options.web_msdf;

    // ==========================================================================
    // Mobile / Cross-compile / Core-only: libs-only mode
    // ==========================================================================
    if (core_only) {
        const dong_core = buildDongCore(
            b,
            target,
            optimize,
            platform,
            options.backend,
            disable_msdf,
            tsfg_sdk_dir,
            tsfg_rt_info.dir,
            tsfg_sdk_step,
            tsfg_bindgen_auto_step,
            lexbor,
            yoga,
            freetype,
            harfbuzz,
            if (disable_msdf) null else msdfgen,
        );

        const libs_only_step = b.step("libs", "Build only static libraries (for mobile/engine integration)");
        if (tsfg_sdk_step) |step| {
            libs_only_step.dependOn(step);
        }

        const tsfg_lib_name = if (platform.is_windows) "tsfg_runtime.lib" else "libtsfg_runtime.a";
        const install_tsfg_runtime = b.addSystemCommand(if (host_is_windows) &.{
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-Command",
            b.fmt(
                "& {{ " ++
                    "$ErrorActionPreference = 'Stop'; " ++
                    "$sdk = {s}; " ++
                    "$libDir = {s}; " ++
                    "$prefix = {s}; " ++
                    "$libSrc = Join-Path $libDir {s}; " ++
                    "$hdrSrc = Join-Path (Join-Path $sdk 'include') 'tsfg_runtime.h'; " ++
                    "$hlpSrc = Join-Path (Join-Path $sdk 'include') 'tsfg_val_helpers.h'; " ++
                    "$libDst = Join-Path $prefix 'lib'; " ++
                    "$incDst = Join-Path $prefix 'include'; " ++
                    "if (Test-Path -LiteralPath $libSrc) {{ New-Item -ItemType Directory -Force -Path $libDst | Out-Null; Copy-Item -Force -LiteralPath $libSrc (Join-Path $libDst {s}) }}; " ++
                    "if (Test-Path -LiteralPath $hdrSrc) {{ New-Item -ItemType Directory -Force -Path $incDst | Out-Null; Copy-Item -Force -LiteralPath $hdrSrc (Join-Path $incDst 'tsfg_runtime.h') }}; " ++
                    "if (Test-Path -LiteralPath $hlpSrc) {{ New-Item -ItemType Directory -Force -Path $incDst | Out-Null; Copy-Item -Force -LiteralPath $hlpSrc (Join-Path $incDst 'tsfg_val_helpers.h') }} " ++
                "}}",
                .{
                    psSingleQuote(b.allocator, tsfg_sdk_dir),
                    psSingleQuote(b.allocator, tsfg_rt_info.dir),
                    psSingleQuote(b.allocator, install_prefix),
                    psSingleQuote(b.allocator, tsfg_lib_name),
                    psSingleQuote(b.allocator, tsfg_lib_name),
                },
            ),
        } else &.{
            "sh",
            "-c",
            b.fmt(
                "set -eu; " ++
                    "sdk={s}; libdir={s}; prefix={s}; libname={s}; " ++
                    "if [ -f \"$libdir/$libname\" ]; then mkdir -p \"$prefix/lib\"; cp -f \"$libdir/$libname\" \"$prefix/lib/$libname\"; fi; " ++
                    "if [ -f \"$sdk/include/tsfg_runtime.h\" ]; then mkdir -p \"$prefix/include\"; cp -f \"$sdk/include/tsfg_runtime.h\" \"$prefix/include/tsfg_runtime.h\"; fi; " ++
                    "if [ -f \"$sdk/include/tsfg_val_helpers.h\" ]; then mkdir -p \"$prefix/include\"; cp -f \"$sdk/include/tsfg_val_helpers.h\" \"$prefix/include/tsfg_val_helpers.h\"; fi",
                .{
                    shSingleQuote(b.allocator, tsfg_sdk_dir),
                    shSingleQuote(b.allocator, tsfg_rt_info.dir),
                    shSingleQuote(b.allocator, install_prefix),
                    shSingleQuote(b.allocator, tsfg_lib_name),
                },
            ),
        });
        if (tsfg_sdk_step) |step| {
            install_tsfg_runtime.step.dependOn(step);
        }

        libs_only_step.dependOn(&install_tsfg_runtime.step);
        libs_only_step.dependOn(&lexbor.step);
        libs_only_step.dependOn(&yoga.step);
        libs_only_step.dependOn(&freetype.step);
        libs_only_step.dependOn(harfbuzz);
        libs_only_step.dependOn(msdfgen);
        libs_only_step.dependOn(&dong_core.step);
        b.getInstallStep().dependOn(libs_only_step);

        const lexbor_step = b.step("lexbor", "Build Lexbor only");
        lexbor_step.dependOn(&lexbor.step);

        const yoga_step = b.step("yoga", "Build Yoga only");
        yoga_step.dependOn(&yoga.step);

        const freetype_step = b.step("freetype", "Build FreeType only");
        freetype_step.dependOn(&freetype.step);

        const harfbuzz_step = b.step("harfbuzz", "Build HarfBuzz only");
        harfbuzz_step.dependOn(harfbuzz);

        const msdfgen_step = b.step("msdfgen", "Build msdfgen only");
        msdfgen_step.dependOn(msdfgen);

        const dong_core_step = b.step("dong-core", "Build Dong Core only");
        dong_core_step.dependOn(&dong_core.step);

        const deps_step = b.step("deps", "Build all third-party dependencies");
        deps_step.dependOn(libs_only_step);

        std.debug.print("\n=== Core-only / Cross-compilation mode ===\n", .{});
        std.debug.print("Target: {s}\n", .{platform.target_triple});
        std.debug.print("Building static libraries only.\n", .{});
        std.debug.print("Output: {s}/lib/\n\n", .{install_prefix});

        const libs_dist_dir = b.fmt("{s}/dist", .{install_prefix});
        const libs_package_name = b.fmt("dong_sdk_{s}", .{platform.target_triple});
        const libs_package_dir = b.fmt("{s}/{s}", .{ libs_dist_dir, libs_package_name });

        const package_libs = b.addSystemCommand(if (host_is_windows) &.{
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-Command",
            b.fmt(
                "& {{ " ++
                    "$ErrorActionPreference = 'Stop'; " ++
                    "$pkg = '{s}'; " ++
                    "if (Test-Path $pkg) {{ Remove-Item -Recurse -Force $pkg }}; " ++
                    "New-Item -ItemType Directory -Force -Path $pkg | Out-Null; " ++
                    "Copy-Item -Recurse -Force '{s}\\include' (Join-Path $pkg 'include'); " ++
                    "Copy-Item -Recurse -Force '{s}\\lib' (Join-Path $pkg 'lib'); " ++
                    "Write-Host ('Packaged to: ' + $pkg); " ++
                "}}",
                .{ libs_package_dir, install_prefix, install_prefix },
            ),
        } else &.{
            "sh",
            "-c",
            b.fmt(
                "set -eu; " ++
                    "pkg='{s}'; " ++
                    "rm -rf \"$pkg\"; mkdir -p \"$pkg\"; " ++
                    "cp -R '{s}/include' \"$pkg/include\"; " ++
                    "cp -R '{s}/lib' \"$pkg/lib\"; " ++
                    "echo \"Packaged to: $pkg\"",
                .{ libs_package_dir, install_prefix, install_prefix },
            ),
        });
        package_libs.step.dependOn(libs_only_step);

        const package_step = b.step("package", "Package SDK (libs-only) to <prefix>/dist/");
        package_step.dependOn(&package_libs.step);

        const package_zip_cmd = b.addSystemCommand(if (host_is_windows) &.{
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-Command",
            b.fmt(
                "& {{ " ++
                    "$ErrorActionPreference = 'Stop'; " ++
                    "$pkg = '{s}'; " ++
                    "$zip = '{s}/{s}.zip'; " ++
                    "if (Test-Path $zip) {{ Remove-Item -Force $zip }}; " ++
                    "Compress-Archive -Path $pkg -DestinationPath $zip -Force; " ++
                    "Write-Host ('Zip created: ' + $zip); " ++
                "}}",
                .{ libs_package_dir, libs_dist_dir, libs_package_name },
            ),
        } else &.{
            "sh",
            "-c",
            b.fmt(
                "set -eu; " ++
                    "pkg='{s}'; dist='{s}'; name='{s}'; " ++
                    "mkdir -p \"$dist\"; " ++
                    "rm -f \"$dist/$name.zip\"; " ++
                    "cd \"$dist\"; zip -r \"$name.zip\" \"$name\"",
                .{ libs_package_dir, libs_dist_dir, libs_package_name },
            ),
        });
        package_zip_cmd.step.dependOn(&package_libs.step);

        const package_zip_step = b.step("package-zip", "Package SDK (libs-only) to zip under <prefix>/dist/");
        package_zip_step.dependOn(&package_zip_cmd.step);

        // Headless native desktop workflow (`-Dbackend=none`): expose `tsfg-ui`,
        // `run-core-unit-tests`, and `run-tsfg-unit-tests` using pure-Zig test binaries
        // while keeping default `zig build -Dbackend=none` and `dong-core` unchanged.
        if (platform.is_native and platform.is_desktop and !options.libs_only and !options.package_only) {
            const tsfg_ui_cmd = buildTsfgUi(
                b,
                host_is_windows,
                options.python_exe,
                config.python_exe,
                tsfg_sdk_dir,
                tsfg_sdk_step,
                install_prefix,
                options.tsfg_aot,
                options.tsfg_aot_profile,
            );
            const tsfg_ui_step = b.step("tsfg-ui", "Compile @dong/ui (dong_ui.tpkg), tsfg examples, and tsfg tests");
            tsfg_ui_step.dependOn(&tsfg_ui_cmd.step);

            const tsfg_devtools_step = b.step("tsfg-devtools", "Build DevTools Overlay tsfg package (via tsfg-ui)");
            tsfg_devtools_step.dependOn(tsfg_ui_step);

            const tsfg_rpg_hud_step = b.step("tsfg-rpg-hud", "Build flagship tsfg-rpg-hud example (via tsfg-ui)");
            tsfg_rpg_hud_step.dependOn(tsfg_ui_step);

            const bin_dir = b.fmt("{s}/bin", .{install_prefix});
            const exe_ext = if (platform.is_windows) ".exe" else "";

            const install_css_anim_tests = buildCoreUnitTestExe(
                b,
                target,
                optimize,
                platform,
                options.backend,
                install_prefix,
                tsfg_sdk_dir,
                tsfg_sdk_step,
                tsfg_bindgen_auto_step,
                dong_core,
                lexbor,
                yoga,
                freetype,
                harfbuzz,
                msdfgen,
                "css_anim_unit_tests",
                "tests/css_anim_unit_tests.cpp",
            );
            const install_layout_render_tests = buildCoreUnitTestExe(
                b,
                target,
                optimize,
                platform,
                options.backend,
                install_prefix,
                tsfg_sdk_dir,
                tsfg_sdk_step,
                tsfg_bindgen_auto_step,
                dong_core,
                lexbor,
                yoga,
                freetype,
                harfbuzz,
                msdfgen,
                "layout_render_unit_tests",
                "tests/layout_render_unit_tests.cpp",
            );
            const install_core_hit_tests = buildCoreUnitTestExe(
                b,
                target,
                optimize,
                platform,
                options.backend,
                install_prefix,
                tsfg_sdk_dir,
                tsfg_sdk_step,
                tsfg_bindgen_auto_step,
                dong_core,
                lexbor,
                yoga,
                freetype,
                harfbuzz,
                msdfgen,
                "core_hit_test_unit_tests",
                "tests/core_hit_test_unit_tests.cpp",
            );
            const install_tsfg_unit_tests = buildCoreUnitTestExe(
                b,
                target,
                optimize,
                platform,
                options.backend,
                install_prefix,
                tsfg_sdk_dir,
                tsfg_sdk_step,
                tsfg_bindgen_auto_step,
                dong_core,
                lexbor,
                yoga,
                freetype,
                harfbuzz,
                msdfgen,
                "tsfg_unit_tests",
                "examples/tsfg_unit_tests.cpp",
            );

            const run_tsfg_unit_tests = b.addSystemCommand(&.{
                b.fmt("{s}/tsfg_unit_tests{s}", .{ bin_dir, exe_ext }),
            });
            run_tsfg_unit_tests.step.dependOn(&install_tsfg_unit_tests.step);
            run_tsfg_unit_tests.step.dependOn(tsfg_ui_step);
            if (b.args) |args| {
                run_tsfg_unit_tests.addArgs(args);
            }
            const run_tsfg_unit_tests_step = b.step("run-tsfg-unit-tests", "Run standalone tsfg C++ unit tests");
            run_tsfg_unit_tests_step.dependOn(&run_tsfg_unit_tests.step);

            const run_css_anim_tests = b.addSystemCommand(&.{
                b.fmt("{s}/css_anim_unit_tests{s}", .{ bin_dir, exe_ext }),
            });
            run_css_anim_tests.step.dependOn(&install_css_anim_tests.step);
            const run_css_anim_tests_step = b.step("run-css-anim-unit-tests", "Run CSS & Animation C++ unit tests");
            run_css_anim_tests_step.dependOn(&run_css_anim_tests.step);

            const run_layout_render_tests = b.addSystemCommand(&.{
                b.fmt("{s}/layout_render_unit_tests{s}", .{ bin_dir, exe_ext }),
            });
            run_layout_render_tests.step.dependOn(&install_layout_render_tests.step);
            const run_layout_render_tests_step = b.step("run-layout-render-unit-tests", "Run Layout & Render IR C++ unit tests");
            run_layout_render_tests_step.dependOn(&run_layout_render_tests.step);

            const run_core_hit_tests = b.addSystemCommand(&.{
                b.fmt("{s}/core_hit_test_unit_tests{s}", .{ bin_dir, exe_ext }),
            });
            run_core_hit_tests.step.dependOn(&install_core_hit_tests.step);
            const run_core_hit_tests_step = b.step("run-core-hit-test-unit-tests", "Run Core & HitTester C++ unit tests");
            run_core_hit_tests_step.dependOn(&run_core_hit_tests.step);

            const core_unit_1 = b.addSystemCommand(&.{
                b.fmt("{s}/css_anim_unit_tests{s}", .{ bin_dir, exe_ext }),
            });
            core_unit_1.step.dependOn(&install_css_anim_tests.step);
            const core_unit_2 = b.addSystemCommand(&.{
                b.fmt("{s}/layout_render_unit_tests{s}", .{ bin_dir, exe_ext }),
            });
            core_unit_2.step.dependOn(&install_layout_render_tests.step);
            core_unit_2.step.dependOn(&core_unit_1.step);
            const core_unit_3 = b.addSystemCommand(&.{
                b.fmt("{s}/core_hit_test_unit_tests{s}", .{ bin_dir, exe_ext }),
            });
            core_unit_3.step.dependOn(&install_core_hit_tests.step);
            core_unit_3.step.dependOn(&core_unit_2.step);
            const run_core_unit_tests_step = b.step("run-core-unit-tests", "Run all core C++ unit test suites (CSS/Anim, Layout/Render, Core/HitTester)");
            run_core_unit_tests_step.dependOn(&core_unit_3.step);
        }

        exportDongPackage(b, target, optimize, options.backend, dong_core);
        return;
    }

    // ==========================================================================
    // Dong Core + in-dreaming/gpu Backend + AppCore + Examples via CMake
    // ==========================================================================
    const cmake_build_dir = b.fmt("build-cmake-{s}", .{backendToCMake(options.backend)});

    var dong_cmake_args = std.array_list.Managed([]const u8).init(b.allocator);
    dong_cmake_args.appendSlice(&.{
        "cmake",
        "-S",
        ".",
        "-B",
        cmake_build_dir,
        b.fmt("-DCMAKE_BUILD_TYPE={s}", .{cmake_build_type}),
    }) catch unreachable;
    if (config.vulkan_sdk_path) |vk_path| {
        dong_cmake_args.append(b.fmt("-DVULKAN_SDK_PATH={s}", .{vk_path})) catch unreachable;
    }

    if (platform.is_windows) {
        dong_cmake_args.appendSlice(&.{
            "-G",
            "Ninja",
            "-DCMAKE_C_COMPILER=clang-cl",
            "-DCMAKE_CXX_COMPILER=clang-cl",
            "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL",
        }) catch unreachable;
    } else if (platform.is_linux) {
        dong_cmake_args.appendSlice(&.{
            "-G",
            "Ninja",
        }) catch unreachable;
    }

    dong_cmake_args.append(
        if (options.optimize_size) "-DDONG_OPTIMIZE_SIZE=ON" else "-DDONG_OPTIMIZE_SIZE=OFF",
    ) catch unreachable;

    dong_cmake_args.append(
        b.fmt("-DDONG_BACKEND={s}", .{backendToCMake(options.backend)}),
    ) catch unreachable;

    dong_cmake_args.append(
        b.fmt("-DTSFG_SDK_PATH={s}", .{tsfg_sdk_dir}),
    ) catch unreachable;

    if (options.python_exe orelse config.python_exe) |py_exe| {
        dong_cmake_args.append(b.fmt("-DPython3_EXECUTABLE={s}", .{py_exe})) catch unreachable;
    }

    const cmake_config = b.addSystemCommand(dong_cmake_args.items);
    if (tsfg_sdk_step) |step| {
        cmake_config.step.dependOn(step);
    }
    if (tsfg_bindgen_auto_step) |step| {
        cmake_config.step.dependOn(step);
    }
    cmake_config.step.dependOn(&lexbor.step);
    cmake_config.step.dependOn(&yoga.step);
    cmake_config.step.dependOn(&freetype.step);
    cmake_config.step.dependOn(harfbuzz);
    cmake_config.step.dependOn(msdfgen);

    const cmake_build = b.addSystemCommand(&.{ "cmake", "--build", cmake_build_dir, "--config", cmake_build_type });
    cmake_build.step.dependOn(&cmake_config.step);

    // Direct cmake --install (never swallow non-zero exit codes!)
    const cmake_install = b.addSystemCommand(&.{ "cmake", "--install", cmake_build_dir, "--prefix", install_prefix });
    cmake_install.step.dependOn(&cmake_build.step);
    b.getInstallStep().dependOn(&cmake_install.step);

    // ==========================================================================
    // tsfg UI Standard Package (@dong/ui) + Examples + Regression Tests
    // ==========================================================================
    const tsfg_ui_cmd = buildTsfgUi(
        b,
        host_is_windows,
        options.python_exe,
        config.python_exe,
        tsfg_sdk_dir,
        tsfg_sdk_step,
        install_prefix,
        options.tsfg_aot,
        options.tsfg_aot_profile,
    );
    const tsfg_ui_step = b.step("tsfg-ui", "Compile @dong/ui (dong_ui.tpkg), tsfg examples, and tsfg tests");
    tsfg_ui_step.dependOn(&tsfg_ui_cmd.step);

    // Serialize cmake install after tsfg-ui to avoid concurrent writes into zig-out/bin/data/
    cmake_install.step.dependOn(tsfg_ui_step);
    b.getInstallStep().dependOn(tsfg_ui_step);

    // ==========================================================================
    // Build Steps
    // ==========================================================================
    const examples_step = b.step("examples", "Build all examples and install to zig-out/bin");
    examples_step.dependOn(&cmake_install.step);
    examples_step.dependOn(tsfg_ui_step);

    // ==========================================================================
    // SDK + Examples Packaging
    // ==========================================================================
    const dist_dir = b.fmt("{s}/dist", .{install_prefix});
    const package_name = b.fmt("dong_sdk_examples_{s}", .{platform.target_triple});
    const package_dir = b.fmt("{s}/{s}", .{ dist_dir, package_name });

    const package_sdk = b.addSystemCommand(if (host_is_windows) &.{
        "powershell",
        "-NoProfile",
        "-ExecutionPolicy",
        "Bypass",
        "-Command",
        b.fmt(
            "& {{ " ++
                "$ErrorActionPreference = 'Stop'; " ++
                "$dist = '{s}'; " ++
                "$pkg = '{s}'; " ++
                "if (Test-Path $pkg) {{ Remove-Item -Recurse -Force $pkg }}; " ++
                "New-Item -ItemType Directory -Force -Path $pkg | Out-Null; " ++
                "Copy-Item -Recurse -Force '{s}\\include' (Join-Path $pkg 'include'); " ++
                "Copy-Item -Recurse -Force '{s}\\lib' (Join-Path $pkg 'lib'); " ++
                "$bin = '{s}\\bin'; if (Test-Path $bin) {{ Copy-Item -Recurse -Force $bin (Join-Path $pkg 'bin') }}; " ++
                "Write-Host ('Packaged to: ' + $pkg); " ++
            "}}",
            .{ dist_dir, package_dir, install_prefix, install_prefix, install_prefix },
        ),
    } else &.{
        "sh",
        "-c",
        b.fmt(
            "set -eu; " ++
                "dist='{s}'; pkg='{s}'; " ++
                "rm -rf \"$pkg\"; mkdir -p \"$pkg\"; " ++
                "cp -R '{s}/include' \"$pkg/include\"; " ++
                "cp -R '{s}/lib' \"$pkg/lib\"; " ++
                "if [ -d '{s}/bin' ]; then cp -R '{s}/bin' \"$pkg/bin\"; fi; " ++
                "echo \"Packaged to: $pkg\"",
            .{ dist_dir, package_dir, install_prefix, install_prefix, install_prefix, install_prefix },
        ),
    });
    package_sdk.step.dependOn(examples_step);

    const package_step = b.step("package", "Package SDK+examples to zig-out/dist/");
    package_step.dependOn(&package_sdk.step);

    const package_zip_cmd = b.addSystemCommand(if (host_is_windows) &.{
        "powershell",
        "-NoProfile",
        "-ExecutionPolicy",
        "Bypass",
        "-Command",
        b.fmt(
            "& {{ " ++
                "$ErrorActionPreference = 'Stop'; " ++
                "$pkg = '{s}'; " ++
                "$zip = '{s}/{s}.zip'; " ++
                "if (Test-Path $zip) {{ Remove-Item -Force $zip }}; " ++
                "Compress-Archive -Path $pkg -DestinationPath $zip -Force; " ++
                "Write-Host ('Zip created: ' + $zip); " ++
            "}}",
            .{ package_dir, dist_dir, package_name },
        ),
    } else &.{
        "sh",
        "-c",
        b.fmt(
            "set -eu; " ++
                "pkg='{s}'; dist='{s}'; name='{s}'; " ++
                "mkdir -p \"$dist\"; " ++
                "rm -f \"$dist/$name.zip\"; " ++
                "cd \"$dist\"; " ++
                "zip -r \"$name.zip\" \"$name\"",
            .{ package_dir, dist_dir, package_name },
        ),
    });
    package_zip_cmd.step.dependOn(&package_sdk.step);

    const package_zip_step = b.step("package-zip", "Package SDK+examples to zip under zig-out/dist/");
    package_zip_step.dependOn(&package_zip_cmd.step);

    // Individual dependency build steps
    const deps_step = b.step("deps", "Build all third-party dependencies only");
    if (tsfg_sdk_step) |step| {
        deps_step.dependOn(step);
    }
    deps_step.dependOn(&lexbor.step);
    deps_step.dependOn(&yoga.step);
    deps_step.dependOn(&freetype.step);
    deps_step.dependOn(harfbuzz);
    deps_step.dependOn(msdfgen);

    const lexbor_step = b.step("lexbor", "Build Lexbor only");
    lexbor_step.dependOn(&lexbor.step);

    const yoga_step = b.step("yoga", "Build Yoga only");
    yoga_step.dependOn(&yoga.step);

    const freetype_step = b.step("freetype", "Build FreeType only");
    freetype_step.dependOn(&freetype.step);

    const harfbuzz_step = b.step("harfbuzz", "Build HarfBuzz only");
    harfbuzz_step.dependOn(harfbuzz);

    const msdfgen_step = b.step("msdfgen", "Build msdfgen only");
    msdfgen_step.dependOn(msdfgen);

    // ==========================================================================
    // Dong Core (Pure Zig Build)
    // ==========================================================================
    const dong_core = buildDongCore(
        b,
        target,
        optimize,
        platform,
        options.backend,
        false,
        tsfg_sdk_dir,
        tsfg_rt_info.dir,
        tsfg_sdk_step,
        tsfg_bindgen_auto_step,
        lexbor,
        yoga,
        freetype,
        harfbuzz,
        msdfgen,
    );
    const dong_core_step = b.step("dong-core", "Build Dong Core (pure Zig)");
    dong_core_step.dependOn(&dong_core.step);

    exportDongPackage(b, target, optimize, options.backend, dong_core);

    // ==========================================================================
    // GPU Backend (CMake builds third_party/gpu + dong_gpu_backend)
    // ==========================================================================
    const gpu_backend_step = b.step("gpu-backend", "Build GPU backend (in-dreaming/gpu via CMake)");
    gpu_backend_step.dependOn(&cmake_build.step);

    // Offline Slang shader precompiler convenience target (backends/gpu/shaders/*.slang)
    const precompile_shaders_cmd = addPythonScriptCommand(
        b,
        host_is_windows,
        options.python_exe,
        config.python_exe,
        &.{
            "scripts/precompile_slang_shaders.py",
            "--shader-dir",
            "backends/gpu/shaders",
            "--out-dir",
            b.fmt("{s}/dong_shaders_precompiled", .{cmake_build_dir}),
            "--allow-missing-slangc",
        },
    );
    const precompile_shaders_step = b.step("precompile-shaders", "Precompile Dong .slang shaders to backend bytecode");
    precompile_shaders_step.dependOn(&precompile_shaders_cmd.step);

    // ==========================================================================
    // Run shortcuts (in-dreaming/gpu backend + examples)
    // ==========================================================================
    const bin_dir = b.fmt("{s}/bin", .{install_prefix});
    const exe_ext = if (platform.is_windows) ".exe" else "";

    const run_demo = b.addSystemCommand(&.{
        b.fmt("{s}/interactive_demo_new{s}", .{ bin_dir, exe_ext }),
    });
    run_demo.step.dependOn(&cmake_install.step);
    run_demo.step.dependOn(tsfg_ui_step);
    const run_step = b.step("run", "Run interactive demo");
    run_step.dependOn(&run_demo.step);

    const run_minimal = b.addSystemCommand(&.{
        b.fmt("{s}/minimal_dong_demo{s}", .{ bin_dir, exe_ext }),
    });
    run_minimal.step.dependOn(&cmake_install.step);
    run_minimal.step.dependOn(tsfg_ui_step);
    const run_minimal_step = b.step("run-minimal", "Run minimal demo");
    run_minimal_step.dependOn(&run_minimal.step);

    const run_3d_simple = b.addSystemCommand(&.{
        b.fmt("{s}/3d_screens_simple{s}", .{ bin_dir, exe_ext }),
    });
    run_3d_simple.step.dependOn(&cmake_install.step);
    run_3d_simple.step.dependOn(tsfg_ui_step);
    const run_3d_simple_step = b.step("run-3d-simple", "Run 3D screens simple demo");
    run_3d_simple_step.dependOn(&run_3d_simple.step);

    const run_rpg_hud = b.addSystemCommand(&.{
        b.fmt("{s}/dong_app{s}", .{ bin_dir, exe_ext }),
        "--html",
        b.fmt("{s}/data/tsfg-rpg-hud/index.html", .{bin_dir}),
    });
    run_rpg_hud.step.dependOn(&cmake_install.step);
    run_rpg_hud.step.dependOn(tsfg_ui_step);
    const run_rpg_hud_step = b.step("run-rpg-hud", "Run flagship tsfg-rpg-hud demo in dong_app");
    run_rpg_hud_step.dependOn(&run_rpg_hud.step);

    const tsfg_devtools_step = b.step("tsfg-devtools", "Build DevTools Overlay tsfg package (via tsfg-ui)");
    tsfg_devtools_step.dependOn(tsfg_ui_step);

    const tsfg_rpg_hud_step = b.step("tsfg-rpg-hud", "Build flagship tsfg-rpg-hud example (via tsfg-ui)");
    tsfg_rpg_hud_step.dependOn(tsfg_ui_step);

    const run_feature_tests = b.addSystemCommand(&.{
        b.fmt("{s}/run_feature_tests{s}", .{ bin_dir, exe_ext }),
    });
    run_feature_tests.step.dependOn(&cmake_install.step);
    run_feature_tests.step.dependOn(tsfg_ui_step);
    if (b.args) |args| {
        run_feature_tests.addArgs(args);
    }
    const run_feature_tests_step = b.step("run-feature-tests", "Run feature tests");
    run_feature_tests_step.dependOn(&run_feature_tests.step);

    const run_html_test = b.addSystemCommand(&.{
        b.fmt("{s}/html_render_test{s}", .{ bin_dir, exe_ext }),
    });
    run_html_test.step.dependOn(&cmake_install.step);
    run_html_test.step.dependOn(tsfg_ui_step);
    if (b.args) |args| {
        run_html_test.addArgs(args);
    }
    const run_html_test_step = b.step("run-html-test", "Run HTML render test (pass args with --)");
    run_html_test_step.dependOn(&run_html_test.step);

    const render_all_tests = b.addSystemCommand(if (host_is_windows) &.{
        "powershell",
        "-NoProfile",
        "-ExecutionPolicy",
        "Bypass",
        "-Command",
        b.fmt(
            "& {{ $ErrorActionPreference = 'Stop'; $bin = '{s}'; $out = '{s}/tmp/tests'; New-Item -ItemType Directory -Force -Path $out | Out-Null; Get-ChildItem (Join-Path $bin 'data/tests/*.html') | ForEach-Object {{ & (Join-Path $bin 'html_render_test.exe') $_.FullName (Join-Path $out ($_.BaseName + '.bmp')) 800 600; if ($LASTEXITCODE -ne 0) {{ exit $LASTEXITCODE }} }} }}",
            .{ bin_dir, install_prefix },
        ),
    } else &.{
        "sh",
        "-c",
        b.fmt(
            "set -eu; mkdir -p '{s}/tmp/tests'; for f in '{s}/data/tests/'*.html; do '{s}/html_render_test' \"$f\" '{s}/tmp/tests/'\"$(basename \"$f\" .html).bmp\" 800 600; done",
            .{ install_prefix, bin_dir, bin_dir, install_prefix },
        ),
    });
    render_all_tests.step.dependOn(&cmake_install.step);
    render_all_tests.step.dependOn(tsfg_ui_step);
    const render_all_step = b.step("render-all-tests", "Render all test HTML files to BMP");
    render_all_step.dependOn(&render_all_tests.step);

    // Standalone tsfg C++ unit tests (links dong directly, no GPU required)
    const run_tsfg_unit_tests = b.addSystemCommand(&.{
        b.fmt("{s}/tsfg_unit_tests{s}", .{ bin_dir, exe_ext }),
    });
    run_tsfg_unit_tests.step.dependOn(&cmake_install.step);
    run_tsfg_unit_tests.step.dependOn(tsfg_ui_step);
    if (b.args) |args| {
        run_tsfg_unit_tests.addArgs(args);
    }
    const run_tsfg_unit_tests_step = b.step("run-tsfg-unit-tests", "Run standalone tsfg C++ unit tests");
    run_tsfg_unit_tests_step.dependOn(&run_tsfg_unit_tests.step);

    // Standalone core C++ unit tests (CSS/Animation, Layout/Render, Core/HitTester)
    const run_css_anim_tests = b.addSystemCommand(&.{
        b.fmt("{s}/css_anim_unit_tests{s}", .{ bin_dir, exe_ext }),
    });
    run_css_anim_tests.step.dependOn(&cmake_install.step);
    const run_css_anim_tests_step = b.step("run-css-anim-unit-tests", "Run CSS & Animation C++ unit tests");
    run_css_anim_tests_step.dependOn(&run_css_anim_tests.step);

    const run_layout_render_tests = b.addSystemCommand(&.{
        b.fmt("{s}/layout_render_unit_tests{s}", .{ bin_dir, exe_ext }),
    });
    run_layout_render_tests.step.dependOn(&cmake_install.step);
    const run_layout_render_tests_step = b.step("run-layout-render-unit-tests", "Run Layout & Render IR C++ unit tests");
    run_layout_render_tests_step.dependOn(&run_layout_render_tests.step);

    const run_core_hit_tests = b.addSystemCommand(&.{
        b.fmt("{s}/core_hit_test_unit_tests{s}", .{ bin_dir, exe_ext }),
    });
    run_core_hit_tests.step.dependOn(&cmake_install.step);
    const run_core_hit_tests_step = b.step("run-core-hit-test-unit-tests", "Run Core & HitTester C++ unit tests");
    run_core_hit_tests_step.dependOn(&run_core_hit_tests.step);

    // Chained aggregated step so output stays clean and non-interleaved
    const core_unit_1 = b.addSystemCommand(&.{
        b.fmt("{s}/css_anim_unit_tests{s}", .{ bin_dir, exe_ext }),
    });
    core_unit_1.step.dependOn(&cmake_install.step);
    const core_unit_2 = b.addSystemCommand(&.{
        b.fmt("{s}/layout_render_unit_tests{s}", .{ bin_dir, exe_ext }),
    });
    core_unit_2.step.dependOn(&core_unit_1.step);
    const core_unit_3 = b.addSystemCommand(&.{
        b.fmt("{s}/core_hit_test_unit_tests{s}", .{ bin_dir, exe_ext }),
    });
    core_unit_3.step.dependOn(&core_unit_2.step);
    const run_core_unit_tests_step = b.step("run-core-unit-tests", "Run all core C++ unit test suites (CSS/Anim, Layout/Render, Core/HitTester)");
    run_core_unit_tests_step.dependOn(&core_unit_3.step);
}

// =============================================================================
// Zig Package exports (build.zig.zon consumers)
// =============================================================================
fn exportDongPackage(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    backend: Backend,
    dong_core: *std.Build.Step.InstallArtifact,
) void {
    _ = backend;
    _ = dong_core;

    const dong_mod = b.addModule("dong", .{
        .root_source_file = b.path("zig/dong.zig"),
        .target = target,
        .optimize = optimize,
    });
    dong_mod.addIncludePath(b.path("include"));
    dong_mod.link_libc = true;
}

// =============================================================================
// Lexbor Build
// =============================================================================
fn createLexborLib(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
) *std.Build.Step.Compile {
    const lexbor = b.addLibrary(.{
        .name = "lexbor_static",
        .linkage = .static,
        .root_module = createRootModule(b, target, optimize),
    });

    const lexbor_src = "third_party/lexbor/source";
    var sources = std.array_list.Managed([]const u8).init(b.allocator);

    const modules = [_][]const u8{
        "lexbor/core",
        "lexbor/css",
        "lexbor/css/at_rule",
        "lexbor/css/property",
        "lexbor/css/selectors",
        "lexbor/css/syntax",
        "lexbor/css/syntax/tokenizer",
        "lexbor/dom",
        "lexbor/dom/interfaces",
        "lexbor/encoding",
        "lexbor/engine",
        "lexbor/html",
        "lexbor/html/interfaces",
        "lexbor/html/tokenizer",
        "lexbor/html/tree",
        "lexbor/html/tree/insertion_mode",
        "lexbor/ns",
        "lexbor/punycode",
        "lexbor/selectors",
        "lexbor/tag",
        "lexbor/unicode",
        "lexbor/url",
        "lexbor/utils",
    };

    const io = b.graph.io;

    for (modules) |mod| {
        const mod_path = b.fmt("{s}/{s}", .{ lexbor_src, mod });
        var dir = IoDir.cwd().openDir(io, mod_path, .{ .iterate = true }) catch continue;
        defer dir.close(io);

        var iter = dir.iterate();
        while (iter.next(io) catch null) |entry| {
            if (entry.kind == .file and std.mem.endsWith(u8, entry.name, ".c")) {
                const full_path = b.fmt("{s}/{s}", .{ mod_path, entry.name });
                sources.append(b.allocator.dupe(u8, full_path) catch unreachable) catch unreachable;
            }
        }
    }

    if (platform.is_windows) {
        const win_port = b.fmt("{s}/lexbor/ports/windows_nt/lexbor/core", .{lexbor_src});
        var dir = IoDir.cwd().openDir(io, win_port, .{ .iterate = true }) catch |err| blk: {
            std.debug.print("Warning: Could not open Windows port dir: {}\n", .{err});
            break :blk null;
        };
        if (dir) |*d| {
            defer d.close(io);
            var iter = d.iterate();
            while (iter.next(io) catch null) |entry| {
                if (entry.kind == .file and std.mem.endsWith(u8, entry.name, ".c")) {
                    const full_path = b.fmt("{s}/{s}", .{ win_port, entry.name });
                    sources.append(b.allocator.dupe(u8, full_path) catch unreachable) catch unreachable;
                }
            }
        }
    } else {
        const posix_port = b.fmt("{s}/lexbor/ports/posix/lexbor/core", .{lexbor_src});
        var dir = IoDir.cwd().openDir(io, posix_port, .{ .iterate = true }) catch |err| blk: {
            std.debug.print("Warning: Could not open POSIX port dir: {}\n", .{err});
            break :blk null;
        };
        if (dir) |*d| {
            defer d.close(io);
            var iter = d.iterate();
            while (iter.next(io) catch null) |entry| {
                if (entry.kind == .file and std.mem.endsWith(u8, entry.name, ".c")) {
                    const full_path = b.fmt("{s}/{s}", .{ posix_port, entry.name });
                    sources.append(b.allocator.dupe(u8, full_path) catch unreachable) catch unreachable;
                }
            }
        }
    }

    const source_slice = sources.toOwnedSlice() catch unreachable;
    const lexbor_flags: []const []const u8 = if (platform.is_wasm) &.{
        "-std=c11",
        "-fvisibility=hidden",
        "-ffunction-sections",
        "-fdata-sections",
    } else &.{
        "-std=c11",
    };
    lexbor.root_module.addCSourceFiles(.{
        .files = source_slice,
        .flags = lexbor_flags,
    });

    lexbor.root_module.addIncludePath(b.path(lexbor_src));
    lexbor.root_module.addCMacro("LEXBOR_STATIC", "");
    linkLibC(lexbor);

    return lexbor;
}

fn buildLexbor(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
) *std.Build.Step.InstallArtifact {
    return b.addInstallArtifact(createLexborLib(b, target, optimize, platform), .{});
}

// =============================================================================
// Yoga Build
// =============================================================================
fn createYogaLib(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
) *std.Build.Step.Compile {
    const yoga = b.addLibrary(.{
        .name = "yogacore",
        .linkage = .static,
        .root_module = createRootModule(b, target, optimize),
    });

    const yoga_src = "third_party/yoga";
    const yoga_is_wasm = target.result.cpu.arch == .wasm32;
    const yoga_flags: []const []const u8 = if (yoga_is_wasm) &.{
        "-std=c++20",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
    } else &.{
        "-std=c++20",
        "-fno-exceptions",
        "-fno-rtti",
    };

    yoga.root_module.addCSourceFiles(.{
        .files = &.{
            yoga_src ++ "/yoga/YGConfig.cpp",
            yoga_src ++ "/yoga/YGEnums.cpp",
            yoga_src ++ "/yoga/YGNode.cpp",
            yoga_src ++ "/yoga/YGNodeLayout.cpp",
            yoga_src ++ "/yoga/YGNodeStyle.cpp",
            yoga_src ++ "/yoga/YGPixelGrid.cpp",
            yoga_src ++ "/yoga/YGValue.cpp",
            yoga_src ++ "/yoga/algorithm/AbsoluteLayout.cpp",
            yoga_src ++ "/yoga/algorithm/Baseline.cpp",
            yoga_src ++ "/yoga/algorithm/Cache.cpp",
            yoga_src ++ "/yoga/algorithm/CalculateLayout.cpp",
            yoga_src ++ "/yoga/algorithm/FlexLine.cpp",
            yoga_src ++ "/yoga/algorithm/PixelGrid.cpp",
            yoga_src ++ "/yoga/config/Config.cpp",
            yoga_src ++ "/yoga/debug/AssertFatal.cpp",
            yoga_src ++ "/yoga/debug/Log.cpp",
            yoga_src ++ "/yoga/event/event.cpp",
            yoga_src ++ "/yoga/node/LayoutResults.cpp",
            yoga_src ++ "/yoga/node/Node.cpp",
        },
        .flags = yoga_flags,
    });

    yoga.root_module.addIncludePath(b.path(yoga_src));
    linkLibCpp(yoga);

    return yoga;
}

fn buildYoga(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
) *std.Build.Step.InstallArtifact {
    return b.addInstallArtifact(createYogaLib(b, target, optimize), .{});
}

// =============================================================================
// FreeType Build
// =============================================================================
fn createFreeTypeLib(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
) *std.Build.Step.Compile {
    const freetype = b.addLibrary(.{
        .name = "freetype",
        .linkage = .static,
        .root_module = createRootModule(b, target, optimize),
    });

    const ft_src = "third_party/freetype/src";
    const ft_include = "third_party/freetype/include";
    var sources = std.array_list.Managed([]const u8).init(b.allocator);

    sources.appendSlice(&.{
        ft_src ++ "/base/ftbase.c",
        ft_src ++ "/base/ftbbox.c",
        ft_src ++ "/base/ftbdf.c",
        ft_src ++ "/base/ftbitmap.c",
        ft_src ++ "/base/ftcid.c",
        ft_src ++ "/base/ftfstype.c",
        ft_src ++ "/base/ftgasp.c",
        ft_src ++ "/base/ftglyph.c",
        ft_src ++ "/base/ftgxval.c",
        ft_src ++ "/base/ftinit.c",
        ft_src ++ "/base/ftmm.c",
        ft_src ++ "/base/ftotval.c",
        ft_src ++ "/base/ftpatent.c",
        ft_src ++ "/base/ftpfr.c",
        ft_src ++ "/base/ftstroke.c",
        ft_src ++ "/base/ftsynth.c",
        ft_src ++ "/base/fttype1.c",
        ft_src ++ "/base/ftwinfnt.c",
    }) catch unreachable;

    if (platform.is_windows) {
        sources.appendSlice(&.{
            "third_party/freetype/builds/windows/ftsystem.c",
            "third_party/freetype/builds/windows/ftdebug.c",
        }) catch unreachable;
    } else {
        sources.appendSlice(&.{
            ft_src ++ "/base/ftsystem.c",
            ft_src ++ "/base/ftdebug.c",
        }) catch unreachable;
    }

    sources.appendSlice(&.{
        ft_src ++ "/truetype/truetype.c",
        ft_src ++ "/type1/type1.c",
        ft_src ++ "/cff/cff.c",
        ft_src ++ "/cid/type1cid.c",
        ft_src ++ "/pfr/pfr.c",
        ft_src ++ "/type42/type42.c",
        ft_src ++ "/winfonts/winfnt.c",
        ft_src ++ "/pcf/pcf.c",
        ft_src ++ "/bdf/bdf.c",
        ft_src ++ "/sfnt/sfnt.c",
    }) catch unreachable;

    sources.appendSlice(&.{
        ft_src ++ "/smooth/smooth.c",
        ft_src ++ "/raster/raster.c",
        ft_src ++ "/sdf/sdf.c",
        ft_src ++ "/svg/svg.c",
    }) catch unreachable;

    sources.appendSlice(&.{
        ft_src ++ "/autofit/autofit.c",
        ft_src ++ "/pshinter/pshinter.c",
        ft_src ++ "/psaux/psaux.c",
        ft_src ++ "/psnames/psnames.c",
        ft_src ++ "/gzip/ftgzip.c",
        ft_src ++ "/lzw/ftlzw.c",
    }) catch unreachable;

    const source_slice = sources.toOwnedSlice() catch unreachable;
    const ft_flags: []const []const u8 = if (platform.is_wasm) &.{
        "-DFT2_BUILD_LIBRARY",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
        "-fvisibility=hidden",
        "-ffunction-sections",
        "-fdata-sections",
    } else &.{
        "-DFT2_BUILD_LIBRARY",
    };

    freetype.root_module.addCSourceFiles(.{
        .files = source_slice,
        .flags = ft_flags,
    });

    if (platform.is_wasm) {
        freetype.root_module.addIncludePath(b.path("src/web/ft_wasm_config"));
    }
    freetype.root_module.addIncludePath(b.path(ft_include));
    linkLibC(freetype);

    return freetype;
}

fn buildFreeType(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
) *std.Build.Step.InstallArtifact {
    const freetype = createFreeTypeLib(b, target, optimize, platform);
    const ft_include = "third_party/freetype/include";

    const ft_dst = b.fmt("{s}/freetype/include/freetype2", .{b.install_prefix});
    const copy_headers = b.addSystemCommand(if (builtin.os.tag == .windows) &.{
        "powershell",
        "-NoProfile",
        "-ExecutionPolicy",
        "Bypass",
        "-Command",
        b.fmt(
            "& {{ " ++
                "$ErrorActionPreference = 'Stop'; " ++
                "$src = '{s}'; " ++
                "$dst = '{s}'; " ++
                "New-Item -ItemType Directory -Force -Path $dst | Out-Null; " ++
                "Copy-Item -Recurse -Force (Join-Path $src '*') $dst; " ++
            "}}",
            .{ ft_include, ft_dst },
        ),
    } else &.{
        "sh",
        "-c",
        b.fmt(
            "set -eu; src='{s}'; dst='{s}'; mkdir -p \"$dst\"; cp -R \"$src\"/* \"$dst\"",
            .{ ft_include, ft_dst },
        ),
    });

    const install_artifact = b.addInstallArtifact(freetype, .{});
    install_artifact.step.dependOn(&copy_headers.step);
    return install_artifact;
}

// =============================================================================
// HarfBuzz Build
// =============================================================================
fn fileExists(io: Io, rel_path: []const u8) bool {
    IoDir.cwd().access(io, rel_path, .{}) catch return false;
    return true;
}

fn isGeneratedFileStale(io: Io, input_path: []const u8, output_path: []const u8) bool {
    const out_stat = IoDir.cwd().statFile(io, output_path, .{}) catch return true;
    const in_stat = IoDir.cwd().statFile(io, input_path, .{}) catch return false;
    return in_stat.mtime.nanoseconds > out_stat.mtime.nanoseconds;
}

fn createHarfBuzzLib(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
) *std.Build.Step.Compile {
    const hb_src = "third_party/harfbuzz/src";
    const hb_amalgamation = hb_src ++ "/harfbuzz.cc";

    const harfbuzz = b.addLibrary(.{
        .name = "harfbuzz",
        .linkage = .static,
        .root_module = createRootModule(b, target, optimize),
    });

    const is_wasm_shared = platform.is_wasm and
        target.result.cpu.features.isEnabled(@intFromEnum(std.Target.wasm.Feature.atomics));

    const hb_flags: []const []const u8 = if (is_wasm_shared) &.{
        "-std=c++17",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
        "-DHAVE_FREETYPE",
        "-DHAVE_CONFIG_H",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
    } else if (platform.is_wasm) &.{
        "-std=c++17",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
        "-DHAVE_FREETYPE",
        "-DHB_NO_MT",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
    } else &.{
        "-std=c++17",
        "-DHAVE_FREETYPE",
        "-DHB_NO_MT",
    };

    if (is_wasm_shared) {
        // WASI libc++ has _LIBCPP_HAS_THREADS=0 (no std::mutex), so provide an atomic spinlock
        // mutex implementation via config.h while letting HarfBuzz use __atomic_* primitives.
        const hb_cfg_wf = b.addWriteFiles();
        _ = hb_cfg_wf.add(
            "config.h",
            "#ifndef DONG_HB_WASM_SHARED_CONFIG_H\n" ++
                "#define DONG_HB_WASM_SHARED_CONFIG_H\n" ++
                "typedef volatile int hb_mutex_impl_t;\n" ++
                "#define hb_mutex_impl_init(M)   __atomic_store_n((M), 0, __ATOMIC_RELAXED)\n" ++
                "#define hb_mutex_impl_lock(M)   do { while (__atomic_exchange_n((M), 1, __ATOMIC_ACQUIRE) != 0) {} } while (0)\n" ++
                "#define hb_mutex_impl_unlock(M) __atomic_store_n((M), 0, __ATOMIC_RELEASE)\n" ++
                "#define hb_mutex_impl_finish(M) __atomic_store_n((M), 0, __ATOMIC_RELAXED)\n" ++
                "#endif\n",
        );
        harfbuzz.root_module.addIncludePath(hb_cfg_wf.getDirectory());
    }

    harfbuzz.root_module.addCSourceFiles(.{
        .files = &.{
            hb_amalgamation,
        },
        .flags = hb_flags,
    });

    harfbuzz.root_module.addIncludePath(b.path(hb_src));
    if (platform.is_wasm) {
        harfbuzz.root_module.addIncludePath(b.path("src/web/ft_wasm_config"));
    }
    harfbuzz.root_module.addIncludePath(b.path("third_party/freetype/include"));
    linkLibCpp(harfbuzz);
    return harfbuzz;
}

fn buildHarfBuzz(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
    freetype_artifact: *std.Build.Step.InstallArtifact,
) *std.Build.Step {
    const hb_src = "third_party/harfbuzz/src";
    const hb_amalgamation = hb_src ++ "/harfbuzz.cc";

    const io = b.graph.io;
    const file_exists = fileExists(io, hb_amalgamation);
    if (!file_exists) {
        const prebuilt = b.step("harfbuzz_prebuilt", "Use prebuilt harfbuzz from zig-out/");
        prebuilt.dependOn(&freetype_artifact.step);

        if (platform.is_windows) {
            const src_lib = if (fileExists(io, "zig-out/harfbuzz/lib/harfbuzz.lib"))
                "zig-out/harfbuzz/lib/harfbuzz.lib"
            else
                "zig-out/lib/harfbuzz.lib";

            if (!fileExists(io, src_lib)) {
                @panic("harfbuzz sources missing (third_party/harfbuzz) and no prebuilt harfbuzz.lib found under zig-out/harfbuzz/lib or zig-out/lib");
            }

            const install_hb = b.addInstallFileWithDir(b.path(src_lib), .lib, "harfbuzz.lib");
            prebuilt.dependOn(&install_hb.step);
            return prebuilt;
        }

        if (fileExists(io, "zig-out/harfbuzz/lib/libharfbuzz.a")) {
            const install_hb = b.addInstallFileWithDir(b.path("zig-out/harfbuzz/lib/libharfbuzz.a"), .lib, "libharfbuzz.a");
            prebuilt.dependOn(&install_hb.step);
            return prebuilt;
        }

        if (fileExists(io, "zig-out/lib/libharfbuzz.a")) {
            return prebuilt;
        }

        @panic("harfbuzz sources missing (third_party/harfbuzz) and no prebuilt libharfbuzz.a found under zig-out");
    }

    if (platform.is_windows and platform.is_native and fileExists(io, "third_party/harfbuzz/CMakeLists.txt")) {
        const build_dir = "third_party/harfbuzz/build-zig";
        const freetype_inc = b.fmt("{s}/zig-out/freetype/include/freetype2", .{b.build_root.path orelse "."});
        const freetype_lib = b.fmt("{s}/zig-out/lib/freetype.lib", .{b.build_root.path orelse "."});

        var cfg_args = std.array_list.Managed([]const u8).init(b.allocator);
        cfg_args.appendSlice(&.{
            "cmake",
            "-S",
            "third_party/harfbuzz",
            "-B",
            build_dir,
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_C_COMPILER=clang-cl",
            "-DCMAKE_CXX_COMPILER=clang-cl",
            "-DHB_HAVE_FREETYPE=ON",
            "-DHB_BUILD_UTILS=OFF",
            "-DHB_BUILD_SUBSET=OFF",
            "-DHB_HAVE_GLIB=OFF",
            "-DHB_HAVE_ICU=OFF",
            "-DHB_HAVE_GRAPHITE2=OFF",
            "-DHB_HAVE_CAIRO=OFF",
            b.fmt("-DFREETYPE_INCLUDE_DIRS={s}", .{freetype_inc}),
            b.fmt("-DFREETYPE_LIBRARY={s}", .{freetype_lib}),
        }) catch unreachable;

        const cmake_cfg = b.addSystemCommand(cfg_args.items);
        cmake_cfg.step.dependOn(&freetype_artifact.step);

        const cmake_build = b.addSystemCommand(&.{ "cmake", "--build", build_dir, "--config", "Release", "--target", "harfbuzz" });
        cmake_build.step.dependOn(&cmake_cfg.step);

        const copy_lib = b.addSystemCommand(&.{
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-Command",
            "& { $ErrorActionPreference = 'Stop'; " ++
                "New-Item -ItemType Directory -Force -Path 'zig-out/lib' | Out-Null; " ++
                "cmake -E copy_if_different 'third_party/harfbuzz/build-zig/harfbuzz.lib' 'zig-out/lib/harfbuzz.lib' | Out-Null; " ++
                "New-Item -ItemType Directory -Force -Path 'zig-out/harfbuzz/include/harfbuzz' | Out-Null; " ++
                "Copy-Item -Force 'third_party/harfbuzz/src/*.h' 'zig-out/harfbuzz/include/harfbuzz/'; " ++
                "if (Test-Path 'third_party/harfbuzz/build-zig/src') { Copy-Item -Force 'third_party/harfbuzz/build-zig/src/*.h' 'zig-out/harfbuzz/include/harfbuzz/' -ErrorAction SilentlyContinue } }",
        });
        copy_lib.step.dependOn(&cmake_build.step);

        const hb_step = b.step("harfbuzz_build", "Build HarfBuzz (CMake, internal)");
        hb_step.dependOn(&copy_lib.step);
        hb_step.dependOn(&freetype_artifact.step);
        return hb_step;
    }

    const harfbuzz = createHarfBuzzLib(b, target, optimize, platform);
    harfbuzz.step.dependOn(&freetype_artifact.step);

    const hb_dst = b.fmt("{s}/harfbuzz/include/harfbuzz", .{b.install_prefix});
    const copy_headers = b.addSystemCommand(if (builtin.os.tag == .windows) &.{
        "powershell",
        "-NoProfile",
        "-ExecutionPolicy",
        "Bypass",
        "-Command",
        b.fmt(
            "& {{ " ++
                "$ErrorActionPreference = 'Stop'; " ++
                "$src = '{s}'; " ++
                "$dst = '{s}'; " ++
                "New-Item -ItemType Directory -Force -Path $dst | Out-Null; " ++
                "Copy-Item -Recurse -Force (Join-Path $src '*') $dst; " ++
            "}}",
            .{ hb_src, hb_dst },
        ),
    } else &.{
        "sh",
        "-c",
        b.fmt(
            "set -eu; src='{s}'; dst='{s}'; mkdir -p \"$dst\"; cp -R \"$src\"/* \"$dst\"",
            .{ hb_src, hb_dst },
        ),
    });

    const install_artifact = b.addInstallArtifact(harfbuzz, .{});
    install_artifact.step.dependOn(&copy_headers.step);
    return &install_artifact.step;
}

// =============================================================================
// msdfgen Build
// =============================================================================
fn createMsdfgenLib(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
) *std.Build.Step.Compile {
    const msdf_root = "third_party/msdfgen";
    const msdf_flags: []const []const u8 = if (platform.is_wasm) &.{
        "-std=c++11",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
        "-DMSDFGEN_USE_CPP11",
        "-DMSDFGEN_DISABLE_SVG",
        "-DMSDFGEN_DISABLE_PNG",
        "-DMSDFGEN_PUBLIC=",
        "-DMSDFGEN_EXT_PUBLIC=",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
    } else &.{
        "-std=c++11",
        "-DMSDFGEN_USE_CPP11",
        "-DMSDFGEN_DISABLE_SVG",
        "-DMSDFGEN_DISABLE_PNG",
        "-DMSDFGEN_PUBLIC=",
        "-DMSDFGEN_EXT_PUBLIC=",
    };

    const msdfgen = b.addLibrary(.{
        .name = "msdfgen",
        .linkage = .static,
        .root_module = createRootModule(b, target, optimize),
    });
    msdfgen.root_module.addCSourceFiles(.{
        .files = &.{
            msdf_root ++ "/core/Contour.cpp",
            msdf_root ++ "/core/DistanceMapping.cpp",
            msdf_root ++ "/core/EdgeHolder.cpp",
            msdf_root ++ "/core/MSDFErrorCorrection.cpp",
            msdf_root ++ "/core/Projection.cpp",
            msdf_root ++ "/core/Scanline.cpp",
            msdf_root ++ "/core/Shape.cpp",
            msdf_root ++ "/core/contour-combiners.cpp",
            msdf_root ++ "/core/convergent-curve-ordering.cpp",
            msdf_root ++ "/core/edge-coloring.cpp",
            msdf_root ++ "/core/edge-segments.cpp",
            msdf_root ++ "/core/edge-selectors.cpp",
            msdf_root ++ "/core/equation-solver.cpp",
            msdf_root ++ "/core/msdf-error-correction.cpp",
            msdf_root ++ "/core/msdfgen.cpp",
            msdf_root ++ "/core/rasterization.cpp",
            msdf_root ++ "/core/render-sdf.cpp",
            msdf_root ++ "/core/sdf-error-estimation.cpp",
            msdf_root ++ "/core/shape-description.cpp",
            msdf_root ++ "/ext/import-font.cpp",
            msdf_root ++ "/ext/resolve-shape-geometry.cpp",
        },
        .flags = msdf_flags,
    });
    msdfgen.root_module.addIncludePath(b.path(msdf_root));
    if (platform.is_wasm) {
        msdfgen.root_module.addIncludePath(b.path("src/web/ft_wasm_config"));
    }
    msdfgen.root_module.addIncludePath(b.path("third_party/freetype/include"));
    linkLibCpp(msdfgen);
    return msdfgen;
}

fn buildMsdfgen(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
    freetype_artifact: *std.Build.Step.InstallArtifact,
) *std.Build.Step {
    const msdf_root = "third_party/msdfgen";
    const msdf_probe = msdf_root ++ "/core/Contour.cpp";
    const io = b.graph.io;

    if (!fileExists(io, msdf_probe)) {
        const prebuilt = b.step("msdfgen_prebuilt", "Use prebuilt msdfgen from zig-out/");
        prebuilt.dependOn(&freetype_artifact.step);

        if (platform.is_windows) {
            const core_src = "zig-out/msdfgen/lib/msdfgen-core.lib";
            const ext_src = "zig-out/msdfgen/lib/msdfgen-ext.lib";
            if (!fileExists(io, core_src) or !fileExists(io, ext_src)) {
                @panic("msdfgen sources missing (third_party/msdfgen) and prebuilt msdfgen-core/msdfgen-ext not found under zig-out/msdfgen/lib");
            }

            const install_core = b.addInstallFileWithDir(b.path(core_src), .lib, "msdfgen-core.lib");
            const install_ext = b.addInstallFileWithDir(b.path(ext_src), .lib, "msdfgen-ext.lib");
            prebuilt.dependOn(&install_core.step);
            prebuilt.dependOn(&install_ext.step);
            return prebuilt;
        }

        if (fileExists(io, "zig-out/lib/libmsdfgen.a")) {
            return prebuilt;
        }

        @panic("msdfgen sources missing (third_party/msdfgen) and no usable prebuilt archive found under zig-out");
    }

    if (platform.is_windows and platform.is_native) {
        const build_dir = "third_party/msdfgen/build-zig";
        const prefix = "zig-out/msdfgen";
        const freetype_inc = b.fmt("{s}/zig-out/freetype/include/freetype2", .{b.build_root.path orelse "."});
        const freetype_lib = b.fmt("{s}/zig-out/lib/freetype.lib", .{b.build_root.path orelse "."});

        var cfg_args = std.array_list.Managed([]const u8).init(b.allocator);
        cfg_args.appendSlice(&.{
            "cmake",
            "-S",
            "third_party/msdfgen",
            "-B",
            build_dir,
            "-G",
            "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_CXX_COMPILER=clang-cl",
            "-DMSDFGEN_INSTALL=ON",
            "-DMSDFGEN_USE_VCPKG=OFF",
            "-DMSDFGEN_BUILD_STANDALONE=OFF",
            "-DMSDFGEN_USE_SKIA=OFF",
            "-DMSDFGEN_USE_OPENMP=OFF",
            "-DMSDFGEN_DISABLE_SVG=ON",
            "-DMSDFGEN_DISABLE_PNG=ON",
            "-DMSDFGEN_DYNAMIC_RUNTIME=ON",
            b.fmt("-DFREETYPE_INCLUDE_DIRS={s}", .{freetype_inc}),
            b.fmt("-DFREETYPE_LIBRARY={s}", .{freetype_lib}),
        }) catch unreachable;

        const cmake_cfg = b.addSystemCommand(cfg_args.items);
        cmake_cfg.step.dependOn(&freetype_artifact.step);

        const cmake_build = b.addSystemCommand(&.{ "cmake", "--build", build_dir, "--config", "Release" });
        cmake_build.step.dependOn(&cmake_cfg.step);

        const cmake_install = b.addSystemCommand(&.{ "cmake", "--install", build_dir, "--prefix", prefix });
        cmake_install.step.dependOn(&cmake_build.step);

        const copy_libs = b.addSystemCommand(&.{
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-Command",
            "& { $ErrorActionPreference = 'Stop'; " ++
                "cmake -E copy_if_different 'zig-out/msdfgen/lib/msdfgen-core.lib' 'zig-out/lib/msdfgen-core.lib' | Out-Null; " ++
                "cmake -E copy_if_different 'zig-out/msdfgen/lib/msdfgen-ext.lib'  'zig-out/lib/msdfgen-ext.lib'  | Out-Null }",
        });
        copy_libs.step.dependOn(&cmake_install.step);

        const step = b.step("msdfgen_build", "Build msdfgen (CMake, internal)");
        step.dependOn(&copy_libs.step);
        return step;
    }

    const msdfgen = createMsdfgenLib(b, target, optimize, platform);
    msdfgen.step.dependOn(&freetype_artifact.step);

    return &b.addInstallArtifact(msdfgen, .{}).step;
}

// =============================================================================
// Dong Core Build (Pure Zig — matches CMakeLists.txt dong target 1:1)
// =============================================================================
fn createDongCoreLib(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
    backend: Backend,
    disable_msdf: bool,
    tsfg_sdk_dir: []const u8,
    tsfg_lib_dir: []const u8,
    tsfg_sdk_step: ?*std.Build.Step,
    tsfg_bindgen_auto_step: ?*std.Build.Step,
) *std.Build.Step.Compile {
    const dong_core = b.addLibrary(.{
        .name = "dong_core",
        .linkage = .static,
        .root_module = createRootModule(b, target, optimize),
    });

    const cxx_flags: []const []const u8 = if (platform.is_wasm) (if (disable_msdf) &.{
        "-std=c++20",
        "-DDONG_STATIC",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
        "-DDONG_DISABLE_MSDF=1",
    } else &.{
        "-std=c++20",
        "-DDONG_STATIC",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
    }) else &.{
        "-std=c++20",
        "-DDONG_STATIC",
    };

    const c_flags: []const []const u8 = if (platform.is_wasm) &.{
        "-std=c11",
        "-DDONG_STATIC",
        "-fvisibility=hidden",
        "-ffunction-sections",
        "-fdata-sections",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
    } else &.{
        "-std=c11",
        "-DDONG_STATIC",
    };

    dong_core.root_module.addCSourceFiles(.{
        .files = &.{
            // Public API & DevTools
            "src/api_bindings.cpp",
            "src/devtools/devtools_overlay.cpp",
            // World / Resource / Vector
            "src/world/world_text.cpp",
            "src/world/world_text_api.cpp",
            "src/world/decal.cpp",
            "src/world/decal_api.cpp",
            "src/world/world_overlay.cpp",
            "src/world/world_overlay_api.cpp",
            "src/resource/resource_pack.cpp",
            "src/resource/resource_pack_api.cpp",
            "src/vector/vector_animation.cpp",
            "src/vector/vector_api.cpp",
            // Core & GlobalShared
            "src/core/context.cpp",
            "src/core/devtools_inspector.cpp",
            "src/core/dong_context.cpp",
            "src/core/engine_view.cpp",
            "src/core/hit_tester.cpp",
            "src/core/input_controller.cpp",
            "src/core/media_controller.cpp",
            "src/core/live_reloader.cpp",
            "src/core/profiler.cpp",
            "src/core/global_shared.cpp",
            "src/core/global_shared_c_api.cpp",
            "src/core/glyph_atlas_c_api.cpp",
            "src/core/resource_loader.cpp",
            // Input
            "src/input/spatial_nav.cpp",
            // DOM & CSS
            "src/dom/dom_manager.cpp",
            "src/dom/event_system.cpp",
            "src/dom/focus_manager.cpp",
            "src/dom/drag_manager.cpp",
            "src/dom/input_element.cpp",
            "src/dom/select_element.cpp",
            "src/dom/details_element.cpp",
            "src/dom/dialog_element.cpp",
            "src/dom/range.cpp",
            "src/dom/selection.cpp",
            "src/dom/text_hit_testing.cpp",
            "src/dom/contenteditable.cpp",
            "src/dom/editing_commands.cpp",
            "src/dom/scene_compiler.cpp",
            "src/dom/css/css_value.cpp",
            "src/dom/css/css_parser.cpp",
            "src/dom/css/css_property_handlers.cpp",
            "src/dom/css/css_value_parser.cpp",
            "src/dom/css/css_shorthand_parser.cpp",
            "src/dom/css/css_function_parser.cpp",
            "src/dom/css/css_at_rule_parser.cpp",
            "src/dom/css/computed_style.cpp",
            "src/dom/css/selector_matcher.cpp",
            "src/dom/css/style_engine.cpp",
            "src/dom/css/style_engine_apply.cpp",
            "src/dom/css/style_engine_cascade.cpp",
            "src/dom/css/style_engine_inheritance.cpp",
            "src/dom/css/style_engine_pseudo.cpp",
            "src/dom/css/css_environment.cpp",
            "src/dom/dom/dom_node.cpp",
            "src/dom/html/html_parser.cpp",
            // Animation
            "src/animation/animation_controller.cpp",
            // Layout
            "src/layout/layout_engine.cpp",
            "src/layout/layout_text_measure.cpp",
            "src/layout/layout_yoga_sync.cpp",
            "src/layout/layout_style_map.cpp",
            "src/layout/layout_bfc_ifc.cpp",
            "src/layout/layout_positioned.cpp",
            "src/layout/aspect_ratio_resolver.cpp",
            "src/layout/display_contents.cpp",
            "src/layout/sticky_positioning.cpp",
            "src/layout/table_layout.cpp",
            "src/layout/grid_layout.cpp",
            // Script (tsfg v1.0.0-rc.8)
            "src/script/script_engine.cpp",
            "src/script/script_host_bridge.cpp",
            "src/script/script_host_scene.cpp",
            "src/script/script_host_overlay.cpp",
            "src/script/tsfg_module_slot.cpp",
            "src/script/tsfg_static_registry_default.cpp",
            "src/script/tsfg_host_callbacks.cpp",
            "src/script/tsfg_cmd_decoder.cpp",
            // Render (platform-agnostic IR, Painter, GlyphAtlas, UI Graph, GTC, Slug)
            "src/render/scene_graph.cpp",
            "src/render/painter.cpp",
            "src/render/painter_select_overlays.cpp",
            "src/render/painter/painter_media.cpp",
            "src/render/painter/painter_text.cpp",
            "src/render/painter/painter_children.cpp",
            "src/render/painter/painter_backdrop.cpp",
            "src/render/painter/painter_caret.cpp",
            "src/render/render_surface.cpp",
            "src/render/resource_manager.cpp",
            "src/render/embedded_fallback_font.cpp",
            "src/render/font_resolver.cpp",
            "src/render/font_finder.cpp",
            "src/render/text_shaper.cpp",
            "src/render/font_metrics.cpp",
            "src/render/glyph_atlas.cpp",
            "src/render/dong_ui_graph.cpp",
            "src/render/ui_pass_compiler.cpp",
            "src/render/list_marker.cpp",
            "src/render/text_layout_core.cpp",
            "src/render/text_renderer_selector.cpp",
            "src/render/drawlist_emitter.cpp",
            "src/render/gtc/dong_gtc.cpp",
            "src/render/gtc/dong_format_policy.cpp",
            "src/render/gtc/dong_image_format_convert.cpp",
            "src/render/gtc/dong_texture_bake.cpp",
            "src/render/slug/slug_outline_loader.cpp",
            "src/render/slug/slug_curve_encoder.cpp",
            "src/render/slug/slug_band_builder.cpp",
            "src/render/slug/slug_font_cache.cpp",
        },
        .flags = cxx_flags,
    });

    dong_core.root_module.addCSourceFiles(.{
        .files = &.{
            "src/core/platform.c",
        },
        .flags = c_flags,
    });

    const io = b.graph.io;
    dong_core.root_module.addIncludePath(b.path("include"));
    dong_core.root_module.addIncludePath(b.path("src"));
    if (platform.is_wasm) {
        dong_core.root_module.addIncludePath(b.path("src/web/ft_wasm_config"));
    }
    const tsfg_inc_path = b.fmt("{s}/include", .{tsfg_sdk_dir});
    if (std.fs.path.isAbsolute(tsfg_sdk_dir)) {
        dong_core.root_module.addIncludePath(.{ .cwd_relative = tsfg_inc_path });
    } else {
        dong_core.root_module.addIncludePath(b.path(tsfg_inc_path));
    }
    if (!platform.is_wasm) {
        if (std.fs.path.isAbsolute(tsfg_lib_dir)) {
            dong_core.root_module.addLibraryPath(.{ .cwd_relative = tsfg_lib_dir });
        } else {
            dong_core.root_module.addLibraryPath(b.path(tsfg_lib_dir));
        }
    }
    dong_core.root_module.addIncludePath(b.path("third_party/lexbor/source"));
    dong_core.root_module.addIncludePath(b.path("third_party/yoga"));
    dong_core.root_module.addIncludePath(b.path("third_party/freetype/include"));
    dong_core.root_module.addIncludePath(b.path("third_party/gpu_texture_compress/include"));
    dong_core.root_module.addIncludePath(b.path("third_party/gpu_texture_compress/sdk/include"));
    dong_core.root_module.addIncludePath(b.path("third_party/gpu_texture_compress/external/stb"));
    if (fileExists(io, "third_party/harfbuzz/src/harfbuzz.cc")) {
        dong_core.root_module.addIncludePath(b.path("third_party/harfbuzz/src"));
    } else {
        dong_core.root_module.addIncludePath(b.path("zig-out/harfbuzz/include/harfbuzz"));
        dong_core.root_module.addIncludePath(b.path("zig-out/harfbuzz/include"));
    }

    if (!disable_msdf) {
        dong_core.root_module.addIncludePath(b.path("zig-out/msdfgen/include"));
        if (fileExists(io, "third_party/msdfgen/core/Contour.cpp")) {
            dong_core.root_module.addIncludePath(b.path("third_party"));
        }
    }
    dong_core.root_module.addCMacro("MSDFGEN_PUBLIC", "");
    dong_core.root_module.addCMacro("MSDFGEN_EXT_PUBLIC", "");
    if (disable_msdf) {
        dong_core.root_module.addCMacro("DONG_DISABLE_MSDF", "1");
    }
    if (backend == .none) {
        dong_core.root_module.addCMacro("DONG_BACKEND_NONE", "1");
    } else {
        dong_core.root_module.addCMacro("DONG_BACKEND_GPU", "1");
    }
    const gtc_shader_dir_raw = b.pathFromRoot("third_party/gpu_texture_compress/sdk/shaders");
    const gtc_shader_dir = std.mem.replaceOwned(u8, b.allocator, gtc_shader_dir_raw, "\\", "/") catch unreachable;
    dong_core.root_module.addCMacro("DONG_GTC_SHADER_DIR", b.fmt("\"{s}\"", .{gtc_shader_dir}));

    linkLibCpp(dong_core);
    linkLibC(dong_core);
    // Do not link tsfg_runtime into static libdong_core.a; final executables/plugins link
    // static libtsfg_runtime.a (or tsfg_runtime.lib) alongside libdong_core.a.

    if (platform.is_windows) {
        dong_core.root_module.addCMacro("_CRT_SECURE_NO_WARNINGS", "");
        dong_core.root_module.addCMacro("NOMINMAX", "");
        linkSystemLib(dong_core, "kernel32");
        linkSystemLib(dong_core, "ntdll");
        linkSystemLib(dong_core, "bcrypt");
        linkSystemLib(dong_core, "user32");
        linkSystemLib(dong_core, "gdi32");
        linkSystemLib(dong_core, "ole32");
        linkSystemLib(dong_core, "shell32");
        linkSystemLib(dong_core, "advapi32");
        linkSystemLib(dong_core, "winhttp");
    } else if (target.result.os.tag.isDarwin()) {
        // Static libdong_core.a only needs Apple framework linkage when building on a Darwin host
        // or when an explicit Apple SDK/sysroot is provided.
        if (builtin.os.tag.isDarwin() or b.sysroot != null) {
            dong_core.root_module.linkFramework("CoreFoundation", .{});
            dong_core.root_module.linkFramework("CoreText", .{});
        }
    } else if (platform.is_linux) {
        linkSystemLib(dong_core, "pthread");
        linkSystemLib(dong_core, "m");
        linkSystemLib(dong_core, "dl");
    }

    if (tsfg_sdk_step) |step| {
        dong_core.step.dependOn(step);
    }
    if (tsfg_bindgen_auto_step) |step| {
        dong_core.step.dependOn(step);
    }

    return dong_core;
}

fn buildDongCore(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
    backend: Backend,
    disable_msdf: bool,
    tsfg_sdk_dir: []const u8,
    tsfg_lib_dir: []const u8,
    tsfg_sdk_step: ?*std.Build.Step,
    tsfg_bindgen_auto_step: ?*std.Build.Step,
    lexbor_artifact: *std.Build.Step.InstallArtifact,
    yoga_artifact: *std.Build.Step.InstallArtifact,
    freetype_artifact: *std.Build.Step.InstallArtifact,
    harfbuzz_step: *std.Build.Step,
    msdfgen_step: ?*std.Build.Step,
) *std.Build.Step.InstallArtifact {
    const dong_core = createDongCoreLib(
        b,
        target,
        optimize,
        platform,
        backend,
        disable_msdf,
        tsfg_sdk_dir,
        tsfg_lib_dir,
        tsfg_sdk_step,
        tsfg_bindgen_auto_step,
    );
    dong_core.step.dependOn(&lexbor_artifact.step);
    dong_core.step.dependOn(&yoga_artifact.step);
    dong_core.step.dependOn(&freetype_artifact.step);
    dong_core.step.dependOn(harfbuzz_step);
    if (msdfgen_step) |step| {
        dong_core.step.dependOn(step);
    }

    return b.addInstallArtifact(dong_core, .{});
}

// =============================================================================
// Headless Pure-Zig C++ Unit Test Executable Builder (`-Dbackend=none`)
// =============================================================================
fn buildCoreUnitTestExe(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.builtin.OptimizeMode,
    platform: PlatformInfo,
    backend: Backend,
    install_prefix: []const u8,
    tsfg_sdk_dir: []const u8,
    tsfg_sdk_step: ?*std.Build.Step,
    tsfg_bindgen_auto_step: ?*std.Build.Step,
    dong_core_artifact: *std.Build.Step.InstallArtifact,
    lexbor_artifact: *std.Build.Step.InstallArtifact,
    yoga_artifact: *std.Build.Step.InstallArtifact,
    freetype_artifact: *std.Build.Step.InstallArtifact,
    harfbuzz_step: *std.Build.Step,
    msdfgen_step: *std.Build.Step,
    name: []const u8,
    source_path: []const u8,
) *std.Build.Step.InstallArtifact {
    const exe = b.addExecutable(.{
        .name = name,
        .root_module = createRootModule(b, target, optimize),
    });

    exe.root_module.addCSourceFiles(.{
        .files = &.{source_path},
        .flags = &.{
            "-std=c++20",
            "-DDONG_STATIC",
        },
    });

    const io = b.graph.io;
    exe.root_module.addIncludePath(b.path("include"));
    exe.root_module.addIncludePath(b.path("src"));
    const tsfg_inc_path = b.fmt("{s}/include", .{tsfg_sdk_dir});
    if (std.fs.path.isAbsolute(tsfg_sdk_dir)) {
        exe.root_module.addIncludePath(.{ .cwd_relative = tsfg_inc_path });
    } else {
        exe.root_module.addIncludePath(b.path(tsfg_inc_path));
    }
    exe.root_module.addIncludePath(b.path("third_party/lexbor/source"));
    exe.root_module.addIncludePath(b.path("third_party/yoga"));
    exe.root_module.addIncludePath(b.path("third_party/freetype/include"));
    exe.root_module.addIncludePath(b.path("third_party/gpu_texture_compress/include"));
    exe.root_module.addIncludePath(b.path("third_party/gpu_texture_compress/sdk/include"));
    exe.root_module.addIncludePath(b.path("third_party/gpu_texture_compress/external/stb"));
    if (fileExists(io, "third_party/harfbuzz/src/harfbuzz.cc")) {
        exe.root_module.addIncludePath(b.path("third_party/harfbuzz/src"));
    } else {
        exe.root_module.addIncludePath(b.path("zig-out/harfbuzz/include/harfbuzz"));
        exe.root_module.addIncludePath(b.path("zig-out/harfbuzz/include"));
    }
    exe.root_module.addIncludePath(b.path("zig-out/msdfgen/include"));
    if (fileExists(io, "third_party/msdfgen/core/Contour.cpp")) {
        exe.root_module.addIncludePath(b.path("third_party"));
    }
    exe.root_module.addCMacro("MSDFGEN_PUBLIC", "");
    exe.root_module.addCMacro("MSDFGEN_EXT_PUBLIC", "");
    if (backend == .none) {
        exe.root_module.addCMacro("DONG_BACKEND_NONE", "1");
    } else {
        exe.root_module.addCMacro("DONG_BACKEND_GPU", "1");
    }

    // Link static archives in strict dependency order so POSIX single-pass archives
    // resolve dong_core -> tsfg_runtime / harfbuzz / msdfgen / lexbor / yoga -> freetype.
    const prefix = platform.lib_prefix;
    const ext = platform.static_lib_ext;
    exe.root_module.addObjectFile(.{ .cwd_relative = b.fmt("{s}/lib/{s}dong_core{s}", .{ install_prefix, prefix, ext }) });

    const tsfg_rt_info = resolveTsfgRuntimeLibDir(b, io, tsfg_sdk_dir, target, platform, .single);
    if (std.fs.path.isAbsolute(tsfg_rt_info.lib_file)) {
        exe.root_module.addObjectFile(.{ .cwd_relative = tsfg_rt_info.lib_file });
    } else {
        exe.root_module.addObjectFile(b.path(tsfg_rt_info.lib_file));
    }

    if (platform.is_windows) {
        const hb_win_lib = if (platform.is_native and fileExists(io, "third_party/harfbuzz/src/harfbuzz.cc") and fileExists(io, "third_party/harfbuzz/CMakeLists.txt"))
            "zig-out/lib/harfbuzz.lib"
        else
            b.fmt("{s}/lib/harfbuzz.lib", .{install_prefix});
        exe.root_module.addObjectFile(.{ .cwd_relative = hb_win_lib });

        const msdf_dir = if (platform.is_native and fileExists(io, "third_party/msdfgen/core/Contour.cpp"))
            "zig-out/lib"
        else
            b.fmt("{s}/lib", .{install_prefix});
        exe.root_module.addObjectFile(.{ .cwd_relative = b.fmt("{s}/msdfgen-core.lib", .{msdf_dir}) });
        exe.root_module.addObjectFile(.{ .cwd_relative = b.fmt("{s}/msdfgen-ext.lib", .{msdf_dir}) });
    } else {
        exe.root_module.addObjectFile(.{ .cwd_relative = b.fmt("{s}/lib/libharfbuzz.a", .{install_prefix}) });
        exe.root_module.addObjectFile(.{ .cwd_relative = b.fmt("{s}/lib/libmsdfgen.a", .{install_prefix}) });
    }

    exe.root_module.addObjectFile(.{ .cwd_relative = b.fmt("{s}/lib/{s}lexbor_static{s}", .{ install_prefix, prefix, ext }) });
    exe.root_module.addObjectFile(.{ .cwd_relative = b.fmt("{s}/lib/{s}yogacore{s}", .{ install_prefix, prefix, ext }) });
    exe.root_module.addObjectFile(.{ .cwd_relative = b.fmt("{s}/lib/{s}freetype{s}", .{ install_prefix, prefix, ext }) });

    linkLibCpp(exe);
    linkLibC(exe);

    if (platform.is_windows) {
        exe.root_module.addCMacro("_CRT_SECURE_NO_WARNINGS", "");
        exe.root_module.addCMacro("NOMINMAX", "");
        linkSystemLib(exe, "kernel32");
        linkSystemLib(exe, "ntdll");
        linkSystemLib(exe, "bcrypt");
        linkSystemLib(exe, "user32");
        linkSystemLib(exe, "gdi32");
        linkSystemLib(exe, "ole32");
        linkSystemLib(exe, "shell32");
        linkSystemLib(exe, "advapi32");
        linkSystemLib(exe, "winhttp");
    } else if (target.result.os.tag.isDarwin()) {
        exe.root_module.linkFramework("CoreFoundation", .{});
        exe.root_module.linkFramework("CoreText", .{});
    } else if (platform.is_linux) {
        linkSystemLib(exe, "pthread");
        linkSystemLib(exe, "m");
        linkSystemLib(exe, "dl");
    }

    if (tsfg_sdk_step) |step| {
        exe.step.dependOn(step);
    }
    if (tsfg_bindgen_auto_step) |step| {
        exe.step.dependOn(step);
    }
    exe.step.dependOn(&dong_core_artifact.step);
    exe.step.dependOn(&lexbor_artifact.step);
    exe.step.dependOn(&yoga_artifact.step);
    exe.step.dependOn(&freetype_artifact.step);
    exe.step.dependOn(harfbuzz_step);
    exe.step.dependOn(msdfgen_step);

    return b.addInstallArtifact(exe, .{});
}

// =============================================================================
// Shared Python 3 Discovery Helper
// =============================================================================
fn psSingleQuote(allocator: std.mem.Allocator, value: []const u8) []const u8 {
    var out = std.array_list.Managed(u8).init(allocator);
    out.append('\'') catch unreachable;
    for (value) |ch| {
        if (ch == '\'') {
            out.appendSlice("''") catch unreachable;
        } else {
            out.append(ch) catch unreachable;
        }
    }
    out.append('\'') catch unreachable;
    return out.toOwnedSlice() catch unreachable;
}

fn shSingleQuote(allocator: std.mem.Allocator, value: []const u8) []const u8 {
    var out = std.array_list.Managed(u8).init(allocator);
    out.append('\'') catch unreachable;
    for (value) |ch| {
        if (ch == '\'') {
            out.appendSlice("'\\''") catch unreachable;
        } else {
            out.append(ch) catch unreachable;
        }
    }
    out.append('\'') catch unreachable;
    return out.toOwnedSlice() catch unreachable;
}

fn addPythonScriptCommand(
    b: *std.Build,
    host_is_windows: bool,
    python_override: ?[]const u8,
    config_python_exe: ?[]const u8,
    script_args: []const []const u8,
) *std.Build.Step.Run {
    if (host_is_windows) {
        var ps_args = std.array_list.Managed(u8).init(b.allocator);
        for (script_args, 0..) |arg, i| {
            if (i > 0) ps_args.appendSlice(", ") catch unreachable;
            ps_args.appendSlice(psSingleQuote(b.allocator, arg)) catch unreachable;
        }
        const cli_py = psSingleQuote(b.allocator, python_override orelse "");
        const cfg_py = psSingleQuote(b.allocator, config_python_exe orelse "");
        return b.addSystemCommand(&.{
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-Command",
            b.fmt(
                "& {{ " ++
                    "$ErrorActionPreference = 'Stop'; " ++
                    "$pyExe = ''; " ++
                    "$pyPrefix = @(); " ++
                    "$cliPy = {s}; " ++
                    "$cfgPy = {s}; " ++
                    "if ($cliPy) {{ $pyExe = $cliPy }} " ++
                    "elseif ($env:PYTHON_EXE) {{ $pyExe = $env:PYTHON_EXE }} " ++
                    "elseif ($cfgPy) {{ $pyExe = $cfgPy }} " ++
                    "else {{ " ++
                    "  $cand = Get-Command python3, python -ErrorAction SilentlyContinue | Where-Object {{ $_.Source -notlike '*WindowsApps*' }} | Select-Object -First 1; " ++
                    "  if ($cand) {{ $pyExe = $cand.Source }} " ++
                    "  else {{ " ++
                    "    $pyLauncher = Get-Command py -ErrorAction SilentlyContinue | Select-Object -First 1; " ++
                    "    if ($pyLauncher) {{ $pyExe = $pyLauncher.Source; $pyPrefix = @('-3') }} " ++
                    "  }} " ++
                    "}}; " ++
                    "if (-not $pyExe) {{ throw 'Python 3 not found. Install Python 3, set PYTHON_EXE (env or build.env), or pass -Dpython=<path>.' }}; " ++
                    "$scriptArgs = @({s}); " ++
                    "& $pyExe @pyPrefix @scriptArgs; " ++
                    "exit $LASTEXITCODE " ++
                "}}",
                .{ cli_py, cfg_py, ps_args.items },
            ),
        });
    }

    var sh_args = std.array_list.Managed(u8).init(b.allocator);
    for (script_args) |arg| {
        sh_args.append(' ') catch unreachable;
        sh_args.appendSlice(shSingleQuote(b.allocator, arg)) catch unreachable;
    }
    const cli_py = shSingleQuote(b.allocator, python_override orelse "");
    const cfg_py = shSingleQuote(b.allocator, config_python_exe orelse "");
    return b.addSystemCommand(&.{
        "sh",
        "-c",
        b.fmt(
            "set -eu; " ++
                "py_cli={s}; py_cfg={s}; " ++
                "if [ -n \"$py_cli\" ]; then py=\"$py_cli\"; " ++
                "elif [ -n \"${{PYTHON_EXE:-}}\" ]; then py=\"$PYTHON_EXE\"; " ++
                "elif [ -n \"$py_cfg\" ]; then py=\"$py_cfg\"; " ++
                "elif command -v python3 >/dev/null 2>&1; then py=\"python3\"; " ++
                "elif command -v python >/dev/null 2>&1; then py=\"python\"; " ++
                "else echo 'Python 3 not found. Install Python 3, set PYTHON_EXE (env or build.env), or pass -Dpython=<path>.' >&2; exit 1; fi; " ++
                "exec \"$py\"{s}",
            .{ cli_py, cfg_py, sh_args.items },
        ),
    });
}

fn addPythonScriptCommandWithTailArgs(
    b: *std.Build,
    host_is_windows: bool,
    python_override: ?[]const u8,
    config_python_exe: ?[]const u8,
    script_args: []const []const u8,
) *std.Build.Step.Run {
    if (host_is_windows) {
        var ps_args = std.array_list.Managed(u8).init(b.allocator);
        for (script_args, 0..) |arg, i| {
            if (i > 0) ps_args.appendSlice(", ") catch unreachable;
            ps_args.appendSlice(psSingleQuote(b.allocator, arg)) catch unreachable;
        }
        const cli_py = psSingleQuote(b.allocator, python_override orelse "");
        const cfg_py = psSingleQuote(b.allocator, config_python_exe orelse "");
        const wf = b.addWriteFiles();
        const ps1 = wf.add("dong_run_py.ps1", b.fmt(
            "param([Parameter(ValueFromRemainingArguments=$true)][string[]]$tail)\n" ++
                "$ErrorActionPreference = 'Stop'\n" ++
                "$pyExe = ''\n" ++
                "$pyPrefix = @()\n" ++
                "$cliPy = {s}\n" ++
                "$cfgPy = {s}\n" ++
                "if ($cliPy) {{ $pyExe = $cliPy }}\n" ++
                "elseif ($env:PYTHON_EXE) {{ $pyExe = $env:PYTHON_EXE }}\n" ++
                "elseif ($cfgPy) {{ $pyExe = $cfgPy }}\n" ++
                "else {{\n" ++
                "  $cand = Get-Command python3, python -ErrorAction SilentlyContinue | Where-Object {{ $_.Source -notlike '*WindowsApps*' }} | Select-Object -First 1\n" ++
                "  if ($cand) {{ $pyExe = $cand.Source }}\n" ++
                "  else {{\n" ++
                "    $pyLauncher = Get-Command py -ErrorAction SilentlyContinue | Select-Object -First 1\n" ++
                "    if ($pyLauncher) {{ $pyExe = $pyLauncher.Source; $pyPrefix = @('-3') }}\n" ++
                "  }}\n" ++
                "}}\n" ++
                "if (-not $pyExe) {{ throw 'Python 3 not found. Install Python 3, set PYTHON_EXE (env or build.env), or pass -Dpython=<path>.' }}\n" ++
                "$scriptArgs = @({s}) + $tail\n" ++
                "& $pyExe @pyPrefix @scriptArgs\n" ++
                "exit $LASTEXITCODE\n",
            .{ cli_py, cfg_py, ps_args.items },
        ));
        const cmd = b.addSystemCommand(&.{
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-File",
        });
        cmd.addFileArg(ps1);
        return cmd;
    }

    var sh_args = std.array_list.Managed(u8).init(b.allocator);
    for (script_args) |arg| {
        sh_args.append(' ') catch unreachable;
        sh_args.appendSlice(shSingleQuote(b.allocator, arg)) catch unreachable;
    }
    const cli_py = shSingleQuote(b.allocator, python_override orelse "");
    const cfg_py = shSingleQuote(b.allocator, config_python_exe orelse "");
    return b.addSystemCommand(&.{
        "sh",
        "-c",
        b.fmt(
            "set -eu; " ++
                "py_cli={s}; py_cfg={s}; " ++
                "if [ -n \"$py_cli\" ]; then py=\"$py_cli\"; " ++
                "elif [ -n \"${{PYTHON_EXE:-}}\" ]; then py=\"$PYTHON_EXE\"; " ++
                "elif [ -n \"$py_cfg\" ]; then py=\"$py_cfg\"; " ++
                "elif command -v python3 >/dev/null 2>&1; then py=\"python3\"; " ++
                "elif command -v python >/dev/null 2>&1; then py=\"python\"; " ++
                "else echo 'Python 3 not found. Install Python 3, set PYTHON_EXE (env or build.env), or pass -Dpython=<path>.' >&2; exit 1; fi; " ++
                "exec \"$py\"{s} \"$@\"",
            .{ cli_py, cfg_py, sh_args.items },
        ),
        "_",
    });
}

// =============================================================================
// tsfg Binary SDK Auto-download
// =============================================================================
const TsfgSdkStamp = struct {
    version: []const u8,
    platform: ?[]const u8 = null,
};

fn tsfgStampMatches(
    allocator: std.mem.Allocator,
    io: Io,
    stamp_path: []const u8,
    expected_version: []const u8,
    expected_platform: ?[]const u8,
) bool {
    const contents = IoDir.cwd().readFileAlloc(io, stamp_path, allocator, .unlimited) catch return false;
    defer allocator.free(contents);

    const parsed = std.json.parseFromSlice(TsfgSdkStamp, allocator, contents, .{
        .ignore_unknown_fields = true,
    }) catch return false;
    defer parsed.deinit();

    if (!std.mem.eql(u8, parsed.value.version, expected_version)) {
        return false;
    }
    if (expected_platform) |exp_plat| {
        if (parsed.value.platform) |actual_plat| {
            if (!std.mem.eql(u8, actual_plat, exp_plat)) {
                return false;
            }
        }
    }
    return true;
}

fn makeTsfgSdkDownloadCmd(
    b: *std.Build,
    host_is_windows: bool,
    python_override: ?[]const u8,
    config_python_exe: ?[]const u8,
    version: []const u8,
    sdk_dir: []const u8,
    with_runtime_targets: bool,
    with_aot_toolchain: bool,
) *std.Build.Step.Run {
    var args = std.array_list.Managed([]const u8).init(b.allocator);
    args.appendSlice(&.{
        "scripts/download_tsfg_sdk.py",
        "--version",
        version,
        "--output",
        sdk_dir,
    }) catch unreachable;
    if (with_aot_toolchain) {
        args.append("--with-aot-toolchain") catch unreachable;
    }
    if (with_runtime_targets) {
        args.append("--with-runtime-targets") catch unreachable;
    }
    return addPythonScriptCommand(b, host_is_windows, python_override, config_python_exe, args.items);
}

const TsfgRuntimeLibInfo = struct {
    dir: []const u8,
    lib_file: []const u8,
    needs_runtime_targets: bool,
};

fn resolveTsfgRuntimeTargetId(
    target: std.Build.ResolvedTarget,
    platform: PlatformInfo,
    web_threading: WebThreading,
) ?[]const u8 {
    const cpu_arch = target.result.cpu.arch;
    if (platform.is_wasm) {
        return if (web_threading == .shared) "wasm32-web-shared" else "wasm32-web-single";
    }
    if (platform.is_android and cpu_arch == .aarch64) return "android-arm64";
    if (platform.is_ios and cpu_arch == .aarch64) {
        return if (target.result.abi == .simulator) "ios-arm64-sim" else "ios-arm64";
    }
    if (platform.is_ohos and cpu_arch == .aarch64) return "ohos-arm64";
    if (platform.is_macos and cpu_arch == .aarch64) return "macos-arm64";
    if (platform.is_linux and target.result.abi.isGnu() and cpu_arch == .aarch64) return "linux-arm64";
    if (platform.is_linux and target.result.abi.isGnu() and cpu_arch == .x86_64) return "linux-x64";
    return null;
}

fn resolveTsfgRuntimeLibDir(
    b: *std.Build,
    io: Io,
    tsfg_sdk_dir: []const u8,
    target: std.Build.ResolvedTarget,
    platform: PlatformInfo,
    web_threading: WebThreading,
) TsfgRuntimeLibInfo {
    const lib_name = if (platform.is_windows) "tsfg_runtime.lib" else "libtsfg_runtime.a";
    if (platform.is_native and !platform.is_wasm) {
        const dir = b.fmt("{s}/lib", .{tsfg_sdk_dir});
        return .{
            .dir = dir,
            .lib_file = b.fmt("{s}/{s}", .{ dir, lib_name }),
            .needs_runtime_targets = false,
        };
    }

    if (resolveTsfgRuntimeTargetId(target, platform, web_threading)) |rt_id| {
        const primary_dir = b.fmt("{s}/runtime-targets/lib/{s}", .{ tsfg_sdk_dir, rt_id });
        const fallback_dir = b.fmt("{s}/lib/{s}", .{ tsfg_sdk_dir, rt_id });
        const primary_file = b.fmt("{s}/{s}", .{ primary_dir, lib_name });
        const fallback_file = b.fmt("{s}/{s}", .{ fallback_dir, lib_name });
        if (!fileExists(io, primary_file) and fileExists(io, fallback_file)) {
            return .{
                .dir = fallback_dir,
                .lib_file = fallback_file,
                .needs_runtime_targets = false,
            };
        }
        return .{
            .dir = primary_dir,
            .lib_file = primary_file,
            .needs_runtime_targets = true,
        };
    }

    // Cross-target without a prebuilt runtime-targets entry: point at target-scoped path rather
    // than silently packaging the host-architecture archive.
    const cross_dir = b.fmt("{s}/runtime-targets/lib/{s}", .{ tsfg_sdk_dir, platform.target_triple });
    return .{
        .dir = cross_dir,
        .lib_file = b.fmt("{s}/{s}", .{ cross_dir, lib_name }),
        .needs_runtime_targets = false,
    };
}

fn ensureTsfgSdk(
    b: *std.Build,
    host_is_windows: bool,
    platform: PlatformInfo,
    config: *BuildConfig,
    python_override: ?[]const u8,
    sdk_dir: []const u8,
    need_runtime_targets: bool,
    need_aot_toolchain: bool,
    target_lib_file: []const u8,
) ?*std.Build.Step {
    const io = b.graph.io;
    const header_path = b.fmt("{s}/include/tsfg_runtime.h", .{sdk_dir});
    const host_lib_path = if (host_is_windows)
        b.fmt("{s}/lib/tsfg_runtime.lib", .{sdk_dir})
    else
        b.fmt("{s}/lib/libtsfg_runtime.a", .{sdk_dir});

    if (config.tsfg_sdk_path != null) {
        if (fileExists(io, header_path) and fileExists(io, host_lib_path)) {
            std.debug.print("tsfg SDK (external) found at: {s}\n", .{sdk_dir});
        } else {
            std.debug.print("Warning: TSFG_SDK_PATH='{s}' missing include/tsfg_runtime.h or runtime static lib\n", .{sdk_dir});
        }
        return null;
    }

    const host_plat: ?[]const u8 = blk: {
        if (builtin.os.tag == .windows and builtin.cpu.arch == .x86_64) break :blk "windows-x64";
        if (builtin.os.tag == .linux and builtin.cpu.arch == .x86_64) break :blk "linux-x64";
        if (builtin.os.tag == .linux and builtin.cpu.arch == .aarch64) break :blk "linux-arm64";
        if (builtin.os.tag == .macos and builtin.cpu.arch == .aarch64) break :blk "macos-arm64";
        break :blk null;
    };

    if (host_plat == null) {
        std.debug.print("Note: unsupported prebuilt SDK host for target ({s}); ensure tsfg SDK is unpacked at {s}\n", .{ platform.target_triple, sdk_dir });
        return null;
    }

    const stamp_path = b.fmt("{s}/.installed.stamp", .{sdk_dir});
    const base_ok = fileExists(io, header_path) and fileExists(io, host_lib_path) and
        tsfgStampMatches(b.allocator, io, stamp_path, config.tsfg_sdk_version, host_plat);

    const aot_ok = if (need_aot_toolchain) blk: {
        const sdk_parent = std.fs.path.dirname(sdk_dir) orelse ".";
        const aot_stamp = b.fmt("{s}/tsfg-aot-toolchain-{s}/.installed.stamp", .{ sdk_parent, host_plat.? });
        break :blk tsfgStampMatches(b.allocator, io, aot_stamp, config.tsfg_sdk_version, host_plat);
    } else true;

    const rt_ok = if (need_runtime_targets) blk: {
        const rt_stamp = b.fmt("{s}/runtime-targets/.installed.stamp", .{sdk_dir});
        const target_present = target_lib_file.len == 0 or fileExists(io, target_lib_file);
        break :blk target_present and tsfgStampMatches(b.allocator, io, rt_stamp, config.tsfg_sdk_version, "multi");
    } else true;

    if (base_ok and aot_ok and rt_ok) {
        std.debug.print("tsfg SDK {s} found at: {s}\n", .{ config.tsfg_sdk_version, sdk_dir });
        return null;
    }

    std.debug.print(
        "tsfg SDK missing or incomplete at {s} (version={s}, aot={}, runtimeTargets={}), syncing...\n",
        .{ sdk_dir, config.tsfg_sdk_version, need_aot_toolchain, need_runtime_targets },
    );
    const download_cmd = makeTsfgSdkDownloadCmd(
        b,
        host_is_windows,
        python_override,
        config.python_exe,
        config.tsfg_sdk_version,
        sdk_dir,
        need_runtime_targets,
        need_aot_toolchain,
    );
    return &download_cmd.step;
}

// =============================================================================
// tsfg C++ Host Bindings Generator (`zig build tsfg-bindgen`)
// =============================================================================
fn makeTsfgBindgenCmd(
    b: *std.Build,
    host_is_windows: bool,
    tsfg_sdk_dir: []const u8,
    tsfg_sdk_step: ?*std.Build.Step,
) *std.Build.Step.Run {
    const tsfgc_rel = if (host_is_windows)
        b.fmt("{s}/bin/tsfgc.exe", .{tsfg_sdk_dir})
    else
        b.fmt("{s}/bin/tsfgc", .{tsfg_sdk_dir});
    const tsfgc_path = if (std.fs.path.isAbsolute(tsfg_sdk_dir))
        tsfgc_rel
    else
        b.pathFromRoot(tsfgc_rel);

    const cmd = b.addSystemCommand(&.{
        tsfgc_path,
        "bindgen",
        "--lang",
        "cpp",
        "--input",
        "packages/dong-ui/src/host.ts",
        "--input",
        "packages/dong-ui/src/events.ts",
        "--output",
        "src/script/tsfg_host_bindings_gen.hpp",
        "--namespace",
        "dong::script::gen",
        "--class",
        "DongHostBindings",
        "--exports",
        "--exports-class",
        "DongScriptExports",
        "--exports-prefix",
        "__dong_",
    });
    if (tsfg_sdk_step) |step| {
        cmd.step.dependOn(step);
    }
    return cmd;
}

// =============================================================================
// tsfg UI Package & Example Compilation (`zig build tsfg-ui`)
// =============================================================================
fn buildTsfgUi(
    b: *std.Build,
    host_is_windows: bool,
    python_override: ?[]const u8,
    config_python_exe: ?[]const u8,
    tsfg_sdk_dir: []const u8,
    tsfg_sdk_step: ?*std.Build.Step,
    install_prefix: []const u8,
    tsfg_aot: bool,
    tsfg_aot_profile: TsfgAotProfile,
) *std.Build.Step.Run {
    const tsfgc_path = if (host_is_windows)
        b.fmt("{s}/bin/tsfgc.exe", .{tsfg_sdk_dir})
    else
        b.fmt("{s}/bin/tsfgc", .{tsfg_sdk_dir});

    var args = std.array_list.Managed([]const u8).init(b.allocator);
    args.appendSlice(&.{
        "packages/dong-ui/tools/compile_tsfg_apps.py",
        "--tsfgc",
        tsfgc_path,
        "--out-prefix",
        install_prefix,
    }) catch unreachable;
    if (tsfg_aot) {
        const host_aot_mode: []const u8 = if (host_is_windows)
            "hot-dll"
        else if (builtin.os.tag == .macos)
            "hot-dylib"
        else
            "hot-so";
        args.appendSlice(&.{
            "--aot",
            "--mode",
            host_aot_mode,
            "--aot-profile",
            tsfgAotProfileToArg(tsfg_aot_profile),
        }) catch unreachable;
    }

    const cmd = addPythonScriptCommand(b, host_is_windows, python_override, config_python_exe, args.items);
    if (tsfg_sdk_step) |step| {
        cmd.step.dependOn(step);
    }
    return cmd;
}

// =============================================================================
// WebAssembly Single-`.wasm` Reactor Pipeline (`zig build web`)
// =============================================================================
fn sanitizeStaticSlugZig(allocator: std.mem.Allocator, raw: []const u8) []const u8 {
    var out = std.array_list.Managed(u8).init(allocator);
    if (raw.len == 0 or (raw[0] >= '0' and raw[0] <= '9')) {
        out.appendSlice("m_") catch unreachable;
    }
    for (raw) |c| {
        if ((c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z') or (c >= '0' and c <= '9') or c == '_') {
            out.append(c) catch unreachable;
        } else {
            out.append('_') catch unreachable;
        }
    }
    return out.toOwnedSlice() catch unreachable;
}

fn addWebBuildStep(
    b: *std.Build,
    optimize: std.builtin.OptimizeMode,
    host_is_windows: bool,
    install_prefix: []const u8,
    config: *const BuildConfig,
    options: BuildOptions,
    tsfg_sdk_dir: []const u8,
    tsfg_sdk_step: ?*std.Build.Step,
    tsfg_bindgen_auto_step: ?*std.Build.Step,
) void {
    const io = b.graph.io;
    const threading_str: []const u8 = if (options.web_threading == .shared) "shared" else "single";
    const web_features = switch (options.web_threading) {
        .single => std.Target.wasm.featureSet(&.{
            .simd128,
            .bulk_memory,
            .sign_ext,
            .nontrapping_fptoint,
            .mutable_globals,
        }),
        .shared => std.Target.wasm.featureSet(&.{
            .simd128,
            .bulk_memory,
            .sign_ext,
            .nontrapping_fptoint,
            .mutable_globals,
            .atomics,
        }),
    };
    const web_target = b.resolveTargetQuery(.{
        .cpu_arch = .wasm32,
        .os_tag = .wasi,
        .cpu_model = .{ .explicit = &std.Target.wasm.cpu.mvp },
        .cpu_features_add = web_features,
    });
    const web_optimize: std.builtin.OptimizeMode = if (optimize == .Debug and !options.web_debug)
        .ReleaseSmall
    else
        optimize;
    const web_platform = getPlatformInfo(b, web_target);
    const disable_msdf = !options.web_msdf;

    const web_rt_info = resolveTsfgRuntimeLibDir(b, io, tsfg_sdk_dir, web_target, web_platform, options.web_threading);
    const web_tsfg_lib_rel = web_rt_info.lib_file;
    const web_rt_stamp = b.fmt("{s}/runtime-targets/.installed.stamp", .{tsfg_sdk_dir});
    const web_rt_ready = fileExists(io, web_tsfg_lib_rel) and
        (config.tsfg_sdk_path != null or tsfgStampMatches(b.allocator, io, web_rt_stamp, config.tsfg_sdk_version, "multi"));
    const web_rt_step: ?*std.Build.Step = if (!web_rt_ready and config.tsfg_sdk_path == null) blk: {
        const dl_rt = makeTsfgSdkDownloadCmd(
            b,
            host_is_windows,
            options.python_exe,
            config.python_exe,
            config.tsfg_sdk_version,
            tsfg_sdk_dir,
            true,
            options.tsfg_aot or (options.web_static_apps != null),
        );
        if (tsfg_sdk_step) |step| {
            dl_rt.step.dependOn(step);
        }
        break :blk &dl_rt.step;
    } else tsfg_sdk_step;

    const web_lexbor = createLexborLib(b, web_target, web_optimize, web_platform);
    const web_yoga = createYogaLib(b, web_target, web_optimize);
    const web_freetype = createFreeTypeLib(b, web_target, web_optimize, web_platform);
    const web_harfbuzz = createHarfBuzzLib(b, web_target, web_optimize, web_platform);
    const web_msdfgen: ?*std.Build.Step.Compile = if (options.web_msdf)
        createMsdfgenLib(b, web_target, web_optimize, web_platform)
    else
        null;
    const web_dong_core = createDongCoreLib(
        b,
        web_target,
        web_optimize,
        web_platform,
        .none,
        disable_msdf,
        tsfg_sdk_dir,
        web_rt_info.dir,
        web_rt_step,
        tsfg_bindgen_auto_step,
    );

    const web_exe = b.addExecutable(.{
        .name = "dong",
        .root_module = createRootModule(b, web_target, web_optimize),
    });
    web_exe.wasi_exec_model = .reactor;
    // Do NOT enable rdynamic (--export-dynamic): explicit export_symbol_names + DONG_WEB_EXPORT
    // attributes let wasm-ld --gc-sections dead-strip unused FreeType/Yoga/tsfg/C++ symbols
    // (including FT_New_Face -> fopen -> wasi path_open) and dramatically shrink dong.wasm.br.
    web_exe.rdynamic = false;
    web_exe.export_memory = true;
    web_exe.export_table = true;
    web_exe.link_gc_sections = true;
    // Use a 2 MiB Wasm stack (instead of Zig's 16 MiB default) so mobile browsers and
    // WeChat/Douyin minigames start with compact linear memory while staying safe for deep DOM recursion.
    web_exe.stack_size = 2 * 1024 * 1024;
    // Keep debug sections on the intermediate reactor output so llvm-objcopy can split
    // detached DWARF into `zig-out/web/dong.wasm.debug` before stripping `dong.wasm`.
    web_exe.root_module.strip = false;
    if (options.web_threading == .shared) {
        web_exe.shared_memory = true;
        web_exe.import_memory = true;
        web_exe.initial_memory = 16 * 1024 * 1024;
        web_exe.max_memory = 256 * 1024 * 1024;
    }

    // Export direct C ABI DrawList/font entrypoints from libdong_core.a + tsfg_web_* runtime exports
    // alongside the 31 __attribute__((export_name("dong_web_*"))) exports in dong_web_exports.cpp.
    web_exe.root_module.export_symbol_names = if (options.web_threading == .shared) &.{
        "dong_drawlist_get_commands",
        "dong_engine_get_drawlist_texture_info",
        "dong_engine_get_drawlist_font_path",
        "dong_engine_rasterize_glyph_bitmap",
        "dong_font_register_memory",
        "dong_engine_invalidate_commands",
        "tsfg_web_abi_version",
        "tsfg_web_threading_mode",
        "tsfg_web_init_host_capabilities",
        "tsfg_web_worker_init",
        "tsfg_web_worker_invoke",
        "tsfg_web_alloc",
        "tsfg_web_free",
        "tsfg_web_ecs_run_wave",
    } else &.{
        "dong_drawlist_get_commands",
        "dong_engine_get_drawlist_texture_info",
        "dong_engine_get_drawlist_font_path",
        "dong_engine_rasterize_glyph_bitmap",
        "dong_font_register_memory",
        "dong_engine_invalidate_commands",
        "tsfg_web_abi_version",
        "tsfg_web_threading_mode",
        "tsfg_web_init_host_capabilities",
    };

    const web_cxx_flags: []const []const u8 = if (disable_msdf) &.{
        "-std=c++20",
        "-DDONG_STATIC",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
        "-DDONG_DISABLE_MSDF=1",
    } else &.{
        "-std=c++20",
        "-DDONG_STATIC",
        "-fno-exceptions",
        "-fno-rtti",
        "-fvisibility=hidden",
        "-fvisibility-inlines-hidden",
        "-ffunction-sections",
        "-fdata-sections",
        "-DFT_CONFIG_STANDARD_LIBRARY_H=<ft_wasm_stdlib.h>",
    };

    web_exe.root_module.addCSourceFile(.{
        .file = b.path("src/web/dong_web_exports.cpp"),
        .flags = web_cxx_flags,
    });

    web_exe.root_module.addIncludePath(b.path("include"));
    web_exe.root_module.addIncludePath(b.path("src"));
    web_exe.root_module.addIncludePath(b.path("src/script"));
    web_exe.root_module.addIncludePath(b.path("src/web/ft_wasm_config"));
    const tsfg_inc_path = b.fmt("{s}/include", .{tsfg_sdk_dir});
    if (std.fs.path.isAbsolute(tsfg_sdk_dir)) {
        web_exe.root_module.addIncludePath(.{ .cwd_relative = tsfg_inc_path });
    } else {
        web_exe.root_module.addIncludePath(b.path(tsfg_inc_path));
    }
    web_exe.root_module.addIncludePath(b.path("third_party/lexbor/source"));
    web_exe.root_module.addIncludePath(b.path("third_party/yoga"));
    web_exe.root_module.addIncludePath(b.path("third_party/freetype/include"));
    if (fileExists(io, "third_party/harfbuzz/src/harfbuzz.cc")) {
        web_exe.root_module.addIncludePath(b.path("third_party/harfbuzz/src"));
    } else {
        web_exe.root_module.addIncludePath(b.path("zig-out/harfbuzz/include/harfbuzz"));
        web_exe.root_module.addIncludePath(b.path("zig-out/harfbuzz/include"));
    }
    web_exe.root_module.addCMacro("DONG_BACKEND_NONE", "1");
    if (disable_msdf) {
        web_exe.root_module.addCMacro("DONG_DISABLE_MSDF", "1");
    }

    // Optional static multi-module AOT `.o` + generated registry linking (`-Dtsfg-aot=true` or `-Dweb-static-apps=...`)
    const static_apps_csv: ?[]const u8 = blk: {
        if (options.web_static_apps) |csv| {
            const trimmed = std.mem.trim(u8, csv, " \t");
            if (trimmed.len > 0) break :blk trimmed;
        }
        if (options.tsfg_aot) {
            break :blk "counter,rpg_hud,test_mixed_tier_tpak";
        }
        break :blk null;
    };

    if (static_apps_csv) |csv| {
        var dedup_tokens = std.array_list.Managed([]const u8).init(b.allocator);
        var dedup_slugs = std.array_list.Managed([]const u8).init(b.allocator);
        var slug_iter = std.mem.splitScalar(u8, csv, ',');
        while (slug_iter.next()) |raw_tok| {
            const tok = std.mem.trim(u8, raw_tok, " \t");
            if (tok.len == 0) continue;
            const slug = sanitizeStaticSlugZig(b.allocator, tok);
            var dup = false;
            for (dedup_slugs.items) |existing| {
                if (std.mem.eql(u8, existing, slug)) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;
            dedup_tokens.append(tok) catch unreachable;
            dedup_slugs.append(slug) catch unreachable;
        }

        if (dedup_slugs.items.len > 0) {
            const dedup_csv = std.mem.join(b.allocator, ",", dedup_tokens.items) catch unreachable;
            const tsfgc_path = if (host_is_windows)
                b.fmt("{s}/bin/tsfgc.exe", .{tsfg_sdk_dir})
            else
                b.fmt("{s}/bin/tsfgc", .{tsfg_sdk_dir});
            const static_out_dir = b.fmt("{s}/web/static-aot", .{install_prefix});

            const static_aot_cmd = addPythonScriptCommandWithTailArgs(
                b,
                host_is_windows,
                options.python_exe,
                config.python_exe,
                &.{
                    "packages/dong-ui/tools/compile_tsfg_apps.py",
                    "--tsfgc",
                    tsfgc_path,
                    "--out-prefix",
                    install_prefix,
                    "--target",
                    "wasm32-web",
                    "--web-threading",
                    threading_str,
                    "--static-aot",
                    "--aot-profile",
                    tsfgAotProfileToArg(options.tsfg_aot_profile),
                    "--static-out-dir",
                    static_out_dir,
                    "--only",
                    dedup_csv,
                },
            );
            // Disable Zig Step.Run caching because TypeScript sources, @dong/ui, and tsfgc
            // are resolved by compile_tsfg_apps.py (tsfgc maintains its own .tsfg-cache).
            static_aot_cmd.has_side_effects = true;
            if (web_rt_step) |step| {
                static_aot_cmd.step.dependOn(step);
            }

            static_aot_cmd.addArg("--static-gen-cpp");
            const gen_cpp_path = static_aot_cmd.addOutputFileArg("tsfg_static_modules_gen.cpp");
            web_exe.root_module.addCSourceFile(.{
                .file = gen_cpp_path,
                .flags = web_cxx_flags,
            });

            for (dedup_slugs.items) |slug| {
                static_aot_cmd.addArg("--static-obj-out");
                const obj_path = static_aot_cmd.addPrefixedOutputFileArg(
                    b.fmt("{s}=", .{slug}),
                    b.fmt("{s}.o", .{slug}),
                );
                web_exe.root_module.addObjectFile(obj_path);
            }
        }
    }

    // Link static archives in dependency order: dong_core -> tsfg_runtime -> harfbuzz -> [msdfgen] -> lexbor -> yoga -> freetype.
    web_exe.root_module.linkLibrary(web_dong_core);
    if (std.fs.path.isAbsolute(tsfg_sdk_dir)) {
        web_exe.root_module.addObjectFile(.{ .cwd_relative = web_tsfg_lib_rel });
    } else {
        web_exe.root_module.addObjectFile(b.path(web_tsfg_lib_rel));
    }
    web_exe.root_module.linkLibrary(web_harfbuzz);
    if (web_msdfgen) |m| {
        web_exe.root_module.linkLibrary(m);
    }
    web_exe.root_module.linkLibrary(web_lexbor);
    web_exe.root_module.linkLibrary(web_yoga);
    web_exe.root_module.linkLibrary(web_freetype);
    linkLibCpp(web_exe);
    linkLibC(web_exe);

    if (web_rt_step) |step| {
        web_exe.step.dependOn(step);
    }
    if (tsfg_bindgen_auto_step) |step| {
        web_exe.step.dependOn(step);
    }

    // Post-link: split detached debug info (`dong.wasm.debug`), strip `dong.wasm`,
    // and emit deterministic RFC 7932 Brotli q11 (`dong.wasm.br`) under `<install_prefix>/web/`.
    const web_out_dir = b.fmt("{s}/web", .{install_prefix});
    const post_link_cmd = if (host_is_windows) blk: {
        const wf = b.addWriteFiles();
        const ps1 = wf.add("dong_web_postlink.ps1", b.fmt(
            "param([string]$inWasm)\n" ++
                "$ErrorActionPreference = 'Stop'\n" ++
                "$outDir = {s}\n" ++
                "$sdkDir = {s}\n" ++
                "New-Item -ItemType Directory -Force -Path $outDir | Out-Null\n" ++
                "$wasmOut = Join-Path $outDir 'dong.wasm'\n" ++
                "$dbgOut = Join-Path $outDir 'dong.wasm.debug'\n" ++
                "$brOut = Join-Path $outDir 'dong.wasm.br'\n" ++
                "$objcopy = $null\n" ++
                "$cands = @(\n" ++
                "  (Join-Path (Split-Path $sdkDir -Parent) 'tsfg-aot-toolchain-windows-x64\\toolchain\\llvm\\bin\\llvm-objcopy.exe'),\n" ++
                "  (Join-Path $sdkDir 'toolchain\\llvm\\bin\\llvm-objcopy.exe'),\n" ++
                "  (Join-Path $env:USERPROFILE '.cache\\tsfg-tools\\llvm\\bin\\llvm-objcopy.exe')\n" ++
                ")\n" ++
                "foreach ($c in $cands) {{ if (Test-Path -LiteralPath $c) {{ $objcopy = $c; break }} }}\n" ++
                "if (-not $objcopy) {{ $cmdObj = Get-Command llvm-objcopy -ErrorAction SilentlyContinue; if ($cmdObj) {{ $objcopy = $cmdObj.Source }} }}\n" ++
                "if ($objcopy) {{\n" ++
                "  & $objcopy --only-keep-debug $inWasm $dbgOut\n" ++
                "  if ($LASTEXITCODE -ne 0) {{ exit $LASTEXITCODE }}\n" ++
                "  & $objcopy --strip-debug $inWasm $wasmOut\n" ++
                "  if ($LASTEXITCODE -ne 0) {{ exit $LASTEXITCODE }}\n" ++
                "}} else {{\n" ++
                "  Remove-Item -Force -ErrorAction SilentlyContinue -LiteralPath $dbgOut\n" ++
                "  Copy-Item -Force -LiteralPath $inWasm $wasmOut\n" ++
                "}}\n" ++
                "$nodeExe = $env:NODE_EXE\n" ++
                "if (-not $nodeExe) {{ $cNode = Join-Path $env:USERPROFILE '.cache\\tsfg-tools\\node\\node.exe'; if (Test-Path -LiteralPath $cNode) {{ $nodeExe = $cNode }} }}\n" ++
                "if (-not $nodeExe) {{ $cmdNode = Get-Command node -ErrorAction SilentlyContinue; if ($cmdNode) {{ $nodeExe = $cmdNode.Source }} }}\n" ++
                "if ($nodeExe) {{\n" ++
                "  & $nodeExe -e \"const fs=require('fs'),z=require('zlib');const b=fs.readFileSync(process.argv[1]);const br=z.brotliCompressSync(b,{{params:{{[z.constants.BROTLI_PARAM_MODE]:z.constants.BROTLI_MODE_GENERIC,[z.constants.BROTLI_PARAM_LGWIN]:22,[z.constants.BROTLI_PARAM_LGBLOCK]:0,[z.constants.BROTLI_PARAM_QUALITY]:11,[z.constants.BROTLI_PARAM_SIZE_HINT]:b.length}}}});fs.writeFileSync(process.argv[2],br);console.log('[dong-web] dong.wasm='+b.length+'B dong.wasm.br='+br.length+'B');\" $wasmOut $brOut\n" ++
                "  if ($LASTEXITCODE -ne 0) {{ exit $LASTEXITCODE }}\n" ++
                "}} else {{ Write-Warning '[dong-web] node not found; skipped dong.wasm.br compression' }}\n",
            .{
                psSingleQuote(b.allocator, web_out_dir),
                psSingleQuote(b.allocator, tsfg_sdk_dir),
            },
        ));
        const cmd = b.addSystemCommand(&.{
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-File",
        });
        cmd.addFileArg(ps1);
        cmd.addFileArg(web_exe.getEmittedBin());
        break :blk cmd;
    } else blk: {
        const host_objcopy_candidates: []const u8 = comptime blk_obj: {
            if (builtin.os.tag == .linux and builtin.cpu.arch == .aarch64) {
                break :blk_obj "  \"$sdk_parent/tsfg-aot-toolchain-linux-arm64/toolchain/llvm/bin/llvm-objcopy\" " ++
                    "  \"$sdk_parent/tsfg-aot-toolchain-linux-x64/toolchain/llvm/bin/llvm-objcopy\" " ++
                    "  \"$sdk_parent/tsfg-aot-toolchain-macos-arm64/toolchain/llvm/bin/llvm-objcopy\" ";
            } else if (builtin.os.tag == .macos and builtin.cpu.arch == .aarch64) {
                break :blk_obj "  \"$sdk_parent/tsfg-aot-toolchain-macos-arm64/toolchain/llvm/bin/llvm-objcopy\" " ++
                    "  \"$sdk_parent/tsfg-aot-toolchain-linux-arm64/toolchain/llvm/bin/llvm-objcopy\" " ++
                    "  \"$sdk_parent/tsfg-aot-toolchain-linux-x64/toolchain/llvm/bin/llvm-objcopy\" ";
            } else {
                break :blk_obj "  \"$sdk_parent/tsfg-aot-toolchain-linux-x64/toolchain/llvm/bin/llvm-objcopy\" " ++
                    "  \"$sdk_parent/tsfg-aot-toolchain-linux-arm64/toolchain/llvm/bin/llvm-objcopy\" " ++
                    "  \"$sdk_parent/tsfg-aot-toolchain-macos-arm64/toolchain/llvm/bin/llvm-objcopy\" ";
            }
        };
        const cmd = b.addSystemCommand(&.{
            "sh",
            "-c",
            b.fmt(
                "set -eu; " ++
                    "in_wasm=\"$1\"; out_dir={s}; sdk_dir={s}; " ++
                    "mkdir -p \"$out_dir\"; " ++
                    "wasm_out=\"$out_dir/dong.wasm\"; " ++
                    "dbg_out=\"$out_dir/dong.wasm.debug\"; " ++
                    "br_out=\"$out_dir/dong.wasm.br\"; " ++
                    "sdk_parent=\"$(dirname \"$sdk_dir\")\"; " ++
                    "objcopy=\"\"; " ++
                    "for c in " ++
                    host_objcopy_candidates ++
                    "  \"$sdk_dir/toolchain/llvm/bin/llvm-objcopy\" " ++
                    "  \"${{HOME:-}}/.cache/tsfg-tools/llvm/bin/llvm-objcopy\"; do " ++
                    "  if [ -x \"$c\" ]; then objcopy=\"$c\"; break; fi; " ++
                    "done; " ++
                    "if [ -z \"$objcopy\" ] && command -v llvm-objcopy >/dev/null 2>&1; then objcopy=\"$(command -v llvm-objcopy)\"; fi; " ++
                    "if [ -n \"$objcopy\" ]; then " ++
                    "  \"$objcopy\" --only-keep-debug \"$in_wasm\" \"$dbg_out\"; " ++
                    "  \"$objcopy\" --strip-debug \"$in_wasm\" \"$wasm_out\"; " ++
                    "else " ++
                    "  rm -f \"$dbg_out\"; " ++
                    "  cp -f \"$in_wasm\" \"$wasm_out\"; " ++
                    "  echo '[dong-web] Warning: llvm-objcopy not found; dong.wasm kept unstripped' >&2; " ++
                    "fi; " ++
                    "node_exe=\"${{NODE_EXE:-}}\"; " ++
                    "if [ -z \"$node_exe\" ] && [ -x \"${{HOME:-}}/.cache/tsfg-tools/node/bin/node\" ]; then node_exe=\"${{HOME:-}}/.cache/tsfg-tools/node/bin/node\"; fi; " ++
                    "if [ -z \"$node_exe\" ] && command -v node >/dev/null 2>&1; then node_exe=\"$(command -v node)\"; fi; " ++
                    "if [ -n \"$node_exe\" ]; then " ++
                    "  \"$node_exe\" -e 'const fs=require(\"fs\"),z=require(\"zlib\");const b=fs.readFileSync(process.argv[1]);const br=z.brotliCompressSync(b,{{params:{{[z.constants.BROTLI_PARAM_MODE]:z.constants.BROTLI_MODE_GENERIC,[z.constants.BROTLI_PARAM_LGWIN]:22,[z.constants.BROTLI_PARAM_LGBLOCK]:0,[z.constants.BROTLI_PARAM_QUALITY]:11,[z.constants.BROTLI_PARAM_SIZE_HINT]:b.length}}}});fs.writeFileSync(process.argv[2],br);const dbgSz=fs.existsSync(process.argv[3])?fs.statSync(process.argv[3]).size:0;console.log(\"[dong-web] dong.wasm=\"+b.length+\"B dong.wasm.br=\"+br.length+\"B dong.wasm.debug=\"+dbgSz+\"B\");' \"$wasm_out\" \"$br_out\" \"$dbg_out\"; " ++
                    "else " ++
                    "  echo '[dong-web] Warning: node not found; skipped dong.wasm.br Brotli q11 compression' >&2; " ++
                    "fi",
                .{
                    shSingleQuote(b.allocator, web_out_dir),
                    shSingleQuote(b.allocator, tsfg_sdk_dir),
                },
            ),
            "_",
        });
        cmd.addFileArg(web_exe.getEmittedBin());
        break :blk cmd;
    };

    const web_step = b.step(
        "web",
        "Build single-binary WebAssembly reactor (zig-out/web/dong.wasm, dong.wasm.debug, dong.wasm.br)",
    );
    web_step.dependOn(&post_link_cmd.step);
}
