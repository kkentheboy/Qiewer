#!/usr/bin/env python3
"""Measure PR59 navigation first-frame SLA on a real Windows corpus.

Measurement-only evidence. This does not replace manual visual acceptance.
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import re
import subprocess
import time
from typing import Any

from benchmark_direct_ab import (
    graceful_shutdown,
    has_target_source_decode,
    has_viewport_ready,
    lines_for_pid,
    log_size,
    parse_perf_summary,
    read_log_delta,
)

if os.name == "nt":
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = (EnumWindowsProc, wintypes.LPARAM)
    user32.EnumWindows.restype = wintypes.BOOL
    user32.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    user32.GetWindowThreadProcessId.restype = wintypes.DWORD
    user32.IsWindowVisible.argtypes = (wintypes.HWND,)
    user32.IsWindowVisible.restype = wintypes.BOOL
    user32.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    user32.PostMessageW.restype = wintypes.BOOL

WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
VK_LEFT = 0x25
VK_RIGHT = 0x27
TARGET_STAGES = (
    "navigation_visual_ack",
    "navigation_first_target",
    "navigation_viewport_ready",
    "navigation_display_latency",
)
ELAPSED_RE = re.compile(r"elapsedMs=(\d+(?:\.\d+)?)", re.IGNORECASE)


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--exe", required=True, type=Path)
    p.add_argument("--start-image", required=True, type=Path)
    p.add_argument("--steps", type=int, default=12)
    p.add_argument("--ready-timeout", type=float, default=30.0)
    p.add_argument("--step-timeout", type=float, default=4.0)
    p.add_argument("--close-timeout", type=float, default=12.0)
    p.add_argument("--settle-seconds", type=float, default=3.0)
    local = os.environ.get("LOCALAPPDATA", "")
    default_log = Path(local) / "Qiewer" / "Logs" / "Qiewer.log" if local else Path("Qiewer.log")
    p.add_argument("--log", type=Path, default=default_log)
    p.add_argument("--output", type=Path)
    return p.parse_args()


def find_window(pid: int) -> int | None:
    result: int | None = None

    @EnumWindowsProc
    def callback(hwnd: int, _lparam: int) -> bool:
        nonlocal result
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            result = int(hwnd)
            return False
        return True

    user32.EnumWindows(callback, 0)
    return result


def wait_for_window(pid: int, deadline: float) -> int | None:
    while time.perf_counter() < deadline:
        hwnd = find_window(pid)
        if hwnd:
            return hwnd
        time.sleep(0.05)
    return None


def post_tap(hwnd: int, key: int) -> None:
    if not user32.PostMessageW(hwnd, WM_KEYDOWN, key, 0):
        raise OSError(ctypes.get_last_error(), "WM_KEYDOWN failed")
    time.sleep(0.055)
    if not user32.PostMessageW(hwnd, WM_KEYUP, key, 0):
        raise OSError(ctypes.get_last_error(), "WM_KEYUP failed")


def tagged_count(lines: list[str], tag: str) -> int:
    needle = f"[{tag}]"
    return sum(needle in line for line in lines)


def target_present_count(lines: list[str]) -> int:
    # Cheap first-frame fallback/PreviewCore commits use NAV_FIRST_PRESENT.
    # Normal raster commits use the authoritative NAV_PRESENT marker.
    return tagged_count(lines, "NAV_FIRST_PRESENT") + tagged_count(lines, "NAV_PRESENT")


def elapsed_values(lines: list[str], tag: str) -> list[float]:
    out: list[float] = []
    needle = f"[{tag}]"
    for line in lines:
        if needle not in line:
            continue
        match = ELAPSED_RE.search(line)
        if match:
            out.append(float(match.group(1)))
    return out


def main() -> int:
    args = parse_args()
    if os.name != "nt":
        raise SystemExit("benchmark_navigation_sla.py requires Windows")
    exe = args.exe.expanduser().resolve()
    image = args.start_image.expanduser().resolve()
    if not exe.is_file():
        raise SystemExit(f"Qiewer executable not found: {exe}")
    if not image.is_file():
        raise SystemExit(f"Start image not found: {image}")
    if args.steps < 8:
        raise SystemExit("--steps must be at least 8")

    baseline = log_size(args.log)
    env = os.environ.copy()
    env["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    process = subprocess.Popen([str(exe), str(image)], env=env)
    started = time.perf_counter()
    deadline = started + args.ready_timeout

    hwnd = wait_for_window(process.pid, deadline)
    if not hwnd:
        process.kill()
        process.wait(timeout=3)
        raise SystemExit("Qiewer window did not appear")

    ready = False
    ready_signal = ""
    while process.poll() is None and time.perf_counter() < deadline:
        lines = lines_for_pid(read_log_delta(args.log, baseline), process.pid)
        if has_viewport_ready(lines, image):
            ready = True
            ready_signal = "viewport-ready"
            break
        if has_target_source_decode(lines, image):
            ready = True
            ready_signal = "target-source-decode"
            break
        time.sleep(0.05)
    if not ready:
        graceful_shutdown(process, args.close_timeout)
        raise SystemExit("initial target decode/ViewportReady timeout")

    time.sleep(max(0.0, args.settle_seconds))
    records: list[dict[str, Any]] = []
    right_count = args.steps * 2 // 3
    directions = [VK_RIGHT] * right_count + [VK_LEFT] * (args.steps - right_count)

    for index, key in enumerate(directions, start=1):
        before = lines_for_pid(read_log_delta(args.log, baseline), process.pid)
        before_present = target_present_count(before)
        before_ack = tagged_count(before, "NAV_VISUAL_ACK")
        before_input_ack = tagged_count(before, "NAV_INPUT_ACK")
        before_target_ack = tagged_count(before, "NAV_TARGET_VISUAL_ACK")
        post_tap(hwnd, key)
        step_started = time.perf_counter()
        first_present_seen = False
        target_visual_seen = False
        while process.poll() is None and time.perf_counter() - step_started < args.step_timeout:
            lines = lines_for_pid(read_log_delta(args.log, baseline), process.pid)
            first_present_seen = first_present_seen or target_present_count(lines) > before_present
            if tagged_count(lines, "NAV_TARGET_VISUAL_ACK") > before_target_ack:
                target_visual_seen = True
                break
            time.sleep(0.025)
        after = lines_for_pid(read_log_delta(args.log, baseline), process.pid)
        records.append({
            "index": index,
            "direction": "right" if key == VK_RIGHT else "left",
            "first_present_seen": first_present_seen,
            "target_visual_seen": target_visual_seen,
            "visual_ack_count_delta": tagged_count(after, "NAV_VISUAL_ACK") - before_ack,
            "input_ack_count_delta": tagged_count(after, "NAV_INPUT_ACK") - before_input_ack,
            "target_visual_ack_count_delta": tagged_count(after, "NAV_TARGET_VISUAL_ACK") - before_target_ack,
            "wait_seconds": round(time.perf_counter() - step_started, 4),
        })
        time.sleep(0.12)

    time.sleep(1.0)
    graceful, shutdown_method = graceful_shutdown(process, args.close_timeout)
    time.sleep(0.05)
    lines = lines_for_pid(read_log_delta(args.log, baseline), process.pid)
    stages = parse_perf_summary(lines)
    selected = {stage: stages[stage] for stage in TARGET_STAGES if stage in stages}

    minimum = min(8, args.steps)
    completed = sum(1 for item in records if item["target_visual_seen"])
    ack_n = int(selected.get("navigation_visual_ack", {}).get("n", 0))
    input_ack_n = tagged_count(lines, "NAV_INPUT_ACK")
    target_ack_n = tagged_count(lines, "NAV_TARGET_VISUAL_ACK")
    first_n = int(selected.get("navigation_first_target", {}).get("n", 0))
    viewport_n = int(selected.get("navigation_viewport_ready", {}).get("n", 0))

    validity = "ok"
    if not graceful:
        validity = "invalid:forced-shutdown"
    elif completed < minimum:
        validity = f"invalid:target-visual-steps-{completed}"
    elif input_ack_n < minimum:
        validity = f"invalid:input-ack-samples-{input_ack_n}"
    elif ack_n < minimum:
        validity = f"invalid:visual-ack-samples-{ack_n}"
    elif target_ack_n < minimum:
        validity = f"invalid:target-visual-ack-samples-{target_ack_n}"
    elif first_n < minimum:
        validity = f"invalid:first-target-samples-{first_n}"
    elif viewport_n < minimum:
        validity = f"invalid:viewport-ready-samples-{viewport_n}"

    report = {
        "schema": 1,
        "executable": str(exe),
        "start_image": str(image),
        "pid": process.pid,
        "steps": args.steps,
        "validity": validity,
        "shutdown": shutdown_method,
        "initial_ready_signal": ready_signal,
        "stages": selected,
        "events": {
            "nav_input_ack_ms": elapsed_values(lines, "NAV_INPUT_ACK"),
            "nav_visual_ack_ms": elapsed_values(lines, "NAV_VISUAL_ACK"),
            "nav_target_visual_ack_ms": elapsed_values(lines, "NAV_TARGET_VISUAL_ACK"),
            "nav_first_present_ms": elapsed_values(lines, "NAV_FIRST_PRESENT"),
            "nav_present_ms": elapsed_values(lines, "NAV_PRESENT"),
        },
        "step_records": records,
        "note": "Measurement-only real-machine evidence; does not replace manual visual acceptance.",
    }

    print(f"PR59 navigation SLA: validity={validity} target-visible-steps={completed}/{args.steps}")
    for stage, fields in selected.items():
        print(
            f"  {stage}: n={int(fields.get('n', 0))} "
            f"p50={fields.get('p50')}ms p95={fields.get('p95')}ms p99={fields.get('p99')}ms"
        )

    if args.output:
        output = args.output.expanduser().resolve()
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(f"Saved JSON report: {output}")

    return 0 if validity == "ok" else 2


if __name__ == "__main__":
    raise SystemExit(main())
