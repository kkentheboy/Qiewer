from __future__ import annotations

import ctypes
from ctypes import wintypes
from pathlib import Path
import subprocess
import sys

import test_gui_stress as stress

user32 = stress.user32

user32.GetWindowTextLengthW.argtypes = [wintypes.HWND]
user32.GetWindowTextLengthW.restype = ctypes.c_int
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.IsWindowVisible.restype = wintypes.BOOL


def window_snapshot(target_pid: int) -> list[str]:
    entries: list[str] = []

    @stress.EnumWindowsProc
    def callback(hwnd: int, _: int) -> bool:
        process_id = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(process_id))
        class_name = ctypes.create_unicode_buffer(128)
        user32.GetClassNameW(hwnd, class_name, len(class_name))
        if process_id.value != target_pid and class_name.value != "QiewerWindow":
            return True
        title_len = max(0, user32.GetWindowTextLengthW(hwnd))
        title = ctypes.create_unicode_buffer(title_len + 1)
        user32.GetWindowTextW(hwnd, title, len(title))
        entries.append(
            f"hwnd=0x{int(hwnd):X} pid={process_id.value} "
            f"class={class_name.value!r} visible={bool(user32.IsWindowVisible(hwnd))} "
            f"title={title.value!r}"
        )
        return True

    user32.EnumWindows(callback, 0)
    return entries


_launch_count = 0


def diagnostic_launch(exe: Path, image: Path) -> tuple[subprocess.Popen[bytes], int]:
    global _launch_count
    _launch_count += 1
    process = subprocess.Popen(
        [str(exe), str(image)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    try:
        hwnd = stress.find_window(process.pid)
    except BaseException as exc:
        working_set, peak, handles = stress.process_metrics(process.pid)
        snapshot = window_snapshot(process.pid)
        poll = process.poll()
        print(
            f"[DIAG] launch={_launch_count} image={image.name!r} pid={process.pid} "
            f"poll={poll} WS={working_set} peakWS={peak} handles={handles}",
            flush=True,
        )
        if snapshot:
            for entry in snapshot:
                print(f"[DIAG] window {entry}", flush=True)
        else:
            print("[DIAG] no top-level window for target pid and no QiewerWindow on desktop", flush=True)
        if process.poll() is None:
            process.kill()
            process.wait(timeout=3)
        raise AssertionError(
            f"GUI launch #{_launch_count} failed for {image.name}: {exc}"
        ) from exc

    if not stress.responsive(hwnd):
        working_set, peak, handles = stress.process_metrics(process.pid)
        print(
            f"[DIAG] launch={_launch_count} pid={process.pid} window=0x{hwnd:X} "
            f"unresponsive WS={working_set} peakWS={peak} handles={handles}",
            flush=True,
        )
        process.kill()
        process.wait(timeout=3)
        raise AssertionError("Qiewer window is not responding after launch")
    return process, hwnd


stress.launch = diagnostic_launch

if __name__ == "__main__":
    raise SystemExit(stress.main())
