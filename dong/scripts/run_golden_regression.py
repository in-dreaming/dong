# SPDX-License-Identifier: MIT
"""Deterministic Lavapipe golden visual regression runner for Dong v2.

Usage:
    python scripts/run_golden_regression.py           # verify all pages against baselines
    python scripts/run_golden_regression.py --update  # regenerate PNG baselines in tests/golden/baselines/
"""

from __future__ import annotations

import argparse
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

WIDTH = 640
HEIGHT = 480
SCENE3D_WIDTH = 640
SCENE3D_HEIGHT = 360
SCENE3D_BASELINE_NAME = "scene3d_gallery.png"
MAX_RMSE = 2.0
MIN_STDDEV = 8.0

DONG_ROOT = Path(__file__).resolve().parent.parent
GOLDEN_DIR = DONG_ROOT / "tests" / "golden"
BASELINE_DIR = GOLDEN_DIR / "baselines"


def resolve_bin(base_name: str) -> Path | None:
    for name in (f"{base_name}.exe", base_name):
        candidate = DONG_ROOT / "zig-out" / "bin" / name
        if candidate.is_file():
            return candidate
    return None


def resolve_html_render_test() -> Path:
    exe = resolve_bin("html_render_test")
    if exe is not None:
        return exe
    raise FileNotFoundError("html_render_test not found under zig-out/bin/. Run `zig build examples -Doptimize=ReleaseFast`.")


