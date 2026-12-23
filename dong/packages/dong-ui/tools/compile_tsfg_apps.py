#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
Zero-dependency Python 3 build driver for @dong/ui and all Dong tsfg UI apps/tests.

Invoked by `zig build tsfg-ui` (and standalone during development) to:
  1. Compile `packages/dong-ui` -> `<out-prefix>/share/dong/dong_ui.{tpkg,tbc,tmeta,tsfgabi,d.ts}`
     (embedding canonical sourceModules + entryModule) and verify via `tsfgc pkg verify`.
  2. Stage each example / support / regression tsfg project under
     `<out-prefix>/tmp/tsfg-stage/<name>/`, linking `@dong/ui` natively through
     `tsfg.project.json` `"dependencies": [{"name": "@dong/ui", "path": ".../dong_ui.tpkg"}]`
     and appending only the unified 9-symbol `@dong/ui` lifecycle re-export block on the
     entry file when omitted.
  3. Run `tsfgc check`, `tsfgc build` (VM `.tbc` + `.tmeta`), and optionally
     `tsfgc aot --mode <hot-dll|hot-so>` for every project, and install HTML + compiled
     artifacts into `<out-prefix>/bin/data/...`.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path


IMPORTS_DONG_UI_RE = re.compile(r'from\s+["\']@dong/ui["\']')

INTERNAL_DONG_EXPORTS = [
    "__dong_clear_cmds",
    "__dong_flush_cmds",
    "__dong_init",
    "__dong_on_event",
    "__dong_on_fetch",
    "__dong_on_frame",
    "__dong_on_raf",
    "__dong_on_timer",
    "__dong_set_event_info",
]

AOT_PROFILE_CHOICES = ["dev-hotreload", "release-patchable", "release-lto"]
DEFAULT_AOT_PROFILE = "release-patchable"
DETERMINISTIC_TPAK_SEED = "0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20"


def inject_internal_dong_exports(source: str) -> str:
    """Auto-append unified @dong/ui lifecycle re-exports on app entry files."""
    export_blocks = re.findall(r'\bexport\s*\{[^}]*\}', source, flags=re.DOTALL)
    export_text = "\n".join(export_blocks)
    exported_syms = set(re.findall(r'\b__dong_[a-zA-Z0-9_]+\b', export_text))
    exported_syms.update(re.findall(r'\bexport\s+(?:function|const|let)\s+(__dong_[a-zA-Z0-9_]+)\b', source))

    missing = [sym for sym in INTERNAL_DONG_EXPORTS if sym not in exported_syms]
    if not missing:
        return source

    import_blocks = re.findall(r'\bimport\s*\{[^}]*\}', source, flags=re.DOTALL)
    imported_syms = set(re.findall(r'\b__dong_[a-zA-Z0-9_]+\b', "\n".join(import_blocks)))

    reexport_local = [sym for sym in missing if sym in imported_syms]
    reexport_direct = [sym for sym in missing if sym not in imported_syms]

    blocks: list[str] = []
    if reexport_local:
        body = ",\n".join(f"  {sym}" for sym in reexport_local)
        blocks.append(f"export {{\n{body},\n}};")
    if reexport_direct:
        body = ",\n".join(f"  {sym}" for sym in reexport_direct)
        blocks.append(f'export {{\n{body},\n}} from "@dong/ui";')

    trailer = "\n\n// Auto-injected @dong/ui lifecycle bridge exports (compile_tsfg_apps.py)\n" + "\n".join(blocks) + "\n"
    return source.rstrip() + trailer


def run_cmd_capture(cmd: list[str], cwd: Path | None = None) -> str:
    proc = subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if proc.returncode != 0:
        sys.stderr.write(f"[compile_tsfg_apps] Command failed (exit {proc.returncode}): {' '.join(cmd)}\n")
        if proc.stdout:
            sys.stderr.write(proc.stdout + "\n")
        if proc.stderr:
            sys.stderr.write(proc.stderr + "\n")
        raise RuntimeError(f"tsfgc failed with exit {proc.returncode}")
    return proc.stdout


def run_cmd(cmd: list[str], cwd: Path | None = None) -> None:
    run_cmd_capture(cmd, cwd=cwd)


