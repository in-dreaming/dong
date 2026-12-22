#!/usr/bin/env python3
"""Strip prebuilt compiler_builtins objects from libdong_taffy.a.

Stable Rust staticlib archives bundle prebuilt compiler_builtins objects
(including fallback math routines such as weak `fmodf` that reference
`rust_eh_personality`). Keeping only `dong_taffy-*.rcgu.o` shrinks the
archive from ~5.3 MiB to ~510 KiB and lets lld / ld.lld / GNU ld resolve
all remaining imports cleanly from libc and libm without `-u fmodf` hacks.
"""

from __future__ import annotations

import argparse
import os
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


def resolve_binutil(env_var: str, names: list[str]) -> str:
    val = os.environ.get(env_var)
    if val:
        return val
    for name in names:
        found = shutil.which(name)
        if found:
            return found
    # Common Windows LLVM / VS Build Tools fallback locations
    if os.name == "nt":
        candidates = [
            Path(r"E:\env\vs2022buildtools\VC\Tools\Llvm\x64\bin"),
            Path(r"C:\Program Files\LLVM\bin"),
            Path(r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\Llvm\x64\bin"),
            Path(r"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin"),
        ]
        for base in candidates:
            for name in names:
                exe = base / (name if name.endswith(".exe") else f"{name}.exe")
                if exe.is_file():
                    return str(exe)
    return names[0]


def run_tool(cmd: list[str]) -> str:
    proc = subprocess.run(cmd, check=True, text=True, capture_output=True)
    return proc.stdout


def extract_undefined_symbols(nm_tool: str, obj_path: Path) -> set[str]:
    out = run_tool([nm_tool, "-u", str(obj_path)])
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


def strip_archive(input_path: Path, output_path: Path, ar_tool: str, nm_tool: str) -> int:
    if not input_path.is_file():
        print(f"ERROR: input archive not found: {input_path}", file=sys.stderr)
        return 1

    before_size = input_path.stat().st_size
    members = [m.strip() for m in run_tool([ar_tool, "t", str(input_path)]).splitlines() if m.strip()]
    keep_members = [m for m in members if m.startswith("dong_taffy-") and m.endswith(".rcgu.o")]
    if not keep_members:
        print(f"ERROR: no dong_taffy-*.rcgu.o members found in {input_path}", file=sys.stderr)
        return 1

    output_path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="dong_taffy_strip_") as tmpdir:
        tmp = Path(tmpdir)
        for member in keep_members:
            subprocess.run(
                [ar_tool, "x", str(input_path.resolve()), member],
                cwd=tmp,
                check=True,
            )

        extracted = [tmp / m for m in keep_members]
        all_undef: set[str] = set()
        for obj in extracted:
            all_undef |= extract_undefined_symbols(nm_tool, obj)

        unexpected = sorted(all_undef - ALLOWED_UNDEFINED_SYMBOLS)
        if unexpected:
            print(
                f"ERROR: unexpected non-libc/libm undefined symbol(s) in {keep_members}: "
                + ", ".join(unexpected),
                file=sys.stderr,
            )
            return 1

        tmp_out = output_path.with_name(output_path.name + ".tmp")
        if tmp_out.exists():
            tmp_out.unlink()

        # Prefer deterministic archive creation when GNU/LLVM ar supports 'D'.
        ar_flags = "rcsD"
        probe = subprocess.run(
            [ar_tool, ar_flags, str(tmp_out.resolve()), *[str(p) for p in extracted]],
            capture_output=True,
            text=True,
        )
        if probe.returncode != 0:
            if tmp_out.exists():
                tmp_out.unlink()
            subprocess.run(
                [ar_tool, "rcs", str(tmp_out.resolve()), *[str(p) for p in extracted]],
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
        default=resolve_binutil("AR", ["llvm-ar", "ar"]),
        help="ar executable",
    )
    parser.add_argument(
        "--nm",
        default=resolve_binutil("NM", ["llvm-nm", "nm"]),
        help="nm executable",
    )
    args = parser.parse_args()

    out = args.output if args.output is not None else args.input
    return strip_archive(args.input, out, args.ar, args.nm)


if __name__ == "__main__":
    raise SystemExit(main())
