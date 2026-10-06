#!/usr/bin/env python3
"""Run the Stage 6 ordinary-raster Proxy->Native vs Direct-Native A/B capture.

This harness is measurement-only. It launches the same image samples in isolated
Qiewer processes, alternates leg order to reduce warm-cache ordering bias, waits
for Viewport Ready, lets background quality work settle briefly, then closes the
window normally so PERF_SUMMARY is flushed.

It deliberately reports per-process percentiles and the median of those per-run
values. It does not pretend that percentiles from separate processes can be
pooled into one statistically exact percentile.
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time
from typing import Any

PERF_RE = re.compile(r"([a-z0-9_]+)\{([^}]*)\}", re.IGNORECASE)
FIELD_RE = re.compile(r"([a-z0-9_]+)=(-?(?:\d+(?:\.\d*)?|\.\d+))", re.IGNORECASE)
PID_RE_TEMPLATE = r"\[pid={pid}\]"
DEFAULT_STAGES = (
    "startup_initial_image",
    "navigation_display_latency",
    "large_raster_viewport_ready",
    "jpeg_decode",
    "resize",
    "icc",
    "monitor_icc",
    "icc_thread_cpu",
    "d2d_upload",
    "first_draw",
    "navigation_visual_ack",
    "navigation_first_target",
    "navigation_viewport_ready",
)
EVENT_TAGS = (
    "NAV_CACHE",
    "SOURCE_DECODE",
    "SOURCE_DECODE_DONE",
    "NATIVE_BEGIN",
    "UPGRADE",
    "GPU_UPLOAD",
    "VIEWPORT_READY",
    "BENCHMARK_DIRECT_NATIVE",
)

DIRECT_NATIVE_SUFFIXES = {
    ".jpg", ".jpeg", ".jpe", ".jfif", ".png", ".webp",
    ".tif", ".tiff", ".mpo", ".heic", ".heif", ".avif",
    ".bmp", ".dib",
}

if os.name == "nt":
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = (EnumWindowsProc, wintypes.LPARAM)
    user32.EnumWindows.restype = wintypes.BOOL
    user32.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    user32.GetWindowThreadProcessId.restype = wintypes.DWORD
    user32.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    user32.PostMessageW.restype = wintypes.BOOL
    WM_CLOSE = 0x0010


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Compare Qiewer Proxy->Native and Direct-Native on the same image samples.")
    parser.add_argument("--exe", required=True, type=Path, help="Qiewer.exe to benchmark")
    parser.add_argument("images", nargs="+", type=Path, help="Representative ordinary-raster images")
    parser.add_argument("--repeat", type=int, default=5,
                        help="Repetitions per image and leg (default: 5; minimum: 3)")
    parser.add_argument("--settle-seconds", type=float, default=2.5,
                        help="Time to leave Qiewer running after first Viewport Ready (default: 2.5)")
    parser.add_argument("--ready-timeout", type=float, default=25.0,
                        help="Maximum seconds to wait for Viewport Ready before closing (default: 25)")
    parser.add_argument("--close-timeout", type=float, default=12.0,
                        help="Maximum seconds to wait for graceful WM_CLOSE shutdown (default: 12)")
    local = os.environ.get("LOCALAPPDATA", "")
    default_log = Path(local) / "Qiewer" / "Logs" / "Qiewer.log" if local else Path("Qiewer.log")
    parser.add_argument("--log", type=Path, default=default_log, help="Qiewer diagnostic log path")
    parser.add_argument("--output", type=Path, help="Write full JSON report to this path")
    return parser.parse_args()


def validate_inputs(args: argparse.Namespace) -> tuple[Path, list[Path]]:
    if os.name != "nt":
        raise SystemExit("benchmark_direct_ab.py requires Windows.")
    exe = args.exe.expanduser().resolve()
    if not exe.is_file():
        raise SystemExit(f"Qiewer executable not found: {exe}")
    if args.repeat < 3:
        raise SystemExit("--repeat must be at least 3 for Stage 6 P50/P95 evidence")
    if args.settle_seconds < 0 or args.ready_timeout <= 0 or args.close_timeout <= 0:
        raise SystemExit("timeouts must be positive and settle time cannot be negative")
    images: list[Path] = []
    for image in args.images:
        resolved = image.expanduser().resolve()
        if not resolved.is_file():
            raise SystemExit(f"Image not found: {resolved}")
        if resolved.suffix.lower() not in DIRECT_NATIVE_SUFFIXES:
            raise SystemExit(
                f"Unsupported Direct-Native A/B sample: {resolved} "
                f"(ordinary raster only)")
        images.append(resolved)
    return exe, images


def log_size(path: Path) -> int:
    try:
        return path.stat().st_size
    except OSError:
        return 0


def read_log_delta(path: Path, baseline: int) -> str:
    try:
        size = path.stat().st_size
        start = baseline if size >= baseline else 0
        with path.open("rb") as handle:
            handle.seek(start)
            raw = handle.read()
        return raw.decode("utf-8", errors="replace")
    except OSError:
        return ""


def lines_for_pid(text: str, pid: int) -> list[str]:
    marker = re.compile(PID_RE_TEMPLATE.format(pid=pid), re.IGNORECASE)
    return [line for line in text.splitlines() if marker.search(line)]


def _path_in_line(line: str, path: Path) -> bool:
    return str(path).lower() in line.lower()


def has_viewport_ready(lines: list[str], path: Path | None = None) -> bool:
    if path is None:
        return any("[VIEWPORT_READY]" in line for line in lines)
    return any(
        "[VIEWPORT_READY]" in line and _path_in_line(line, path)
        for line in lines
    )


def has_target_source_decode(lines: list[str], path: Path) -> bool:
    return any(
        "[SOURCE_DECODE_DONE]" in line and _path_in_line(line, path)
        for line in lines
    )


def close_windows_for_pid(pid: int) -> int:
    closed = 0

    @EnumWindowsProc
    def callback(hwnd: int, _lparam: int) -> bool:
        nonlocal closed
        owner_pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner_pid))
        if owner_pid.value == pid:
            if user32.PostMessageW(hwnd, WM_CLOSE, 0, 0):
                closed += 1
        return True

    user32.EnumWindows(callback, 0)
    return closed


def graceful_shutdown(process: subprocess.Popen[Any], close_timeout: float) -> tuple[bool, str]:
    if process.poll() is not None:
        return True, "already-exited"
    posted = close_windows_for_pid(process.pid)
    try:
        process.wait(timeout=close_timeout)
        return True, f"wm-close:{posted}"
    except subprocess.TimeoutExpired:
        process.terminate()
        try:
            process.wait(timeout=3.0)
            return False, f"terminate-after-wm-close:{posted}"
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=3.0)
            return False, f"kill-after-wm-close:{posted}"


def parse_perf_summary(lines: list[str]) -> dict[str, dict[str, float]]:
    summary_line = next((line for line in reversed(lines) if "[PERF_SUMMARY]" in line), "")
    if not summary_line:
        return {}
    stages: dict[str, dict[str, float]] = {}
    for match in PERF_RE.finditer(summary_line):
        fields = {name.lower(): float(value) for name, value in FIELD_RE.findall(match.group(2))}
        stages[match.group(1).lower()] = fields
    return stages


def event_counts(lines: list[str]) -> dict[str, int]:
    return {tag.lower(): sum(f"[{tag}]" in line for line in lines) for tag in EVENT_TAGS}


def source_decode_times(lines: list[str], path: Path | None = None) -> list[float]:
    values: list[float] = []
    for line in lines:
        if "[SOURCE_DECODE_DONE]" not in line:
            continue
        if path is not None and not _path_in_line(line, path):
            continue
        match = re.search(r"elapsedMs=(\d+(?:\.\d+)?)", line)
        if match:
            values.append(float(match.group(1)))
    return values


def run_one(
    exe: Path,
    image: Path,
    leg: str,
    log_path: Path,
    settle_seconds: float,
    ready_timeout: float,
    close_timeout: float,
) -> dict[str, Any]:
    baseline = log_size(log_path)
    env = os.environ.copy()
    env["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    env.pop("QIEWER_BENCHMARK_DIRECT_NATIVE", None)
    env.pop("QIEWER_BENCH_FORCE_DIRECT_NATIVE", None)

    command = [str(exe), str(image)]
    if leg == "direct_native":
        command = [str(exe), "--benchmark-direct-native", str(image)]

    started = time.perf_counter()
    process = subprocess.Popen(command, env=env)
    ready_seen = False
    ready_signal = ""
    ready_seen_at: float | None = None
    deadline = started + ready_timeout

    while process.poll() is None and time.perf_counter() < deadline:
        text = read_log_delta(log_path, baseline)
        pid_lines = lines_for_pid(text, process.pid)
        if has_viewport_ready(pid_lines, image):
            ready_seen = True
            ready_signal = "viewport-ready"
            ready_seen_at = time.perf_counter()
            break
        if has_target_source_decode(pid_lines, image):
            # Startup does not always emit VIEWPORT_READY even though the target
            # foreground decode has completed.  Use this only as the live settle
            # trigger; final validity below still proves the requested A/B path.
            ready_seen = True
            ready_signal = "target-source-decode"
            ready_seen_at = time.perf_counter()
            break
        time.sleep(0.05)

    if ready_seen_at is not None:
        remaining = settle_seconds
        while process.poll() is None and remaining > 0.0:
            chunk = min(0.1, remaining)
            time.sleep(chunk)
            remaining -= chunk

    graceful, shutdown_method = graceful_shutdown(process, close_timeout)
    elapsed = time.perf_counter() - started

    # Shutdown writes PERF_SUMMARY after worker producers are joined. Give the
    # logger a tiny filesystem-flush margin after process exit.
    time.sleep(0.05)
    delta = read_log_delta(log_path, baseline)
    pid_lines = lines_for_pid(delta, process.pid)
    stages = parse_perf_summary(pid_lines)
    events = event_counts(pid_lines)
    decode_times = source_decode_times(pid_lines, image)

    direct_probe_eligible = any(
        "[BENCHMARK_DIRECT_NATIVE]" in line and
        "action=probe" in line and "eligible=1" in line
        for line in pid_lines)
    direct_foreground_full = any(
        "[BENCHMARK_DIRECT_NATIVE]" in line and
        "action=foreground-full" in line
        for line in pid_lines)
    direct_marked = direct_probe_eligible and direct_foreground_full
    native_started = any(
        "[NATIVE_BEGIN]" in line and "full=1" in line and _path_in_line(line, image)
        for line in pid_lines
    )
    native_committed = any(
        "[UPGRADE]" in line and "atomic detail upgrade committed" in line and
        _path_in_line(line, image)
        for line in pid_lines
    )
    source_decoded = bool(decode_times)
    if not ready_seen:
        validity = "invalid:viewport-ready-timeout"
    elif process.returncode not in (0, None):
        validity = f"invalid:process-exit-{process.returncode}"
    elif leg == "direct_native" and not direct_marked:
        validity = "invalid:direct-seam-not-observed"
    elif leg == "proxy_native" and direct_marked:
        validity = "invalid:direct-marker-in-control"
    elif not source_decoded:
        validity = "invalid:no-source-decode"
    elif leg == "proxy_native" and not native_started:
        validity = "invalid:proxy-native-start-not-observed"
    elif leg == "proxy_native" and not native_committed:
        validity = "invalid:proxy-native-commit-not-observed"
    elif not stages:
        validity = "invalid:missing-perf-summary"
    elif not graceful:
        validity = "invalid:forced-shutdown"
    else:
        validity = "ok"

    return {
        "leg": leg,
        "image": str(image),
        "pid": process.pid,
        "exit_code": process.returncode,
        "elapsed_seconds": round(elapsed, 4),
        "viewport_ready_seen": has_viewport_ready(pid_lines, image),
        "ready_signal": ready_signal,
        "shutdown": shutdown_method,
        "validity": validity,
        "events": events,
        "direct_probe_eligible": direct_probe_eligible,
        "direct_foreground_full": direct_foreground_full,
        "source_decode_elapsed_ms": decode_times,
        "stages": stages,
    }


def finite(values: list[float]) -> list[float]:
    return [value for value in values if math.isfinite(value)]


def aggregate(runs: list[dict[str, Any]], stages: tuple[str, ...]) -> dict[str, Any]:
    report: dict[str, Any] = {}
    for leg in ("proxy_native", "direct_native"):
        leg_runs = [run for run in runs if run["leg"] == leg and run["validity"] == "ok"]
        stage_report: dict[str, Any] = {}
        for stage in stages:
            p50 = finite([
                float(run["stages"][stage]["p50"])
                for run in leg_runs
                if stage in run["stages"] and "p50" in run["stages"][stage]
            ])
            p95 = finite([
                float(run["stages"][stage]["p95"])
                for run in leg_runs
                if stage in run["stages"] and "p95" in run["stages"][stage]
            ])
            if p50 or p95:
                stage_report[stage] = {
                    "runs_with_stage": max(len(p50), len(p95)),
                    "median_run_p50_ms": statistics.median(p50) if p50 else None,
                    "median_run_p95_ms": statistics.median(p95) if p95 else None,
                    "run_p50_ms": p50,
                    "run_p95_ms": p95,
                }
        report[leg] = {
            "valid_runs": len(leg_runs),
            "total_runs": len([run for run in runs if run["leg"] == leg]),
            "stages": stage_report,
        }

    deltas: dict[str, Any] = {}
    left = report["proxy_native"]["stages"]
    right = report["direct_native"]["stages"]
    for stage in stages:
        if stage not in left or stage not in right:
            continue
        a50 = left[stage]["median_run_p50_ms"]
        b50 = right[stage]["median_run_p50_ms"]
        a95 = left[stage]["median_run_p95_ms"]
        b95 = right[stage]["median_run_p95_ms"]
        deltas[stage] = {
            "direct_minus_proxy_median_run_p50_ms":
                None if a50 is None or b50 is None else b50 - a50,
            "direct_minus_proxy_median_run_p95_ms":
                None if a95 is None or b95 is None else b95 - a95,
        }
    report["direct_minus_proxy"] = deltas
    return report


def print_summary(report: dict[str, Any]) -> None:
    print("\nStage 6 Direct-Native A/B summary")
    for leg in ("proxy_native", "direct_native"):
        block = report[leg]
        print(f"\n{leg}: valid {block['valid_runs']}/{block['total_runs']}")
        for stage, stats in block["stages"].items():
            print(
                f"  {stage}: median-run p50={stats['median_run_p50_ms']} ms "
                f"p95={stats['median_run_p95_ms']} ms "
                f"(runs={stats['runs_with_stage']})"
            )
    if report["direct_minus_proxy"]:
        print("\nDirect - Proxy delta (negative favors Direct-Native):")
        for stage, delta in report["direct_minus_proxy"].items():
            print(
                f"  {stage}: p50={delta['direct_minus_proxy_median_run_p50_ms']} ms "
                f"p95={delta['direct_minus_proxy_median_run_p95_ms']} ms"
            )


def main() -> int:
    args = parse_args()
    exe, images = validate_inputs(args)
    log_path = args.log.expanduser()
    runs: list[dict[str, Any]] = []

    # Alternate A/B order each repetition to reduce systematic warm-cache bias.
    for repetition in range(args.repeat):
        leg_order = ("proxy_native", "direct_native") if repetition % 2 == 0 else (
            "direct_native", "proxy_native")
        for image in images:
            for leg in leg_order:
                print(f"[{len(runs) + 1}] {leg}: {image}")
                result = run_one(
                    exe, image, leg, log_path,
                    args.settle_seconds, args.ready_timeout, args.close_timeout)
                result["repetition"] = repetition + 1
                runs.append(result)
                print(
                    f"    {result['validity']} ready={result['viewport_ready_seen']} "
                    f"shutdown={result['shutdown']} exit={result['exit_code']}"
                )

    report = {
        "schema": 1,
        "executable": str(exe),
        "log": str(log_path),
        "images": [str(image) for image in images],
        "repeat": args.repeat,
        "settle_seconds": args.settle_seconds,
        "note": (
            "Percentiles are produced by each isolated Qiewer process. Aggregate values "
            "are medians of per-run percentiles, not pooled sample percentiles."
        ),
        "runs": runs,
        "aggregate": aggregate(runs, DEFAULT_STAGES),
    }
    print_summary(report["aggregate"])

    if args.output:
        output = args.output.expanduser().resolve()
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(f"\nSaved JSON report: {output}")

    invalid = [run for run in runs if run["validity"] != "ok"]
    if invalid:
        print(f"\nInvalid runs: {len(invalid)}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
