from __future__ import annotations

import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

from test_gui_stress import (
    PROCESS_MEMORY_COUNTERS_EX,
    PROCESS_QUERY_LIMITED_INFORMATION,
    PROCESS_VM_READ,
    find_window,
    kernel32,
    process_metrics,
    psapi,
    responsive,
    user32,
    WM_CLOSE,
)


ROOT = Path(__file__).resolve().parents[1]


class IO_COUNTERS(ctypes.Structure):
    _fields_ = [
        ("ReadOperationCount", ctypes.c_ulonglong),
        ("WriteOperationCount", ctypes.c_ulonglong),
        ("OtherOperationCount", ctypes.c_ulonglong),
        ("ReadTransferCount", ctypes.c_ulonglong),
        ("WriteTransferCount", ctypes.c_ulonglong),
        ("OtherTransferCount", ctypes.c_ulonglong),
    ]


kernel32.GetProcessIoCounters.argtypes = [wintypes.HANDLE, ctypes.POINTER(IO_COUNTERS)]
kernel32.GetProcessIoCounters.restype = wintypes.BOOL


def metrics(pid: int, _hwnd: int) -> dict[str, int]:
    """Collect the process counters used by the startup matrix.

    The matrix does not need window telemetry.  Keep its established
    ``metrics(pid, hwnd)`` call shape while deriving its counters from the
    maintained GUI-stress helper, so this entry point stays self-contained.
    """
    working_set, peak_working_set, handle_count = process_metrics(pid)
    result = {
        "working_set_bytes": working_set,
        "peak_working_set_bytes": peak_working_set,
        "handle_count": handle_count,
    }
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, False, pid)
    if not handle:
        return result
    try:
        counters = PROCESS_MEMORY_COUNTERS_EX()
        counters.cb = ctypes.sizeof(counters)
        if psapi.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb):
            result["private_bytes"] = int(counters.PrivateUsage)
        io = IO_COUNTERS()
        if kernel32.GetProcessIoCounters(handle, ctypes.byref(io)):
            result["read_bytes"] = int(io.ReadTransferCount)
            result["write_bytes"] = int(io.WriteTransferCount)
            result["other_io_bytes"] = int(io.OtherTransferCount)
    finally:
        kernel32.CloseHandle(handle)
    return result

user32.SendMessageTimeoutW.argtypes = [
    wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
    wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t),
]
user32.SendMessageTimeoutW.restype = wintypes.LPARAM

def windows_for_pid(pid: int) -> list[int]:
    found: list[int] = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def callback(hwnd: int, _: int) -> bool:
        process_id = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(process_id))
        if process_id.value == pid and user32.IsWindow(hwnd):
            found.append(hwnd)
        return True

    user32.EnumWindows(callback, 0)
    return found


def qiewer_windows_for_pid(pid: int) -> list[int]:
    return [
        hwnd for hwnd in windows_for_pid(pid)
        if (buffer := ctypes.create_unicode_buffer(64)) is not None and
        user32.GetClassNameW(hwnd, buffer, len(buffer)) and
        buffer.value == "QiewerWindow"
    ]


def responsive_qiewer_windows_for_pids(pids: set[int]) -> dict[int, int]:
    """Return the first responsive Qiewer window for every pending PID.

    Secondary startup is measured from each process's launch to *its own*
    ready HWND.  Enumerating all pending PIDs in one pass avoids turning the
    earlier process's observation time into latency for later processes.
    """
    found: dict[int, int] = {}

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def callback(hwnd: int, _: int) -> bool:
        process_id = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(process_id))
        pid = int(process_id.value)
        if pid not in pids or not user32.IsWindow(hwnd):
            return True
        buffer = ctypes.create_unicode_buffer(64)
        if not user32.GetClassNameW(hwnd, buffer, len(buffer)):
            return True
        if buffer.value == "QiewerWindow" and responsive(hwnd):
            found.setdefault(pid, hwnd)
        return True

    user32.EnumWindows(callback, 0)
    return found


WM_APP = 0x8000
MESSAGE_QUERY_STARTUP_INITIAL_IMAGE = WM_APP + 28


