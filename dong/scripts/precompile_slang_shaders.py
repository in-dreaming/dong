#!/usr/bin/env python3
"""Offline Slang shader precompiler for Dong v2's Vulkan/GPU backend.

Compiles every *_v2.slang file under dong/backends/gpu/shaders/ into target bytecode
(SPIR-V, MSL, WGSL, and optionally DXIL when DXC is available) using slangc,
extracts deterministic binding reflection metadata via -reflection-json, and
emits a single self-contained C++20 header with zero runtime file or compiler
dependencies.

All compiles pass -matrix-layout-column-major so host column-major matrices
(dong_mat4_t, see scene3d_textured_v2.slang) match DXC/GLM/Vulkan conventions even
when a shader omits an explicit column_major qualifier.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Tuple


def find_slangc(explicit: Optional[str]) -> Path:
    candidates: List[Path] = []
    if explicit:
        candidates.append(Path(explicit))
    env_slangc = os.environ.get("SLANGC")
    if env_slangc:
        candidates.append(Path(env_slangc))
    on_path = shutil.which("slangc")
    if on_path:
        candidates.append(Path(on_path))
    for sdk_env in ("VULKAN_SDK", "VK_SDK_PATH"):
        sdk_root = os.environ.get(sdk_env, "").strip()
        if sdk_root:
            base = Path(sdk_root)
            for rel in (
                ("Bin", "slangc.exe"),
                ("Bin", "slangc"),
                ("bin", "slangc"),
                ("bin", "slangc.exe"),
            ):
                candidates.append(base.joinpath(*rel))

    for cand in candidates:
        if cand.is_file() and os.access(cand, os.X_OK):
            return cand.resolve()
    raise FileNotFoundError(
        "slangc not found. Pass --slangc, set SLANGC, set VULKAN_SDK/VK_SDK_PATH, or add slangc to PATH."
    )

STAGE_TO_FLAG = {
    "vertex": "vertex",
    "fragment": "fragment",
    "compute": "compute",
}

STAGE_TO_BIT = {
    "vertex": 1 << 0,
    "fragment": 1 << 1,
    "compute": 1 << 2,
}

ENTRY_RE = re.compile(
    r'\[shader\s*\(\s*"(vertex|fragment|compute)"\s*\)\]\s*'
    r'(?:\[[^\]]*\]\s*)*'
    r'(?:[\w:<>]+\s+)+(\w+)\s*\(',
    re.MULTILINE,
)

# Normalized reflection target names
TARGET_SPECS = {
    "spirv": {"slang_target": "spirv", "profile": "spirv_1_5", "ext": "spv", "text": False},
    "msl": {"slang_target": "metal", "profile": None, "ext": "metal", "text": True},
    "wgsl": {"slang_target": "wgsl", "profile": None, "ext": "wgsl", "text": True},
    "dxil": {"slang_target": "dxil", "profile": "sm_6_0", "ext": "dxil", "text": False},
}


@dataclass
class BindingInfo:
    name: str
    kind: str  # "texture", "sampler", "cbuffer", "buffer", "other"
    slot: int
    space: int
    stage_mask: int = 0
    byte_size: int = 0  # non-zero for cbuffers when reported


@dataclass
class EntryArtifact:
    stage: str
    entry: str
    blobs: Dict[str, bytes] = field(default_factory=dict)


@dataclass
class ShaderArtifact:
    stem: str
    filename: str
    entries: List[EntryArtifact] = field(default_factory=list)
    bindings: List[BindingInfo] = field(default_factory=list)
    slang_module: Optional[bytes] = None


VALID_BINDING_KINDS = frozenset({
    "descriptorTableSlot",
    "constantBuffer",
    "shaderResource",
    "samplerState",
    "unorderedAccess",
})





def get_slangc_version(slangc: Path) -> str:
    res = subprocess.run([str(slangc), "-v"], capture_output=True, text=True, check=False)
    out = (res.stdout or res.stderr).strip().splitlines()
    return out[0].strip() if out else "unknown"


def discover_entry_points(shader_path: Path) -> List[Tuple[str, str]]:
    text = shader_path.read_text(encoding="utf-8")
    # Strip block comments and line comments to avoid matching commented-out attributes.
    stripped = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    stripped = re.sub(r"//.*", "", stripped)
    entries = [(m.group(1), m.group(2)) for m in ENTRY_RE.finditer(stripped)]
    if not entries:
        raise ValueError(f"No [shader(...)] entry points found in {shader_path}")
    return entries


def classify_param_kind(param: dict) -> Tuple[str, int]:
    """Return (kind_str, byte_size_if_cbuffer) from Slang reflection JSON parameter."""
    t = param.get("type", {}) or {}
    kind = t.get("kind", "")
    if kind == "resource":
        base = t.get("baseShape", "")
        if base in ("texture1D", "texture2D", "texture3D", "textureCube", "textureBuffer"):
            return "texture", 0
        if "Buffer" in base or base == "structuredBuffer":
            return "buffer", 0
        return "texture", 0
    if kind == "samplerState":
        return "sampler", 0
    if kind == "constantBuffer":
        byte_size = 0
        for sz in (t.get("elementVarLayout", {}) or {}).get("type", {}).get("sizes", []) or []:
            if sz.get("kind") == "uniform":
                byte_size = int(sz.get("value", 0))
        return "cbuffer", byte_size
    return "other", 0


def parse_reflection(refl: dict) -> List[BindingInfo]:
    params_by_name: Dict[str, dict] = {}
    for p in refl.get("parameters", []) or []:
        name = p.get("name")
        if name:
            params_by_name[name] = p

    merged: Dict[Tuple[int, int, str], BindingInfo] = {}
    for p in refl.get("parameters", []) or []:
        name = p.get("name", "")
        binding = p.get("binding", {}) or {}
        if binding.get("kind") not in VALID_BINDING_KINDS:
            continue
        slot = int(binding.get("index", 0))
        space = int(binding.get("space", 0))
        p_kind, byte_size = classify_param_kind(p)
        key = (space, slot, name)
        merged[key] = BindingInfo(name=name, kind=p_kind, slot=slot, space=space, byte_size=byte_size)

    # Also read per-entry bindings for stage masks and any entries missing top-level slot info
    for ep in refl.get("entryPoints", []) or []:
        stage_name = ep.get("stage", "")
        stage_bit = STAGE_TO_BIT.get(stage_name, 0)
        for b in ep.get("bindings", []) or []:
            name = b.get("name", "")
            binding = b.get("binding", {}) or {}
            if binding.get("kind") not in VALID_BINDING_KINDS:
                continue
            slot = int(binding.get("index", 0))
            space = int(binding.get("space", 0))
            key = (space, slot, name)
            if key not in merged:
                p_info = params_by_name.get(name, {})
                p_kind, byte_size = classify_param_kind(p_info) if p_info else ("other", 0)
                merged[key] = BindingInfo(
                    name=name, kind=p_kind, slot=slot, space=space, byte_size=byte_size
                )
            merged[key].stage_mask |= stage_bit

    return sorted(merged.values(), key=lambda x: (x.space, x.slot, x.name))


def run_slangc(args: List[str], label: str) -> None:
    res = subprocess.run(args, capture_output=True, text=True, check=False)
    if res.returncode != 0:
        detail = (res.stderr or res.stdout).strip()
        raise RuntimeError(f"slangc failed for {label}:\n{detail}")


def compile_shader(
    slangc: Path,
    shader_path: Path,
    targets: List[str],
    dxil_profile: str,
    emit_slang_module: bool,
    emit_dir: Optional[Path],
    tmpdir: Path,
) -> ShaderArtifact:
    stem = shader_path.stem
    entries = discover_entry_points(shader_path)
    artifact = ShaderArtifact(stem=stem, filename=shader_path.name)

    # 1) Whole-module reflection pass (using SPIR-V so -reflection-json works)
    refl_spv = tmpdir / f"{stem}_refl.spv"
    refl_json_path = tmpdir / f"{stem}_refl.json"
    run_slangc(
        [
            str(slangc),
            str(shader_path),
            "-matrix-layout-column-major",
            "-target", "spirv",
            "-profile", TARGET_SPECS["spirv"]["profile"],
            "-o", str(refl_spv),
            "-reflection-json", str(refl_json_path),
        ],
        f"{shader_path.name} (reflection)",
    )
    refl_data = json.loads(refl_json_path.read_text(encoding="utf-8"))
    artifact.bindings = parse_reflection(refl_data)

    # 2) Optional serialized .slang-module IR (only loadable by exact same slangc version)
    if emit_slang_module:
        mod_path = tmpdir / f"{stem}.slang-module"
        run_slangc(
            [
                str(slangc),
                str(shader_path),
                "-matrix-layout-column-major",
                "-o", str(mod_path),
            ],
            f"{shader_path.name} (slang-module)",
        )
        artifact.slang_module = mod_path.read_bytes()
        if emit_dir is not None:
            (emit_dir / f"{stem}.slang-module").write_bytes(artifact.slang_module)

    # 3) Per-entry-point, per-target compilation
    for stage, entry in entries:
        ep_art = EntryArtifact(stage=stage, entry=entry)
        for tgt in targets:
            spec = TARGET_SPECS[tgt]
            profile = dxil_profile if tgt == "dxil" else spec["profile"]
            out_path = tmpdir / f"{stem}_{entry}.{spec['ext']}"
            cmd = [
                str(slangc),
                str(shader_path),
                "-matrix-layout-column-major",
                "-target", spec["slang_target"],
            ]
            if profile:
                cmd.extend(["-profile", profile])
            cmd.extend([
                "-entry", entry,
                "-stage", STAGE_TO_FLAG[stage],
                "-o", str(out_path),
            ])
            run_slangc(cmd, f"{shader_path.name}:{entry} [{tgt}]")
            blob = out_path.read_bytes()
            ep_art.blobs[tgt] = blob
            if emit_dir is not None:
                (emit_dir / f"{stem}_{entry}.{spec['ext']}").write_bytes(blob)
        artifact.entries.append(ep_art)

    return artifact


def sanitize_ident(name: str) -> str:
    return re.sub(r"[^a-zA-Z0-9_]", "_", name)


def format_byte_array(data: bytes, indent: str = "    ", cols: int = 16) -> str:
    if not data:
        return ""
    lines: List[str] = []
    for i in range(0, len(data), cols):
        chunk = data[i : i + cols]
        lines.append(indent + ", ".join(f"0x{b:02x}" for b in chunk) + ",")
    return "\n".join(lines)


def kind_enum(kind: str) -> str:
    return {
        "texture": "BindingKind::Texture",
        "sampler": "BindingKind::Sampler",
        "cbuffer": "BindingKind::ConstantBuffer",
        "buffer": "BindingKind::Buffer",
    }.get(kind, "BindingKind::Other")


def target_enum(tgt: str) -> str:
    return {
        "spirv": "ShaderTarget::Spirv",
        "msl": "ShaderTarget::Msl",
        "wgsl": "ShaderTarget::Wgsl",
        "dxil": "ShaderTarget::Dxil",
    }[tgt]


def stage_enum(stage: str) -> str:
    return {
        "vertex": "ShaderStage::Vertex",
        "fragment": "ShaderStage::Fragment",
        "compute": "ShaderStage::Compute",
    }[stage]


def generate_header(
    shaders: List[ShaderArtifact],
    targets: List[str],
    slangc_version: str,
) -> str:
    lines: List[str] = [
        "// AUTO-GENERATED by dong/scripts/precompile_slang_shaders.py -- DO NOT EDIT.",
        f"// slangc version: {slangc_version}",
        "// matrix layout: column_major (-matrix-layout-column-major)",
        f"// targets: {', '.join(targets)}",
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <cstring>",
        "",
        "namespace dong::gpu_backend::embedded_shaders {",
        "",
        "enum class ShaderTarget : uint8_t {",
        "    Spirv = 0,",
        "    Dxil  = 1,",
        "    Msl   = 2,",
        "    Wgsl  = 3,",
        "};",
        "",
        "enum class ShaderStage : uint8_t {",
        "    Vertex   = 0,",
        "    Fragment = 1,",
        "    Compute  = 2,",
        "};",
        "",
        "enum class BindingKind : uint8_t {",
        "    Texture        = 0,",
        "    Sampler        = 1,",
        "    ConstantBuffer = 2,",
        "    Buffer         = 3,",
        "    Other          = 4,",
        "};",
        "",
        "struct ByteSlice {",
        "    const uint8_t* data;",
        "    size_t size;",
        "};",
        "",
        "struct BindingDesc {",
        "    const char* name;",
        "    BindingKind kind;",
        "    uint32_t slot;",
        "    uint32_t space;",
        "    uint8_t stage_mask; // bit0=vertex, bit1=fragment, bit2=compute",
        "    uint32_t byte_size;",
        "};",
        "",
        "struct EntryBlob {",
        "    const char* entry_point;",
        "    ShaderStage stage;",
        "    ShaderTarget target;",
        "    ByteSlice code;",
        "};",
        "",
        "struct EmbeddedShader {",
        "    const char* name; // e.g. \"rect.slang\"",
        "    const EntryBlob* blobs;",
        "    size_t blob_count;",
        "    const BindingDesc* bindings;",
        "    size_t binding_count;",
        "    ByteSlice slang_module; // empty unless emitted with --emit-slang-module",
        "};",
        "",
        "inline constexpr char kSlangcVersion[] = " + json.dumps(slangc_version) + ";",
        "",
        "// If no DONG_SHADER_TARGET_* macro is defined, expose all embedded targets.",
        "#if !defined(DONG_SHADER_TARGET_SPIRV) && !defined(DONG_SHADER_TARGET_DXIL) && \\",
        "    !defined(DONG_SHADER_TARGET_MSL) && !defined(DONG_SHADER_TARGET_WGSL)",
    ]
    for tgt in targets:
        lines.append(f"#define DONG_SHADER_TARGET_{tgt.upper()} 1")
    lines.extend([
        "#endif",
        "",
    ])
    for spec_tgt in TARGET_SPECS:
        if spec_tgt not in targets:
            guard = f"DONG_SHADER_TARGET_{spec_tgt.upper()}"
            lines.append(f"#if defined({guard})")
            lines.append(
                f'#error "Shader target {spec_tgt} is not embedded; rerun precompile_slang_shaders.py --targets {",".join(targets)},{spec_tgt}"'
            )
            lines.append("#endif")
    lines.append("")

    for sh in shaders:
        ident = sanitize_ident(sh.stem)
        lines.append(f"// -----------------------------------------------------------------------------")
        lines.append(f"// {sh.filename}")
        lines.append(f"// -----------------------------------------------------------------------------")

        blob_refs: List[str] = []
        for ep in sh.entries:
            ep_ident = sanitize_ident(ep.entry)
            for tgt in targets:
                data = ep.blobs[tgt]
                sym = f"k_{ident}_{ep_ident}_{tgt}"
                guard = f"DONG_SHADER_TARGET_{tgt.upper()}"
                lines.append(f"#if defined({guard})")
                lines.append(f"alignas(4) inline constexpr uint8_t {sym}[{len(data)}] = {{")
                lines.append(format_byte_array(data))
                lines.append("};")
                lines.append("#endif")
                blob_refs.append(f"#if defined({guard})")
                blob_refs.append(
                    f"    {{{json.dumps(ep.entry)}, {stage_enum(ep.stage)}, {target_enum(tgt)}, {{{sym}, sizeof({sym})}}}},"
                )
                blob_refs.append("#endif")

        if sh.slang_module is not None:
            msym = f"k_{ident}_slang_module"
            lines.append(f"alignas(4) inline constexpr uint8_t {msym}[{len(sh.slang_module)}] = {{")
            lines.append(format_byte_array(sh.slang_module))
            lines.append("};")

        bsym = f"k_{ident}_blobs"
        lines.append(f"inline constexpr EntryBlob {bsym}[] = {{")
        lines.extend(blob_refs)
        lines.append("};")

        rsym = f"k_{ident}_bindings"
        if sh.bindings:
            lines.append(f"inline constexpr BindingDesc {rsym}[] = {{")
            for b in sh.bindings:
                lines.append(
                    f"    {{{json.dumps(b.name)}, {kind_enum(b.kind)}, {b.slot}u, {b.space}u, 0x{b.stage_mask:02x}u, {b.byte_size}u}},"
                )
            lines.append("};")
        lines.append("")

    lines.append(f"inline constexpr EmbeddedShader kEmbeddedShaders[] = {{")
    for sh in shaders:
        ident = sanitize_ident(sh.stem)
        bsym = f"k_{ident}_blobs"
        rsym = f"k_{ident}_bindings" if sh.bindings else "nullptr"
        mod_init = (
            f"{{k_{ident}_slang_module, sizeof(k_{ident}_slang_module)}}"
            if sh.slang_module is not None
            else "{nullptr, 0}"
        )
        lines.append(
            f"    {{{json.dumps(sh.filename)}, {bsym}, sizeof({bsym}) / sizeof({bsym}[0]), {rsym}, {len(sh.bindings)}, {mod_init}}},"
        )
    lines.append("};")
    lines.append("")
    lines.append("inline constexpr size_t kEmbeddedShaderCount = sizeof(kEmbeddedShaders) / sizeof(kEmbeddedShaders[0]);")
    lines.append("")
    lines.extend([
        "inline const EmbeddedShader* findShader(const char* name) {",
        "    if (!name) return nullptr;",
        "    for (size_t i = 0; i < kEmbeddedShaderCount; ++i) {",
        "        if (std::strcmp(kEmbeddedShaders[i].name, name) == 0) {",
        "            return &kEmbeddedShaders[i];",
        "        }",
        "    }",
        "    return nullptr;",
        "}",
        "",
        "inline ByteSlice findBlob(const EmbeddedShader* shader, const char* entry_point,",
        "                          ShaderStage stage, ShaderTarget target) {",
        "    if (!shader || !entry_point) return {nullptr, 0};",
        "    for (size_t i = 0; i < shader->blob_count; ++i) {",
        "        const EntryBlob& b = shader->blobs[i];",
        "        if (b.stage == stage && b.target == target && std::strcmp(b.entry_point, entry_point) == 0) {",
        "            return b.code;",
        "        }",
        "    }",
        "    return {nullptr, 0};",
        "}",
        "",
        "} // namespace dong::gpu_backend::embedded_shaders",
        "",
    ])
    return "\n".join(lines)


DEFAULT_GTC_FORMATS = (
    "bc1", "bc3", "bc4", "bc5", "bc6h", "bc7",
    "astc_4x4", "astc_5x4", "astc_5x5", "astc_6x5", "astc_6x6",
    "astc_8x5", "astc_8x6", "astc_8x8",
    "astc_10x5", "astc_10x6", "astc_10x8", "astc_10x10",
    "astc_12x10", "astc_12x12",
)


def compile_gtc_shader(
    slangc: Path,
    gtc_shader_dir: Path,
    fmt: str,
    targets: List[str],
    dxil_profile: str,
    tmpdir: Path,
) -> ShaderArtifact:
    shader_path = gtc_shader_dir / "dispatch" / f"{fmt}_cs.hlsl"
    if not shader_path.is_file():
        raise FileNotFoundError(f"GTC shader not found: {shader_path}")

    artifact = ShaderArtifact(stem=f"gtc_{fmt}", filename=f"{fmt}_cs.hlsl")
    refl_spv = tmpdir / f"gtc_{fmt}_refl.spv"
    refl_json_path = tmpdir / f"gtc_{fmt}_refl.json"
    run_slangc(
        [
            str(slangc),
            str(shader_path),
            "-matrix-layout-column-major",
            "-I", str(gtc_shader_dir),
            "-target", "spirv",
            "-profile", TARGET_SPECS["spirv"]["profile"],
            "-entry", "MainCS",
            "-stage", "compute",
            "-o", str(refl_spv),
            "-reflection-json", str(refl_json_path),
        ],
        f"gtc:{shader_path.name} (reflection)",
    )
    artifact.bindings = parse_reflection(json.loads(refl_json_path.read_text(encoding="utf-8")))

    ep_art = EntryArtifact(stage="compute", entry="MainCS")
    for tgt in targets:
        spec = TARGET_SPECS[tgt]
        profile = dxil_profile if tgt == "dxil" else spec["profile"]
        out_path = tmpdir / f"gtc_{fmt}.{spec['ext']}"
        cmd = [
            str(slangc),
            str(shader_path),
            "-matrix-layout-column-major",
            "-I", str(gtc_shader_dir),
            "-target", spec["slang_target"],
        ]
        if profile:
            cmd.extend(["-profile", profile])
        cmd.extend([
            "-entry", "MainCS",
            "-stage", "compute",
            "-o", str(out_path),
        ])
        run_slangc(cmd, f"gtc:{shader_path.name} [{tgt}]")
        ep_art.blobs[tgt] = out_path.read_bytes()
    artifact.entries.append(ep_art)
    return artifact


def write_text_atomic_if_changed(path: Path, content: str) -> bool:
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_file() and path.read_text(encoding="utf-8") == content:
        return False
    fd, tmp_name = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=str(path.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(content)
        os.chmod(tmp_name, 0o644)
        os.replace(tmp_name, path)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise
    return True


def main() -> int:
    repo_dong = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description="Precompile Dong .slang shaders to embedded C++ bytecode.")
    parser.add_argument(
        "--shader-dir",
        type=Path,
        default=repo_dong / "backends" / "gpu" / "shaders",
        help="Directory containing .slang source files.",
    )
    parser.add_argument(
        "--out-header",
        type=Path,
        default=repo_dong / "backends" / "gpu" / "generated_shaders" / "dong_shaders_embedded.hpp",
        help="Output C++ header path.",
    )
    parser.add_argument(
        "--targets",
        default="spirv,msl,wgsl",
        help="Comma-separated target list: spirv,msl,wgsl,dxil (default: spirv,msl,wgsl).",
    )
    parser.add_argument(
        "--dxil-profile",
        default="sm_6_0",
        help="Shader model profile for DXIL when dxil target is enabled (default: sm_6_0).",
    )
    parser.add_argument(
        "--slangc",
        default=None,
        help="Explicit path to slangc executable (overrides SLANGC env and PATH).",
    )
    parser.add_argument(
        "--include-legacy",
        action="store_true",
        help="Also embed legacy v1 .slang shaders (default: v2 shaders *_v2.slang only).",
    )
    parser.add_argument(
        "--emit-slang-module",
        action="store_true",
        help="Also embed serialized .slang-module IR blobs (large & exact-version-locked).",
    )
    parser.add_argument(
        "--emit-files",
        type=Path,
        default=None,
        help="Optional directory to also write raw per-entry compiled bytecode files.",
    )
    parser.add_argument(
        "--include-gtc",
        action="store_true",
        help="Also compile wired LDR GTC compute shaders into a separate dong_gtc_shaders_embedded.hpp header.",
    )
    parser.add_argument(
        "--gtc-shader-dir",
        type=Path,
        default=repo_dong / "third_party" / "gpu_texture_compress" / "shaders",
        help="Path to gpu_texture_compress/shaders/ directory.",
    )
    parser.add_argument(
        "--gtc-formats",
        default=",".join(DEFAULT_GTC_FORMATS),
        help="Comma-separated GTC formats to compile with --include-gtc (default: all 20 wired LDR formats).",
    )
    parser.add_argument(
        "--gtc-out-header",
        type=Path,
        default=repo_dong / "backends" / "gpu" / "generated_shaders" / "dong_gtc_shaders_embedded.hpp",
        help="Output C++ header path for GTC compute shaders.",
    )
    args = parser.parse_args()

    targets = [t.strip().lower() for t in args.targets.split(",") if t.strip()]
    for t in targets:
        if t not in TARGET_SPECS:
            parser.error(f"Unknown target '{t}'. Valid: {', '.join(TARGET_SPECS)}")

    slangc = find_slangc(args.slangc)
    version = get_slangc_version(slangc)

    all_shaders = sorted(args.shader_dir.glob("*.slang"), key=lambda p: p.name)
    shader_files = all_shaders if args.include_legacy else [p for p in all_shaders if p.stem.endswith("_v2")]
    if not shader_files:
        print(f"ERROR: no matching .slang files found in {args.shader_dir}", file=sys.stderr)
        return 1

    if args.emit_files is not None:
        args.emit_files.mkdir(parents=True, exist_ok=True)

    artifacts: List[ShaderArtifact] = []
    gtc_artifacts: List[ShaderArtifact] = []
    with tempfile.TemporaryDirectory(prefix="dong_slang_") as td:
        tmpdir = Path(td)
        for sf in shader_files:
            art = compile_shader(
                slangc=slangc,
                shader_path=sf,
                targets=targets,
                dxil_profile=args.dxil_profile,
                emit_slang_module=args.emit_slang_module,
                emit_dir=args.emit_files,
                tmpdir=tmpdir,
            )
            artifacts.append(art)

        if args.include_gtc:
            gtc_formats = [f.strip().lower() for f in args.gtc_formats.split(",") if f.strip()]
            for fmt in gtc_formats:
                gtc_artifacts.append(
                    compile_gtc_shader(
                        slangc=slangc,
                        gtc_shader_dir=args.gtc_shader_dir,
                        fmt=fmt,
                        targets=targets,
                        dxil_profile=args.dxil_profile,
                        tmpdir=tmpdir,
                    )
                )

    header = generate_header(artifacts, targets, version)
    changed = write_text_atomic_if_changed(args.out_header, header)

    # Summary table
    totals: Dict[str, int] = {t: 0 for t in targets}
    for sh in artifacts:
        parts = []
        for tgt in targets:
            sz = sum(len(ep.blobs[tgt]) for ep in sh.entries)
            totals[tgt] += sz
            parts.append(f"{tgt}={sz}B")
        eps = ",".join(f"{ep.entry}({ep.stage[0]})" for ep in sh.entries)
        binds = ",".join(f"{b.name}@{b.space}:{b.slot}({b.kind[0]})" for b in sh.bindings)
        print(f"OK {sh.filename:<24} entries=[{eps}]  {' '.join(parts)}  bindings=[{binds}]")
    print(
        f"TOTAL ({len(artifacts)} shaders, slangc {version}, updated={changed}): "
        + " ".join(f"{t}={totals[t]}B" for t in targets)
        + f"  header={args.out_header.stat().st_size}B"
    )

    if args.include_gtc:
        gtc_header = generate_header(gtc_artifacts, targets, version).replace(
            "namespace dong::gpu_backend::embedded_shaders",
            "namespace dong::gpu_backend::embedded_gtc_shaders",
        )
        gtc_changed = write_text_atomic_if_changed(args.gtc_out_header, gtc_header)
        gtc_totals: Dict[str, int] = {t: 0 for t in targets}
        for sh in gtc_artifacts:
            for tgt in targets:
                gtc_totals[tgt] += sum(len(ep.blobs[tgt]) for ep in sh.entries)
        print(
            f"GTC TOTAL ({len(gtc_artifacts)} shaders -> {args.gtc_out_header.name}, updated={gtc_changed}): "
            + " ".join(f"{t}={gtc_totals[t]}B" for t in targets)
            + f"  header={args.gtc_out_header.stat().st_size}B"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
