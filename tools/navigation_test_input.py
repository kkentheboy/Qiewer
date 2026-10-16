#!/usr/bin/env python3
"""Shared input protocol helpers for the bounded Qiewer test runners.

This module owns the test-side keyboard protocol only.  It deliberately does
not own navigation state, process lifecycle, logging, or visual acceptance.
Both runners use the same lParam construction, SendInput ABI, foreground
precondition, repeat policy, and release cleanup through this module.
"""

from __future__ import annotations

import ctypes
import os
import time
from contextlib import ExitStack, contextmanager
from ctypes import wintypes
from typing import Any, Callable


WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
VK_LEFT = 0x25
VK_RIGHT = 0x27

INPUT_MODE_DISCRETE = "discrete"
INPUT_MODE_HELD_MESSAGE = "held-message"
INPUT_MODE_REAL_HELD = "real-held"
INPUT_MODES = (INPUT_MODE_DISCRETE, INPUT_MODE_HELD_MESSAGE, INPUT_MODE_REAL_HELD)

KEY_REPEAT_BIT = 1 << 30
KEY_RELEASE_BIT = 1 << 31
KEY_EXTENDED_BIT = 1 << 24
KEYEVENTF_KEYUP = 0x0002
INPUT_KEYBOARD = 1
MAPVK_VK_TO_VSC = 0

Clock = Callable[[], int]


if os.name == "nt":
    # LRESULT is LONG_PTR.  c_ssize_t is pointer-sized on both x86 and x64,
    # which keeps the callback ABI correct for DefWindowProcW.
    WNDPROC = ctypes.WINFUNCTYPE(
        ctypes.c_ssize_t,
        wintypes.HWND,
        wintypes.UINT,
        wintypes.WPARAM,
        wintypes.LPARAM,
    )
else:  # pragma: no cover - Windows runners exercise the sink callback.
    WNDPROC = ctypes.c_void_p


class WNDCLASSEXW(ctypes.Structure):
    _fields_ = [
        ("cbSize", wintypes.UINT),
        ("style", wintypes.UINT),
        ("lpfnWndProc", WNDPROC),
        ("cbClsExtra", ctypes.c_int),
        ("cbWndExtra", ctypes.c_int),
        ("hInstance", ctypes.c_void_p),
        ("hIcon", ctypes.c_void_p),
        ("hCursor", ctypes.c_void_p),
        ("hbrBackground", ctypes.c_void_p),
        ("lpszMenuName", ctypes.c_wchar_p),
        ("lpszClassName", ctypes.c_wchar_p),
        ("hIconSm", ctypes.c_void_p),
    ]


