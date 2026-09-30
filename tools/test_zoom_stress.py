from __future__ import annotations

import ctypes
from ctypes import wintypes
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

if sys.platform != "win32":
    print("[SKIP] Windows zoom stress test requires Windows")
    raise SystemExit(0)

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)

WM_NULL = 0x0000
WM_CLOSE = 0x0010
WM_MOUSEWHEEL = 0x020A
MK_CONTROL = 0x0008
WHEEL_DELTA = 120
SMTO_ABORTIFHUNG = 0x0002
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PROCESS_VM_READ = 0x0010

EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
ULONG_PTR = ctypes.c_size_t

user32.EnumWindows.argtypes = [EnumWindowsProc, wintypes.LPARAM]
user32.EnumWindows.restype = wintypes.BOOL
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.GetWindowThreadProcessId.restype = wintypes.DWORD
user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetClassNameW.restype = ctypes.c_int
user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user32.GetWindowRect.restype = wintypes.BOOL
user32.SendMessageTimeoutW.argtypes = [
    wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
    wintypes.UINT, wintypes.UINT, ctypes.POINTER(ULONG_PTR),
]
user32.SendMessageTimeoutW.restype = wintypes.LPARAM
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.PostMessageW.restype = wintypes.BOOL
kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
kernel32.OpenProcess.restype = wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.CloseHandle.restype = wintypes.BOOL
kernel32.GetProcessHandleCount.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
kernel32.GetProcessHandleCount.restype = wintypes.BOOL


class PROCESS_MEMORY_COUNTERS_EX(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD),
        ("PageFaultCount", wintypes.DWORD),
        ("PeakWorkingSetSize", ctypes.c_size_t),
        ("WorkingSetSize", ctypes.c_size_t),
        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
        ("PagefileUsage", ctypes.c_size_t),
        ("PeakPagefileUsage", ctypes.c_size_t),
        ("PrivateUsage", ctypes.c_size_t),
    ]


psapi.GetProcessMemoryInfo.argtypes = [
    wintypes.HANDLE, ctypes.POINTER(PROCESS_MEMORY_COUNTERS_EX), wintypes.DWORD,
]
psapi.GetProcessMemoryInfo.restype = wintypes.BOOL


def write_bmp(path: Path, width: int = 1600, height: int = 1200) -> None:
    row_bytes = ((width * 3 + 3) // 4) * 4
    pixel_bytes = row_bytes * height
    header = bytearray(b"BM")
    header += struct.pack("<IHHI", 54 + pixel_bytes, 0, 0, 54)
    header += struct.pack("<IIIHHIIIIII", 40, width, height, 1, 24, 0, pixel_bytes, 2835, 2835, 0, 0)
    pixels = bytearray(pixel_bytes)
    for y in range(height):
        row = y * row_bytes
        for x in range(width):
            i = row + x * 3
            pixels[i] = (x * 7 + y * 3) & 255
            pixels[i + 1] = (x * 2 + y * 5) & 255
            pixels[i + 2] = ((x ^ y) * 3) & 255
    path.write_bytes(header + pixels)


def find_window(pid: int, timeout: float = 8.0) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        found: list[int] = []

        @EnumWindowsProc
        def callback(hwnd: int, _: int) -> bool:
            process_id = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(process_id))
            class_name = ctypes.create_unicode_buffer(64)
            user32.GetClassNameW(hwnd, class_name, len(class_name))
            if process_id.value == pid and class_name.value == "QiewerWindow":
                found.append(hwnd)
                return False
            return True

        user32.EnumWindows(callback, 0)
        if found:
            return found[0]
        time.sleep(0.05)
    raise AssertionError(f"no Qiewer window for pid={pid}")


def responsive(hwnd: int, timeout_ms: int = 3000) -> bool:
    result = ULONG_PTR()
    return bool(user32.SendMessageTimeoutW(
        hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, timeout_ms, ctypes.byref(result)
    ))


def metrics(pid: int) -> tuple[int, int]:
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, False, pid)
    if not handle:
        return 0, 0
    try:
        counters = PROCESS_MEMORY_COUNTERS_EX()
        counters.cb = ctypes.sizeof(counters)
        ws = 0
        if psapi.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb):
            ws = int(counters.WorkingSetSize)
        count = wintypes.DWORD()
        if not kernel32.GetProcessHandleCount(handle, ctypes.byref(count)):
            count.value = 0
        return ws, int(count.value)
    finally:
        kernel32.CloseHandle(handle)


def wheel_wparam(delta: int) -> int:
    return ((delta & 0xFFFF) << 16) | MK_CONTROL


def point_lparam(x: int, y: int) -> int:
    return ((y & 0xFFFF) << 16) | (x & 0xFFFF)


def main() -> int:
    if len(sys.argv) not in (2, 3):
        print("usage: test_zoom_stress.py <Qiewer.exe> [wheel_messages]")
        return 2
    exe = Path(sys.argv[1]).resolve()
    count = int(sys.argv[2]) if len(sys.argv) == 3 else 500
    if not exe.is_file() or count <= 0:
        print("[ERROR] invalid executable or wheel message count")
        return 2

    ws = 0
    handles = 0
    with tempfile.TemporaryDirectory(prefix="qiewer_zoom_stress_") as temp:
        image = Path(temp) / "zoom_stress.bmp"
        write_bmp(image)
        process = subprocess.Popen(
            [str(exe), str(image)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        try:
            hwnd = find_window(process.pid)
            if not responsive(hwnd):
                raise AssertionError("Qiewer is not responsive after zoom-stress launch")
            _, initial_handles = metrics(process.pid)

            rect = wintypes.RECT()
            if not user32.GetWindowRect(hwnd, ctypes.byref(rect)):
                raise ctypes.WinError(ctypes.get_last_error())
            x = (rect.left + rect.right) // 2
            y = (rect.top + rect.bottom) // 2
            lparam = point_lparam(x, y)

            for index in range(count):
                direction = 1 if ((index // 5) & 1) == 0 else -1
                if not user32.PostMessageW(
                    hwnd, WM_MOUSEWHEEL, wheel_wparam(direction * WHEEL_DELTA), lparam
                ):
                    raise ctypes.WinError(ctypes.get_last_error())
                time.sleep(0.004)
                if index % 25 == 24 and not responsive(hwnd, 5000):
                    raise AssertionError(f"Qiewer became unresponsive after {index + 1} zoom messages")
                if process.poll() is not None:
                    raise AssertionError(f"Qiewer exited during zoom stress: {process.returncode}")

            if not responsive(hwnd, 5000):
                raise AssertionError("Qiewer did not settle after zoom stress")
            ws, handles = metrics(process.pid)
            if ws > 1536 * 1024 * 1024:
                raise AssertionError(f"working set runaway after zoom: {ws / 1048576:.1f} MiB")
            if initial_handles and handles > initial_handles + 800:
                raise AssertionError(f"handle runaway after zoom: {initial_handles} -> {handles}")

            if not user32.PostMessageW(hwnd, WM_CLOSE, 0, 0):
                raise ctypes.WinError(ctypes.get_last_error())
            process.wait(timeout=20)
            if process.returncode != 0:
                raise AssertionError(f"Qiewer exit code after zoom stress: {process.returncode:#x}")
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=3)

    print(
        f"[OK] Zoom stress passed: {count} Ctrl+wheel messages; "
        f"WS={ws / 1048576:.1f} MiB handles={handles}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