def probe_default_icd() -> str | None:
    if sys.platform.startswith("linux"):
        icd_dir = Path("/usr/share/vulkan/icd.d")
        if icd_dir.is_dir():
            matches = sorted(icd_dir.glob("lvp_icd*.json"))
            if matches:
                return str(matches[0])
    return None


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def decode_png_rgba(path: Path) -> tuple[int, int, bytes]:
    """Minimal zero-dependency PNG decoder supporting 8-bit RGB/RGBA non-interlaced PNGs."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: invalid PNG signature")
    pos = 8
    width = height = bit_depth = color_type = 0
    idat = bytearray()
    while pos < len(data):
        length = struct.unpack(">I", data[pos : pos + 4])[0]
        ctype = data[pos + 4 : pos + 8]
        chunk = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, comp, flt, interlace = struct.unpack(">IIBBBBB", chunk)
            if bit_depth != 8 or comp != 0 or flt != 0 or interlace != 0:
                raise ValueError(f"{path}: unsupported PNG format depth={bit_depth} color={color_type} interlace={interlace}")
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break

    if color_type == 6:
        bpp = 4
    elif color_type == 2:
        bpp = 3
    else:
        raise ValueError(f"{path}: unsupported PNG color_type={color_type}")

    raw = zlib.decompress(bytes(idat))
    stride = width * bpp
    rows = bytearray(height * stride)
    src = 0
    for y in range(height):
        flt = raw[src]
        src += 1
        row_start = y * stride
        prev_start = row_start - stride
        for x in range(stride):
            val = raw[src]
            src += 1
            a = rows[row_start + x - bpp] if x >= bpp else 0
            b = rows[prev_start + x] if y > 0 else 0
            c = rows[prev_start + x - bpp] if (y > 0 and x >= bpp) else 0
            if flt == 0:
                recon = val
            elif flt == 1:
                recon = (val + a) & 0xFF
            elif flt == 2:
                recon = (val + b) & 0xFF
            elif flt == 3:
                recon = (val + ((a + b) >> 1)) & 0xFF
            elif flt == 4:
                recon = (val + _paeth(a, b, c)) & 0xFF
            else:
                raise ValueError(f"{path}: unknown PNG filter {flt}")
            rows[row_start + x] = recon

    if bpp == 4:
        return width, height, bytes(rows)
    rgba = bytearray(width * height * 4)
    for i in range(width * height):
        rgba[i * 4 + 0] = rows[i * 3 + 0]
        rgba[i * 4 + 1] = rows[i * 3 + 1]
        rgba[i * 4 + 2] = rows[i * 3 + 2]
        rgba[i * 4 + 3] = 255
    return width, height, bytes(rgba)


def write_compressed_png_rgba(path: Path, width: int, height: int, rgba: bytes) -> None:
    """Re-encodes RGBA8 pixels as a compact lossless zlib-level-9 PNG."""
    def chunk(ctype: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + ctype + payload + struct.pack(">I", zlib.crc32(ctype + payload) & 0xFFFFFFFF)

    stride = width * 4
    raw = bytearray((stride + 1) * height)
    for y in range(height):
        raw[y * (stride + 1)] = 0
        raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)] = rgba[y * stride : (y + 1) * stride]
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 9)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b""))


def compute_stddev_rgb(rgba: bytes) -> float:
    n = len(rgba) // 4
    if n == 0:
        return 0.0
    total = 0.0
    total_sq = 0.0
    for i in range(0, len(rgba), 4):
        lum = 0.299 * rgba[i] + 0.587 * rgba[i + 1] + 0.114 * rgba[i + 2]
        total += lum
        total_sq += lum * lum
    mean = total / n
    var = max(0.0, (total_sq / n) - mean * mean)
    return math.sqrt(var)


def compute_rmse_rgba(a: bytes, b: bytes) -> float:
    if len(a) != len(b):
        return float("inf")
    sq_sum = 0
    for x, y in zip(a, b):
        d = x - y
        sq_sum += d * d
    return math.sqrt(sq_sum / len(a))


def render_page(exe: Path, html_path: Path, out_png: Path, env: dict[str, str]) -> None:
    cmd = [str(exe), str(html_path), str(out_png), str(WIDTH), str(HEIGHT), "--software"]
    proc = subprocess.run(cmd, cwd=str(DONG_ROOT), env=env, capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(
            f"html_render_test failed ({proc.returncode}) for {html_path.name}:\n{proc.stdout}\n{proc.stderr}"
        )


def render_scene3d(exe: Path, out_png: Path, env: dict[str, str]) -> None:
    run_env = env.copy()
    run_env.setdefault("DONG_PREFER_SOFTWARE", "1")
    # Pin resource root to examples/data so the 3D golden baseline is identical
    # whether or not `zig build tsfg-ui` populated a partial zig-out/bin/data.
    run_env.setdefault("DONG_DATA_ROOT", str(DONG_ROOT / "examples" / "data"))
    cmd = [
        str(exe),
        "--width",
        str(SCENE3D_WIDTH),
        "--height",
        str(SCENE3D_HEIGHT),
        "--headless",
        "--frames",
        "2",
        "--dump",
        str(out_png),
    ]
    proc = subprocess.run(cmd, cwd=str(DONG_ROOT), env=run_env, capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(
            f"3d_screens_simple failed ({proc.returncode}):\n{proc.stdout}\n{proc.stderr}"
        )


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Dong v2 Lavapipe golden visual regression suite.")
    parser.add_argument("--update", action="store_true", help="Regenerate PNG baselines under tests/golden/baselines/.")
    parser.add_argument("--max-rmse", type=float, default=MAX_RMSE, help=f"Maximum allowed RGBA RMSE (default: {MAX_RMSE}).")
    parser.add_argument("--no-3d", action="store_true", help="Skip the 3D Scene3D golden baseline check.")
    args = parser.parse_args()

    exe = resolve_html_render_test()
    scene3d_exe = None if args.no_3d else resolve_bin("3d_screens_simple")
    pages = sorted(GOLDEN_DIR.glob("*.html"))
    if not pages:
        print(f"ERROR: no golden HTML pages found in {GOLDEN_DIR}", file=sys.stderr)
        return 1

    env = os.environ.copy()
    if "VK_ICD_FILENAMES" not in env:
        default_icd = probe_default_icd()
        if default_icd is not None:
            env["VK_ICD_FILENAMES"] = default_icd

    if args.update:
        BASELINE_DIR.mkdir(parents=True, exist_ok=True)
        for page in pages:
            out_png = BASELINE_DIR / f"{page.stem}.png"
            render_page(exe, page, out_png, env)
            w, h, rgba = decode_png_rgba(out_png)
            if w != WIDTH or h != HEIGHT:
                print(f"FAIL: {page.name} rendered {w}x{h}, expected {WIDTH}x{HEIGHT}", file=sys.stderr)
                return 1
            sd = compute_stddev_rgb(rgba)
            if sd < MIN_STDDEV:
                print(f"FAIL: {page.name} blank/low-variance baseline (stddev={sd:.2f})", file=sys.stderr)
                return 1
            write_compressed_png_rgba(out_png, w, h, rgba)
            print(f"  UPDATED: {out_png.name} ({w}x{h}, {out_png.stat().st_size} B, stddev={sd:.2f})")
        updated_3d = 0
        if scene3d_exe is not None:
            out_3d = BASELINE_DIR / SCENE3D_BASELINE_NAME
            render_scene3d(scene3d_exe, out_3d, env)
            w, h, rgba = decode_png_rgba(out_3d)
            if w != SCENE3D_WIDTH or h != SCENE3D_HEIGHT:
                print(f"FAIL: {SCENE3D_BASELINE_NAME} rendered {w}x{h}, expected {SCENE3D_WIDTH}x{SCENE3D_HEIGHT}", file=sys.stderr)
                return 1
            sd = compute_stddev_rgb(rgba)
            if sd < MIN_STDDEV:
                print(f"FAIL: {SCENE3D_BASELINE_NAME} blank/low-variance baseline (stddev={sd:.2f})", file=sys.stderr)
                return 1
            write_compressed_png_rgba(out_3d, w, h, rgba)
            print(f"  UPDATED: {out_3d.name} ({w}x{h}, {out_3d.stat().st_size} B, stddev={sd:.2f})")
            updated_3d = 1
        elif not args.no_3d:
            print("  SKIP: 3d_screens_simple not found under zig-out/bin/; 3D baseline not updated.")
        print(f"Updated {len(pages)} 2D + {updated_3d} 3D golden baselines in {BASELINE_DIR}.")
        return 0

    failures = 0
    passed_3d = 0
    with tempfile.TemporaryDirectory(prefix="dong-golden-") as tmp_dir:
        tmp_path = Path(tmp_dir)
        for page in pages:
            baseline_png = BASELINE_DIR / f"{page.stem}.png"
            if not baseline_png.is_file():
                print(f"  FAIL: {page.name} missing baseline {baseline_png}")
                failures += 1
                continue
            actual_png = tmp_path / f"{page.stem}.png"
            render_page(exe, page, actual_png, env)
            aw, ah, a_rgba = decode_png_rgba(actual_png)
            bw, bh, b_rgba = decode_png_rgba(baseline_png)
            if (aw, ah) != (WIDTH, HEIGHT) or (bw, bh) != (WIDTH, HEIGHT):
                print(f"  FAIL: {page.name} dimension mismatch actual={aw}x{ah} baseline={bw}x{bh}")
                failures += 1
                continue
            sd = compute_stddev_rgb(a_rgba)
            if sd < MIN_STDDEV:
                print(f"  FAIL: {page.name} blank/low-variance render (stddev={sd:.2f} < {MIN_STDDEV})")
                failures += 1
                continue
            rmse = compute_rmse_rgba(a_rgba, b_rgba)
            if rmse > args.max_rmse:
                print(f"  FAIL: {page.name} RMSE={rmse:.3f} > {args.max_rmse:.3f} (stddev={sd:.2f})")
                failures += 1
            else:
                print(f"  PASS: {page.name} ({aw}x{ah}, stddev={sd:.2f}, RMSE={rmse:.3f})")

        if not args.no_3d:
            if scene3d_exe is None:
                print("  SKIP: scene3d_gallery (3d_screens_simple not found under zig-out/bin/)")
            else:
                baseline_3d = BASELINE_DIR / SCENE3D_BASELINE_NAME
                if not baseline_3d.is_file():
                    print(f"  FAIL: {SCENE3D_BASELINE_NAME} missing baseline {baseline_3d}")
                    failures += 1
                else:
                    actual_3d = tmp_path / SCENE3D_BASELINE_NAME
                    render_scene3d(scene3d_exe, actual_3d, env)
                    aw, ah, a_rgba = decode_png_rgba(actual_3d)
                    bw, bh, b_rgba = decode_png_rgba(baseline_3d)
                    if (aw, ah) != (SCENE3D_WIDTH, SCENE3D_HEIGHT) or (bw, bh) != (SCENE3D_WIDTH, SCENE3D_HEIGHT):
                        print(f"  FAIL: {SCENE3D_BASELINE_NAME} dimension mismatch actual={aw}x{ah} baseline={bw}x{bh}")
                        failures += 1
                    else:
                        sd = compute_stddev_rgb(a_rgba)
                        if sd < MIN_STDDEV:
                            print(f"  FAIL: {SCENE3D_BASELINE_NAME} blank/low-variance render (stddev={sd:.2f} < {MIN_STDDEV})")
                            failures += 1
                        else:
                            rmse = compute_rmse_rgba(a_rgba, b_rgba)
                            if rmse > args.max_rmse:
                                print(f"  FAIL: {SCENE3D_BASELINE_NAME} RMSE={rmse:.3f} > {args.max_rmse:.3f} (stddev={sd:.2f})")
                                failures += 1
                            else:
                                print(f"  PASS: {SCENE3D_BASELINE_NAME} ({aw}x{ah}, stddev={sd:.2f}, RMSE={rmse:.3f})")
                                passed_3d = 1

    total = len(pages) + (0 if args.no_3d or scene3d_exe is None else 1)
    if failures:
        print(f"Golden regression FAILED ({failures}/{total} failed).", file=sys.stderr)
        return 1
    print(f"All {len(pages)} 2D + {passed_3d} 3D golden regression checks passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
