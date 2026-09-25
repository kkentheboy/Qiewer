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
    print("[SKIP] Windows GUI stress test requires Windows")
    raise SystemExit(0)

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)

WM_NULL = 0x0000
WM_CLOSE = 0x0010
WM_KEYDOWN = 0x0100
VK_LEFT = 0x25
VK_RIGHT = 0x27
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
user32.IsWindow.argtypes = [wintypes.HWND]
user32.IsWindow.restype = wintypes.BOOL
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
kernel32.CreateProcessW.argtypes = [
    wintypes.LPCWSTR, wintypes.LPWSTR, ctypes.c_void_p, ctypes.c_void_p,
    wintypes.BOOL, wintypes.DWORD, ctypes.c_void_p, wintypes.LPCWSTR,
    ctypes.c_void_p, ctypes.c_void_p,
]
kernel32.CreateProcessW.restype = wintypes.BOOL
kernel32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
kernel32.TerminateProcess.restype = wintypes.BOOL
kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
kernel32.WaitForSingleObject.restype = wintypes.DWORD
kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
kernel32.GetExitCodeProcess.restype = wintypes.BOOL
user32.OpenInputDesktop.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
user32.OpenInputDesktop.restype = wintypes.HANDLE
user32.SetThreadDesktop.argtypes = [wintypes.HANDLE]
user32.SetThreadDesktop.restype = wintypes.BOOL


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


def write_bmp(path: Path, width: int, height: int, seed: int) -> None:
    row_bytes = ((width * 3 + 3) // 4) * 4
    pixel_bytes = row_bytes * height
    file_size = 54 + pixel_bytes
    header = bytearray()
    header += b"BM"
    header += struct.pack("<IHHI", file_size, 0, 0, 54)
    header += struct.pack("<IIIHHIIIIII", 40, width, height, 1, 24, 0, pixel_bytes, 2835, 2835, 0, 0)
    pixels = bytearray(pixel_bytes)
    for y in range(height):
        row = y * row_bytes
        for x in range(width):
            i = row + x * 3
            pixels[i + 0] = (x * 3 + seed * 17) & 0xFF
            pixels[i + 1] = (y * 5 + seed * 29) & 0xFF
            pixels[i + 2] = ((x ^ y) + seed * 11) & 0xFF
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
            if (process_id.value == pid and user32.IsWindow(hwnd) and
                    class_name.value == "QiewerWindow"):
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
    ok = user32.SendMessageTimeoutW(
        hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, timeout_ms, ctypes.byref(result)
    )
    return bool(ok)


def process_metrics(pid: int) -> tuple[int, int, int]:
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, False, pid)
    if not handle:
        return 0, 0, 0
    try:
        counters = PROCESS_MEMORY_COUNTERS_EX()
        counters.cb = ctypes.sizeof(counters)
        working_set = 0
        peak = 0
        if psapi.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb):
            working_set = int(counters.WorkingSetSize)
            peak = int(counters.PeakWorkingSetSize)
        handle_count = wintypes.DWORD()
        if not kernel32.GetProcessHandleCount(handle, ctypes.byref(handle_count)):
            handle_count.value = 0
        return working_set, peak, int(handle_count.value)
    finally:
        kernel32.CloseHandle(handle)


class STARTUPINFOW(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD),
        ("lpReserved", wintypes.LPWSTR),
        ("lpDesktop", wintypes.LPWSTR),
        ("lpTitle", wintypes.LPWSTR),
        ("dwX", wintypes.DWORD),
        ("dwY", wintypes.DWORD),
        ("dwXSize", wintypes.DWORD),
        ("dwYSize", wintypes.DWORD),
        ("dwXCountChars", wintypes.DWORD),
        ("dwYCountChars", wintypes.DWORD),
        ("dwFillAttribute", wintypes.DWORD),
        ("dwFlags", wintypes.DWORD),
        ("wShowWindow", wintypes.WORD),
        ("cbReserved2", wintypes.WORD),
        ("lpReserved2", ctypes.c_void_p),
        ("hStdInput", wintypes.HANDLE),
        ("hStdOutput", wintypes.HANDLE),
        ("hStdError", wintypes.HANDLE),
    ]