def wait_for_initial_image(hwnd: int, started_perf: float, timeout: float = 8.0) -> float | None:
    deadline = time.perf_counter() + timeout
    while time.perf_counter() < deadline:
        ready = ctypes.c_size_t()
        sent = user32.SendMessageTimeoutW(
            hwnd, MESSAGE_QUERY_STARTUP_INITIAL_IMAGE, 0, 0,
            0x0002, 50, ctypes.byref(ready))  # SMTO_ABORTIFHUNG
        if sent and ready.value:
            return round((time.perf_counter() - started_perf) * 1000.0, 3)
        time.sleep(0.005)
    return None


def close_pid(process: subprocess.Popen[bytes], timeout: float = 22.0) -> dict[str, object]:
    hwnds = windows_for_pid(process.pid)
    for hwnd in hwnds:
        user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
    deadline = time.monotonic() + timeout
    while process.poll() is None and time.monotonic() < deadline:
        time.sleep(0.1)
    result: dict[str, object] = {"pid": process.pid, "exit_code": process.poll(), "watchdog": False}
    if process.poll() is None:
        result["watchdog"] = True
        process.kill()
        process.wait(timeout=5)
        result["exit_code"] = process.returncode
    return result


def single_case(
    exe: Path,
    name: str,
    args: list[str],
    output: list[dict[str, object]],
    measure_initial_image: bool = False,
) -> None:
    started = time.time()
    started_perf = time.perf_counter()
    process = subprocess.Popen([str(exe), *args], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    case: dict[str, object] = {"kind": "single", "name": name, "args": args, "pid": process.pid,
                               "started": started}
    try:
        try:
            hwnd = find_window(process.pid, timeout=8.0)
            case["window_found"] = True
            case["window_found_ms"] = round((time.perf_counter() - started_perf) * 1000.0, 3)
            if measure_initial_image:
                initial_image_ms = wait_for_initial_image(hwnd, started_perf)
                case["initial_image_ready"] = initial_image_ms is not None
                if initial_image_ms is not None:
                    case["initial_image_ms"] = initial_image_ms
            case["metrics"] = metrics(process.pid, hwnd)
        except AssertionError as error:
            case["window_found"] = False
            case["window_error"] = str(error)
        case.update(close_pid(process))
    finally:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=5)
    output.append(case)


