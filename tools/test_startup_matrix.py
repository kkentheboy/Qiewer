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

from test_close_repro_telemetry import metrics
from test_gui_stress import find_window, user32, WM_CLOSE


ROOT = Path(__file__).resolve().parents[1]

user32.SendMessageTimeoutW.argtypes = [
    wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
    wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t),
]
user32.SendMessageTimeoutW.restype = wintypes.LPARAM
user32.GetWindowTextLengthW.argtypes = [wintypes.HWND]
user32.GetWindowTextLengthW.restype = ctypes.c_int
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int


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


def window_text(hwnd: int) -> str:
    length = max(0, int(user32.GetWindowTextLengthW(hwnd)))
    buffer = ctypes.create_unicode_buffer(length + 1)
    if length:
        user32.GetWindowTextW(hwnd, buffer, len(buffer))
    return buffer.value


WM_APP = 0x8000
MESSAGE_QUERY_STARTUP_INITIAL_IMAGE = WM_APP + 28


def query_initial_image(hwnd: int) -> tuple[bool, bool]:
    ready = ctypes.c_size_t()
    sent = user32.SendMessageTimeoutW(
        hwnd, MESSAGE_QUERY_STARTUP_INITIAL_IMAGE, 0, 0,
        0x0002, 50, ctypes.byref(ready))  # SMTO_ABORTIFHUNG
    return bool(sent), bool(sent and ready.value)


def wait_for_initial_image(
    hwnd: int,
    started_perf: float,
    timeout: float = 8.0,
) -> tuple[float | None, dict[str, object]]:
    deadline = time.perf_counter() + timeout
    attempts = 0
    successful_sends = 0
    while time.perf_counter() < deadline:
        attempts += 1
        sent, ready = query_initial_image(hwnd)
        if sent:
            successful_sends += 1
        if ready:
            return round((time.perf_counter() - started_perf) * 1000.0, 3), {
                "attempts": attempts,
                "successful_sends": successful_sends,
            }
        time.sleep(0.005)
    return None, {
        "attempts": attempts,
        "successful_sends": successful_sends,
        "window_title": window_text(hwnd),
        "window_visible": bool(user32.IsWindowVisible(hwnd)),
    }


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


