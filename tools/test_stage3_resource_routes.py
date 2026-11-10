"""Measure supplied real-format routes and existing owner reclaim in one Viewer."""
from __future__ import annotations

import ctypes
from contextlib import ExitStack
from ctypes import wintypes
import json
import os
from pathlib import Path
import sys
import time

from PIL import Image
import test_gui_stress as gui
from test_progressive_draft_delivery import viewer


def send_drop(hwnd: int, path: Path, point: tuple[int, int] | None = None) -> int:
    class CopyData(ctypes.Structure):
        _fields_ = [("dwData", ctypes.c_size_t), ("cbData", wintypes.DWORD),
                    ("lpData", ctypes.c_void_p)]
    payload = ctypes.create_unicode_buffer(str(path))
    data = CopyData(0x51335254, ctypes.sizeof(payload), ctypes.cast(payload, ctypes.c_void_p))
    result = gui.ULONG_PTR()
    # WM_COPYDATA marshals bytes; the controlled Viewer dispatches through the
    # actual HandleDroppedImagePath used by both Shell/OLE drop callers.
    location = 0 if point is None else (point[0] & 0xFFFF) | ((point[1] & 0xFFFF) << 16)
    if not gui.user32.SendMessageTimeoutW(hwnd, 0x004A, location, ctypes.addressof(data),
            gui.SMTO_ABORTIFHUNG, 5000, ctypes.byref(result)) or not result.value:
        raise AssertionError(f"drop-path handler timed out or rejected request: {path}")
    return result.value


def observe(hwnd: int, pressure: bool = False) -> int:
    result = gui.ULONG_PTR()
    if not gui.user32.SendMessageTimeoutW(hwnd, 0x8000 + 77, 4 if pressure else 3, 0,
            gui.SMTO_ABORTIFHUNG, 5000, ctypes.byref(result)):
        raise AssertionError("resource observation timed out")
    return result.value


def main() -> int:
    if len(sys.argv) < 4:
        print("usage: test_stage3_resource_routes.py <Qiewer.exe> <artifact-dir> <real sample>...")
        return 2
    exe, root = (Path(arg).resolve() for arg in sys.argv[1:3])
    sources = [Path(arg).resolve() for arg in sys.argv[3:]]
    if not root.is_relative_to(Path(__file__).resolve().parents[1]):
        raise ValueError("artifacts/settings must remain project-local")
    for source in sources:
        if not source.is_file():
            raise FileNotFoundError(source)
    root.mkdir(parents=True, exist_ok=False)
    baseline = root / "baseline.png"
    Image.new("RGB", (240, 160), "gray").save(baseline)
    (root / "settings.ini").write_text(
        "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n"
        "[Session]\nOpenLastOnStartup=0\n", encoding="utf-8")
    os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
    os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(root)
    os.environ["TEMP"] = os.environ["TMP"] = str(root)
    log = root / "Logs" / "Qiewer.log"
    records = []
    with viewer(exe, baseline) as (process, hwnd):
        time.sleep(2)
        for source in sources:
            before_log = len(log.read_text(encoding="utf-8", errors="replace")) if log.exists() else 0
            route_stack = ExitStack()
            standalone = send_drop(hwnd, source) == 2
            route_process, route_hwnd = (route_stack.enter_context(viewer(exe, source))
                                         if standalone else (process, hwnd))
            try:
                started = time.monotonic()
                observations = []
                while time.monotonic() - started < 45:
                    if route_process.poll() is not None:
                        raise AssertionError(f"Viewer exited on {source}")
                    observations.append(gui.process_metrics(route_process.pid))
                    status = observe(route_hwnd)
                    text = log.read_text(encoding="utf-8", errors="replace")
                    if status == 0 and f"ready=1 path={source}" in text[before_log:]:
                        break
                    time.sleep(0.25)
                else:
                    raise AssertionError(f"real route did not present within 45s: {source}")
                time.sleep(0.5)
                observe(route_hwnd, True)
                pressure_log = log.read_text(encoding="utf-8", errors="replace")[before_log:]
                pressure_metrics = gui.process_metrics(route_process.pid)
            finally:
                route_stack.close()
            return_log = len(log.read_text(encoding="utf-8", errors="replace"))
            send_drop(hwnd, baseline)
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                status = observe(hwnd)
                text = log.read_text(encoding="utf-8", errors="replace")
                if status == 0 and f"ready=1 path={baseline}" in text[return_log:]:
                    break
                time.sleep(0.1)
            else:
                raise AssertionError(f"return to baseline did not present after {source}")
            time.sleep(0.5)
            observe(hwnd, True)
            released_metrics = gui.process_metrics(process.pid)
            release_log = log.read_text(encoding="utf-8", errors="replace")[return_log:]
            records.append({"source": str(source), "presented": True, "standalone_window": standalone,
                "sampled_peak_working_set": max(row[0] for row in observations),
                "after_pressure_metrics": pressure_metrics,
                "after_return_and_pressure_metrics": released_metrics,
                "after_return_owner_log": [line for line in release_log.splitlines()
                    if "[RESOURCE_ROUTE_TEST]" in line or "[RESOURCE_BUDGET]" in line],
                "owner_log": [line for line in pressure_log.splitlines()
                    if "[RESOURCE_ROUTE_TEST]" in line or "[RESOURCE_BUDGET]" in line]})
            print(f"PASS real route {source.suffix}: peak_ws={records[-1]['sampled_peak_working_set']} "
                  f"pressure_ws={pressure_metrics[0]} return_ws={released_metrics[0]}", flush=True)
        if not gui.responsive(hwnd):
            raise AssertionError("Viewer is unresponsive after resource routes")
    (root / "result.json").write_text(json.dumps({"result": "PASS", "routes": records,
        "visual_acceptance": "NOT_RUN", "metrics": "process working set and owner-local cache bytes; driver allocations excluded"},
        ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"PASS real format owner observation/reclaim; test-created Viewer exited; artifacts={root}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