class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [
        ("hProcess", wintypes.HANDLE),
        ("hThread", wintypes.HANDLE),
        ("dwProcessId", wintypes.DWORD),
        ("dwThreadId", wintypes.DWORD),
    ]


class Win32Process:
    def __init__(self, pi: PROCESS_INFORMATION) -> None:
        self.pid = pi.dwProcessId
        self._hProcess = pi.hProcess
        self._hThread = pi.hThread
        self.returncode: int | None = None

    def poll(self) -> int | None:
        if self.returncode is not None:
            return self.returncode
        code = wintypes.DWORD()
        if kernel32.GetExitCodeProcess(self._hProcess, ctypes.byref(code)) and code.value == 259:
            return None
        self.returncode = code.value
        return self.returncode

    def kill(self) -> None:
        kernel32.TerminateProcess(self._hProcess, 1)
        self.returncode = 1

    def wait(self, timeout: float = 3.0) -> int:
        if self.returncode is not None:
            return self.returncode
        res = kernel32.WaitForSingleObject(self._hProcess, int(timeout * 1000))
        if res == 0x00000102:
            raise subprocess.TimeoutExpired(cmd=str(self.pid), timeout=timeout)
        code = wintypes.DWORD()
        kernel32.GetExitCodeProcess(self._hProcess, ctypes.byref(code))
        self.returncode = code.value
        return self.returncode

    def __del__(self) -> None:
        if hasattr(self, "_hThread") and self._hThread:
            kernel32.CloseHandle(self._hThread)
        if hasattr(self, "_hProcess") and self._hProcess:
            kernel32.CloseHandle(self._hProcess)