def stage_project(
    proj_dir: Path,
    stage_dir: Path,
    dong_ui_tpkg: Path,
    fallback_manifest_path: Path | None = None,
    name_override: str | None = None,
    inject_dong_exports: bool = True,
) -> tuple[str, Path]:
    manifest_path = proj_dir / "tsfg.project.json"
    if not manifest_path.is_file():
        if fallback_manifest_path is not None and fallback_manifest_path.is_file():
            manifest_path = fallback_manifest_path
        else:
            raise FileNotFoundError(f"Missing tsfg.project.json in {proj_dir}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if name_override:
        manifest["name"] = name_override
    proj_name: str = manifest["name"]
    entry_file: str = manifest.get("entryFile", "src/main.ts")

    src_dir = proj_dir / "src"
    ts_files = sorted(src_dir.rglob("*.ts"))
    imports_dong_ui = any(
        IMPORTS_DONG_UI_RE.search(ts_file.read_text(encoding="utf-8")) is not None
        for ts_file in ts_files
    )

    # Wire native .tpkg dependency for `@dong/ui` (skip on surgical patches with zero `@dong/ui` imports)
    tpkg_abs = str(dong_ui_tpkg.resolve())
    raw_deps = manifest.get("dependencies")
    deps_list: list[dict[str, str]] = []
    if isinstance(raw_deps, list):
        for item in raw_deps:
            if isinstance(item, dict) and item.get("name") != "@dong/ui":
                deps_list.append(item)
    elif isinstance(raw_deps, dict):
        for dep_name, dep_path in raw_deps.items():
            if dep_name != "@dong/ui" and isinstance(dep_path, str):
                deps_list.append({"name": dep_name, "path": dep_path})
    if inject_dong_exports or imports_dong_ui:
        deps_list.append({"name": "@dong/ui", "path": tpkg_abs})
    if deps_list:
        manifest["dependencies"] = deps_list
    elif "dependencies" in manifest:
        del manifest["dependencies"]

    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True, exist_ok=True)

    (stage_dir / "tsfg.project.json").write_text(
        json.dumps(manifest, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    dst_src_dir = stage_dir / "src"
    dst_src_dir.mkdir(parents=True, exist_ok=True)

    entry_dst_resolved = (stage_dir / entry_file).resolve()
    for ts_file in ts_files:
        rel = ts_file.relative_to(src_dir)
        dst_file = dst_src_dir / rel
        dst_file.parent.mkdir(parents=True, exist_ok=True)
        content = ts_file.read_text(encoding="utf-8")
        if (
            inject_dong_exports
            and dst_file.resolve() == entry_dst_resolved
            and IMPORTS_DONG_UI_RE.search(content) is not None
        ):
            content = inject_internal_dong_exports(content)
        dst_file.write_text(content, encoding="utf-8", newline="\n")

    return proj_name, stage_dir / entry_file


def compute_base_slot_map(tsfgc: Path, base_tbc: Path) -> str:
    """
    Build deterministic `--slot-map fn:slot:fid,...` sorted in ASCII lexicographical order
    of exported function names (matching `aot-patch-redirect.cpp` std::map export ordering).
    """
    inspect_json = run_cmd_capture([str(tsfgc), "inspect", str(base_tbc)])
    data = json.loads(inspect_json)
    exported: list[tuple[str, int]] = []
    for fn in data.get("functions", []):
        if fn.get("isExported") and fn.get("name"):
            exported.append((str(fn["name"]), int(fn["index"])))
    exported.sort(key=lambda item: item[0])

    seen_fids: set[int] = set()
    mappings: list[str] = []
    slot_idx = 0
    for fn_name, fn_idx in exported:
        if fn_idx in seen_fids:
            continue
        seen_fids.add(fn_idx)
        mappings.append(f"{fn_name}:{slot_idx}:{fn_idx}")
        slot_idx += 1
    return ",".join(mappings)


def compile_patch_tbc(
    tsfgc: Path,
    dong_ui_tpkg: Path,
    base_proj_dir: Path,
    patch_dir: Path,
    patch_stage_dir: Path,
    out_tbc_path: Path,
    patch_name: str,
    clean: bool,
) -> Path:
    """Stage and compile a companion patch project into an isolated output `.tbc`."""
    patch_proj_name, staged_entry = stage_project(
        patch_dir,
        patch_stage_dir,
        dong_ui_tpkg,
        fallback_manifest_path=base_proj_dir / "tsfg.project.json",
        name_override=patch_name,
        inject_dong_exports=False,
    )
    run_cmd([str(tsfgc), "check", str(staged_entry)])

    patch_build_out = patch_stage_dir / "_out"
    if patch_build_out.exists():
        shutil.rmtree(patch_build_out)
    patch_build_out.mkdir(parents=True, exist_ok=True)

    build_cmd = [str(tsfgc), "build", str(patch_stage_dir), "--out", str(patch_build_out)]
    if clean:
        build_cmd.append("--clean")
    run_cmd(build_cmd)

    built_tbc = patch_build_out / f"{patch_proj_name}.tbc"
    if not built_tbc.is_file():
        raise FileNotFoundError(f"Expected compiled patch bytecode missing: {built_tbc}")
    shutil.copy2(built_tbc, out_tbc_path)
    return out_tbc_path


def build_tpak_patch_fixtures(
    tsfgc: Path,
    dong_ui_tpkg: Path,
    stage_root: Path,
    rel_tag: str,
    proj_dir: Path,
    proj_name: str,
    out_dir: Path,
    clean: bool,
) -> bool:
    """
    When `<proj_dir>/patch_v2/src/main.ts` exists, deterministically compile & sign
    `<proj_name>_v2.tbc`, `<proj_name>_v2.tpak` (epoch 1), `<proj_name>_v3.tpak` (epoch 2),
    and raw 32-byte Ed25519 `<proj_name>.pubkey`, verifying each archive via `tsfgc verify-patch`.
    """
    patch_v2_dir = proj_dir / "patch_v2"
    if not (patch_v2_dir / "src" / "main.ts").is_file():
        return False

    base_tbc = out_dir / f"{proj_name}.tbc"
    base_tmeta = out_dir / f"{proj_name}.tmeta"
    slot_map = compute_base_slot_map(tsfgc, base_tbc)

    # 1. Compile patch_v2 -> <out_dir>/<proj_name>_v2.tbc
    v2_tbc = compile_patch_tbc(
        tsfgc=tsfgc,
        dong_ui_tpkg=dong_ui_tpkg,
        base_proj_dir=proj_dir,
        patch_dir=patch_v2_dir,
        patch_stage_dir=stage_root / f"{rel_tag}_patch_v2",
        out_tbc_path=out_dir / f"{proj_name}_v2.tbc",
        patch_name=f"{proj_name}_v2",
        clean=clean,
    )

    # 2. Optional patch_v3 -> <out_dir>/<proj_name>_v3.tbc (otherwise reuse v2.tbc at epoch 2)
    patch_v3_dir = proj_dir / "patch_v3"
    if (patch_v3_dir / "src" / "main.ts").is_file():
        v3_tbc = compile_patch_tbc(
            tsfgc=tsfgc,
            dong_ui_tpkg=dong_ui_tpkg,
            base_proj_dir=proj_dir,
            patch_dir=patch_v3_dir,
            patch_stage_dir=stage_root / f"{rel_tag}_patch_v3",
            out_tbc_path=out_dir / f"{proj_name}_v3.tbc",
            patch_name=f"{proj_name}_v3",
            clean=clean,
        )
    else:
        v3_tbc = v2_tbc

    # 3. Deterministic Ed25519 keypair + raw 32-byte <proj_name>.pubkey
    key_dir = stage_root / f"{rel_tag}_tpak_keys"
    key_dir.mkdir(parents=True, exist_ok=True)
    priv_key_path = key_dir / f"{proj_name}.priv"
    pub_hex_path = key_dir / f"{proj_name}.pub.hex"
    run_cmd([
        str(tsfgc),
        "keygen",
        "--seed",
        DETERMINISTIC_TPAK_SEED,
        "--out-priv",
        str(priv_key_path),
        "--out-pub",
        str(pub_hex_path),
    ])

    pub_raw = bytes.fromhex(pub_hex_path.read_text(encoding="utf-8").strip())
    if len(pub_raw) != 32:
        raise RuntimeError(f"Expected 32-byte Ed25519 public key, got {len(pub_raw)} bytes")
    pubkey_out = out_dir / f"{proj_name}.pubkey"
    pubkey_out.write_bytes(pub_raw)

    # 4. Pack & verify epoch 1 (_v2.tpak) and epoch 2 (_v3.tpak)
    for epoch, src_tbc, dst_tpak in (
        (1, v2_tbc, out_dir / f"{proj_name}_v2.tpak"),
        (2, v3_tbc, out_dir / f"{proj_name}_v3.tpak"),
    ):
        pack_cmd = [
            str(tsfgc),
            "pack-patch",
            "--tbc",
            str(src_tbc),
            "--signing-key",
            str(priv_key_path),
            "--module-name",
            proj_name,
            "--epoch",
            str(epoch),
        ]
        verify_cmd = [
            str(tsfgc),
            "verify-patch",
            str(dst_tpak),
            "--public-key",
            str(pubkey_out),
            "--min-epoch",
            str(epoch - 1),
        ]
        if base_tmeta.is_file():
            pack_cmd.extend(["--base-tmeta", str(base_tmeta)])
            verify_cmd.extend(["--base-tmeta", str(base_tmeta)])
        if slot_map:
            pack_cmd.extend(["--slot-map", slot_map])
        pack_cmd.extend(["-o", str(dst_tpak)])

        run_cmd(pack_cmd)
        run_cmd(verify_cmd)

    return True


def sanitize_static_slug(name: str) -> str:
    slug = re.sub(r"[^A-Za-z0-9_]", "_", name)
    if not slug or slug[0].isdigit():
        slug = f"m_{slug}"
    return slug


def project_uses_interpreted(stage_dir: Path) -> bool:
    src_dir = stage_dir / "src"
    if not src_dir.is_dir():
        return False
    for ts_file in src_dir.rglob("*.ts"):
        if "@interpreted" in ts_file.read_text(encoding="utf-8"):
            return True
    return False


def try_run_cmd(cmd: list[str], cwd: Path | None = None) -> tuple[bool, str, str]:
    proc = subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    return proc.returncode == 0, proc.stdout, proc.stderr


SUPPORTED_TARGETS = (
    "native",
    "wasm32-web",
    "linux-x86_64-gnu",
    "linux-aarch64-gnu",
    "macos-arm64",
    "android-arm64",
    "ios-arm64",
    "ios-arm64-sim",
    "windows-x86_64-msvc",
)

STATIC_ONLY_TARGETS = frozenset({"wasm32-web", "ios-arm64", "ios-arm64-sim"})


def normalize_tsfgc_target(target: str) -> str:
    """Normalize user/dong target aliases & raw LLVM/Zig triples to canonical tsfgc --target IDs."""
    t = target.strip().lower()
    aliases = {
        "native": "native",
        "linux-x64": "linux-x86_64-gnu",
        "linux-x86_64": "linux-x86_64-gnu",
        "x86_64-linux-gnu": "linux-x86_64-gnu",
        "x86_64-unknown-linux-gnu": "linux-x86_64-gnu",
        "linux-arm64": "linux-aarch64-gnu",
        "linux-aarch64": "linux-aarch64-gnu",
        "aarch64-linux-gnu": "linux-aarch64-gnu",
        "aarch64-unknown-linux-gnu": "linux-aarch64-gnu",
        "windows-x64": "windows-x86_64-msvc",
        "win64": "windows-x86_64-msvc",
        "x86_64-windows-msvc": "windows-x86_64-msvc",
        "x86_64-pc-windows-msvc": "windows-x86_64-msvc",
        "macos-arm64": "macos-arm64",
        "darwin-arm64": "macos-arm64",
        "aarch64-macos": "macos-arm64",
        "aarch64-apple-darwin": "macos-arm64",
        "arm64-apple-darwin": "macos-arm64",
        "aarch64-apple-macosx": "macos-arm64",
        "arm64-apple-macosx": "macos-arm64",
        "android-arm64": "android-arm64",
        "aarch64-linux-android": "android-arm64",
        "arm64-linux-android": "android-arm64",
        "ios-arm64": "ios-arm64",
        "aarch64-ios": "ios-arm64",
        "aarch64-apple-ios": "ios-arm64",
        "arm64-apple-ios": "ios-arm64",
        "ios-arm64-sim": "ios-arm64-sim",
        "aarch64-ios-simulator": "ios-arm64-sim",
        "aarch64-apple-ios-simulator": "ios-arm64-sim",
        "arm64-apple-ios-simulator": "ios-arm64-sim",
        "wasm32-web": "wasm32-web",
        "wasm32-web-single": "wasm32-web",
        "wasm32-web-shared": "wasm32-web",
        "wasm32-wasi": "wasm32-web",
        "wasm32-freestanding": "wasm32-web",
    }
    if t in aliases:
        return aliases[t]
    if t.startswith(("x86_64-linux-gnu.", "x86_64-unknown-linux-gnu.")):
        return "linux-x86_64-gnu"
    if t.startswith(("aarch64-linux-gnu.", "aarch64-unknown-linux-gnu.")):
        return "linux-aarch64-gnu"
    if t.startswith(("aarch64-linux-android", "arm64-linux-android")):
        return "android-arm64"
    if t.startswith(("aarch64-apple-ios", "arm64-apple-ios", "aarch64-ios")):
        if "simulator" in t or t.endswith("-sim"):
            return "ios-arm64-sim"
        return "ios-arm64"
    if t.startswith(("aarch64-apple-macosx", "arm64-apple-macosx", "aarch64-apple-darwin", "arm64-apple-darwin", "aarch64-macos")):
        return "macos-arm64"
    return t


def is_static_only_target(target: str) -> bool:
    return normalize_tsfgc_target(target) in STATIC_ONLY_TARGETS


def resolve_effective_aot_mode_and_ext(aot_mode: str, tsfgc_target: str) -> tuple[str, str]:
    """
    Resolve effective (tsfgc_aot_mode, file_ext) for dynamic AOT.
    When cross-compiling (tsfgc_target != 'native'), derive mode & extension from tsfgc_target
    so host defaults (--mode hot-so on Linux or hot-dll on Windows) never bleed into cross builds.
    """
    if tsfgc_target != "native":
        if "windows" in tsfgc_target:
            return "hot-dll", "dll"
        if "macos" in tsfgc_target or "darwin" in tsfgc_target:
            return "hot-dylib", "dylib"
        return "hot-so", "so"

    if aot_mode == "hot-dll":
        return "hot-dll", "dll"
    if aot_mode == "hot-dylib":
        return "hot-dylib", "dylib"
    return "hot-so", "so"


def read_sdk_fingerprint(tsfgc: Path) -> dict[str, str]:
    """Read SDK version, contractSetId, and manifest_sha256 from sdk-manifest.json for cache freshness."""
    sdk_manifest = tsfgc.parent.parent / "sdk-manifest.json"
    fp: dict[str, str] = {"version": "", "contractSetId": "", "manifest_sha256": ""}
    if sdk_manifest.is_file():
        try:
            raw_bytes = sdk_manifest.read_bytes()
            data = json.loads(raw_bytes.decode("utf-8"))
            if isinstance(data, dict):
                fp["version"] = str(data.get("version") or data.get("sdkVersion") or "")
                fp["contractSetId"] = str(data.get("contractSetId") or "")
            fp["manifest_sha256"] = hashlib.sha256(raw_bytes).hexdigest()
        except Exception:
            pass
    return fp


def extract_aot_path_from_build_stdout(stdout_s: str) -> Path | None:
    """Extract `payload["paths"]["aotPath"]` from `tsfgc build` JSON output."""
    text = stdout_s.strip()
    if not text:
        return None
    candidates: list[str] = [text]
    for line in reversed(text.splitlines()):
        stripped = line.strip()
        if stripped.startswith("{") and stripped.endswith("}"):
            candidates.append(stripped)
    for cand in candidates:
        try:
            payload = json.loads(cand)
        except Exception:
            continue
        if isinstance(payload, dict):
            aot_p = (payload.get("paths") or {}).get("aotPath")
            if isinstance(aot_p, str) and aot_p and Path(aot_p).is_file():
                return Path(aot_p)
    return None


def generate_static_modules_cpp(
    records: list[dict[str, object]],
    aot_profile: str,
) -> str:
    _ = aot_profile
    seen: set[str] = set()
    for rec in records:
        slug = str(rec["slug"])
        if slug in seen:
            raise ValueError(f"Duplicate static AOT module slug '{slug}' in registry generation")
        seen.add(slug)

    out: list[str] = [
        "// SPDX-License-Identifier: MIT",
        "// Auto-generated by compile_tsfg_apps.py (--static-aot). DO NOT EDIT.",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        '#include "dong_script_v2.h"',
        '#include "tsfg_static_registry.h"',
        "",
    ]

    if not records:
        out.extend([
            'extern "C" void dong_tsfg_register_generated_static_modules(void) {',
            "    (void)dong_script_v2_register_static_modules(nullptr, 0u);",
            "}",
            "",
        ])
        return "\n".join(out)

    out.append('extern "C" {')
    for rec in records:
        slug = str(rec["slug"])
        out.append(f"const TsfgHotModuleDesc* tsfg_static_module_{slug}_desc_ptr(void);")
        out.append(f"void** tsfg_static_module_{slug}_redirect_table_ptr(void);")
        out.append(f"uint32_t tsfg_static_module_{slug}_redirect_table_len(void);")
        out.append(
            f"const TsfgPatchRedirectEntry* tsfg_static_module_{slug}_redirect_descriptors_ptr(void);"
        )
        out.append(f"const uint8_t* tsfg_static_module_{slug}_companion_tbc_ptr(void);")
        out.append(f"size_t tsfg_static_module_{slug}_companion_tbc_len(void);")
        out.append(f"uint32_t tsfg_static_module_{slug}_fn_count(void);")
        out.append(f"void* tsfg_static_module_{slug}_get_fn(uint32_t fn_idx);")
    out.append("}")
    out.append("")

    # File-scope constant table initialized strictly from string literals & function pointers so
    # kModules[] resides in pure .rodata with zero `__cxa_guard_acquire` dynamic init.
    out.append("namespace {")
    out.append("const DongStaticTsfgModuleEntry kModules[] = {")
    for rec in records:
        slug = str(rec["slug"])
        mod_name = str(rec["name"])
        out.extend([
            "    {",
            f"        {json.dumps(slug)},",
            f"        {json.dumps(mod_name)},",
            f"        &tsfg_static_module_{slug}_desc_ptr,",
            f"        &tsfg_static_module_{slug}_redirect_table_ptr,",
            f"        &tsfg_static_module_{slug}_redirect_table_len,",
            f"        &tsfg_static_module_{slug}_redirect_descriptors_ptr,",
            f"        &tsfg_static_module_{slug}_companion_tbc_ptr,",
            f"        &tsfg_static_module_{slug}_companion_tbc_len,",
            f"        &tsfg_static_module_{slug}_fn_count,",
            f"        &tsfg_static_module_{slug}_get_fn,",
            "    },",
        ])
    out.append("};")
    out.append("} // namespace")
    out.append("")

    out.append('extern "C" void dong_tsfg_register_generated_static_modules(void) {')
    out.append("    (void)dong_script_v2_register_static_modules(")
    out.append("        kModules, sizeof(kModules) / sizeof(kModules[0]));")
    out.append("}")
    out.append("")
    return "\n".join(out)


def build_staged_app(
    tsfgc: Path,
    dong_root: Path,
    dong_ui_tpkg: Path,
    stage_root: Path,
    proj_dir: Path,
    out_dir: Path,
    html_copies: list[tuple[Path, Path]],
    emit_aot: bool,
    aot_mode: str,
    aot_profile: str,
    clean: bool,
    target: str = "native",
    web_threading: str = "single",
    static_aot: bool = False,
    static_out_dir: Path | None = None,
    static_obj_overrides: dict[str, Path] | None = None,
    seen_static_slugs: dict[str, str] | None = None,
) -> dict[str, object] | None:
    rel_tag = proj_dir.relative_to(dong_root).as_posix().replace("/", "_")
    stage_dir = stage_root / rel_tag
    proj_name, staged_entry = stage_project(proj_dir, stage_dir, dong_ui_tpkg)

    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Static check (auto-discovers tsfg.project.json & links dong_ui.tpkg)
    run_cmd([str(tsfgc), "check", str(staged_entry)])

    # 2. Bytecode + metadata build (using single-pass `--emit tbc,hot-so/hot-dll/hot-dylib` on native desktop when available)
    tbc_out = out_dir / f"{proj_name}.tbc"
    used_single_pass = False
    tsfgc_target = normalize_tsfgc_target(target)
    static_only_target = is_static_only_target(tsfgc_target)
    tsfgc_aot_mode, desktop_aot_ext = resolve_effective_aot_mode_and_ext(aot_mode, tsfgc_target)
    if (
        emit_aot
        and not static_aot
        and tsfgc_target == "native"
        and tsfgc_aot_mode in ("hot-so", "hot-dll", "hot-dylib")
    ):
        aot_out = out_dir / f"{proj_name}.{desktop_aot_ext}"
        prefixed_ext = out_dir / f"lib{proj_name}.{desktop_aot_ext}"
        # Unlink stale AOT binaries BEFORE running single-pass build so we never ship a stale
        # `<proj>.so`/`.dylib`/`.dll` from a previous build or profile.
        stale_paths = [aot_out, prefixed_ext]
        if desktop_aot_ext == "dylib":
            stale_paths.extend([out_dir / f"lib{proj_name}.so", out_dir / f"{proj_name}.so"])
        for stale in stale_paths:
            if stale.is_file():
                stale.unlink()

        single_cmd = [
            str(tsfgc),
            "build",
            str(stage_dir),
            "--out",
            str(out_dir),
            "--emit",
            f"tbc,{tsfgc_aot_mode}",
            "--profile",
            aot_profile,
        ]
        if clean:
            single_cmd.append("--clean")
        ok, stdout_s, _stderr = try_run_cmd(single_cmd)
        if ok and tbc_out.is_file():
            # Resolve freshly emitted AOT path from `tsfgc build` JSON first, then `lib<proj>.<ext>`
            # before `<proj>.<ext>`.
            emitted_aot = extract_aot_path_from_build_stdout(stdout_s)
            if emitted_aot is None:
                fallback_candidates = [prefixed_ext]
                if desktop_aot_ext == "dylib":
                    fallback_candidates.append(out_dir / f"lib{proj_name}.so")
                fallback_candidates.append(aot_out)
                if desktop_aot_ext == "dylib":
                    fallback_candidates.append(out_dir / f"{proj_name}.so")
                for cand in fallback_candidates:
                    if cand.is_file():
                        emitted_aot = cand
                        break
            if emitted_aot is not None:
                if emitted_aot.resolve() != aot_out.resolve():
                    shutil.copy2(emitted_aot, aot_out)
                used_single_pass = True
        if not used_single_pass:
            sys.stderr.write(
                f"  [tsfg-ui] Single-pass --emit tbc,{tsfgc_aot_mode} unavailable for {proj_name}; "
                "falling back to two-step build + aot.\n"
            )

    if not used_single_pass:
        build_cmd = [str(tsfgc), "build", str(stage_dir), "--out", str(out_dir)]
        if clean:
            build_cmd.append("--clean")
        run_cmd(build_cmd)

        # 3. Optional dynamic AOT hot-dll / hot-so / hot-dylib build (two-step fallback / cross-target)
        if emit_aot and not static_aot and not static_only_target:
            aot_out = out_dir / f"{proj_name}.{desktop_aot_ext}"
            if aot_out.is_file():
                aot_out.unlink()
            dyn_aot_cmd = [
                str(tsfgc),
                "aot",
                str(staged_entry),
                "--mode",
                tsfgc_aot_mode,
                "--profile",
                aot_profile,
                "--out",
                str(aot_out),
            ]
            if tsfgc_target and tsfgc_target != "native":
                dyn_aot_cmd.extend(["--target", tsfgc_target])
            run_cmd(dyn_aot_cmd)

    # 3b. Optional static multi-module AOT `.o` build (`--static-aot`, wasm32-web / ARM64 / native)
    static_record: dict[str, object] | None = None
    if static_aot:
        if static_out_dir is None:
            raise ValueError("static_out_dir is required when static_aot=True")
        static_out_dir.mkdir(parents=True, exist_ok=True)
        slug = sanitize_static_slug(proj_name)
        if seen_static_slugs is not None:
            if slug in seen_static_slugs:
                raise ValueError(
                    f"Duplicate static AOT module slug '{slug}' "
                    f"(colliding projects: '{seen_static_slugs[slug]}' and '{proj_name}')"
                )
            seen_static_slugs[slug] = proj_name
        obj_out = static_out_dir / f"{slug}.o"

        aot_cmd = [
            str(tsfgc),
            "aot",
            str(staged_entry),
            "--mode",
            "static-obj",
            "--static-module",
            slug,
            "--profile",
            aot_profile,
            "--out",
            str(obj_out),
        ]
        if tsfgc_target and tsfgc_target != "native":
            aot_cmd.extend(["--target", tsfgc_target])
            if tsfgc_target == "wasm32-web":
                aot_cmd.extend(["--web-threading", web_threading])
        run_cmd(aot_cmd)

        if not obj_out.is_file():
            raise FileNotFoundError(f"Expected static AOT object missing: {obj_out}")

        if static_obj_overrides and slug in static_obj_overrides:
            override_path = static_obj_overrides[slug]
            override_path.parent.mkdir(parents=True, exist_ok=True)
            if override_path.resolve() != obj_out.resolve():
                shutil.copy2(obj_out, override_path)

        has_interpreted = project_uses_interpreted(stage_dir)
        static_record = {
            "name": proj_name,
            "slug": slug,
            "obj": str(obj_out),
            "tbc": str(tbc_out),
            "has_interpreted": has_interpreted,
        }

    # 4. Optional deterministic signed `.tpak` patch fixtures (`patch_v2/` [+ optional `patch_v3/`])
    built_tpak = build_tpak_patch_fixtures(
        tsfgc=tsfgc,
        dong_ui_tpkg=dong_ui_tpkg,
        stage_root=stage_root,
        rel_tag=rel_tag,
        proj_dir=proj_dir,
        proj_name=proj_name,
        out_dir=out_dir,
        clean=clean,
    )

    # 5. Copy associated HTML files
    for src_html, dst_html in html_copies:
        if src_html.is_file():
            dst_html.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src_html, dst_html)

    if static_aot:
        mode_str = f".tbc + static-obj ({tsfgc_target}/{aot_profile})"
    elif emit_aot and not static_only_target:
        pass_tag = "single-pass" if used_single_pass else "two-step"
        mode_str = f".tbc + .{desktop_aot_ext} ({aot_profile}, {pass_tag})"
    else:
        mode_str = ".tbc"
    if built_tpak:
        mode_str += " + .tpak/.pubkey"
    print(f"  [tsfg-ui] Built {proj_name} ({mode_str}) -> {out_dir}")
    return static_record


def main() -> int:
    parser = argparse.ArgumentParser(description="Compile @dong/ui and all Dong tsfg UI apps/tests.")
    parser.add_argument("--tsfgc", required=True, help="Path to tsfgc executable")
    parser.add_argument("--dong-root", default=None, help="Path to dong/ subdirectory (auto-detected if omitted)")
    parser.add_argument("--out-prefix", required=True, help="Output prefix (e.g., dong/zig-out)")
    parser.add_argument("--aot", action="store_true", help="Also compile AOT hot-dll / hot-so / hot-dylib artifacts")
    parser.add_argument(
        "--mode",
        default="hot-dll" if os.name == "nt" else ("hot-dylib" if sys.platform == "darwin" else "hot-so"),
        choices=["hot-dll", "hot-so", "hot-dylib"],
        help="Desktop AOT shared library mode (default: hot-dll on Windows, hot-dylib on macOS, hot-so on Linux)",
    )
    parser.add_argument(
        "--aot-profile",
        default=DEFAULT_AOT_PROFILE,
        choices=AOT_PROFILE_CHOICES,
        help=f"AOT compilation profile (default: {DEFAULT_AOT_PROFILE})",
    )
    parser.add_argument(
        "--target",
        default="native",
        help=(
            "Compilation target (native | wasm32-web | linux-x86_64-gnu | linux-aarch64-gnu | "
            "linux-arm64 | macos-arm64 | android-arm64 | ios-arm64 | ios-arm64-sim | "
            "windows-x86_64-msvc | or matching LLVM/Zig triple)"
        ),
    )
    parser.add_argument(
        "--web-threading",
        default="single",
        choices=["single", "shared"],
        help="Wasm32 web threading variant when --target wasm32-web (default: single)",
    )
    parser.add_argument(
        "--static-aot",
        action="store_true",
        help="Compile selected apps to static multi-module AOT .o files and emit tsfg_static_modules_gen.cpp",
    )
    parser.add_argument(
        "--static-out-dir",
        default=None,
        help="Output directory for static AOT .o files and tsfg_static_modules_gen.cpp",
    )
    parser.add_argument(
        "--static-gen-cpp",
        default=None,
        help="Optional explicit output path for generated tsfg_static_modules_gen.cpp (for Zig build DAG)",
    )
    parser.add_argument(
        "--static-obj-out",
        action="append",
        default=[],
        help="Optional repeatable slug=path mapping to copy/write specific static AOT .o outputs",
    )
    parser.add_argument("--clean", action="store_true", help="Pass --clean to tsfgc build")
    parser.add_argument("--only", default="", help="Optional comma-separated filter of project names")
    args = parser.parse_args()

    tsfgc_target = normalize_tsfgc_target(args.target)
    if tsfgc_target not in SUPPORTED_TARGETS:
        sys.stderr.write(
            f"[compile_tsfg_apps] Unsupported --target '{args.target}' "
            f"(normalized: '{tsfgc_target}'). Supported canonical targets: "
            f"{', '.join(SUPPORTED_TARGETS)}\n"
        )
        return 1

    if args.aot and tsfgc_target in STATIC_ONLY_TARGETS:
        sys.stderr.write(
            f"[compile_tsfg_apps] Dynamic AOT (--aot) is unsupported on static-only target "
            f"'{args.target}' (canonical: '{tsfgc_target}'); use --static-aot to emit static-obj "
            ".o archives (or omit --aot for .tbc).\n"
        )
        return 1

    tsfgc = Path(args.tsfgc).resolve()
    if not tsfgc.is_file():
        sys.stderr.write(f"[compile_tsfg_apps] tsfgc not found: {tsfgc}\n")
        return 1

    script_dir = Path(__file__).resolve().parent
    dong_root = Path(args.dong_root).resolve() if args.dong_root else script_dir.parent.parent.parent
    out_prefix = Path(args.out_prefix).resolve()
    dong_ui_dir = dong_root / "packages" / "dong-ui"
    dong_ui_src = dong_ui_dir / "src"
    stage_root = out_prefix / "tmp" / "tsfg-stage"
    dong_ui_cache_dir = out_prefix / "tmp" / "tsfg-cache" / "dong-ui"
    bin_data = out_prefix / "bin" / "data"
    share_dong = out_prefix / "share" / "dong"
    dong_ui_tpkg = share_dong / "dong_ui.tpkg"
    dong_ui_stamp = share_dong / ".dong_ui_sdk_stamp.json"

    static_out_dir: Path | None = None
    if args.static_aot:
        if args.static_out_dir:
            static_out_dir = Path(args.static_out_dir).resolve()
        elif tsfgc_target == "wasm32-web":
            static_out_dir = out_prefix / "web" / "static-aot"
        elif tsfgc_target != "native":
            static_out_dir = out_prefix / "tmp" / "static-aot" / tsfgc_target
        else:
            static_out_dir = out_prefix / "tmp" / "static-aot"

    static_obj_overrides: dict[str, Path] = {}
    for spec in args.static_obj_out:
        if "=" not in spec:
            sys.stderr.write(f"[compile_tsfg_apps] Invalid --static-obj-out '{spec}' (expected slug=path)\n")
            return 1
        k, v = spec.split("=", 1)
        san_k = sanitize_static_slug(k.strip())
        if san_k in static_obj_overrides:
            sys.stderr.write(f"[compile_tsfg_apps] Duplicate --static-obj-out slug '{san_k}'\n")
            return 1
        static_obj_overrides[san_k] = Path(v).resolve()

    only_filter = {s.strip() for s in args.only.split(",") if s.strip()}

    # 1. Build official @dong/ui package (dong_ui.tpkg with embedded sourceModules)
    need_rebuild_dong_ui = not only_filter or "dong_ui" in only_filter or not dong_ui_tpkg.is_file()
    expected_fp = read_sdk_fingerprint(tsfgc)
    expected_csid = expected_fp["contractSetId"] or None
    force_clean_dong_ui = bool(args.clean)

    stamped_fp: dict[str, str] | None = None
    if dong_ui_stamp.is_file():
        try:
            loaded = json.loads(dong_ui_stamp.read_text(encoding="utf-8"))
            if isinstance(loaded, dict):
                stamped_fp = {k: str(loaded.get(k) or "") for k in ("version", "contractSetId", "manifest_sha256")}
        except Exception:
            stamped_fp = None

    if any(expected_fp.values()) and stamped_fp != expected_fp:
        need_rebuild_dong_ui = True
        force_clean_dong_ui = True

    if not need_rebuild_dong_ui and dong_ui_tpkg.is_file():
        ok_v, out_v, _ = try_run_cmd([str(tsfgc), "pkg", "verify", str(dong_ui_tpkg)])
        actual_csid = None
        if ok_v:
            try:
                actual_csid = (json.loads(out_v).get("package") or {}).get("contractSetId")
            except Exception:
                actual_csid = None
        if not ok_v or (expected_csid and actual_csid and actual_csid != expected_csid):
            need_rebuild_dong_ui = True
            force_clean_dong_ui = True

    if need_rebuild_dong_ui:
        share_dong.mkdir(parents=True, exist_ok=True)
        dong_ui_cache_dir.mkdir(parents=True, exist_ok=True)
        run_cmd([str(tsfgc), "check", str(dong_ui_src / "index.ts")])
        pkg_cmd = [
            str(tsfgc),
            "build",
            str(dong_ui_dir),
            "--out",
            str(share_dong),
            "--cache",
            str(dong_ui_cache_dir),
        ]
        if force_clean_dong_ui:
            pkg_cmd.append("--clean")
        run_cmd(pkg_cmd)

        ok_v, verify_out, verify_err = try_run_cmd([str(tsfgc), "pkg", "verify", str(dong_ui_tpkg)])
        actual_csid = None
        if ok_v:
            try:
                actual_csid = (json.loads(verify_out).get("package") or {}).get("contractSetId")
            except Exception:
                actual_csid = None

        csid_mismatch = bool(expected_csid and actual_csid and actual_csid != expected_csid)
        if not ok_v or csid_mismatch:
            if not force_clean_dong_ui:
                print("  [tsfg-ui] Detected stale @dong/ui cache; rebuilding cleanly...")
                run_cmd([
                    str(tsfgc),
                    "build",
                    str(dong_ui_dir),
                    "--out",
                    str(share_dong),
                    "--cache",
                    str(dong_ui_cache_dir),
                    "--clean",
                ])
                run_cmd([str(tsfgc), "pkg", "verify", str(dong_ui_tpkg)])
            else:
                if verify_out:
                    sys.stderr.write(verify_out + "\n")
                if verify_err:
                    sys.stderr.write(verify_err + "\n")
                raise RuntimeError("tsfgc pkg verify failed on freshly rebuilt dong_ui.tpkg")

        dong_ui_stamp.write_text(json.dumps(expected_fp, indent=2) + "\n", encoding="utf-8", newline="\n")
        print(f"  [tsfg-ui] Built & verified dong_ui.tpkg -> {share_dong}")

    # 2. Collect all app, support, and regression test targets
    targets: list[tuple[str, Path, Path, list[tuple[Path, Path]]]] = [
        (
            "counter",
            dong_root / "examples" / "tsfg-counter",
            bin_data / "tsfg-counter",
            [(dong_root / "examples" / "tsfg-counter" / "index.html", bin_data / "tsfg-counter" / "index.html")],
        ),
        (
            "todo",
            dong_root / "examples" / "tsfg-todo",
            bin_data / "tsfg-todo",
            [(dong_root / "examples" / "tsfg-todo" / "index.html", bin_data / "tsfg-todo" / "index.html")],
        ),
        (
            "game_hud",
            dong_root / "examples" / "tsfg-game-hud",
            bin_data / "tsfg-game-hud",
            [(dong_root / "examples" / "tsfg-game-hud" / "index.html", bin_data / "tsfg-game-hud" / "index.html")],
        ),
        (
            "dong_devtools",
            dong_root / "packages" / "dong-devtools",
            bin_data / "devtools",
            [(dong_root / "packages" / "dong-devtools" / "index.html", bin_data / "devtools" / "index.html")],
        ),
        (
            "rpg_hud",
            dong_root / "examples" / "tsfg-rpg-hud",
            bin_data / "tsfg-rpg-hud",
            [(dong_root / "examples" / "tsfg-rpg-hud" / "index.html", bin_data / "tsfg-rpg-hud" / "index.html")],
        ),
        (
            "hud",
            dong_root / "examples" / "data" / "hud_tsfg",
            bin_data,
            [(dong_root / "examples" / "data" / "hud.html", bin_data / "hud.html")],
        ),
        (
            "interactive_demo",
            dong_root / "examples" / "data" / "interactive_demo_tsfg",
            bin_data,
            [],
        ),
        (
            "multiview",
            dong_root / "examples" / "data" / "multiview_1js",
            bin_data / "multiview_1js",
            [
                (dong_root / "examples" / "data" / "multiview_1js" / "main.html", bin_data / "multiview_1js" / "main.html"),
                (dong_root / "examples" / "data" / "multiview_1js" / "display.html", bin_data / "multiview_1js" / "display.html"),
            ],
        ),
    ]

    tsfg_tests_dir = dong_root / "examples" / "data" / "tests" / "tsfg"
    tsfg_test_names = [
        "test_dom_mutation",
        "test_closure_events",
        "test_signals",
        "test_timers_raf",
        "test_fuel_trap",
        "test_exception_isolation",
        "test_zero_gc_direct_draw",
        "test_multiview",
        "test_reentrant_unicode",
        "test_mixed_tier_tpak",
        "test_isolation_a",
        "test_isolation_b",
        "test_tpak_callbacks",
        "test_virtlist_keys",
    ]
    for name in tsfg_test_names:
        html_list = [(tsfg_tests_dir / f"{name}.html", bin_data / "tests" / "tsfg" / f"{name}.html")]
        if name == "test_multiview":
            html_list.append(
                (tsfg_tests_dir / "test_multiview_display.html", bin_data / "tests" / "tsfg" / "test_multiview_display.html")
            )
        if name == "test_isolation_a":
            html_list.append(
                (tsfg_tests_dir / "test_isolation.html", bin_data / "tests" / "tsfg" / "test_isolation.html")
            )
        targets.append((name, tsfg_tests_dir / name, bin_data / "tests" / "tsfg", html_list))

    static_records: list[dict[str, object]] = []
    seen_static_slugs: dict[str, str] = {}
    for name, proj_dir, out_dir, html_copies in targets:
        if only_filter and name not in only_filter:
            continue
        rec = build_staged_app(
            tsfgc=tsfgc,
            dong_root=dong_root,
            dong_ui_tpkg=dong_ui_tpkg,
            stage_root=stage_root,
            proj_dir=proj_dir,
            out_dir=out_dir,
            html_copies=html_copies,
            emit_aot=args.aot,
            aot_mode=args.mode,
            aot_profile=args.aot_profile,
            clean=args.clean,
            target=tsfgc_target,
            web_threading=args.web_threading,
            static_aot=args.static_aot,
            static_out_dir=static_out_dir,
            static_obj_overrides=static_obj_overrides,
            seen_static_slugs=seen_static_slugs,
        )
        if rec is not None:
            static_records.append(rec)

    if args.static_aot and static_out_dir is not None:
        built_slugs = {str(rec["slug"]) for rec in static_records}
        missing_overrides = sorted(s for s in static_obj_overrides if s not in built_slugs)
        if missing_overrides:
            sys.stderr.write(
                f"[compile_tsfg_apps] Requested static AOT app(s) not found in target registry: "
                f"{', '.join(missing_overrides)}\n"
            )
            return 1

        static_out_dir.mkdir(parents=True, exist_ok=True)
        gen_cpp_src = generate_static_modules_cpp(static_records, args.aot_profile)
        gen_cpp_path = static_out_dir / "tsfg_static_modules_gen.cpp"
        gen_cpp_path.write_text(gen_cpp_src, encoding="utf-8", newline="\n")

        if args.static_gen_cpp:
            explicit_gen = Path(args.static_gen_cpp).resolve()
            explicit_gen.parent.mkdir(parents=True, exist_ok=True)
            if explicit_gen != gen_cpp_path.resolve():
                explicit_gen.write_text(gen_cpp_src, encoding="utf-8", newline="\n")

        manifest_entries = [
            {
                "name": rec["name"],
                "slug": rec["slug"],
                "obj": rec["obj"],
                "tbc": rec["tbc"],
                "has_interpreted": rec["has_interpreted"],
            }
            for rec in static_records
        ]
        (static_out_dir / "static_modules_manifest.json").write_text(
            json.dumps(
                {
                    "target": tsfgc_target,
                    "web_threading": args.web_threading,
                    "aot_profile": args.aot_profile,
                    "register_fn": "dong_tsfg_register_generated_static_modules",
                    "gen_cpp": str(gen_cpp_path),
                    "modules": manifest_entries,
                },
                indent=2,
            )
            + "\n",
            encoding="utf-8",
            newline="\n",
        )
        print(
            f"  [tsfg-ui] Generated static AOT registry ({len(static_records)} modules) -> {gen_cpp_path}"
        )

    print("[tsfg-ui] All tsfg UI targets built successfully.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
