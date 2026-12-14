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


def run_cmd(cmd: list[str], cwd: Path | None = None) -> None:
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


def stage_project(
    proj_dir: Path,
    stage_dir: Path,
    dong_ui_tpkg: Path,
) -> tuple[str, Path]:
    manifest_path = proj_dir / "tsfg.project.json"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"Missing tsfg.project.json in {proj_dir}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    proj_name: str = manifest["name"]
    entry_file: str = manifest.get("entryFile", "src/main.ts")

    # Wire native .tpkg dependency for `@dong/ui`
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
    deps_list.append({"name": "@dong/ui", "path": tpkg_abs})
    manifest["dependencies"] = deps_list

    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True, exist_ok=True)

    (stage_dir / "tsfg.project.json").write_text(
        json.dumps(manifest, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    src_dir = proj_dir / "src"
    dst_src_dir = stage_dir / "src"
    dst_src_dir.mkdir(parents=True, exist_ok=True)

    entry_dst_resolved = (stage_dir / entry_file).resolve()
    for ts_file in src_dir.rglob("*.ts"):
        rel = ts_file.relative_to(src_dir)
        dst_file = dst_src_dir / rel
        dst_file.parent.mkdir(parents=True, exist_ok=True)
        content = ts_file.read_text(encoding="utf-8")
        if dst_file.resolve() == entry_dst_resolved and IMPORTS_DONG_UI_RE.search(content) is not None:
            content = inject_internal_dong_exports(content)
        dst_file.write_text(content, encoding="utf-8", newline="\n")

    return proj_name, stage_dir / entry_file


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
    clean: bool,
) -> None:
    rel_tag = proj_dir.relative_to(dong_root).as_posix().replace("/", "_")
    stage_dir = stage_root / rel_tag
    proj_name, staged_entry = stage_project(proj_dir, stage_dir, dong_ui_tpkg)

    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Static check (auto-discovers tsfg.project.json & links dong_ui.tpkg)
    run_cmd([str(tsfgc), "check", str(staged_entry)])

    # 2. Bytecode + metadata build (with optional AOT hot-dll / hot-so)
    build_cmd = [str(tsfgc), "build", str(stage_dir), "--out", str(out_dir)]
    if clean:
        build_cmd.append("--clean")
    run_cmd(build_cmd)

    # 3. Optional AOT hot-dll / hot-so build
    if emit_aot:
        ext = "so" if aot_mode.endswith("so") else "dll"
        aot_out = out_dir / f"{proj_name}.{ext}"
        run_cmd([
            str(tsfgc),
            "aot",
            str(staged_entry),
            "--mode",
            aot_mode,
            "--out",
            str(aot_out),
        ])

    # 4. Copy associated HTML files
    for src_html, dst_html in html_copies:
        if src_html.is_file():
            dst_html.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src_html, dst_html)

    mode_str = f".tbc + .{('so' if aot_mode.endswith('so') else 'dll')}" if emit_aot else ".tbc"
    print(f"  [tsfg-ui] Built {proj_name} ({mode_str}) -> {out_dir}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Compile @dong/ui and all Dong tsfg UI apps/tests.")
    parser.add_argument("--tsfgc", required=True, help="Path to tsfgc executable")
    parser.add_argument("--dong-root", default=None, help="Path to dong/ subdirectory (auto-detected if omitted)")
    parser.add_argument("--out-prefix", required=True, help="Output prefix (e.g., dong/zig-out)")
    parser.add_argument("--aot", action="store_true", help="Also compile AOT hot-dll / hot-so artifacts")
    parser.add_argument(
        "--mode",
        default="hot-dll" if os.name == "nt" else "hot-so",
        choices=["hot-dll", "hot-so"],
        help="AOT shared library mode (default: hot-dll on Windows, hot-so on Linux)",
    )
    parser.add_argument("--clean", action="store_true", help="Pass --clean to tsfgc build")
    parser.add_argument("--only", default="", help="Optional comma-separated filter of project names")
    args = parser.parse_args()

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
    bin_data = out_prefix / "bin" / "data"
    share_dong = out_prefix / "share" / "dong"
    dong_ui_tpkg = share_dong / "dong_ui.tpkg"

    only_filter = {s.strip() for s in args.only.split(",") if s.strip()}

    # 1. Build official @dong/ui package (dong_ui.tpkg with embedded sourceModules)
    if not only_filter or "dong_ui" in only_filter or not dong_ui_tpkg.is_file():
        share_dong.mkdir(parents=True, exist_ok=True)
        run_cmd([str(tsfgc), "check", str(dong_ui_src / "index.ts")])
        pkg_cmd = [str(tsfgc), "build", str(dong_ui_dir), "--out", str(share_dong)]
        if args.clean:
            pkg_cmd.append("--clean")
        run_cmd(pkg_cmd)
        run_cmd([str(tsfgc), "pkg", "verify", str(dong_ui_tpkg)])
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
    ]
    for name in tsfg_test_names:
        html_list = [(tsfg_tests_dir / f"{name}.html", bin_data / "tests" / "tsfg" / f"{name}.html")]
        if name == "test_multiview":
            html_list.append(
                (tsfg_tests_dir / "test_multiview_display.html", bin_data / "tests" / "tsfg" / "test_multiview_display.html")
            )
        targets.append((name, tsfg_tests_dir / name, bin_data / "tests" / "tsfg", html_list))

    for name, proj_dir, out_dir, html_copies in targets:
        if only_filter and name not in only_filter:
            continue
        build_staged_app(
            tsfgc=tsfgc,
            dong_root=dong_root,
            dong_ui_tpkg=dong_ui_tpkg,
            stage_root=stage_root,
            proj_dir=proj_dir,
            out_dir=out_dir,
            html_copies=html_copies,
            emit_aot=args.aot,
            aot_mode=args.mode,
            clean=args.clean,
        )

    print("[tsfg-ui] All tsfg UI targets built successfully.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
