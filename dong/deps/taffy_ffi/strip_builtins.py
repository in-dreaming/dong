#!/usr/bin/env python3
"""Strip prebuilt compiler_builtins objects from libdong_taffy.a.

Stable Rust staticlib archives bundle prebuilt compiler_builtins objects
(including fallback math routines such as weak `fmodf` that reference
`rust_eh_personality`). Keeping only `dong_taffy-*.rcgu.o` shrinks the
archive from ~3.7-5.3 MiB to ~350-510 KiB and lets lld / ld.lld / GNU ld
resolve all remaining imports cleanly from libc and libm without `-u fmodf`
hacks.
"""

from __future__ import annotations

import argparse
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ALLOWED_UNDEFINED_SYMBOLS = frozenset({
    "__chkstk",
    "___chkstk_ms",
    "_fltused",
    "__linear_memory",
    "__stack_pointer",
    "__indirect_function_table",
    "__wasm_call_ctors",
    "abort",
    "bcmp",
    "calloc",
    "ceilf",
    "copysignf",
    "fabsf",
    "floorf",
    "fmodf",
    "free",
    "malloc",
    "memcmp",
    "memcpy",
    "memmove",
    "memset",
    "realloc",
    "roundf",
    "sqrtf",
    "truncf",
})


def resolve_ar_cmd(explicit: str | None) -> list[str]:
    if explicit:
        return shlex.split(explicit, posix=(os.name != "nt"))
    env_ar = os.environ.get("AR", "").strip()
    if env_ar:
        return shlex.split(env_ar, posix=(os.name != "nt"))
    for name in ("llvm-ar", "ar"):
        found = shutil.which(name)
        if found:
            return [found]
    zig = shutil.which("zig")
    if zig:
        return [zig, "ar"]
    raise RuntimeError(
        "No archive tool found. Install llvm-ar/ar or ensure `zig` is on PATH, or pass --ar."
    )


def resolve_nm_cmd(explicit: str | None) -> list[str] | None:
    if explicit:
        return shlex.split(explicit, posix=(os.name != "nt"))
    env_nm = os.environ.get("NM", "").strip()
    if env_nm:
        return shlex.split(env_nm, posix=(os.name != "nt"))
    for name in ("llvm-nm", "nm"):
        found = shutil.which(name)
        if found:
            return [found]
    return None


def run_tool(cmd: list[str]) -> str:
    proc = subprocess.run(cmd, check=True, text=True, capture_output=True)
    return proc.stdout


def extract_undefined_symbols(nm_cmd: list[str], obj_path: Path) -> set[str]:
    out = run_tool([*nm_cmd, "-u", str(obj_path)])
    syms: set[str] = set()
    for line in out.splitlines():
        parts = line.split()
        if not parts:
            continue
        # Handle both `U sym` and `0000... U sym` forms.
        sym = parts[-1]
        # Strip optional leading underscore on Mach-O or @VERSION suffix on ELF.
        sym = sym.split("@", 1)[0]
        if sym.startswith("_") and sym[1:] in ALLOWED_UNDEFINED_SYMBOLS:
            sym = sym[1:]
        syms.add(sym)
    return syms


def strip_archive(
    input_path: Path,
    output_path: Path,
    ar_cmd: list[str],
    nm_cmd: list[str] | None,
    dry_run: bool = False,
) -> int:
    if not input_path.is_file():
        print(f"ERROR: input archive not found: {input_path}", file=sys.stderr)
        return 1

    before_size = input_path.stat().st_size
    members = [m.strip() for m in run_tool([*ar_cmd, "t", str(input_path)]).splitlines() if m.strip()]
    keep_members = [m for m in members if m.startswith("dong_taffy-") and m.endswith(".rcgu.o")]
    if not keep_members:
        print(f"ERROR: no dong_taffy-*.rcgu.o members found in {input_path}", file=sys.stderr)
        return 1

    if dry_run:
        print(
            f"DRY-RUN {input_path}: {len(members)} -> {len(keep_members)} member(s) "
            f"kept: {', '.join(keep_members)}"
        )
        return 0

    output_path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="dong_taffy_strip_") as tmpdir:
        tmp = Path(tmpdir)
        for member in keep_members:
            subprocess.run(
                [*ar_cmd, "x", str(input_path.resolve()), member],
                cwd=tmp,
                check=True,
            )

        extracted = [tmp / m for m in keep_members]
        all_undef: set[str] = set()
        if nm_cmd is not None:
            for obj in extracted:
                all_undef |= extract_undefined_symbols(nm_cmd, obj)

            unexpected = sorted(all_undef - ALLOWED_UNDEFINED_SYMBOLS)
            if unexpected:
                print(
                    f"ERROR: unexpected non-libc/libm undefined symbol(s) in {keep_members}: "
                    + ", ".join(unexpected),
                    file=sys.stderr,
                )
                return 1
        else:
            print(
                "NOTE: llvm-nm/nm not found; skipping undefined-symbol audit "
                "(archive filtering still runs via " + " ".join(ar_cmd) + ")."
            )

        tmp_out = output_path.with_name(output_path.name + ".tmp")
        if tmp_out.exists():
            tmp_out.unlink()

        # Prefer deterministic archive creation when GNU/LLVM ar supports 'D'.
        probe = subprocess.run(
            [*ar_cmd, "rcsD", str(tmp_out.resolve()), *[str(p) for p in extracted]],
            capture_output=True,
            text=True,
        )
        if probe.returncode != 0:
            if tmp_out.exists():
                tmp_out.unlink()
            subprocess.run(
                [*ar_cmd, "rcs", str(tmp_out.resolve()), *[str(p) for p in extracted]],
                check=True,
            )

        os.replace(tmp_out, output_path)

    after_size = output_path.stat().st_size
    print(
        f"Stripped {input_path} -> {output_path}: "
        f"{len(members)} -> {len(keep_members)} member(s), "
        f"{before_size} -> {after_size} bytes "
        f"(saved {before_size - after_size} bytes)"
    )
    if nm_cmd is not None:
        print("Undefined symbols: " + ", ".join(sorted(all_undef)))
    return 0


def main() -> int:
    default_lib = Path(__file__).resolve().parent / "target" / "release" / "libdong_taffy.a"
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-i", "--input", type=Path, default=default_lib, help="Input staticlib archive")
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        default=None,
        help="Output archive path (defaults to replacing --input in place)",
    )
    parser.add_argument(
        "--ar",
        default=None,
        help="Archive executable command (default: $AR, llvm-ar, ar, or `zig ar`)",
    )
    parser.add_argument(
        "--nm",
        default=None,
        help="Symbol listing executable command (default: $NM, llvm-nm, or nm; optional)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Inspect archive members without writing --output",
    )
    args = parser.parse_args()

    try:
        ar_cmd = resolve_ar_cmd(args.ar)
    except RuntimeError as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1
    nm_cmd = resolve_nm_cmd(args.nm)

    out = args.output if args.output is not None else args.input
    return strip_archive(args.input, out, ar_cmd, nm_cmd, dry_run=args.dry_run)


if __name__ == "__main__":
    raise SystemExit(main())