def close_many(processes: list[subprocess.Popen[bytes]], timeout: float = 22.0) -> list[dict[str, object]]:
    for process in processes:
        for hwnd in windows_for_pid(process.pid):
            user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
    deadline = time.monotonic() + timeout
    pending = {process.pid: process for process in processes}
    while pending and time.monotonic() < deadline:
        for pid, process in list(pending.items()):
            if process.poll() is not None:
                del pending[pid]
        if pending:
            time.sleep(0.1)
    results: list[dict[str, object]] = []
    for process in processes:
        watchdog = process.poll() is None
        if watchdog:
            process.kill()
            process.wait(timeout=5)
        results.append({
            "pid": process.pid,
            "exit_code": process.poll(),
            "watchdog": watchdog,
        })
    return results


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
                initial_image_ms, probe = wait_for_initial_image(hwnd, started_perf)
                case["initial_image_ready"] = initial_image_ms is not None
                case["initial_image_probe"] = probe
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
        "secondary_pids": [],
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

        # Ordinary Qiewer.exe <path> launches are independent windows. Only the
        # explicit --compare-files entry point forwards to an existing Compare
        # session. Exercise actual multi-open semantics without serial waits that
        # would inflate later startup samples.
        results: dict[int, dict[str, object]] = {
            process.pid: {"pid": process.pid, "window_found": False}
            for process in secondaries
        }
        pending = {process.pid: process for process in secondaries}
        deadline = time.perf_counter() + 8.0
        while pending and time.perf_counter() < deadline:
            for pid, process in list(pending.items()):
                exit_code = process.poll()
                if exit_code is not None:
                    results[pid].update({
                        "exit_code": exit_code,
                        "exited_before_window": True,
                    })
                    del pending[pid]
                    continue
                hwnds = qiewer_windows_for_pid(pid)
                if not hwnds:
                    continue
                hwnd = hwnds[0]
                result = results[pid]
                result.update({
                    "window_found": True,
                    "window_found_ms": round(
                        (time.perf_counter() - secondary_started_perf[pid]) * 1000.0, 3),
                    "hwnd": hwnd,
                    "window_count": len(hwnds),
                    "metrics": metrics(pid, hwnd),
                })
                del pending[pid]
            if pending:
                time.sleep(0.01)

        for pid, process in pending.items():
            results[pid].update({
                "window_found": False,
                "window_timeout": True,
                "exit_code": process.poll(),
                "window_count": len(qiewer_windows_for_pid(pid)),
            })

        time.sleep(0.5)
        case["first_still_running"] = first.poll() is None
        case["first_window_count"] = len(qiewer_windows_for_pid(first.pid))
        for process in secondaries:
            result = results[process.pid]
            result["still_running"] = process.poll() is None
            if result.get("window_found"):
                result["window_count"] = len(qiewer_windows_for_pid(process.pid))
        case["secondary_results"] = [results[process.pid] for process in secondaries]
    except AssertionError as error:
        case["first_window_found"] = False
        case["window_error"] = str(error)
    finally:
        case["first_close"] = close_pid(first)
        case["secondary_cleanup"] = close_many(secondaries)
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
        print("[INFO] stress corpus is not shipped in the clean project; generating it on demand...")
        generator = ROOT / "tools" / "generate_stress_corpus.py"
        completed = subprocess.run([sys.executable, str(generator)], cwd=ROOT, check=False)
        if completed.returncode != 0 or not source.is_file():
            print("[ERROR] failed to generate test_artifacts/stress_corpus")
            return 2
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
    secondary_image = paths / "secondary.png"
    shutil.copy2(source, secondary_image)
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
        multi_case(exe, count, source, secondary_image, cases)

    startup_samples = [
        float(case["window_found_ms"]) for case in cases
        if case.get("kind") == "single" and "window_found_ms" in case
    ]
    initial_image_samples = [
        float(case["initial_image_ms"]) for case in cases
        if case.get("kind") == "single" and "initial_image_ms" in case
    ]
    secondary_window_samples = [
        float(item["window_found_ms"])
        for case in cases if case.get("kind") == "multi"
        for item in case.get("secondary_results", [])
        if isinstance(item, dict) and "window_found_ms" in item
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
            "mean": round(sum(secondary_window_samples) / len(secondary_window_samples), 3)
                    if secondary_window_samples else None,
        },
    }

    output_dir = ROOT / "test_artifacts" / "telemetry"
    output_dir.mkdir(parents=True, exist_ok=True)
    output = output_dir / f"startup_matrix_{time.strftime('%Y%m%d_%H%M%S')}.json"
    output.write_text(json.dumps({"performance": performance_summary, "cases": cases, "blocked": [
        "empty_argument_token (Windows process argv cannot represent a standalone empty path reliably)",
        "network_path_and_disconnected_drive (no safe network fixture supplied)",
    ]}, ensure_ascii=False, indent=2), encoding="utf-8")

    failures: list[dict[str, object]] = []
    startup_limit_text = os.environ.get("QIEWER_STARTUP_MAX_WINDOW_MS", "").strip()
    image_limit_text = os.environ.get("QIEWER_STARTUP_MAX_INITIAL_IMAGE_MS", "").strip()
    secondary_window_limit_text = os.environ.get("QIEWER_SECONDARY_WINDOW_MAX_MS", "").strip()
    startup_limit = float(startup_limit_text) if startup_limit_text else None
    image_limit = float(image_limit_text) if image_limit_text else None
    secondary_window_limit = float(secondary_window_limit_text) if secondary_window_limit_text else None

    for case in cases:
        failed = False
        if case.get("watchdog") or case.get("exit_code") not in (None, 0):
            failed = True
        if startup_limit is not None:
            value = case.get("window_found_ms", case.get("first_window_found_ms"))
            if isinstance(value, (int, float)) and value > startup_limit:
                failed = True
        if case.get("kind") == "single" and case.get("initial_image_ready") is False:
            failed = True
        if image_limit is not None and isinstance(case.get("initial_image_ms"), (int, float)):
            if case["initial_image_ms"] > image_limit:
                failed = True
        if case.get("kind") == "multi":
            if not case.get("first_window_found"):
                failed = True
            if not case.get("first_still_running") or case.get("first_window_count") != 1:
                failed = True
            if case.get("first_close", {}).get("watchdog") or case.get("first_close", {}).get("exit_code") != 0:
                failed = True
            secondary_results = case.get("secondary_results", [])
            if len(secondary_results) != max(1, int(case.get("count", 1)) - 1):
                failed = True
            for item in secondary_results:
                if not isinstance(item, dict):
                    failed = True
                    continue
                if not item.get("window_found") or not item.get("still_running"):
                    failed = True
                if item.get("window_count") != 1:
                    failed = True
                item_metrics = item.get("metrics")
                if not isinstance(item_metrics, dict) or not item_metrics.get("responsive"):
                    failed = True
                if (secondary_window_limit is not None and
                        isinstance(item.get("window_found_ms"), (int, float)) and
                        item["window_found_ms"] > secondary_window_limit):
                    failed = True
            for item in case.get("secondary_cleanup", []):
                if not isinstance(item, dict) or item.get("watchdog") or item.get("exit_code") != 0:
                    failed = True
        if failed:
            failures.append(case)

    summary = {"output": str(output.relative_to(ROOT)), "cases": len(cases),
               "failed_cases": len(failures), "performance": performance_summary}
    print(json.dumps(summary, ensure_ascii=True))
    for case in failures:
        print("[FAILED_CASE] " + json.dumps(case, ensure_ascii=True, sort_keys=True))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
