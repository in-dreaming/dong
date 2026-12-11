import argparse
import json
import os
import subprocess
import sys
from pathlib import Path
from typing import List, Optional


def run(cmd, cwd=None, env=None):
    merged_env = os.environ.copy()
    if env:
        merged_env.update(env)
    p = subprocess.run(
        cmd,
        cwd=cwd,
        env=merged_env,
        shell=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        universal_newlines=True,
    )
    if p.returncode != 0:
        sys.stderr.write(p.stdout)
        sys.stderr.write(p.stderr)
        raise RuntimeError(f"Command failed ({p.returncode}): {' '.join(cmd)}")
    return p.stdout


def find_html_render_test(bin_dir: Path) -> Optional[Path]:
    for name in ("html_render_test", "html_render_test.exe"):
        p = bin_dir / name
        if p.exists():
            return p
    return None


def compute_pixel_diff_metrics(base_path: Path, frame_path: Path, channel_tolerance: int) -> dict:
    """Compare two images (RGB) and compute pixel-diff metrics."""
    from PIL import Image, ImageChops

    with Image.open(base_path) as b_img, Image.open(frame_path) as f_img:
        base_rgb = b_img.convert("RGB")
        frame_rgb = f_img.convert("RGB")
        if frame_rgb.size != base_rgb.size:
            nearest = getattr(Image, "Resampling", Image).NEAREST
            frame_rgb = frame_rgb.resize(base_rgb.size, nearest)

        diff = ImageChops.difference(base_rgb, frame_rgb)
        raw = diff.tobytes()
        total_pixels = base_rgb.width * base_rgb.height
        if total_pixels == 0:
            return {
                "total_pixels": 0,
                "diff_pixels": 0,
                "diff_ratio": 0.0,
                "mean_abs_diff": 0.0,
                "max_channel_diff": 0,
            }

        tol = max(0, int(channel_tolerance))
        diff_pixels = 0
        total_channel_abs = 0
        max_channel_diff = 0

        for i in range(0, len(raw), 3):
            dr = raw[i]
            dg = raw[i + 1]
            db = raw[i + 2]
            total_channel_abs += dr + dg + db
            m = dr if dr >= dg else dg
            if db > m:
                m = db
            if m > max_channel_diff:
                max_channel_diff = m
            if m > tol:
                diff_pixels += 1

        return {
            "total_pixels": total_pixels,
            "diff_pixels": diff_pixels,
            "diff_ratio": diff_pixels / float(total_pixels),
            "mean_abs_diff": total_channel_abs / float(total_pixels * 3),
            "max_channel_diff": max_channel_diff,
        }


def _evaluate_thresholds(metrics: dict, args) -> List[str]:
    reasons = []
    if args.max_diff_ratio is not None and metrics["diff_ratio"] > args.max_diff_ratio:
        reasons.append(
            f"diff_ratio={metrics['diff_ratio']:.4f} > max_diff_ratio={args.max_diff_ratio:.4f}"
        )
    if args.max_mean_diff is not None and metrics["mean_abs_diff"] > args.max_mean_diff:
        reasons.append(
            f"mean_abs_diff={metrics['mean_abs_diff']:.2f} > max_mean_diff={args.max_mean_diff:.2f}"
        )
    if args.max_channel_diff is not None and metrics["max_channel_diff"] > args.max_channel_diff:
        reasons.append(
            f"max_channel_diff={metrics['max_channel_diff']} > max_channel_diff={args.max_channel_diff}"
        )
    if args.fail_on_diff and metrics["diff_pixels"] > 0:
        reasons.append(
            f"diff_pixels={metrics['diff_pixels']} > 0 (channel_tolerance={args.channel_tolerance})"
        )
    return reasons