def close_process(process: subprocess.Popen[bytes] | Win32Process, hwnd: int, timeout: float = 22.0) -> None:
    if process.poll() is not None:
        raise AssertionError(f"Qiewer exited unexpectedly: {process.returncode}")
    ctypes.set_last_error(0)
    if not user32.PostMessageW(hwnd, WM_CLOSE, 0, 0):
        error = ctypes.get_last_error()
        process.kill()
        process.wait(timeout=3)
        raise AssertionError(
            f"WM_CLOSE PostMessage failed for pid={process.pid}: winerror={error}"
        )
    close_started = time.monotonic()
    try:
        process.wait(timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        elapsed = time.monotonic() - close_started
        working_set, peak, handles = process_metrics(process.pid)
        process.kill()
        process.wait(timeout=3)
        raise AssertionError(
            f"Qiewer pid={process.pid} did not exit {elapsed:.1f}s after WM_CLOSE; "
            f"WS={working_set} peakWS={peak} handles={handles}"
        ) from exc
    if process.returncode not in (0,):
        raise AssertionError(f"Qiewer exit code after WM_CLOSE: {process.returncode:#x}")


def launch(exe: Path, image: Path) -> tuple[subprocess.Popen[bytes] | Win32Process, int]:
    hdesk = user32.OpenInputDesktop(0, False, 0x01FF)
    if hdesk:
        user32.SetThreadDesktop(hdesk)

    si = STARTUPINFOW()
    si.cb = ctypes.sizeof(STARTUPINFOW)
    si.lpDesktop = "WinSta0\\Default"
    pi = PROCESS_INFORMATION()
    cmd = f'"{exe}" "{image}"'
    if kernel32.CreateProcessW(None, cmd, None, None, False, 0, None, None, ctypes.byref(si), ctypes.byref(pi)):
        proc = Win32Process(pi)
        hwnd = find_window(proc.pid)
        if not responsive(hwnd):
            proc.kill()
            proc.wait(timeout=3)
            raise AssertionError("Qiewer window is not responding after launch")
        return proc, hwnd

    process = subprocess.Popen(
        [str(exe), str(image)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    hwnd = find_window(process.pid)
    if not responsive(hwnd):
        process.kill()
        process.wait(timeout=3)
        raise AssertionError("Qiewer window is not responding after launch")
    return process, hwnd


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: test_gui_stress.py <Qiewer.exe> [message_count] [launch_cycles]")
        return 2
    exe = Path(sys.argv[1]).resolve()
    if not exe.is_file():
        print(f"[ERROR] Qiewer executable not found: {exe}")
        return 2
    message_count = int(sys.argv[2]) if len(sys.argv) >= 3 else 10000
    launch_cycles = int(sys.argv[3]) if len(sys.argv) >= 4 else 10

    with tempfile.TemporaryDirectory(prefix="qiewer_gui_stress_") as temp_dir:
        root = Path(temp_dir)
        images = []
        for index in range(64):
            path = root / f"stress_{index:03d}.bmp"
            write_bmp(path, 320, 240, index)
            images.append(path)

        # Repeated startup/close catches startup/shutdown races and leaked helper
        # processes before the longer same-process navigation stress begins.
        for cycle in range(launch_cycles):
            process, hwnd = launch(exe, images[cycle % len(images)])
            close_process(process, hwnd)

        process, hwnd = launch(exe, images[len(images) // 2])
        initial_ws, _, initial_handles = process_metrics(process.pid)

        # Bounce across the folder so every queued key remains a legal operation
        # instead of spending most of the test pinned at one boundary.
        direction = VK_RIGHT
        run = 0
        for index in range(message_count):
            ctypes.set_last_error(0)
            if not user32.PostMessageW(hwnd, WM_KEYDOWN, direction, 0):
                error = ctypes.get_last_error()
                process.kill()
                process.wait(timeout=3)
                raise AssertionError(
                    f"PostMessage failed at navigation message {index}: winerror={error}"
                )
            run += 1
            if run >= 48:
                direction = VK_LEFT if direction == VK_RIGHT else VK_RIGHT
                run = 0
            # Model sustained physical key repeat instead of exhausting the
            # per-thread Windows message queue with an unbounded producer.
            time.sleep(0.008)
            if index % 100 == 99:
                drain = ULONG_PTR()
                ctypes.set_last_error(0)
                if not user32.SendMessageTimeoutW(
                        hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 5000, ctypes.byref(drain)):
                    error = ctypes.get_last_error()
                    process.kill()
                    process.wait(timeout=3)
                    raise AssertionError(
                        f"navigation queue did not drain after message {index + 1}: "
                        f"winerror={error}"
                    )
            if index % 1000 == 999:
                if process.poll() is not None:
                    raise AssertionError(
                        f"Qiewer exited during navigation stress at {index + 1}: {process.returncode}"
                    )

        # Give the latest-only queues time to settle, then require a responsive
        # UI and a bounded process footprint. The threshold is intentionally high
        # enough for decoder caches/4K systems but catches runaway growth.
        deadline = time.monotonic() + 12.0
        settled = False
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise AssertionError(f"Qiewer exited during navigation settle: {process.returncode}")
            if responsive(hwnd, 1200):
                settled = True
                break
            time.sleep(0.2)
        if not settled:
            process.kill()
            process.wait(timeout=3)
            raise AssertionError("Qiewer remained unresponsive after navigation stress")

        working_set, peak_ws, handles = process_metrics(process.pid)
        if working_set > 1536 * 1024 * 1024:
            raise AssertionError(f"working set runaway after navigation: {working_set / 1048576:.1f} MiB")
        if initial_handles and handles > initial_handles + 1500:
            raise AssertionError(
                f"handle count runaway after navigation: {initial_handles} -> {handles}"
            )
        close_process(process, hwnd)

    print(
        "[OK] GUI stress passed: "
        f"{launch_cycles} launch/close cycles + {message_count} navigation messages; "
        f"WS={working_set / 1048576:.1f} MiB peak={peak_ws / 1048576:.1f} MiB "
        f"handles={handles}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
