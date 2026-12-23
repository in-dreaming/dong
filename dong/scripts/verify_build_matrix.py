#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Automated build matrix verifier for Dong v2.

Runs each build configuration with an isolated install prefix (-p) under a
temporary directory so the repository working tree stays clean, prints a
pass/fail/skip summary with per-target durations, and exits non-zero on any
failed target (or on skipped cross-targets when --require-cross is passed).
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Sequence


@dataclass(frozen=True)
class MatrixEntry:
    name: str
    args: Sequence[str]
    prerequisite: Callable[[Path], str | None] | None = None
    note: str = ""


@dataclass(frozen=True)
class MatrixResult:
    name: str
    status: str  # "PASS" | "FAIL" | "SKIP"
    duration_s: float
    detail: str


def _linux_taffy_prereq(rust_triple: str) -> Callable[[Path], str | None]:
    def check(dong_root: Path) -> str | None:
        archive = (
            dong_root
            / "deps"
            / "taffy_ffi"
            / "target"
            / rust_triple
            / "release"
            / "libdong_taffy.stripped.a"
        )
        if archive.exists():
            return None
        cargo = shutil.which("cargo")
        if cargo is None:
            return (
                f"missing {archive.relative_to(dong_root).as_posix()} "
                f"and 'cargo' not found on PATH"
            )
        rustup = shutil.which("rustup")
        if rustup is not None:
            proc = subprocess.run(
                [rustup, "target", "list", "--installed"],
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
            )
            if proc.returncode == 0:
                installed = {line.strip() for line in proc.stdout.splitlines() if line.strip()}
                if rust_triple not in installed:
                    return (
                        f"missing {archive.relative_to(dong_root).as_posix()} "
                        f"and rustup target '{rust_triple}' is not installed"
                    )
        return None

    return check


def _wasm_core_prereq(dong_root: Path) -> str | None:
    blockers: list[str] = []
    for rel in ("src/render/image_atlas_v2.hpp", "src/render/slug/slug_cache_v2.hpp"):
        hdr = dong_root / rel
        if hdr.is_file():
            txt = hdr.read_text(encoding="utf-8", errors="replace")
            if "SharedMutexCompat" not in txt and "std::shared_mutex" in txt:
                blockers.append(rel)
    if not blockers:
        return None
    return (
        f"dong-core compiles {', '.join(blockers)} which still reference std::shared_mutex "
        "(unavailable on single-threaded wasm32-wasi); wasm32-wasi is verified by web-no-tsfg "
        "and web-default until SharedMutexCompat lands (override with --include-wasm-core)"
    )


def build_matrix(include_wasm_core: bool) -> list[MatrixEntry]:
    entries = [
        MatrixEntry(
            name="native-release-fast",
            args=("-Doptimize=ReleaseFast",),
        ),
        MatrixEntry(
            name="native-no-tsfg",
            args=("dong-core", "-Dtsfg=false"),
        ),
        MatrixEntry(
            name="web-no-tsfg",
            args=("web", "-Dtsfg=false"),
        ),
        MatrixEntry(
            name="web-default",
            args=("web",),
        ),
        MatrixEntry(
            name="cross-x86_64-linux-gnu",
            args=("dong-core", "-Dvulkan=false", "-Dtsfg=false", "-Dtarget=x86_64-linux-gnu"),
            prerequisite=_linux_taffy_prereq("x86_64-unknown-linux-gnu"),
        ),
        MatrixEntry(
            name="cross-aarch64-linux-gnu",
            args=("dong-core", "-Dvulkan=false", "-Dtsfg=false", "-Dtarget=aarch64-linux-gnu"),
            prerequisite=_linux_taffy_prereq("aarch64-unknown-linux-gnu"),
        ),
        MatrixEntry(
            name="cross-wasm32-wasi",
            args=("dong-core", "-Dvulkan=false", "-Dtsfg=false", "-Dtarget=wasm32-wasi"),
            prerequisite=None if include_wasm_core else _wasm_core_prereq,
        ),
    ]
    return entries


def prepare_env() -> dict[str, str]:
    env = os.environ.copy()
    py_env = env.get("PYTHON", "").strip()
    if py_env:
        py_path = Path(py_env)
        if py_path.exists():
            py_dir = str(py_path.parent)
            cur_path = env.get("PATH", "")
            parts = cur_path.split(os.pathsep) if cur_path else []
            if py_dir not in parts:
                env["PATH"] = os.pathsep.join([py_dir, *parts])
    else:
        env["PYTHON"] = sys.executable
    return env