if os.name == "nt":
    USER32 = ctypes.WinDLL("user32", use_last_error=True)
    KERNEL32 = ctypes.WinDLL("kernel32", use_last_error=True)
    USER32.PostMessageW.argtypes = (
        wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    USER32.PostMessageW.restype = wintypes.BOOL
    USER32.MapVirtualKeyW.argtypes = (wintypes.UINT, wintypes.UINT)
    USER32.MapVirtualKeyW.restype = wintypes.UINT
    USER32.GetAsyncKeyState.argtypes = (ctypes.c_int,)
    USER32.GetAsyncKeyState.restype = ctypes.c_short
    USER32.SendInput.argtypes = (wintypes.UINT, ctypes.c_void_p, ctypes.c_int)
    USER32.SendInput.restype = wintypes.UINT
    USER32.GetForegroundWindow.argtypes = ()
    USER32.GetForegroundWindow.restype = wintypes.HWND
    USER32.SetForegroundWindow.argtypes = (wintypes.HWND,)
    USER32.SetForegroundWindow.restype = wintypes.BOOL
    USER32.BringWindowToTop.argtypes = (wintypes.HWND,)
    USER32.BringWindowToTop.restype = wintypes.BOOL
    USER32.GetWindowThreadProcessId.argtypes = (
        wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    USER32.GetWindowThreadProcessId.restype = wintypes.DWORD
    USER32.AttachThreadInput.argtypes = (
        wintypes.DWORD, wintypes.DWORD, wintypes.BOOL)
    USER32.AttachThreadInput.restype = wintypes.BOOL
    USER32.SetFocus.argtypes = (wintypes.HWND,)
    USER32.SetFocus.restype = wintypes.HWND
    USER32.OpenInputDesktop.argtypes = (
        wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
    USER32.OpenInputDesktop.restype = wintypes.HANDLE
    USER32.SetThreadDesktop.argtypes = (wintypes.HANDLE,)
    USER32.SetThreadDesktop.restype = wintypes.BOOL
    USER32.GetThreadDesktop.argtypes = (wintypes.DWORD,)
    USER32.GetThreadDesktop.restype = wintypes.HANDLE
    USER32.CloseDesktop.argtypes = (wintypes.HANDLE,)
    USER32.CloseDesktop.restype = wintypes.BOOL
    USER32.DefWindowProcW.argtypes = (
        wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    USER32.DefWindowProcW.restype = ctypes.c_ssize_t
    USER32.RegisterClassExW.argtypes = (ctypes.POINTER(WNDCLASSEXW),)
    USER32.RegisterClassExW.restype = wintypes.ATOM
    USER32.UnregisterClassW.argtypes = (wintypes.LPCWSTR, wintypes.HINSTANCE)
    USER32.UnregisterClassW.restype = wintypes.BOOL
    USER32.CreateWindowExW.argtypes = (
        wintypes.DWORD, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.DWORD,
        ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
        wintypes.HWND, wintypes.HMENU, wintypes.HINSTANCE, ctypes.c_void_p)
    USER32.CreateWindowExW.restype = wintypes.HWND
    USER32.DestroyWindow.argtypes = (wintypes.HWND,)
    USER32.DestroyWindow.restype = wintypes.BOOL
    USER32.ShowWindow.argtypes = (wintypes.HWND, ctypes.c_int)
    USER32.ShowWindow.restype = wintypes.BOOL
    USER32.UpdateWindow.argtypes = (wintypes.HWND,)
    USER32.UpdateWindow.restype = wintypes.BOOL
    KERNEL32.GetCurrentThreadId.argtypes = ()
    KERNEL32.GetCurrentThreadId.restype = wintypes.DWORD
    KERNEL32.GetModuleHandleW.argtypes = (wintypes.LPCWSTR,)
    KERNEL32.GetModuleHandleW.restype = wintypes.HMODULE
else:  # pragma: no cover - Windows runners exercise these paths.
    USER32 = None
    KERNEL32 = None


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [
        ("dx", wintypes.LONG),
        ("dy", wintypes.LONG),
        ("mouseData", wintypes.DWORD),
        ("dwFlags", wintypes.DWORD),
        ("time", wintypes.DWORD),
        ("dwExtraInfo", ctypes.c_size_t),
    ]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [
        ("wVk", wintypes.WORD),
        ("wScan", wintypes.WORD),
        ("dwFlags", wintypes.DWORD),
        ("time", wintypes.DWORD),
        ("dwExtraInfo", ctypes.c_size_t),
    ]


class HARDWAREINPUT(ctypes.Structure):
    _fields_ = [
        ("uMsg", wintypes.DWORD),
        ("wParamL", wintypes.WORD),
        ("wParamH", wintypes.WORD),
    ]


class INPUTUNION(ctypes.Union):
    # MOUSEINPUT is the largest member on both Win32 and Win64.  Leaving it
    # out changes sizeof(INPUT), so SendInput rejects the call with
    # ERROR_INVALID_PARAMETER on x64.
    _fields_ = [
        ("mi", MOUSEINPUT),
        ("ki", KEYBDINPUT),
        ("hi", HARDWAREINPUT),
    ]


class INPUT(ctypes.Structure):
    _anonymous_ = ("u",)
    _fields_ = [("type", wintypes.DWORD), ("u", INPUTUNION)]


EXPECTED_INPUT_SIZE = 40 if ctypes.sizeof(ctypes.c_void_p) == 8 else 28


def assert_input_layout() -> int:
    """Check the Win32 INPUT ABI before any real keyboard injection."""
    actual = ctypes.sizeof(INPUT)
    if actual != EXPECTED_INPUT_SIZE:
        raise RuntimeError(
            f"unexpected INPUT size: actual={actual}, expected={EXPECTED_INPUT_SIZE}")
    assert actual == EXPECTED_INPUT_SIZE
    return actual


def _api(user32_obj: Any | None = None) -> Any:
    api = USER32 if user32_obj is None else user32_obj
    if api is None:
        raise RuntimeError("Windows user32 is required for GUI input")
    return api


WS_EX_TOOLWINDOW = 0x00000080
WS_POPUP = 0x80000000
SW_SHOWNOACTIVATE = 4


class _TemporaryFocusSink:
    """A tiny owned window used only to make an explicit focus-loss test safe.

    The sink is registered and created by this invocation, then destroyed and
    unregistered by the same context manager.  It is never a user window and
    the protocol never attempts to restore a previously foreground user
    window.  The WNDPROC and all Win32 signatures are explicit so the callback
    does not rely on ctypes' default calling convention or return type.
    """

    def __init__(self, api: Any) -> None:
        self.api = api
        self.hwnd: int | None = None
        self._class_name = (
            f"QiewerHeldFocusSink_{os.getpid()}_{id(self):x}_"
            f"{time.perf_counter_ns():x}"
        )
        self._hinstance: Any = None
        self._registered = False
        self._wndproc = WNDPROC(self._window_proc) if os.name == "nt" else None

    def _window_proc(
        self,
        hwnd: int,
        message: int,
        wparam: int,
        lparam: int,
    ) -> int:
        return int(self.api.DefWindowProcW(hwnd, message, wparam, lparam))

    def create(self) -> int:
        if os.name != "nt":
            raise RuntimeError("temporary focus sink requires Windows")
        if self.hwnd is not None:
            return int(self.hwnd)
        try:
            self._hinstance = KERNEL32.GetModuleHandleW(None)
            if not self._hinstance:
                raise OSError(_last_error() or 1, "GetModuleHandleW failed")
            window_class = WNDCLASSEXW()
            window_class.cbSize = ctypes.sizeof(WNDCLASSEXW)
            window_class.lpfnWndProc = self._wndproc
            window_class.hInstance = self._hinstance
            window_class.lpszClassName = self._class_name
            _clear_last_error()
            atom = self.api.RegisterClassExW(ctypes.byref(window_class))
            if not atom:
                raise OSError(_last_error() or 1, "RegisterClassExW failed")
            self._registered = True
            _clear_last_error()
            created = self.api.CreateWindowExW(
                WS_EX_TOOLWINDOW,
                self._class_name,
                self._class_name,
                WS_POPUP,
                0,
                0,
                1,
                1,
                None,
                None,
                self._hinstance,
                None,
            )
            if not created:
                raise OSError(_last_error() or 1, "CreateWindowExW failed")
            self.hwnd = int(created)
            # A visible, non-activating-style popup is eligible for foreground
            # activation while remaining a 1x1 tool window owned by this test.
            self.api.ShowWindow(created, SW_SHOWNOACTIVATE)
            self.api.UpdateWindow(created)
            return int(self.hwnd)
        except Exception:
            self.destroy()
            raise

    def destroy(self) -> None:
        hwnd = self.hwnd
        self.hwnd = None
        if hwnd:
            try:
                self.api.DestroyWindow(hwnd)
            except (OSError, TypeError, ValueError):
                pass
        if self._registered:
            try:
                self.api.UnregisterClassW(self._class_name, self._hinstance)
            except (OSError, TypeError, ValueError):
                pass
            self._registered = False


@contextmanager
def temporary_focus_sink(api: Any):
    """Create and always destroy the invocation-owned focus sink window."""
    sink = _TemporaryFocusSink(api)
    sink.create()
    try:
        yield sink
    finally:
        sink.destroy()


def _now(clock: Clock | None) -> int:
    return int(clock()) if clock is not None else time.perf_counter_ns()


def _clear_last_error() -> None:
    if hasattr(ctypes, "set_last_error"):
        ctypes.set_last_error(0)


def _last_error() -> int | None:
    return ctypes.get_last_error() if os.name == "nt" else None


def signed_lparam(value: int) -> int:
    raw = int(value) & 0xFFFFFFFF
    return raw - (1 << 32) if raw & 0x80000000 else raw


def unsigned_lparam(value: int) -> int:
    return int(value) & 0xFFFFFFFF


def key_lparam(
    key: int,
    *,
    repeat: bool = False,
    release: bool = False,
    scan_code: int | None = None,
    user32_obj: Any | None = None,
) -> int:
    """Build the documented WM_KEY* lParam bits for an arrow key."""
    if scan_code is None:
        api = user32_obj if user32_obj is not None else USER32
        if os.name == "nt" and api is not None:
            scan_code = int(api.MapVirtualKeyW(int(key), MAPVK_VK_TO_VSC))
        else:
            scan_code = {VK_LEFT: 0x4B, VK_RIGHT: 0x4D}.get(int(key), 0)
    raw = 1 | ((int(scan_code) & 0xFF) << 16)
    if int(key) in (VK_LEFT, VK_RIGHT):
        raw |= KEY_EXTENDED_BIT
    if repeat or release:
        raw |= KEY_REPEAT_BIT
    if release:
        raw |= KEY_RELEASE_BIT
    return unsigned_lparam(raw)


def lparam_flags(value: int) -> dict[str, bool]:
    raw = unsigned_lparam(value)
    return {
        "repeat": bool(raw & KEY_REPEAT_BIT),
        "release": bool(raw & KEY_RELEASE_BIT),
        "extended": bool(raw & KEY_EXTENDED_BIT),
        "has_scan_code": bool(raw & 0x00FF0000),
    }


def typematic_profile() -> dict[str, Any]:
    """Report the explicit repeat policy without reading system settings."""
    return {
        "available": False,
        "reason": "system typematic settings are intentionally not read by this worker",
    }


def async_key_down(key: int, *, user32_obj: Any | None = None) -> bool | None:
    if os.name != "nt":
        return None
    return bool(int(_api(user32_obj).GetAsyncKeyState(int(key))) & 0x8000)


def post_key(
    hwnd: int,
    key: int,
    message: int,
    lparam: int = 0,
    *,
    transport: str = INPUT_MODE_DISCRETE,
    phase: str | None = None,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
) -> dict[str, Any]:
    api = _api(user32_obj)
    start = _now(clock)
    error: int | None = None
    posted = False
    try:
        _clear_last_error()
        posted = bool(api.PostMessageW(
            hwnd, message, key, signed_lparam(lparam)))
        if not posted:
            error = _last_error()
    except (OSError, TypeError, ValueError) as exc:
        error = int(getattr(exc, "errno", 1) or 1)
    event: dict[str, Any] = {
        "message": int(message),
        "key": int(key),
        "lparam": unsigned_lparam(lparam),
        "lparam_signed": signed_lparam(lparam),
        "lparam_flags": lparam_flags(lparam),
        "transport": transport,
        "posted": posted,
        "error": error,
        "async_down": None,
        "qpc_start": start,
        "qpc_end": _now(clock),
    }
    if phase is not None:
        event["phase"] = phase
    return event


def send_input_key(
    key: int,
    *,
    release: bool = False,
    phase: str | None = None,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
) -> dict[str, Any]:
    """Inject one real keyboard transition and report the OS result."""
    assert_input_layout()
    api = _api(user32_obj)
    event = INPUT()
    event.type = INPUT_KEYBOARD
    event.ki.wVk = int(key) & 0xFFFF
    event.ki.wScan = 0
    event.ki.dwFlags = KEYEVENTF_KEYUP if release else 0
    event.ki.time = 0
    event.ki.dwExtraInfo = 0
    start = _now(clock)
    _clear_last_error()
    sent = int(api.SendInput(1, ctypes.byref(event), ctypes.sizeof(INPUT)))
    error = _last_error() if sent != 1 else None
    result: dict[str, Any] = {
        "transport": INPUT_MODE_REAL_HELD,
        "message": WM_KEYUP if release else WM_KEYDOWN,
        "key": int(key),
        "lparam": None,
        "lparam_flags": None,
        "posted": sent == 1,
        "error": error,
        "qpc_start": start,
        "qpc_end": _now(clock),
        "async_down": async_key_down(key, user32_obj=user32_obj),
        "keybd_flags": KEYEVENTF_KEYUP if release else 0,
    }
    if phase is not None:
        result["phase"] = phase
    return result


@contextmanager
def _input_desktop(api: Any):
    """Temporarily use the input desktop and release only our opened handle.

    ``OpenInputDesktop`` returns an owned desktop handle.  The handle returned
    by ``GetThreadDesktop`` is the thread's existing desktop and must not be
    closed by this helper.  Keeping those lifetimes separate matters when a
    runner reuses the same Python thread for several focus operations.
    """
    original_desktop = None
    opened_desktop = None
    switched = False
    try:
        try:
            get_thread_id = getattr(api, "GetCurrentThreadId", None)
            if get_thread_id is None and KERNEL32 is not None:
                get_thread_id = KERNEL32.GetCurrentThreadId
            thread_id = get_thread_id() if get_thread_id is not None else None
            if thread_id is None:
                raise AttributeError("GetCurrentThreadId is unavailable")
            original_desktop = api.GetThreadDesktop(thread_id)
        except (OSError, TypeError, AttributeError):
            original_desktop = None
        try:
            opened_desktop = api.OpenInputDesktop(0, False, 0x01FF)
        except (OSError, TypeError, AttributeError):
            opened_desktop = None
        if opened_desktop:
            try:
                switched = bool(api.SetThreadDesktop(opened_desktop))
            except (OSError, TypeError, AttributeError):
                switched = False
        yield
    finally:
        if switched and original_desktop:
            try:
                api.SetThreadDesktop(original_desktop)
            except (OSError, TypeError, AttributeError):
                pass
        if opened_desktop:
            try:
                api.CloseDesktop(opened_desktop)
            except (OSError, TypeError, AttributeError):
                pass


def focus_window(hwnd: int, *, user32_obj: Any | None = None) -> tuple[int | None, bool]:
    """Use the controlled foreground-input pattern used by corpus browsing."""
    api = _api(user32_obj)
    with _input_desktop(api):
        previous = api.GetForegroundWindow()
        previous_int = int(previous) if previous else None
        foreground_pid = wintypes.DWORD()
        target_pid = wintypes.DWORD()
        foreground_thread = (
            int(api.GetWindowThreadProcessId(
                wintypes.HWND(previous_int), ctypes.byref(foreground_pid)))
            if previous_int else 0)
        target_thread = int(api.GetWindowThreadProcessId(
            wintypes.HWND(hwnd), ctypes.byref(target_pid)))
        attached = False
        try:
            if foreground_thread and target_thread and foreground_thread != target_thread:
                attached = bool(api.AttachThreadInput(
                    wintypes.DWORD(foreground_thread), wintypes.DWORD(target_thread), True))
            api.BringWindowToTop(wintypes.HWND(hwnd))
            api.SetForegroundWindow(wintypes.HWND(hwnd))
            api.SetFocus(wintypes.HWND(hwnd))
            time.sleep(0.12)
            current = api.GetForegroundWindow()
            return previous_int, bool(current and int(current) == int(hwnd))
        finally:
            if attached:
                api.AttachThreadInput(
                    wintypes.DWORD(foreground_thread), wintypes.DWORD(target_thread), False)


def move_foreground(hwnd: int | None, *, user32_obj: Any | None = None) -> bool:
    """Move focus to a saved window for the explicit blur branch."""
    if not hwnd:
        return False
    api = _api(user32_obj)
    current = api.GetForegroundWindow()
    current_int = int(current) if current else None
    if current_int == int(hwnd):
        return True
    current_pid = wintypes.DWORD()
    target_pid = wintypes.DWORD()
    current_thread = (
        int(api.GetWindowThreadProcessId(
            wintypes.HWND(current_int), ctypes.byref(current_pid)))
        if current_int else 0)
    target_thread = int(api.GetWindowThreadProcessId(
        wintypes.HWND(hwnd), ctypes.byref(target_pid)))
    attached = False
    try:
        if current_thread and target_thread and current_thread != target_thread:
            attached = bool(api.AttachThreadInput(
                wintypes.DWORD(current_thread), wintypes.DWORD(target_thread), True))
        api.BringWindowToTop(wintypes.HWND(hwnd))
        api.SetForegroundWindow(wintypes.HWND(hwnd))
        time.sleep(0.08)
        foreground = api.GetForegroundWindow()
        return bool(foreground and int(foreground) == int(hwnd))
    finally:
        if attached:
            api.AttachThreadInput(
                wintypes.DWORD(current_thread), wintypes.DWORD(target_thread), False)


def wait_until(deadline: float) -> None:
    while True:
        remaining = deadline - time.perf_counter()
        if remaining <= 0:
            return
        time.sleep(min(remaining, 0.01))


def held_message_event_counts(
    down_event: dict[str, Any], events: list[dict[str, Any]],
) -> dict[str, int]:
    """Summarize attempted versus successful navigation injections.

    ``repeat_count`` historically counted repeat records, even when a
    ``PostMessageW`` call returned false.  Keep that field as the successful
    repeat count and expose both sides explicitly so a failed producer cannot
    be mistaken for an accepted input sequence.
    """
    repeat_events = [event for event in events if event.get("phase") == "repeat"]
    repeat_attempted = len(repeat_events)
    repeat_succeeded = sum(1 for event in repeat_events if event.get("posted"))
    down_succeeded = int(bool(down_event.get("posted")))
    return {
        "down_attempted_count": 1,
        "down_succeeded_count": down_succeeded,
        "repeat_attempted_count": repeat_attempted,
        "repeat_succeeded_count": repeat_succeeded,
        "repeat_count": repeat_succeeded,
        "navigation_attempted_count": 1 + repeat_attempted,
        "navigation_succeeded_count": down_succeeded + repeat_succeeded,
        "injected_event_count": down_succeeded + repeat_succeeded,
    }


def post_tap(
    hwnd: int,
    key: int,
    *,
    keyup_delay: float = 0.055,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
) -> dict[str, Any]:
    """Keep the legacy discrete lParam=0 down/up protocol."""
    events: list[dict[str, Any]] = []
    down = post_key(
        hwnd, key, WM_KEYDOWN, 0,
        transport=INPUT_MODE_DISCRETE, phase="down",
        clock=clock, user32_obj=user32_obj)
    events.append(down)
    down_sent = bool(down["posted"])
    released = False
    try:
        if keyup_delay > 0.0:
            time.sleep(keyup_delay)
        up = post_key(
            hwnd, key, WM_KEYUP, 0,
            transport=INPUT_MODE_DISCRETE, phase="up",
            clock=clock, user32_obj=user32_obj)
        events.append(up)
        released = bool(up["posted"])
    finally:
        if down_sent and not released:
            try:
                events.append(post_key(
                    hwnd, key, WM_KEYUP, 0,
                    transport=INPUT_MODE_DISCRETE, phase="finally-keyup",
                    clock=clock, user32_obj=user32_obj))
            except Exception:
                pass
    return {
        "input_mode": INPUT_MODE_DISCRETE,
        "events": events,
        "repeat_count": 0,
        "repeat_attempted_count": 0,
        "repeat_succeeded_count": 0,
        "navigation_attempted_count": 1,
        "navigation_succeeded_count": int(down["posted"]),
        "injected_event_count": int(down["posted"]),
        "navigation_event_count": int(down["posted"]),
        "keydown": down,
        "keyup": up,
        "qpc_start": down["qpc_start"],
        "qpc_end": up["qpc_end"],
        "posted": bool(down["posted"] and up["posted"]),
    }


def held_message_sequence(
    hwnd: int,
    key: int,
    *,
    hold_ms: float,
    repeat_interval_ms: float,
    focus_loss_after_ms: float | None = None,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
) -> dict[str, Any]:
    """Send a synthetic held-message sequence with explicit repeat bits."""
    if hold_ms <= 0.0 or repeat_interval_ms <= 0.0:
        raise ValueError("hold_ms and repeat_interval_ms must be positive")
    events: list[dict[str, Any]] = []
    down_sent = False
    released = False
    try:
        down = post_key(
            hwnd, key, WM_KEYDOWN, key_lparam(key, user32_obj=user32_obj),
            transport=INPUT_MODE_HELD_MESSAGE, phase="down",
            clock=clock, user32_obj=user32_obj)
        events.append(down)
        down_sent = bool(down["posted"])
        started = time.perf_counter()
        deadline = started + hold_ms / 1000.0
        next_repeat = started + repeat_interval_ms / 1000.0
        focus_loss_record: dict[str, Any] | None = None
        while True:
            now = time.perf_counter()
            if (focus_loss_after_ms is not None and focus_loss_record is None and
                    now >= started + max(0.0, focus_loss_after_ms) / 1000.0):
                focus_loss_record = {
                    "phase": "focus-loss-requested",
                    "transport": INPUT_MODE_HELD_MESSAGE,
                    "key": int(key),
                    "qpc_start": _now(clock),
                    "qpc_end": _now(clock),
                    "posted": True,
                    "supported": False,
                    "reason": "window-message transport does not change foreground focus",
                }
                events.append(focus_loss_record)
            if now >= deadline:
                break
            if now < next_repeat:
                wait_until(min(next_repeat, deadline))
                continue
            events.append(post_key(
                hwnd, key, WM_KEYDOWN,
                key_lparam(key, repeat=True, user32_obj=user32_obj),
                transport=INPUT_MODE_HELD_MESSAGE, phase="repeat",
                clock=clock, user32_obj=user32_obj))
            next_repeat += repeat_interval_ms / 1000.0
        up = post_key(
            hwnd, key, WM_KEYUP,
            key_lparam(key, release=True, user32_obj=user32_obj),
            transport=INPUT_MODE_HELD_MESSAGE, phase="up",
            clock=clock, user32_obj=user32_obj)
        events.append(up)
        released = bool(up["posted"])
    finally:
        if down_sent and not released:
            try:
                events.append(post_key(
                    hwnd, key, WM_KEYUP,
                    key_lparam(key, release=True, user32_obj=user32_obj),
                    transport=INPUT_MODE_HELD_MESSAGE, phase="finally-keyup",
                    clock=clock, user32_obj=user32_obj))
            except Exception:
                pass
    counts = held_message_event_counts(down, events)
    return {
        "input_mode": INPUT_MODE_HELD_MESSAGE,
        "events": events,
        **counts,
        "navigation_event_count": counts["navigation_succeeded_count"],
        "target_navigation_event_count": counts["navigation_succeeded_count"],
        "keydown": down,
        "keyup": up,
        "posted": bool(down["posted"] and up["posted"] and
                        all(event.get("posted", True) for event in events)),
        "focus_loss_supported": False,
    }


def real_held_sequence(
    hwnd: int,
    key: int,
    *,
    hold_ms: float,
    repeat_interval_ms: float,
    focus_loss_after_ms: float | None = None,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
    focus_sink_factory: Callable[[Any], Any] | None = None,
) -> dict[str, Any]:
    # Foreground state is desktop-relative, while SendInput targets the input
    # desktop. Keep observation, optional sink lifetime and owned key release
    # on that same desktop; restore the caller only after all input is finished.
    with _input_desktop(_api(user32_obj)):
        return _real_held_sequence_on_desktop(
            hwnd, key, hold_ms=hold_ms, repeat_interval_ms=repeat_interval_ms,
            focus_loss_after_ms=focus_loss_after_ms, clock=clock,
            user32_obj=user32_obj, focus_sink_factory=focus_sink_factory)


def _real_held_sequence_on_desktop(
    hwnd: int,
    key: int,
    *,
    hold_ms: float,
    repeat_interval_ms: float,
    focus_loss_after_ms: float | None = None,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
    focus_sink_factory: Callable[[Any], Any] | None = None,
) -> dict[str, Any]:
    """Send real foreground down, explicit repeats, and one owned key-up.

    Every repeat is gated by the target remaining foreground.  An explicit
    focus-loss test moves focus to an invocation-owned sink and then stops all
    repeats; an unexpected focus change follows the same stop path and marks
    the result failed.  Neither path attempts to reclaim a user window.
    """
    if hold_ms <= 0.0 or repeat_interval_ms <= 0.0:
        raise ValueError("hold_ms and repeat_interval_ms must be positive")
    api = _api(user32_obj)
    previous, focused = focus_window(hwnd, user32_obj=api)
    if not focused:
        raise RuntimeError("real-held input could not acquire the foreground window")
    events: list[dict[str, Any]] = []
    down_sent = False
    released = False
    focus_loss_record: dict[str, Any] | None = None
    protocol_error: str | None = None
    sink_context = None
    if focus_loss_after_ms is not None:
        sink_context = (
            focus_sink_factory(api)
            if focus_sink_factory is not None
            else temporary_focus_sink(api)
        )
    sink = None
    with ExitStack() as stack:
        if sink_context is not None:
            sink = stack.enter_context(sink_context)
            if not getattr(sink, "hwnd", None):
                raise RuntimeError("focus-loss sink did not expose an owned hwnd")
        try:
            current = api.GetForegroundWindow()
            current_int = int(current) if current else None
            if current_int != int(hwnd):
                raise RuntimeError(
                    "real-held target lost foreground before keydown; refusing SendInput")
            if async_key_down(key, user32_obj=api) is True:
                raise RuntimeError(
                    "real-held key was already down before injection; refusing to take ownership")
            down = send_input_key(
                key, release=False, phase="down", clock=clock, user32_obj=api)
            events.append(down)
            down_sent = bool(down["posted"])
            if not down_sent or down.get("async_down") is not True:
                raise RuntimeError(
                    "real key down was not observed by GetAsyncKeyState; refusing to infer typematic")
            started = time.perf_counter()
            deadline = started + hold_ms / 1000.0
            next_repeat = started + repeat_interval_ms / 1000.0
            loss_deadline = (
                started + max(0.0, focus_loss_after_ms) / 1000.0
                if focus_loss_after_ms is not None else None
            )
            repeats_stopped = False
            while True:
                now = time.perf_counter()
                if (loss_deadline is not None and focus_loss_record is None and
                        now < deadline and now >= loss_deadline):
                    target = int(sink.hwnd) if sink is not None else None
                    moved = bool(target and move_foreground(target, user32_obj=api))
                    current = api.GetForegroundWindow()
                    current_int = int(current) if current else None
                    supported = bool(moved and target and current_int == target)
                    focus_loss_record = {
                        "phase": "focus-loss" if supported else "focus-loss-failed",
                        "transport": INPUT_MODE_REAL_HELD,
                        "key": int(key),
                        "target_hwnd": target,
                        "sink_owned": True,
                        "posted": moved,
                        "supported": supported,
                        "qpc_start": _now(clock),
                        "qpc_end": _now(clock),
                        "async_down": async_key_down(key, user32_obj=api),
                    }
                    events.append(focus_loss_record)
                    repeats_stopped = True
                    if not supported:
                        protocol_error = (
                            "focus-loss sink could not become foreground; repeats stopped"
                        )
                if now >= deadline:
                    break
                if repeats_stopped:
                    wait_until(deadline)
                    continue
                if now < next_repeat:
                    wait_until(min(next_repeat, deadline))
                    continue
                current = api.GetForegroundWindow()
                current_int = int(current) if current else None
                if current_int != int(hwnd):
                    focus_loss_record = {
                        "phase": "unexpected-focus-loss",
                        "transport": INPUT_MODE_REAL_HELD,
                        "key": int(key),
                        "target_hwnd": current_int,
                        "sink_owned": False,
                        "posted": False,
                        "supported": False,
                        "reason": "foreground-changed-before-repeat",
                        "qpc_start": _now(clock),
                        "qpc_end": _now(clock),
                        "async_down": async_key_down(key, user32_obj=api),
                    }
                    events.append(focus_loss_record)
                    protocol_error = (
                        f"unexpected foreground loss before repeat: hwnd={current_int!r}"
                    )
                    repeats_stopped = True
                    # The new foreground may belong to the user. Release our
                    # key immediately instead of keeping global down state for
                    # the remainder of a long measurement window.
                    break
                if async_key_down(key, user32_obj=api) is not True:
                    raise RuntimeError(
                        "real-held repeat was not sent while GetAsyncKeyState remained down")
                repeat = send_input_key(
                    key, release=False, phase="repeat", clock=clock, user32_obj=api)
                events.append(repeat)
                if not repeat["posted"] or repeat.get("async_down") is not True:
                    raise RuntimeError("real-held repeat SendInput failed")
                next_repeat += repeat_interval_ms / 1000.0
            release_phase = "finally-keyup" if focus_loss_record is not None else "up"
            up = send_input_key(
                key, release=True, phase=release_phase, clock=clock, user32_obj=api)
            events.append(up)
            released = bool(up["posted"])
            if not released:
                raise RuntimeError("real-held key-up SendInput failed")
        finally:
            if down_sent and not released:
                try:
                    events.append(send_input_key(
                        key, release=True, phase="finally-keyup",
                        clock=clock, user32_obj=api))
                except Exception:
                    pass
    focus_loss_index = next(
        (index for index, event in enumerate(events)
         if event.get("phase") in {
             "focus-loss", "focus-loss-failed", "unexpected-focus-loss"
         }),
        len(events),
    )
    target_repeat_events = [
        event for event in events[:focus_loss_index]
        if event.get("phase") == "repeat"
    ]
    repeat_events = [event for event in events if event.get("phase") == "repeat"]
    target_repeats = sum(1 for event in target_repeat_events if event.get("posted"))
    repeat_attempted = len(repeat_events)
    repeat_succeeded = sum(1 for event in repeat_events if event.get("posted"))
    down_succeeded = int(bool(events[0].get("posted")))
    navigation_succeeded = down_succeeded + repeat_succeeded
    return {
        "input_mode": INPUT_MODE_REAL_HELD,
        "events": events,
        "repeat_count": repeat_succeeded,
        "repeat_attempted_count": repeat_attempted,
        "repeat_succeeded_count": repeat_succeeded,
        "navigation_attempted_count": 1 + repeat_attempted,
        "navigation_succeeded_count": navigation_succeeded,
        "injected_event_count": navigation_succeeded,
        "navigation_event_count": navigation_succeeded,
        "target_navigation_event_count": down_succeeded + target_repeats,
        "keydown": events[0],
        "keyup": events[-1],
        "posted": protocol_error is None and all(
            event.get("posted", True) for event in events),
        "focus_loss_supported": any(
            event.get("phase") == "focus-loss" and event.get("supported")
            for event in events),
        "previous_foreground": previous,
        "protocol_error": protocol_error,
    }


def release_real_key(
    key: int,
    *,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
) -> dict[str, Any]:
    """Best-effort KEYUP for an injected key owned by this invocation."""
    return send_input_key(
        key, release=True, phase="finally-keyup", clock=clock, user32_obj=user32_obj)


def send_navigation_input(
    hwnd: int,
    key: int,
    input_mode: str,
    *,
    keyup_delay: float = 0.0,
    hold_ms: float = 180.0,
    repeat_interval_ms: float = 55.0,
    focus_loss_after_ms: float | None = None,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
    focus_sink_factory: Callable[[Any], Any] | None = None,
) -> dict[str, Any]:
    if input_mode == INPUT_MODE_DISCRETE:
        return post_tap(
            hwnd, key, keyup_delay=keyup_delay,
            clock=clock, user32_obj=user32_obj)
    if input_mode == INPUT_MODE_HELD_MESSAGE:
        return held_message_sequence(
            hwnd, key, hold_ms=hold_ms, repeat_interval_ms=repeat_interval_ms,
            focus_loss_after_ms=focus_loss_after_ms,
            clock=clock, user32_obj=user32_obj)
    if input_mode == INPUT_MODE_REAL_HELD:
        return real_held_sequence(
            hwnd, key, hold_ms=hold_ms, repeat_interval_ms=repeat_interval_ms,
            focus_loss_after_ms=focus_loss_after_ms,
            clock=clock, user32_obj=user32_obj,
            focus_sink_factory=focus_sink_factory)
    raise ValueError(f"unsupported input mode: {input_mode}")


def release_owned_posted_keys(
    hwnd: int,
    keys: set[int],
    *,
    clock: Clock | None = None,
    user32_obj: Any | None = None,
) -> list[dict[str, Any]]:
    """Release only discrete keys posted by this invocation."""
    released: list[dict[str, Any]] = []
    for key in sorted(keys):
        try:
            released.append(post_key(
                hwnd, key, WM_KEYUP, 0,
                transport=INPUT_MODE_DISCRETE, phase="finally-keyup",
                clock=clock, user32_obj=user32_obj))
        except Exception as exc:
            released.append({
                "phase": "finally-keyup",
                "transport": INPUT_MODE_DISCRETE,
                "key": int(key),
                "posted": False,
                "error": f"{type(exc).__name__}:{exc}",
            })
    return released
