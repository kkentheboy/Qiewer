"""Bounded production browse test with real samples and project-local settings."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

import test_gui_stress as gui


def main() -> int:
    exe, root, samples = (Path(arg).resolve() for arg in sys.argv[1:4])
    project = Path(__file__).resolve().parents[1]
    if not root.is_relative_to(project):
        raise ValueError("artifacts must remain in this checkout")
    root.mkdir(parents=True, exist_ok=False)
    images = Path(sys.argv[4]).resolve() if len(sys.argv) > 4 else root / "images"
    reuse = len(sys.argv) > 4
    if not images.is_relative_to(project):
        raise ValueError("reused fixtures must stay inside the project")
    if not reuse:
        images.mkdir()
    sources = ["50.jpg", "vp_sky_v1_003.jpg", "vp_sky_v1_071.png",
               "blue__01_icc_perceptual_cmyk - 副本 - 副本 - 副本.tif"]
    paths = []
    for i, name in enumerate(sources):
        source = samples / name
        if not source.is_file():
            raise FileNotFoundError(source)
        target = images / (f"{i:02d}" + source.suffix)
        if not reuse:
            shutil.copyfile(source, target)
        if not target.is_file():
            raise FileNotFoundError(target)
        paths.append(target)
    case = root / "run"
    case.mkdir()
    env = os.environ.copy()
    env.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_VERBOSE_DIAGNOSTICS="1",
               QIEWER_CONTROLLED_GUI_TEST_ROOT=str(case), TEMP=str(root), TMP=str(root))
    log = case / "Logs" / "Qiewer.log"
    process = subprocess.Popen([str(exe), str(paths[1])], env=env,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    hwnd = 0
    samples_seen = []
    try:
        hwnd = gui.find_window(process.pid)

        def cpu_seconds():
            created, exited, kernel, user = (wintypes.FILETIME() for _ in range(4))
            get_times = ctypes.windll.kernel32.GetProcessTimes
            get_times.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
            if get_times(process._handle, ctypes.byref(created), ctypes.byref(exited), ctypes.byref(kernel), ctypes.byref(user)):
                return sum((v.dwHighDateTime << 32) | v.dwLowDateTime for v in (kernel, user)) / 10_000_000
            return None

        def text() -> str:
            if process.poll() is not None:
                raise AssertionError(f"Viewer exited: {process.returncode}")
            return log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""

        def wait(predicate, description, timeout=45.0):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                value = text()
                if predicate(value):
                    return value
                time.sleep(0.05)
            raise AssertionError(f"timeout: {description}; {log}")

        def ready_path(value, path):
            return any("[VIEWPORT_READY]" in line and str(path).lower() in line.lower()
                       for line in value.splitlines())

        wait(lambda value: ready_path(value, paths[1]), "initial Fit Viewport Ready")
        wait(lambda value: all(any("[NEIGHBOUR_READY]" in line and str(p).lower() in line.lower()
                                  for line in value.splitlines()) for p in (paths[0], paths[2])),
             "both real immediate neighbours ready")
        baseline = text()
        assert "[NATIVE_START]" not in baseline, "viewport measurement must precede idle Native"
        viewport_summary = next((line for line in reversed(baseline.splitlines()) if "[VIEWPORT_METRICS]" in line), "")
        viewport_cpu_seconds = cpu_seconds()
        viewport_icc = re.search(r"icc_thread_cpu\{[^}]*total=([0-9.]+)", viewport_summary)
        viewport_icc_ms = float(viewport_icc.group(1)) if viewport_icc else None
        # B -> C -> B must use resident Viewport Ready as the first accepted frame.
        for key, path in [(gui.VK_RIGHT, paths[2]), (gui.VK_LEFT, paths[1])]:
            before = len(text())
            gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, key, 0)
            gui.user32.PostMessageW(hwnd, 0x0101, key, 0)
            wait(lambda value: any("[NAV_FIRST_PRESENT]" in line and "viewportReady=1" in line and
                 str(path).lower() in line.lower() for line in value[before:].splitlines()),
                 "resident first frame ready")
            after = text()[before:]
            first = next(i for i, line in enumerate(after.splitlines()) if "[NAV_FIRST_PRESENT]" in line)
            assert not any("[SOURCE_DECODE]" in line and str(path).lower() in line.lower() and "edge=0 " not in line
                           for line in after.splitlines()[:first]), "resident navigation must not decode another bounded frame"
            assert any("[NAV_CACHE]" in line and "hit=1" in line for line in after.splitlines())
            samples_seen.append({"path": str(path), "first_frame_viewport_ready": True, "cache_hit": True})
            time.sleep(0.8)
        # Fit idle Native is allowed in RAM but cannot replace the accepted presentation.
        wait(lambda value: "[NATIVE_START]" in value, "idle Native starts after settled neighbours", timeout=30.0)
        before_cancel = len(text())
        gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, gui.VK_RIGHT, 0)
        gui.user32.PostMessageW(hwnd, 0x0101, gui.VK_RIGHT, 0)
        wait(lambda value: "[NATIVE_CANCEL]" in value[before_cancel:], "navigation cancels admitted idle Native")
        wait(lambda value: ready_path(value[before_cancel:], paths[2]), "new current wins over idle Native")
        gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, gui.VK_LEFT, 0)
        gui.user32.PostMessageW(hwnd, 0x0101, gui.VK_LEFT, 0)
        wait(lambda value: "destination=detail-cache" in value[before_cancel:], "idle Native detail cache", timeout=30.0)
        fit_events = text()
        assert "atomic detail upgrade committed" not in fit_events[len(baseline):], "ready Fit cannot visibly swap to Native"
        assert "[ORDER_FALLBACK_LOCAL]" in fit_events, "non-Explorer startup must use local order"
        # Explicit 100% still reaches the original stable atomic detail path.
        before = len(fit_events)
        gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, ord("1"), 0)
        gui.user32.PostMessageW(hwnd, 0x0101, ord("1"), 0)
        wait(lambda value: "atomic detail upgrade committed" in value[before:], "100% Native commit")
        gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, ord("0"), 0)
        gui.user32.PostMessageW(hwnd, 0x0101, ord("0"), 0)
        assert gui.responsive(hwnd), "UI became unresponsive"
        # Rapid direction changes must preserve responsiveness and settle to the latest target.
        before = len(text())
        for key in [gui.VK_RIGHT, gui.VK_RIGHT, gui.VK_LEFT, gui.VK_LEFT, gui.VK_RIGHT]:
            gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, key, 0)
            gui.user32.PostMessageW(hwnd, 0x0101, key, 0)
            time.sleep(0.045)
        def latest_ready(value):
            lines = value[before:].splitlines()
            inputs = [i for i, line in enumerate(lines) if "[NAV_INPUT]" in line]
            return len(inputs) >= 5 and str(paths[2]).lower() in lines[inputs[-1]].lower() and any(
                "[NAV_FIRST_PRESENT]" in line and "viewportReady=1" in line and str(paths[2]).lower() in line.lower()
                for line in lines[inputs[-1] + 1:])
        wait(latest_ready, "rapid navigation latest target ready")
        assert gui.responsive(hwnd), "rapid navigation stranded UI"
        inputs = [line for line in text()[before:].splitlines() if "[NAV_INPUT]" in line]
        assert inputs and str(paths[2]).lower() in inputs[-1].lower(), "latest target must be PNG"
        before = len(text())
        gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, gui.VK_RIGHT, 0)
        gui.user32.PostMessageW(hwnd, 0x0101, gui.VK_RIGHT, 0)
        wait(lambda value: ready_path(value[before:], paths[3]), "real CMYK TIFF reaches Viewport Ready")
        gui.close_process(process, hwnd)
        final_log = log.read_text(encoding="utf-8", errors="replace")
        summary = next((line for line in final_log.splitlines() if "[PERF_SUMMARY]" in line), "")
        process_cpu = cpu_seconds()
        icc_cpu = re.search(r"icc_thread_cpu\{[^}]*total=([0-9.]+)", summary)
        icc_cpu_ms = float(icc_cpu.group(1)) if icc_cpu else None
        (root / "result.json").write_text(json.dumps({
            "result": "PASS", "real_samples": sources, "resident_navigation": samples_seen,
            "viewport_phase": {"summary": viewport_summary, "process_cpu_seconds": viewport_cpu_seconds,
                "icc_cpu_ms": viewport_icc_ms, "icc_cpu_share_percent": viewport_icc_ms / (viewport_cpu_seconds * 10)
                if viewport_icc_ms is not None and viewport_cpu_seconds else None},
            "idle_native_yields_to_navigation": True, "fit_native_cache_only": True, "detail_100_percent": True,
            "rapid_latest_target_responsive": True,
            "performance_summary": summary,
            "process_cpu_seconds": process_cpu, "icc_cpu_ms": icc_cpu_ms,
            "icc_fraction_of_probe_process_cpu_percent": icc_cpu_ms / (process_cpu * 10) if icc_cpu_ms is not None and process_cpu else None,
            "visual_acceptance": "NOT_RUN", "baseline_log_bytes": len(baseline),
        }, ensure_ascii=False, indent=2), encoding="utf-8")
        print("PASS: real JPEG/PNG/TIFF, resident first frame, Fit cache-only Native, 100%, rapid navigation")
    finally:
        if process.poll() is None:
            if hwnd:
                gui.close_process(process, hwnd)
            else:
                process.terminate()
                process.wait(timeout=5)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