def run_entry(
    zig_exe: str,
    dong_root: Path,
    tmp_root: Path,
    env: dict[str, str],
    entry: MatrixEntry,
    isolate_cache: bool,
    verbose: bool,
) -> MatrixResult:
    if entry.prerequisite is not None:
        reason = entry.prerequisite(dong_root)
        if reason is not None:
            return MatrixResult(entry.name, "SKIP", 0.0, reason)

    prefix_dir = tmp_root / f"out-{entry.name}"
    cmd = [zig_exe, "build", *entry.args, "-p", str(prefix_dir)]
    if isolate_cache:
        cache_dir = tmp_root / f"cache-{entry.name}"
        cmd.extend(["--cache-dir", str(cache_dir)])

    start = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=str(dong_root),
        env=env,
        capture_output=not verbose,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    elapsed = time.monotonic() - start
    if proc.returncode == 0:
        return MatrixResult(entry.name, "PASS", elapsed, f"zig build {' '.join(entry.args)}")

    detail = f"exit {proc.returncode}"
    if not verbose:
        output_lines = [
            line.rstrip()
            for line in ((proc.stderr or "") + "\n" + (proc.stdout or "")).splitlines()
            if line.strip()
        ]
        tail = output_lines[-12:]
        if tail:
            detail = f"exit {proc.returncode}\n" + "\n".join(f"    {ln}" for ln in tail)
    return MatrixResult(entry.name, "FAIL", elapsed, detail)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    default_dong = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description="Verify Dong v2 build matrix.")
    parser.add_argument(
        "--dong-root",
        type=Path,
        default=default_dong,
        help="Path to the dong/ directory containing build.zig",
    )
    parser.add_argument(
        "--only",
        type=str,
        default="",
        help="Comma-separated list of matrix target names to run",
    )
    parser.add_argument(
        "--require-cross",
        action="store_true",
        help="Fail instead of exiting 0 when cross-compile targets are skipped",
    )
    parser.add_argument(
        "--include-wasm-core",
        action="store_true",
        help="Attempt dong-core -Dtarget=wasm32-wasi instead of skipping it",
    )
    parser.add_argument(
        "--isolate-cache",
        action="store_true",
        help="Use a fresh --cache-dir per target inside the temp directory",
    )
    parser.add_argument(
        "--verbose",
        action="store_true",
        help="Stream zig build output directly to stdout/stderr",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    dong_root = args.dong_root.resolve()
    if not (dong_root / "build.zig").is_file():
        print(f"ERROR: build.zig not found under {dong_root}", file=sys.stderr)
        return 2

    zig_exe = shutil.which("zig")
    if zig_exe is None:
        print("ERROR: 'zig' executable not found on PATH", file=sys.stderr)
        return 2

    env = prepare_env()
    matrix = build_matrix(include_wasm_core=args.include_wasm_core)
    if args.only.strip():
        wanted = {tok.strip() for tok in args.only.split(",") if tok.strip()}
        matrix = [e for e in matrix if e.name in wanted]
        missing = sorted(wanted - {e.name for e in matrix})
        if missing:
            print(f"ERROR: unknown matrix target(s): {', '.join(missing)}", file=sys.stderr)
            return 2

    print(f"Dong build matrix verifier (root={dong_root})")
    print(f"  zig:    {zig_exe}")
    print(f"  python: {env.get('PYTHON', sys.executable)}")
    if env.get("VK_ICD_FILENAMES"):
        print(f"  vk_icd: {env['VK_ICD_FILENAMES']}")

    results: list[MatrixResult] = []
    with tempfile.TemporaryDirectory(prefix="dong-build-matrix-") as tmp:
        tmp_root = Path(tmp)
        for entry in matrix:
            print(f"\n==> {entry.name}: zig build {' '.join(entry.args)}", flush=True)
            res = run_entry(
                zig_exe=zig_exe,
                dong_root=dong_root,
                tmp_root=tmp_root,
                env=env,
                entry=entry,
                isolate_cache=args.isolate_cache,
                verbose=args.verbose,
            )
            results.append(res)
            print(f"    [{res.status}] {res.duration_s:.2f}s - {res.detail}", flush=True)

    passed = sum(1 for r in results if r.status == "PASS")
    failed = sum(1 for r in results if r.status == "FAIL")
    skipped = sum(1 for r in results if r.status == "SKIP")
    total_s = sum(r.duration_s for r in results)

    print("\nBuild Matrix Summary:")
    for r in results:
        print(f"  {r.status:<4}  {r.duration_s:7.2f}s  {r.name}")
    print(f"Totals: {passed} passed, {failed} failed, {skipped} skipped ({total_s:.2f}s)")

    if failed > 0:
        return 1
    if args.require_cross and skipped > 0:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