def multi_case(
    exe: Path,
    count: int,
    image: Path,
    secondary_image: Path,
    output: list[dict[str, object]],
) -> None:
    first_started_perf = time.perf_counter()
    first = subprocess.Popen([str(exe), str(image)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    secondaries: list[subprocess.Popen[bytes]] = []
    secondary_started_perf: dict[int, float] = {}
    case: dict[str, object] = {
        "kind": "multi",
        "count": count,
        "first_pid": first.pid,
        "secondary_pids": [process.pid for process in secondaries],
    }
    try:
        first_hwnd = find_window(first.pid, timeout=8.0)
        case["first_window_found"] = True
        case["first_window_found_ms"] = round((time.perf_counter() - first_started_perf) * 1000.0, 3)
        case["first_hwnd"] = first_hwnd
        for _ in range(max(1, count - 1)):
            secondary_started = time.perf_counter()
            process = subprocess.Popen(
                [str(exe), str(secondary_image)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL)
            secondaries.append(process)
            secondary_started_perf[process.pid] = secondary_started
        case["secondary_pids"] = [process.pid for process in secondaries]
        # A normal file launch owns an independent Browse window.  Only the
        # explicit --compare-files entry point transfers into a Compare session;
        # treating ordinary secondary launches as single-instance forwarding
        # falsely turns the intended multi-window workflow into a timeout.
        # Observe every secondary in one polling loop.  Do not call the
        # per-PID blocking find_window() helper here: its wait for an earlier
        # PID used to inflate the later PID's launch-to-window sample.
        secondary_items = {process.pid: {"pid": process.pid} for process in secondaries}
        pending = {process.pid: process for process in secondaries}
        secondary_watchdog = time.perf_counter() + 8.0
        while pending and time.perf_counter() < secondary_watchdog:
            ready_windows = responsive_qiewer_windows_for_pids(set(pending))
            for pid, hwnd in ready_windows.items():
                if pid not in pending:
                    continue
                ready_timestamp = time.perf_counter()
                item = secondary_items[pid]
                item["window_found"] = True
                item["launch_timestamp"] = secondary_started_perf[pid]
                item["ready_timestamp"] = ready_timestamp
                item["secondary_window_ms"] = round(
                    (ready_timestamp - secondary_started_perf[pid]) * 1000.0, 3)
                item["forward_ms"] = item["secondary_window_ms"]
                item["window_count"] = len(qiewer_windows_for_pid(pid))
                item["responsive"] = True
                # Resource collection is intentionally after ready_timestamp:
                # process/private-byte/I/O sampling must not pollute latency.
                item["metrics"] = metrics(pid, hwnd)
                del pending[pid]
            for pid, process in list(pending.items()):
                if process.poll() is not None:
                    item = secondary_items[pid]
                    item["window_found"] = False
                    item["window_error"] = f"process exited before QiewerWindow ready: {process.returncode}"
                    del pending[pid]
            if pending:
                time.sleep(0.005)
        if pending:
            case["secondary_observation_watchdog"] = True
            for pid in pending:
                item = secondary_items[pid]
                item["window_found"] = False
                item["window_error"] = "timeout waiting for responsive QiewerWindow"
        secondary_results = [secondary_items[process.pid] for process in secondaries]
        case["secondary_results"] = secondary_results
        time.sleep(0.5)
        case["first_still_running"] = first.poll() is None
        case["first_window_count"] = len(qiewer_windows_for_pid(first.pid))
    except AssertionError as error:
        case["first_window_found"] = False
        case["window_error"] = str(error)
    finally:
        case["first_close"] = close_pid(first)
        for process in secondaries:
            if process.poll() is None:
                case.setdefault("secondary_cleanup", []).append(close_pid(process))
    output.append(case)


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: test_startup_matrix.py <Qiewer.exe>")
        return 2
    exe = Path(sys.argv[1]).resolve()
    if not exe.is_file():
        print(f"[ERROR] missing executable: {exe}")
        return 2
    corpus = ROOT / "test_artifacts" / "stress_corpus"
    source = corpus / "png" / "root_photo_source.png"
    if not source.is_file():
        fixture = ROOT / "tools" / "test_assets" / "pbr_fixture" / "Fixture_BaseColor.png"
        if not fixture.is_file():
            print(f"[ERROR] missing startup fixture: {fixture}")
            return 2
        source.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(fixture, source)
    paths = corpus / "startup_paths"
    paths.mkdir(parents=True, exist_ok=True)
    spaced = paths / "space path.png"
    chinese = paths / "中文路径.png"
    emoji = paths / "emoji😀.png"
    for target in (spaced, chinese, emoji):
        shutil.copy2(source, target)
    long_dir = paths
    while len(str(long_dir)) < 260:
        long_dir = long_dir / ("long_segment_" + str(len(str(long_dir))))
    long_dir.mkdir(parents=True, exist_ok=True)
    long_file = long_dir / "long.png"
    shutil.copy2(source, long_file)
    readonly = paths / "readonly.png"
    if readonly.exists():
        readonly.chmod(0o666)
    shutil.copy2(source, readonly)
    readonly.chmod(0o444)
    forwarded = paths / "forwarded.png"
    shutil.copy2(source, forwarded)
    fake_psd = corpus / "other_formats" / "fake_multilayer.psd"
    fake_ai = paths / "invalid.ai"
    if fake_psd.is_file():
        shutil.copy2(fake_psd, fake_ai)

    cases: list[dict[str, object]] = []
    single_case(exe, "no_arguments", [], cases)
    single_case(exe, "normal_png", [str(source)], cases, True)
    single_case(exe, "nonexistent", [str(paths / "missing.png")], cases)
    single_case(exe, "directory", [str(corpus / "png")], cases)
    single_case(exe, "space_path", [str(spaced)], cases, True)
    single_case(exe, "chinese_path", [str(chinese)], cases, True)
    single_case(exe, "emoji_path", [str(emoji)], cases, True)
    single_case(exe, "long_path", [str(long_file)], cases, True)
    single_case(exe, "readonly_file", [str(readonly)], cases, True)
    if fake_psd.is_file():
        single_case(exe, "psd_path", [str(fake_psd)], cases)
    if fake_ai.is_file():
        single_case(exe, "ai_path", [str(fake_ai)], cases)
    for count in (2, 5, 20):
        multi_case(exe, count, source, forwarded, cases)

    startup_samples = [
        float(case["window_found_ms"]) for case in cases
        if case.get("kind") == "single" and "window_found_ms" in case
    ]
    initial_image_samples = [
        float(case["initial_image_ms"]) for case in cases
        if case.get("kind") == "single" and "initial_image_ms" in case
    ]
    secondary_window_samples = [
        float(item["secondary_window_ms"])
        for case in cases if case.get("kind") == "multi"
        for item in case.get("secondary_results", [])
        if isinstance(item, dict) and "secondary_window_ms" in item
    ]
    performance_summary = {
        "startup_window_ms": {
            "samples": len(startup_samples),
            "min": min(startup_samples) if startup_samples else None,
            "max": max(startup_samples) if startup_samples else None,
            "mean": round(sum(startup_samples) / len(startup_samples), 3) if startup_samples else None,
        },
        "startup_initial_image_ms": {
            "samples": len(initial_image_samples),
            "min": min(initial_image_samples) if initial_image_samples else None,
            "max": max(initial_image_samples) if initial_image_samples else None,
            "mean": round(sum(initial_image_samples) / len(initial_image_samples), 3) if initial_image_samples else None,
        },
        "secondary_window_ms": {
            "samples": len(secondary_window_samples),
            "min": min(secondary_window_samples) if secondary_window_samples else None,
            "max": max(secondary_window_samples) if secondary_window_samples else None,
            "mean": round(sum(secondary_window_samples) / len(secondary_window_samples), 3) if secondary_window_samples else None,
        },
    }

    output_dir = ROOT / "test_artifacts" / "telemetry"
    output_dir.mkdir(parents=True, exist_ok=True)
    output = output_dir / f"startup_matrix_{time.strftime('%Y%m%d_%H%M%S')}.json"
    output.write_text(json.dumps({"performance": performance_summary, "cases": cases, "blocked": [
        "empty_argument_token (Windows process argv cannot represent a standalone empty path reliably)",
        "network_path_and_disconnected_drive (no safe network fixture supplied)",
    ]}, ensure_ascii=False, indent=2), encoding="utf-8")
    failures = []
    startup_limit_text = os.environ.get("QIEWER_STARTUP_MAX_WINDOW_MS", "").strip()
    image_limit_text = os.environ.get("QIEWER_STARTUP_MAX_INITIAL_IMAGE_MS", "").strip()
    secondary_window_limit_text = os.environ.get("QIEWER_SECONDARY_WINDOW_MAX_MS", "").strip()
    startup_limit = float(startup_limit_text) if startup_limit_text else None
    image_limit = float(image_limit_text) if image_limit_text else None
    secondary_window_limit = float(secondary_window_limit_text) if secondary_window_limit_text else None
    for case in cases:
        if case.get("watchdog") or case.get("exit_code") not in (None, 0):
            failures.append(case)
        if any(isinstance(item, dict) and (
                item.get("watchdog") or item.get("exit_code") not in (None, 0))
                for item in case.get("close_results", [])):
            failures.append(case)
        if startup_limit is not None:
            value = case.get("window_found_ms", case.get("first_window_found_ms"))
            if isinstance(value, (int, float)) and value > startup_limit:
                failures.append(case)
        if case.get("kind") == "single" and case.get("initial_image_ready") is False:
            failures.append(case)
        if image_limit is not None and isinstance(case.get("initial_image_ms"), (int, float)):
            if case["initial_image_ms"] > image_limit:
                failures.append(case)
        if case.get("kind") == "multi":
            if not case.get("first_still_running") or case.get("first_window_count") != 1:
                failures.append(case)
            if case.get("first_close", {}).get("watchdog") or case.get("first_close", {}).get("exit_code") != 0:
                failures.append(case)
            if any(not item.get("window_found") or item.get("window_count") != 1 or
                   not item.get("responsive") for item in case.get("secondary_results", [])):
                failures.append(case)
            if any(item.get("watchdog") or item.get("exit_code") != 0
                   for item in case.get("secondary_cleanup", [])):
                failures.append(case)
            if secondary_window_limit is not None and any(
                    isinstance(item.get("secondary_window_ms"), (int, float)) and item["secondary_window_ms"] > secondary_window_limit
                    for item in case.get("secondary_results", [])):
                failures.append(case)
    print(json.dumps({"output": str(output.relative_to(ROOT)), "cases": len(cases),
                      "failed_cases": len(failures), "performance": performance_summary}, ensure_ascii=False))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
