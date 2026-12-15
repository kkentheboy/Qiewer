from __future__ import annotations

import ctypes
from ctypes import wintypes
import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

from gui_test_lifecycle import wait_for_clean_exit

import navigation_test_input as input_protocol
from navigation_test_input import (
    INPUT_MODE_DISCRETE,
    INPUT_MODE_HELD_MESSAGE,
    INPUT_MODE_REAL_HELD,
    INPUT_MODES,
    KEY_RELEASE_BIT,
    KEY_REPEAT_BIT,
    VK_LEFT,
    VK_RIGHT,
    WM_KEYDOWN,
    WM_KEYUP,
)

if sys.platform != "win32":
    print("[SKIP] Windows GUI stress test requires Windows")
    raise SystemExit(0)

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)

WM_NULL = 0x0000
WM_CLOSE = 0x0010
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
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.IsWindowVisible.restype = wintypes.BOOL
user32.GetWindow.argtypes = [wintypes.HWND, wintypes.UINT]
user32.GetWindow.restype = wintypes.HWND
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int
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
        if not kernel32.TerminateProcess(self._hProcess, 1) and self.poll() is None:
            raise ctypes.WinError()
        # TerminateProcess is asynchronous; wait must observe the actual exit.

    def wait(self, timeout: float = 3.0) -> int:
        if self.returncode is not None:
            return self.returncode
        res = kernel32.WaitForSingleObject(self._hProcess, int(timeout * 1000))
        if res == 0x00000102:
            raise subprocess.TimeoutExpired(cmd=str(self.pid), timeout=timeout)
        if res != 0:
            raise ctypes.WinError()
        code = wintypes.DWORD()
        if not kernel32.GetExitCodeProcess(self._hProcess, ctypes.byref(code)):
            raise ctypes.WinError()
        self.returncode = code.value
        return self.returncode

    def __del__(self) -> None:
        if hasattr(self, "_hThread") and self._hThread:
            kernel32.CloseHandle(self._hThread)
        if hasattr(self, "_hProcess") and self._hProcess:
            kernel32.CloseHandle(self._hProcess)


def owned_modal_dialogs(pid: int, owner: int) -> list[str]:
    """Visible native dialogs owned by the exact test-created Viewer."""
    found: list[str] = []

    @EnumWindowsProc
    def inspect(hwnd: int, _: int) -> bool:
        window_pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(window_pid))
        if (window_pid.value != pid or user32.GetWindow(hwnd, 4) != owner
                or not user32.IsWindowVisible(hwnd)):
            return True
        kind = ctypes.create_unicode_buffer(64)
        user32.GetClassNameW(hwnd, kind, len(kind))
        if kind.value == "#32770":
            caption = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(hwnd, caption, len(caption))
            found.append(f"hwnd={hwnd:#x} class={kind.value} title={caption.value!r}")
        return True

    user32.EnumWindows(inspect, 0)
    return found


def close_process(process: subprocess.Popen[bytes] | Win32Process, hwnd: int,
                  timeout: float = 22.0) -> None:
    if process.poll() is not None:
        raise AssertionError(f"Qiewer exited unexpectedly: {process.returncode}")

    def check():
        dialogs = owned_modal_dialogs(process.pid, hwnd)
        if dialogs:
            raise AssertionError("unexpected owned modal during test cleanup: " + "; ".join(dialogs))

    close_started = time.monotonic()
    try:
        check()
        ctypes.set_last_error(0)
        if not user32.PostMessageW(hwnd, WM_CLOSE, 0, 0):
            raise AssertionError(
                f"WM_CLOSE PostMessage failed for pid={process.pid}: winerror={ctypes.get_last_error()}")
        wait_for_clean_exit(process, timeout, check)
        if process.returncode != 0:
            raise AssertionError(f"Qiewer exit code after WM_CLOSE: {process.returncode:#x}")
    except BaseException as exc:
        elapsed = time.monotonic() - close_started
        if process.poll() is None:
            working_set, peak, handles = process_metrics(process.pid)
            process.kill()
            process.wait(timeout=3)
            print(f"[FAIL] owned Viewer pid={process.pid} terminated after {elapsed:.1f}s; "
                  f"WS={working_set} peakWS={peak} handles={handles}", file=sys.stderr)
        if isinstance(exc, subprocess.TimeoutExpired):
            raise AssertionError(f"Qiewer pid={process.pid} did not exit after WM_CLOSE") from exc
        raise