def _run_single_case(stem, html, case_dir, args, exe, baseline, vl_multi, bin_dir) -> dict:
    """Run baseline + dong render + merge + pixel-diff evaluation for a single test case."""
    for p in case_dir.glob(f"{stem}_f*.bmp"):
        try:
            p.unlink()
        except OSError:
            pass
    for p in [
        case_dir / f"{stem}.bmp",
        case_dir / f"{stem}_merged.png",
        case_dir / f"{stem}_report.json",
        case_dir / f"{stem}_base.png",
    ]:
        try:
            if p.exists():
                p.unlink()
        except OSError:
            pass

    # Browser baseline
    base_png = case_dir / f"{stem}_base.png"
    print(f"[BASE] {stem} -> {base_png}")
    cmd_base = [
        sys.executable,
        str(baseline),
        str(html),
        "--out",
        str(base_png),
        "--width",
        str(args.width),
        "--height",
        str(args.height),
        "--wait-ms",
        str(args.base_wait_ms),
    ]
    click_seq = args.click_seq or args.click
    if click_seq:
        cmd_base += ["--click-seq", click_seq, "--post-click-wait-ms", str(args.base_post_click_wait_ms)]
    run(cmd_base)

    # Dong frames
    out_base = case_dir / f"{stem}.bmp"
    print(f"[DONG] {stem} frames={args.frames} -> {case_dir}")

    dong_env = {"DONG_DISABLE_SCROLLBARS": "1", "DONG_TEST_CLICK_FRAME": str(args.dong_click_frame)}
    dong_click_seq = args.dong_click_seq or args.dong_click or args.click_seq or args.click
    if dong_click_seq:
        if ";" in dong_click_seq:
            dong_env["DONG_TEST_CLICKS"] = dong_click_seq
        else:
            dong_env["DONG_TEST_CLICK"] = dong_click_seq

    cmd = [
        str(exe),
        str(html),
        str(out_base),
        str(args.width),
        str(args.height),
        str(args.frames),
        "--frame-ms",
        str(args.frame_ms),
    ]
    if not args.update:
        cmd.append("--no-update")
    run(cmd, cwd=str(bin_dir), env=dong_env)

    # Merge + report
    merged = case_dir / f"{stem}_merged.png"
    report = case_dir / f"{stem}_report.json"
    print(f"[MERGE] {stem} -> {merged}")
    cmd2 = [sys.executable, str(vl_multi), str(html), "--base", str(base_png)]
    if args.frames <= 1:
        frame_files = [out_base]
        cmd2 += ["--frames", str(out_base)]
    else:
        frame_files = sorted(case_dir.glob(f"{stem}_f*.bmp"))
        cmd2 += ["--glob", str(case_dir / f"{stem}_f*.bmp")]
    cmd2 += ["--out-image", str(merged), "--out-json", str(report)]
    if not args.llm:
        cmd2.append("--no-llm")
    run(cmd2)

    if not frame_files or not frame_files[-1].exists():
        raise RuntimeError(f"No captured Dong frame found for {stem}")

    metrics = compute_pixel_diff_metrics(base_png, frame_files[-1], args.channel_tolerance)
    failures = _evaluate_thresholds(metrics, args)

    # Enrich per-case JSON report with pixel diff metrics & threshold verdict
    if report.exists():
        try:
            rep_data = json.loads(report.read_text(encoding="utf-8"))
        except Exception:
            rep_data = {}
        rep_data["pixel_diff"] = metrics
        rep_data["channel_tolerance"] = args.channel_tolerance
        rep_data["passed"] = len(failures) == 0
        rep_data["threshold_failures"] = failures
        report.write_text(json.dumps(rep_data, ensure_ascii=False, indent=2), encoding="utf-8")

    return {
        "case": stem,
        "passed": len(failures) == 0,
        "pixel_diff": metrics,
        "threshold_failures": failures,
        "report": str(report),
        "merged": str(merged),
    }


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Render browser baseline + dong multi-frame outputs, build a merged diff image + JSON report, and enforce optional pixel-diff thresholds."
    )
    ap.add_argument("--bin-dir", default="zig-out/bin", help="Directory containing html_render_test (default: zig-out/bin)")
    ap.add_argument("--tests-dir", default="zig-out/bin/data/tests", help="Directory containing *.html")
    ap.add_argument("--out-dir", default="zig-out/tmp/baseline_compare", help="Output directory")
    ap.add_argument("--width", type=int, default=800)
    ap.add_argument("--height", type=int, default=600)
    ap.add_argument("--frames", type=int, default=60)
    ap.add_argument("--frame-ms", type=int, default=16)
    ap.add_argument("--update", action="store_true", help="Run full engine tick updates between frames")
    ap.add_argument("--llm", action="store_true", help="Enable LLM analysis in vl_tool_multi.py")
    ap.add_argument("--case", default="", help="Only run one case by stem (e.g. cursor_test)")
    ap.add_argument("--skip", nargs="*", default=[], help="Skip cases by stem (e.g. --skip complex foo)")

    ap.add_argument("--click", default="", help="Optional baseline click before capture, format: x,y (e.g. 240,250)")
    ap.add_argument("--click-seq", default="", help="Optional baseline click sequence, format: x1,y1;x2,y2 (separator ';')")
    ap.add_argument("--dong-click", default="", help="Optional dong click, format: x,y (button defaults to 1)")
    ap.add_argument("--dong-click-seq", default="", help="Optional dong click sequence, format: x1,y1;x2,y2 (separator ';')")
    ap.add_argument(
        "--dong-click-frame",
        type=int,
        default=1,
        help="Frame index to inject DONG_TEST_CLICK(S) (default: 1; use 0 to open UI on first frame)",
    )
    ap.add_argument("--base-wait-ms", type=int, default=50, help="Baseline extra wait before click/screenshot (default: 50ms)")
    ap.add_argument("--base-post-click-wait-ms", type=int, default=50, help="Baseline extra wait after click (default: 50ms)")

    # Pixel-diff pass/fail threshold flags
    ap.add_argument(
        "--channel-tolerance",
        type=int,
        default=2,
        help="Per-channel difference tolerance in [0..255] before a pixel counts as different (default: 2)",
    )
    ap.add_argument(
        "--max-diff-ratio",
        type=float,
        default=None,
        help="Fail a case if fraction of differing pixels (0.0..1.0) exceeds this threshold",
    )
    ap.add_argument(
        "--max-mean-diff",
        type=float,
        default=None,
        help="Fail a case if mean absolute channel difference (0.0..255.0) exceeds this threshold",
    )
    ap.add_argument(
        "--max-channel-diff",
        type=int,
        default=None,
        help="Fail a case if maximum single-channel pixel difference (0..255) exceeds this threshold",
    )
    ap.add_argument(
        "--fail-on-diff",
        action="store_true",
        help="Fail a case if any pixel differs beyond --channel-tolerance",
    )

    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parents[2]
    bin_dir = (repo_root / args.bin_dir).resolve()
    tests_dir = (repo_root / args.tests_dir).resolve()
    out_dir = (repo_root / args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    exe = find_html_render_test(bin_dir)
    if not exe:
        cand = [str((bin_dir / n).resolve()) for n in ("html_render_test", "html_render_test.exe")]
        print("ERROR: html_render_test binary not found. Tried:\n  " + "\n  ".join(cand), file=sys.stderr)
        return 2

    baseline = (repo_root / "scripts/tools/html_baseline_render.py").resolve()
    vl_multi = (repo_root / "scripts/tools/vl_tool_multi.py").resolve()

    html_files = sorted(tests_dir.glob("*.html"))
    if args.case:
        html_files = [p for p in html_files if p.stem == args.case]
    if args.skip:
        skip_set = set(args.skip)
        html_files = [p for p in html_files if p.stem not in skip_set]

    if not html_files:
        print("ERROR: no html tests selected", file=sys.stderr)
        return 3

    summary = []
    crashed = []
    threshold_failed = []

    for html in html_files:
        stem = html.stem
        case_dir = out_dir / stem
        case_dir.mkdir(parents=True, exist_ok=True)

        try:
            res = _run_single_case(stem, html, case_dir, args, exe, baseline, vl_multi, bin_dir)
            summary.append(res)
            m = res["pixel_diff"]
            if res["passed"]:
                print(
                    f"[PASS] {stem} diff_ratio={m['diff_ratio']:.4f} mean_diff={m['mean_abs_diff']:.2f} "
                    f"max_diff={m['max_channel_diff']}"
                )
            else:
                threshold_failed.append(stem)
                print(
                    f"[FAIL] {stem}: {'; '.join(res['threshold_failures'])}",
                    file=sys.stderr,
                )
        except RuntimeError as e:
            print(f"[CRASH] {stem}: {e}", file=sys.stderr)
            crashed.append(stem)
            summary.append({"case": stem, "passed": False, "error": str(e)})

    summary_path = out_dir / "summary.json"
    summary_path.write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"\n[SUMMARY] {summary_path}")

    if crashed:
        print(f"FAIL: {len(crashed)} case(s) crashed: {', '.join(crashed)}", file=sys.stderr)
    if threshold_failed:
        print(
            f"FAIL: {len(threshold_failed)} case(s) exceeded pixel-diff thresholds: {', '.join(threshold_failed)}",
            file=sys.stderr,
        )
    return 1 if (crashed or threshold_failed) else 0


if __name__ == "__main__":
    raise SystemExit(main())
