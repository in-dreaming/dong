#!/usr/bin/env python3
"""Offline Slang shader precompiler for Dong's in-dreaming/gpu backend.

Compiles all `.slang` shaders under `dong/backends/gpu/shaders/` into:
  1. Target-specific binary cache layout:
       <out-dir>/<target>/<name>.slang-module
       <out-dir>/<target>/<name>.vs.<ext>
       <out-dir>/<target>/<name>.fs.<ext>
     consumed directly by `PipelineRegistry::tryLoadPrecompiledShader()`.
  2. Optional C++ embedded header (`--emit-header <path>`) defining
     `dong::gpu_backend::registerEmbeddedPrecompiledShaders()` for
     single-binary distribution with zero runtime Slang compilation.

Compatible with Python 3.6+ (no 3.7+ subprocess/typing syntax required).
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import platform
import shutil
import subprocess
import sys

# All graphics shaders under dong/backends/gpu/shaders/ share vsMain/fsMain entry points.
DEFAULT_SHADERS = [
    ("rect", "vsMain", "fsMain"),
    ("image", "vsMain", "fsMain"),
    ("text", "vsMain", "fsMain"),
    ("slug_text", "vsMain", "fsMain"),
    ("round_rect", "vsMain", "fsMain"),
    ("shadow", "vsMain", "fsMain"),
    ("gradient", "vsMain", "fsMain"),
    ("conic_gradient", "vsMain", "fsMain"),
    ("nineslice", "vsMain", "fsMain"),
    ("uber_quad_instanced", "vsMain", "fsMain"),
    ("video_yuv", "vsMain", "fsMain"),
    ("scene3d_textured", "vsMain", "fsMain"),
]

TARGET_SPECS = {
    "spirv": {
        "slang_target": "spirv",
        "ext": "spv",
        "enum": "GPU_SHADER_TARGET_SPIRV",
        "extra_flags": ["-force-glsl-scalar-layout", "-D__VULKAN__=1"],
        "ir_flags": ["-force-glsl-scalar-layout", "-D__VULKAN__=1"],
    },
    "dxil": {
        "slang_target": "dxil",
        "ext": "dxil",
        "enum": "GPU_SHADER_TARGET_DXIL",
        "extra_flags": ["-profile", "sm_6_0", "-force-glsl-scalar-layout", "-D__D3D12__=1"],
        "ir_flags": ["-force-glsl-scalar-layout", "-D__D3D12__=1"],
    },
    "msl": {
        "slang_target": "metal",
        "ext": "metal",
        "enum": "GPU_SHADER_TARGET_MSL",
        "extra_flags": ["-force-glsl-scalar-layout", "-D__METAL__=1"],
        "ir_flags": ["-force-glsl-scalar-layout", "-D__METAL__=1"],
    },
    "wgsl": {
        "slang_target": "wgsl",
        "ext": "wgsl",
        "enum": "GPU_SHADER_TARGET_WGSL",
        "extra_flags": ["-force-glsl-scalar-layout"],
        "ir_flags": ["-force-glsl-scalar-layout"],
    },
}


def default_targets_for_host():
    sys_name = platform.system().lower()
    if sys_name == "windows":
        return ["spirv", "dxil"]
    if sys_name == "darwin":
        return ["spirv", "msl"]
    return ["spirv"]


def find_slangc(explicit_path, dong_root):
    if explicit_path and os.path.isfile(explicit_path):
        return explicit_path

    env_path = os.environ.get("SLANGC")
    if env_path and os.path.isfile(env_path):
        return env_path

    exe = "slangc.exe" if os.name == "nt" else "slangc"
    candidates = [
        os.path.join(dong_root, "build-cmake-gpu", "_deps", "slang-src", "bin", exe),
        os.path.join(dong_root, "build", "_deps", "slang-src", "bin", exe),
        os.path.join(dong_root, "third_party", "gpu", "build", "_deps", "slang-src", "bin", exe),
        os.path.join(dong_root, "third_party", "gpu", "modules", "3rd", "slang", "bin", exe),
    ]
    for cand in candidates:
        if os.path.isfile(cand):
            return cand

    which_path = shutil.which("slangc")
    if which_path:
        return which_path

    return None


def is_up_to_date(src_path, dst_paths):
    src_mtime = os.path.getmtime(src_path)
    for dst in dst_paths:
        if not os.path.isfile(dst):
            return False
        if os.path.getmtime(dst) < src_mtime:
            return False
    return True


def run_cmd(cmd):
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    stdout_b, stderr_b = proc.communicate()
    if proc.returncode != 0:
        msg = (stderr_b or stdout_b or b"").decode("utf-8", errors="replace").strip()
        raise RuntimeError("Command failed (%d): %s\n%s" % (proc.returncode, " ".join(cmd), msg))


def compile_shader_for_target(slangc, src_path, name, vs_entry, fs_entry, target_name, out_dir, force):
    spec = TARGET_SPECS[target_name]
    target_dir = os.path.join(out_dir, target_name)
    os.makedirs(target_dir, exist_ok=True)

    ir_path = os.path.join(target_dir, "%s.slang-module" % name)
    vs_path = os.path.join(target_dir, "%s.vs.%s" % (name, spec["ext"]))
    fs_path = os.path.join(target_dir, "%s.fs.%s" % (name, spec["ext"]))

    if not force and is_up_to_date(src_path, [ir_path, vs_path, fs_path]):
        return (ir_path, vs_path, fs_path, False)

    # 1. Serialized Slang module IR (used by slang-rhi for reflection/layout with zero downstream compile)
    run_cmd([slangc, src_path] + spec["ir_flags"] + ["-o", ir_path])

    # 2. Vertex & Fragment backend entry point bytecode
    run_cmd(
        [slangc, src_path, "-target", spec["slang_target"]]
        + spec["extra_flags"]
        + ["-entry", vs_entry, "-stage", "vertex", "-o", vs_path]
    )
    run_cmd(
        [slangc, src_path, "-target", spec["slang_target"]]
        + spec["extra_flags"]
        + ["-entry", fs_entry, "-stage", "fragment", "-o", fs_path]
    )
    return (ir_path, vs_path, fs_path, True)


def format_c_array(symbol_name, data):
    lines = ["static const uint8_t %s[%d] = {" % (symbol_name, len(data))]
    row = []
    for idx, b in enumerate(data):
        row.append("0x%02x" % b)
        if len(row) == 16 or idx == len(data) - 1:
            lines.append("    " + ", ".join(row) + ",")
            row = []
    lines.append("};")
    return "\n".join(lines)


def emit_embedded_header(header_path, compiled_entries):
    parent = os.path.dirname(os.path.abspath(header_path))
    if parent:
        os.makedirs(parent, exist_ok=True)

    parts = [
        "// Auto-generated by dong/scripts/precompile_slang_shaders.py. Do not edit.",
        "#pragma once",
        "",
        '#include "gpu_pipeline_registry.hpp"',
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace dong::gpu_backend {",
        "#ifdef DONG_HAS_IN_DREAMING_GPU",
        "namespace precompiled_shaders {",
        "",
    ]

    table_rows = []
    for name, target_name, ir_path, vs_path, fs_path in compiled_entries:
        spec = TARGET_SPECS[target_name]
        prefix = "k_%s_%s" % (name, target_name)
        with open(ir_path, "rb") as f:
            ir_data = f.read()
        with open(vs_path, "rb") as f:
            vs_data = f.read()
        with open(fs_path, "rb") as f:
            fs_data = f.read()

        parts.append(format_c_array(prefix + "_ir", ir_data))
        parts.append(format_c_array(prefix + "_vs", vs_data))
        parts.append(format_c_array(prefix + "_fs", fs_data))
        parts.append("")
        table_rows.append(
            '    {"%s", %s, %s_ir, sizeof(%s_ir), %s_vs, sizeof(%s_vs), %s_fs, sizeof(%s_fs)},'
            % (name, spec["enum"], prefix, prefix, prefix, prefix, prefix, prefix)
        )

    if table_rows:
        parts.append("static const PrecompiledShaderEntry kEmbeddedShaders[] = {")
        parts.extend(table_rows)
        parts.append("};")
        parts.append("")
    parts.append("} // namespace precompiled_shaders")
    parts.append("")
    if table_rows:
        parts.append("inline void registerEmbeddedPrecompiledShaders() {")
        parts.append(
            "    PipelineRegistry::registerPrecompiledShaders("
            "precompiled_shaders::kEmbeddedShaders, "
            "sizeof(precompiled_shaders::kEmbeddedShaders) / sizeof(precompiled_shaders::kEmbeddedShaders[0]));"
        )
        parts.append("}")
    else:
        parts.append("inline void registerEmbeddedPrecompiledShaders() {}")
    parts.append("#else")
    parts.append("inline void registerEmbeddedPrecompiledShaders() {}")
    parts.append("#endif")
    parts.append("} // namespace dong::gpu_backend")
    parts.append("")

    content = "\n".join(parts)
    if os.path.isfile(header_path):
        with open(header_path, "r", encoding="utf-8") as f:
            if f.read() == content:
                return False
    with open(header_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(content)
    return True


def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    dong_root = os.path.abspath(os.path.join(script_dir, ".."))
    default_shader_dir = os.path.join(dong_root, "backends", "gpu", "shaders")
    default_out_dir = os.path.join(default_shader_dir, "precompiled")

    parser = argparse.ArgumentParser(description="Precompile Dong .slang shaders to backend bytecode + Slang IR.")
    parser.add_argument("--slangc", default=None, help="Explicit path to slangc executable")
    parser.add_argument("--shader-dir", default=default_shader_dir, help="Directory containing .slang source files")
    parser.add_argument("--out-dir", default=default_out_dir, help="Output root for <target>/<shader>.* artifacts")
    parser.add_argument(
        "--targets",
        default=",".join(default_targets_for_host()),
        help="Comma-separated target list (spirv,dxil,msl,wgsl) or 'all'",
    )
    parser.add_argument("--emit-header", default=None, help="Optional path to emit embedded C++ header")
    parser.add_argument(
        "--extra-shader",
        action="append",
        default=[],
        help="Extra shader to compile in format name=path (uses vsMain/fsMain)",
    )
    parser.add_argument("--force", action="store_true", help="Recompile even if outputs are newer than sources")
    parser.add_argument(
        "--jobs",
        type=int,
        default=max(1, min(8, os.cpu_count() or 4)),
        help="Max concurrent slangc invocations (default: min(8, cpu_count))",
    )
    parser.add_argument(
        "--allow-missing-slangc",
        action="store_true",
        help="Exit 0 with warning if slangc cannot be found (falls back to runtime .slang compilation)",
    )
    args = parser.parse_args()

    slangc = find_slangc(args.slangc, dong_root)
    if not slangc:
        msg = "[precompile_slang_shaders] slangc not found; runtime .slang compilation will be used"
        if args.allow_missing_slangc:
            if args.emit_header:
                emit_embedded_header(args.emit_header, [])
            print(msg)
            return 0
        sys.stderr.write(msg + "\n")
        return 1

    if args.targets.strip().lower() == "all":
        targets = ["spirv", "dxil", "msl", "wgsl"]
    else:
        targets = [t.strip().lower() for t in args.targets.split(",") if t.strip()]
    for t in targets:
        if t not in TARGET_SPECS:
            sys.stderr.write("[precompile_slang_shaders] unknown target: %s\n" % t)
            return 2

    shader_entries = list(DEFAULT_SHADERS)
    extra_paths = {}
    for spec in args.extra_shader:
        if "=" not in spec:
            sys.stderr.write("[precompile_slang_shaders] invalid --extra-shader (expected name=path): %s\n" % spec)
            return 2
        ename, epath = spec.split("=", 1)
        ename = ename.strip()
        epath = epath.strip()
        if not ename or not epath:
            sys.stderr.write("[precompile_slang_shaders] invalid --extra-shader: %s\n" % spec)
            return 2
        extra_paths[ename] = epath
        if not any(n == ename for n, _, _ in shader_entries):
            shader_entries.append((ename, "vsMain", "fsMain"))

    work_items = []
    for name, vs_entry, fs_entry in shader_entries:
        src_path = extra_paths.get(name, os.path.join(args.shader_dir, name + ".slang"))
        if not os.path.isfile(src_path):
            sys.stderr.write("[precompile_slang_shaders] missing shader source: %s\n" % src_path)
            return 1
        for target_name in targets:
            work_items.append((name, vs_entry, fs_entry, src_path, target_name))

    def _compile_one(item):
        name, vs_entry, fs_entry, src_path, target_name = item
        ir_path, vs_path, fs_path, rebuilt = compile_shader_for_target(
            slangc, src_path, name, vs_entry, fs_entry, target_name, args.out_dir, args.force
        )
        return (name, target_name, ir_path, vs_path, fs_path, rebuilt)

    compiled_entries = []
    rebuilt_count = 0
    skipped_count = 0
    jobs = max(1, args.jobs)
    if jobs == 1 or len(work_items) <= 1:
        results = [_compile_one(it) for it in work_items]
    else:
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(_compile_one, work_items))

    for name, target_name, ir_path, vs_path, fs_path, rebuilt in results:
        compiled_entries.append((name, target_name, ir_path, vs_path, fs_path))
        if rebuilt:
            rebuilt_count += 1
        else:
            skipped_count += 1

    header_note = ""
    if args.emit_header:
        wrote = emit_embedded_header(args.emit_header, compiled_entries)
        header_note = " header=%s(%s)" % (args.emit_header, "updated" if wrote else "unchanged")

    print(
        "[precompile_slang_shaders] slangc=%s targets=%s compiled=%d up_to_date=%d out=%s%s"
        % (slangc, ",".join(targets), rebuilt_count, skipped_count, args.out_dir, header_note)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