def launch(exe: Path, image: Path) -> tuple[subprocess.Popen[bytes] | Win32Process, int]:
    # Keep the controlled startup on the input desktop, but let the shared
    # protocol helper restore the caller's desktop and close only its own
    # OpenInputDesktop handle before returning.
    with input_protocol._input_desktop(input_protocol.USER32):
        return _launch_process(exe, image)


def _launch_process(exe: Path, image: Path) -> tuple[subprocess.Popen[bytes] | Win32Process, int]:
    si = STARTUPINFOW()
    si.cb = ctypes.sizeof(STARTUPINFOW)
    si.lpDesktop = "WinSta0\\Default"
    pi = PROCESS_INFORMATION()
    cmd = f'"{exe}" "{image}"'
    if kernel32.CreateProcessW(None, cmd, None, None, False, 0, None, None, ctypes.byref(si), ctypes.byref(pi)):
        proc = Win32Process(pi)
        return _finish_launch(proc)

    process = subprocess.Popen(
        [str(exe), str(image)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    return _finish_launch(process)


def _finish_launch(process):
    try:
        hwnd = find_window(process.pid)
        if not responsive(hwnd):
            raise AssertionError("Qiewer window is not responding after launch")
        return process, hwnd
    except BaseException:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=3)
        raise


def _write_protocol_report(path: Path | None, report: dict) -> None:
    if path is None:
        return
    resolved = path.expanduser().resolve()
    project = Path(__file__).resolve().parents[1]
    if not resolved.is_relative_to(project):
        raise ValueError(f"--output must stay inside the project: {resolved}")
    resolved.parent.mkdir(parents=True, exist_ok=True)
    resolved.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def _own_discrete_key_if_posted(
    owned_keys: set[int], key: int, event: dict[str, object],
) -> None:
    """Track only keys whose down message was actually posted by this run."""
    if bool(event.get("posted")):
        owned_keys.add(int(key))


def run_protocol_self_tests() -> None:
    """Pure input-record tests; no Viewer process or keyboard injection."""
    input_protocol.assert_input_layout()
    assert input_protocol.lparam_flags(0) == {
        "repeat": False, "release": False, "extended": False, "has_scan_code": False}
    down = input_protocol.key_lparam(VK_RIGHT)
    repeat = input_protocol.key_lparam(VK_RIGHT, repeat=True)
    release = input_protocol.key_lparam(VK_RIGHT, release=True)
    assert input_protocol.lparam_flags(down)["has_scan_code"]
    assert not input_protocol.lparam_flags(down)["repeat"]
    assert input_protocol.lparam_flags(repeat)["repeat"]
    assert not input_protocol.lparam_flags(repeat)["release"]
    assert input_protocol.lparam_flags(release)["repeat"]
    assert input_protocol.lparam_flags(release)["release"]
    assert input_protocol.signed_lparam(release) < 0
    assert input_protocol.signed_lparam(down) != 0

    owned_keys: set[int] = set()
    _own_discrete_key_if_posted(owned_keys, VK_RIGHT, {"posted": False})
    assert owned_keys == set()
    _own_discrete_key_if_posted(owned_keys, VK_RIGHT, {"posted": True})
    assert owned_keys == {VK_RIGHT}

    class FakeSendInputUser32:
        def __init__(self) -> None:
            self.size: int | None = None

        def SendInput(self, count: int, _payload: object, size: int) -> int:
            assert int(count) == 1
            self.size = int(size)
            return 1

        def GetAsyncKeyState(self, _key: int) -> int:
            return 0x8000

    fake_send = FakeSendInputUser32()
    sent = input_protocol.send_input_key(
        VK_RIGHT, user32_obj=fake_send, phase="down")
    assert sent["posted"] and sent["async_down"] is True
    assert fake_send.size == input_protocol.EXPECTED_INPUT_SIZE
    failed_repeat_counts = input_protocol.held_message_event_counts(
        {"posted": True},
        [
            {"phase": "repeat", "posted": True},
            {"phase": "repeat", "posted": False},
        ],
    )
    assert failed_repeat_counts["repeat_attempted_count"] == 2
    assert failed_repeat_counts["repeat_succeeded_count"] == 1
    assert failed_repeat_counts["navigation_attempted_count"] == 3
    assert failed_repeat_counts["navigation_succeeded_count"] == 2

    # Focus-loss protocol checks use mocks only.  A real-held sequence must
    # stop all repeats after the owned sink becomes foreground, keep the key
    # down until the deadline, and release it before destroying that sink.
    class FakeFocusApi:
        def __init__(self, hwnd: int) -> None:
            self.current = hwnd
            self.key_down = False

        def GetForegroundWindow(self) -> int:
            return self.current

        def GetAsyncKeyState(self, _key: int) -> int:
            return 0x8000 if self.key_down else 0

    class FakeSink:
        def __init__(self, hwnd: int, order: list[str]) -> None:
            self.hwnd = hwnd
            self.order = order
            self.entered = False
            self.destroyed = False

        def __enter__(self) -> "FakeSink":
            self.entered = True
            self.order.append("sink-enter")
            return self

        def __exit__(self, _exc_type: object, _exc: object, _tb: object) -> bool:
            self.destroyed = True
            self.order.append("sink-destroy")
            return False

    original_focus_window = input_protocol.focus_window
    original_move_foreground = input_protocol.move_foreground
    original_send_input_key = input_protocol.send_input_key
    try:
        input_protocol.focus_window = lambda _hwnd, user32_obj=None: (0x222, True)

        expected_api = FakeFocusApi(0x100)
        expected_order: list[str] = []
        expected_sink = FakeSink(0x777, expected_order)
        expected_move_calls: list[int] = []
        expected_send_calls: list[str] = []

        def expected_move(hwnd: int, *, user32_obj=None) -> bool:
            expected_move_calls.append(int(hwnd))
            expected_api.current = int(hwnd)
            return True

        def fake_expected_send(
            key: int, *, release: bool = False, phase: str | None = None,
            clock=None, user32_obj=None,
        ) -> dict[str, object]:
            expected_send_calls.append(str(phase))
            if release:
                expected_api.key_down = False
                expected_order.append("keyup")
            else:
                expected_api.key_down = True
                expected_order.append(str(phase))
            return {
                "key": int(key),
                "phase": phase,
                "posted": True,
                "async_down": not release,
                "qpc_start": 1,
                "qpc_end": 2,
            }

        input_protocol.move_foreground = expected_move
        input_protocol.send_input_key = fake_expected_send
        expected = input_protocol.real_held_sequence(
            0x100,
            VK_RIGHT,
            hold_ms=8.0,
            repeat_interval_ms=1.0,
            focus_loss_after_ms=2.0,
            user32_obj=expected_api,
            focus_sink_factory=lambda _api: expected_sink,
        )
        loss_index = next(
            index for index, event in enumerate(expected["events"])
            if event.get("phase") == "focus-loss"
        )
        assert expected["posted"] and expected["focus_loss_supported"]
        assert expected_move_calls == [expected_sink.hwnd]
        assert expected_sink.entered and expected_sink.destroyed
        assert expected["keyup"]["phase"] == "finally-keyup"
        assert all(
            event.get("phase") != "repeat"
            for event in expected["events"][loss_index + 1:]
        )
        assert expected_order.index("keyup") < expected_order.index("sink-destroy")

        # An unrelated foreground change is a hard failure.  It stops repeats,
        # does not call move_foreground, and still releases the owned key.
        unexpected_api = FakeFocusApi(0x100)
        unexpected_move_calls: list[int] = []
        unexpected_send_calls: list[str] = []
        repeat_count = 0

        def unexpected_move(hwnd: int, *, user32_obj=None) -> bool:
            unexpected_move_calls.append(int(hwnd))
            return True

        def fake_unexpected_send(
            key: int, *, release: bool = False, phase: str | None = None,
            clock=None, user32_obj=None,
        ) -> dict[str, object]:
            nonlocal_repeat[0] += int(phase == "repeat")
            unexpected_send_calls.append(str(phase))
            unexpected_api.key_down = not release
            if phase == "repeat":
                unexpected_api.current = 0x999
            return {
                "key": int(key),
                "phase": phase,
                "posted": True,
                "async_down": not release,
                "qpc_start": 1,
                "qpc_end": 2,
            }

        # A mutable cell avoids changing the test function's local binding
        # from inside the callback while keeping the assertion explicit.
        nonlocal_repeat = [repeat_count]
        input_protocol.move_foreground = unexpected_move
        input_protocol.send_input_key = fake_unexpected_send
        unexpected = input_protocol.real_held_sequence(
            0x100,
            VK_RIGHT,
            hold_ms=8.0,
            repeat_interval_ms=1.0,
            user32_obj=unexpected_api,
        )
        unexpected_index = next(
            index for index, event in enumerate(unexpected["events"])
            if event.get("phase") == "unexpected-focus-loss"
        )
        assert not unexpected["posted"]
        assert "unexpected foreground loss" in str(unexpected["protocol_error"])
        assert unexpected["keyup"]["phase"] == "finally-keyup"
        assert nonlocal_repeat[0] == 1
        assert unexpected_move_calls == []
        assert all(
            event.get("phase") != "repeat"
            for event in unexpected["events"][unexpected_index + 1:]
        )

        # Sink creation failure is explicit and occurs before any keydown; a
        # failed factory cannot cause a repeat or an unowned cleanup key-up.
        class FailingSink:
            def __init__(self) -> None:
                self.entered = False
                self.destroyed = False

            def __enter__(self) -> "FailingSink":
                self.entered = True
                raise RuntimeError("mock sink creation failed")

            def __exit__(self, _exc_type: object, _exc: object, _tb: object) -> bool:
                self.destroyed = True
                return False

        failing_sink = FailingSink()
        creation_send_calls: list[str] = []

        def fake_creation_send(
            key: int, *, release: bool = False, phase: str | None = None,
            clock=None, user32_obj=None,
        ) -> dict[str, object]:
            creation_send_calls.append(str(phase))
            return {"key": int(key), "phase": phase, "posted": True, "async_down": not release}

        input_protocol.send_input_key = fake_creation_send
        try:
            input_protocol.real_held_sequence(
                0x100,
                VK_RIGHT,
                hold_ms=8.0,
                repeat_interval_ms=1.0,
                focus_loss_after_ms=1.0,
                user32_obj=expected_api,
                focus_sink_factory=lambda _api: failing_sink,
            )
        except RuntimeError as exc:
            assert "mock sink creation failed" in str(exc)
        else:
            raise AssertionError("sink creation failure was not propagated")
        assert creation_send_calls == []
        assert failing_sink.entered and not failing_sink.destroyed
    finally:
        input_protocol.focus_window = original_focus_window
        input_protocol.move_foreground = original_move_foreground
        input_protocol.send_input_key = original_send_input_key
    print("test_gui_stress input protocol self-tests: PASS")


def main() -> int:
    parser = argparse.ArgumentParser(description="Bounded Qiewer GUI/input stress test")
    parser.add_argument("exe", nargs="?")
    parser.add_argument("message_count", nargs="?", type=int, default=10000)
    parser.add_argument("launch_cycles", nargs="?", type=int, default=10)
    parser.add_argument("--input-mode", choices=INPUT_MODES, default=INPUT_MODE_DISCRETE)
    parser.add_argument("--hold-ms", type=float, default=180.0)
    parser.add_argument("--repeat-interval-ms", type=float, default=55.0)
    parser.add_argument("--focus-loss-after-ms", type=float, default=None)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--self-test", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.self_test:
        run_protocol_self_tests()
        return 0
    if not args.exe:
        parser.print_usage()
        return 2
    exe = Path(args.exe).resolve()
    if not exe.is_file():
        print(f"[ERROR] Qiewer executable not found: {exe}")
        return 2
    message_count = args.message_count
    launch_cycles = args.launch_cycles
    if message_count <= 0 or launch_cycles < 0:
        print("[ERROR] message_count must be positive and launch_cycles cannot be negative")
        return 2
    if args.input_mode != INPUT_MODE_DISCRETE and (
            args.hold_ms <= 0 or args.repeat_interval_ms <= 0):
        print("[ERROR] held input requires positive --hold-ms and --repeat-interval-ms")
        return 2
    if args.focus_loss_after_ms is not None and args.focus_loss_after_ms < 0:
        print("[ERROR] --focus-loss-after-ms cannot be negative")
        return 2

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

        process = None
        hwnd = None
        owned_discrete_keys: set[int] = set()
        cleanup_events: list[dict] = []
        records: list[dict] = []
        expected_index = len(images) // 2
        initial_ws = initial_handles = working_set = peak_ws = handles = 0
        try:
            process, hwnd = launch(exe, images[expected_index])
            initial_ws, _, initial_handles = process_metrics(process.pid)

            # Bounce across the folder so every queued key remains a legal operation
            # instead of spending most of the test pinned at one boundary.  The
            # default discrete branch intentionally keeps the historical down-only
            # producer; its owned keys are released in finally.
            direction = VK_RIGHT
            run = 0
            for index in range(message_count):
                sign = 1 if direction == VK_RIGHT else -1
                if args.input_mode == INPUT_MODE_DISCRETE:
                    timing = {
                        "input_mode": INPUT_MODE_DISCRETE,
                        "events": [input_protocol.post_key(
                            hwnd, direction, WM_KEYDOWN, 0,
                            transport=INPUT_MODE_DISCRETE, phase="down",
                            user32_obj=input_protocol.USER32)],
                        "down_attempted_count": 1,
                        "down_succeeded_count": 0,
                        "repeat_count": 0,
                        "repeat_attempted_count": 0,
                        "repeat_succeeded_count": 0,
                        "navigation_attempted_count": 1,
                        "navigation_succeeded_count": 0,
                        "injected_event_count": 0,
                        "target_navigation_event_count": 0,
                    }
                    timing["posted"] = bool(timing["events"][0]["posted"])
                    timing["down_succeeded_count"] = int(timing["posted"])
                    timing["navigation_succeeded_count"] = int(timing["posted"])
                    timing["injected_event_count"] = int(timing["posted"])
                    timing["navigation_event_count"] = int(timing["posted"])
                    timing["target_navigation_event_count"] = int(timing["posted"])
                    _own_discrete_key_if_posted(
                        owned_discrete_keys, direction, timing["events"][0])
                    # Model sustained physical key repeat instead of exhausting the
                    # per-thread Windows message queue with an unbounded producer.
                    time.sleep(0.008)
                elif args.input_mode == INPUT_MODE_HELD_MESSAGE:
                    timing = input_protocol.held_message_sequence(
                        hwnd, direction,
                        hold_ms=args.hold_ms,
                        repeat_interval_ms=args.repeat_interval_ms,
                        focus_loss_after_ms=args.focus_loss_after_ms)
                else:
                    timing = input_protocol.real_held_sequence(
                        hwnd, direction,
                        hold_ms=args.hold_ms,
                        repeat_interval_ms=args.repeat_interval_ms,
                        focus_loss_after_ms=args.focus_loss_after_ms)

                target_events = int(timing["target_navigation_event_count"])
                start_index = expected_index
                expected_index = (expected_index + sign * target_events) % len(images)
                records.append({
                    "sequence": index + 1,
                    "input_mode": args.input_mode,
                    "direction": "right" if sign > 0 else "left",
                    "start_index": start_index,
                    "expected_navigation_event_count": target_events,
                    "down_attempted_count": int(timing.get("down_attempted_count", 1)),
                    "down_succeeded_count": int(timing.get(
                        "down_succeeded_count", timing.get("posted", False))),
                    "repeat_count": int(timing["repeat_count"]),
                    "repeat_attempted_count": int(timing.get("repeat_attempted_count", 0)),
                    "repeat_succeeded_count": int(timing.get("repeat_succeeded_count", 0)),
                    "navigation_attempted_count": int(timing.get(
                        "navigation_attempted_count", target_events)),
                    "navigation_succeeded_count": int(timing.get(
                        "navigation_succeeded_count", target_events)),
                    "injected_event_count": int(timing.get(
                        "injected_event_count", target_events)),
                    "expected_end_index": expected_index,
                    "expected_end_path": str(images[expected_index]),
                    "focus_loss_supported": timing.get("focus_loss_supported"),
                    "posted": bool(timing.get("posted")),
                    "events": timing["events"],
                })
                if not timing.get("posted"):
                    raise AssertionError(
                        f"{args.input_mode} input failed at navigation sequence {index + 1}")
                run += 1
                if run >= 48:
                    direction = VK_LEFT if direction == VK_RIGHT else VK_RIGHT
                    run = 0
                if index % 100 == 99:
                    drain = ULONG_PTR()
                    ctypes.set_last_error(0)
                    if not user32.SendMessageTimeoutW(
                            hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 5000, ctypes.byref(drain)):
                        error = ctypes.get_last_error()
                        raise AssertionError(
                            f"navigation queue did not drain after sequence {index + 1}: "
                            f"winerror={error}"
                        )
                if index % 1000 == 999 and process.poll() is not None:
                    raise AssertionError(
                        f"Qiewer exited during navigation stress at {index + 1}: {process.returncode}")

            # Give the latest-only queues time to settle, then require a responsive
            # UI and a bounded process footprint. The threshold is intentionally high
            # enough for decoder caches/4K systems but catches runaway growth.
            deadline = time.monotonic() + 12.0
            settled = False
            while time.monotonic() < deadline:
                if process.poll() is not None:
                    raise AssertionError(
                        f"Qiewer exited during navigation settle: {process.returncode}")
                if responsive(hwnd, 1200):
                    settled = True
                    break
                time.sleep(0.2)
            if not settled:
                raise AssertionError("Qiewer remained unresponsive after navigation stress")

            working_set, peak_ws, handles = process_metrics(process.pid)
            if working_set > 1536 * 1024 * 1024:
                raise AssertionError(
                    f"working set runaway after navigation: {working_set / 1048576:.1f} MiB")
            if initial_handles and handles > initial_handles + 1500:
                raise AssertionError(
                    f"handle count runaway after navigation: {initial_handles} -> {handles}")
        finally:
            # Release only keys this run owns, before asking its own test process
            # to close.  Held protocols release at the end of each sequence and
            # real-held has its own finally, while the legacy down-only producer
            # is retired here with one KEYUP per distinct key.
            if hwnd is not None and process is not None and process.poll() is None:
                if owned_discrete_keys:
                    cleanup_events.extend(input_protocol.release_owned_posted_keys(
                        hwnd, owned_discrete_keys, user32_obj=input_protocol.USER32))
                if process.poll() is None:
                    try:
                        close_process(process, hwnd)
                    except Exception:
                        if process.poll() is None:
                            process.kill()
                            process.wait(timeout=3)
                        raise

        report = {
            "schema": 1,
            "input_protocol": {
                "mode": args.input_mode,
                "hold_ms": args.hold_ms if args.input_mode != INPUT_MODE_DISCRETE else None,
                "repeat_interval_ms": args.repeat_interval_ms if args.input_mode != INPUT_MODE_DISCRETE else None,
                "focus_loss_after_ms": args.focus_loss_after_ms,
                "typematic_profile": input_protocol.typematic_profile(),
                "real_key_down_async_state_required": args.input_mode == INPUT_MODE_REAL_HELD,
                "real_repeat_policy": (
                    "explicit SendInput repeat while async key remains down"
                    if args.input_mode == INPUT_MODE_REAL_HELD else "not-applicable"),
                "discrete_lparam": 0,
                "held_repeat_bit": KEY_REPEAT_BIT,
                "held_release_bits": KEY_REPEAT_BIT | KEY_RELEASE_BIT,
                "send_input_struct_size": input_protocol.EXPECTED_INPUT_SIZE,
                "real_key_ownership": (
                    "preexisting async-down state is rejected before SendInput; "
                    "finally releases only an injected key"
                ),
            },
            "message_count": message_count,
            "launch_cycles": launch_cycles,
            "records": records,
            "expected_final": {
                "index": expected_index,
                "path": str(images[expected_index]),
                "basis": "accepted protocol event count and direction; not generation count",
            },
            "cleanup": {
                "owned_discrete_keys": sorted(owned_discrete_keys),
                "events": cleanup_events,
                "test_process_only": True,
            },
            "visual_acceptance": "not-performed-by-this-tool",
            "metrics": {
                "initial_working_set": initial_ws,
                "working_set": working_set,
                "peak_working_set": peak_ws,
                "initial_handles": initial_handles,
                "handles": handles,
            },
        }
        _write_protocol_report(args.output, report)

    print(
        "[OK] GUI stress passed: "
        f"{launch_cycles} launch/close cycles + {message_count} {args.input_mode} sequences; "
        f"WS={working_set / 1048576:.1f} MiB peak={peak_ws / 1048576:.1f} MiB "
        f"handles={handles}; expected-final={expected_index}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
