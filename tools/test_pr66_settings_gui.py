"""Bounded native Settings-window smoke test for PR66.

This test exercises only the reversible Settings shell.  It opens the dialog
through the production Viewer WM_COMMAND route, enumerates the owned native
window, switches pages, resizes it, and closes it with WM_CLOSE.  It does not
click association, cache, editor-picker, OCR, or other immediate-action
commands.  The OCR direct-entry route is deliberately reported as pending:
reaching it through the production prompt would require starting an OCR
request or an authentication flow.
"""
from __future__ import annotations

import ctypes
from ctypes import wintypes
from pathlib import Path
import os
import re
import sys
import time
from PIL import ImageGrab


if sys.platform != "win32":
    print("[SKIP] PR66 Settings GUI check requires Windows")
    raise SystemExit(0)


TOOLS_DIR = Path(__file__).resolve().parent
PROJECT_DIR = TOOLS_DIR.parent
sys.path.insert(0, str(TOOLS_DIR))

# Reuse the repository's bounded startup/close harness and its viewer context.
import test_gui_stress as gui  # noqa: E402
from test_progressive_draft_delivery import viewer  # noqa: E402


WM_COMMAND = 0x0111
WM_CLOSE = 0x0010
WM_VSCROLL = 0x0115
WM_HSCROLL = 0x0114
WM_NEXTDLGCTL = 0x0028
WM_SETREDRAW = 0x000B
BN_CLICKED = 0
CB_SHOWDROPDOWN = 0x014F
CB_GETDROPPEDSTATE = 0x0157
SB_PAGERIGHT = 3
SB_BOTTOM = 7
SB_TOP = 6
SB_LINEDOWN = 1
SB_HORZ = 0
SB_VERT = 1
GW_OWNER = 4
SWP_NOMOVE = 0x0002
SWP_NOZORDER = 0x0004
SWP_NOACTIVATE = 0x0010
SWP_SHOWWINDOW = 0x0040
SMTO_ABORTIFHUNG = 0x0002
SIF_ALL = 0x0017

RUN_TIMEOUT_SECONDS = 90.0
WINDOW_TIMEOUT_SECONDS = 10.0


EnumChildProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

user32 = gui.user32
kernel32 = gui.kernel32
user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
user32.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
user32.RedrawWindow.argtypes = [wintypes.HWND, ctypes.c_void_p, ctypes.c_void_p, wintypes.UINT]
user32.RedrawWindow.restype = wintypes.BOOL
# Match the viewer's native pixels; a DPI-unaware harness otherwise mixes
# virtualized GetWindowRect coordinates with GetDpiForWindow's physical DPI.
if not user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4)):
    raise OSError("cannot make Settings GUI test thread per-monitor DPI aware")

user32.EnumChildWindows.argtypes = [wintypes.HWND, EnumChildProc, wintypes.LPARAM]
user32.EnumChildWindows.restype = wintypes.BOOL
user32.GetWindow.argtypes = [wintypes.HWND, wintypes.UINT]
user32.GetWindow.restype = wintypes.HWND
user32.GetParent.argtypes = [wintypes.HWND]
user32.GetParent.restype = wintypes.HWND
user32.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
user32.GetDlgItem.restype = wintypes.HWND
user32.GetDlgCtrlID.argtypes = [wintypes.HWND]
user32.GetDlgCtrlID.restype = ctypes.c_int
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.IsWindowVisible.restype = wintypes.BOOL
user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user32.GetWindowRect.restype = wintypes.BOOL
user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user32.GetClientRect.restype = wintypes.BOOL
user32.ScreenToClient.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
user32.ScreenToClient.restype = wintypes.BOOL
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int
user32.SetWindowPos.argtypes = [
    wintypes.HWND,
    wintypes.HWND,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
    wintypes.UINT,
]
user32.SetWindowPos.restype = wintypes.BOOL
user32.SetForegroundWindow.argtypes = [wintypes.HWND]
user32.SetForegroundWindow.restype = wintypes.BOOL
user32.SetActiveWindow.argtypes = [wintypes.HWND]
user32.SetActiveWindow.restype = wintypes.HWND
user32.SetFocus.argtypes = [wintypes.HWND]
user32.SetFocus.restype = wintypes.HWND
user32.GetFocus.argtypes = []
user32.GetFocus.restype = wintypes.HWND
user32.GetGUIThreadInfo.argtypes = [wintypes.DWORD, ctypes.c_void_p]
user32.GetGUIThreadInfo.restype = wintypes.BOOL
user32.GetPropW.argtypes = [wintypes.HWND, wintypes.LPCWSTR]
user32.GetPropW.restype = wintypes.HANDLE
user32.AttachThreadInput.argtypes = [wintypes.DWORD, wintypes.DWORD, wintypes.BOOL]
user32.AttachThreadInput.restype = wintypes.BOOL
user32.GetScrollInfo.argtypes = [wintypes.HWND, ctypes.c_int, ctypes.c_void_p]
user32.GetScrollInfo.restype = wintypes.BOOL
kernel32.GetCurrentThreadId.argtypes = []
kernel32.GetCurrentThreadId.restype = wintypes.DWORD
kernel32.GetPrivateProfileStringW.argtypes = [
    wintypes.LPCWSTR,
    wintypes.LPCWSTR,
    wintypes.LPCWSTR,
    wintypes.LPWSTR,
    wintypes.DWORD,
    wintypes.LPCWSTR,
]
kernel32.GetPrivateProfileStringW.restype = wintypes.DWORD

try:
    user32.GetDpiForWindow.argtypes = [wintypes.HWND]
    user32.GetDpiForWindow.restype = wintypes.UINT
    _get_dpi_for_window = user32.GetDpiForWindow
except AttributeError:
    _get_dpi_for_window = None


class SCROLLINFO(ctypes.Structure):
    _fields_ = [
        ("cbSize", wintypes.UINT),
        ("fMask", wintypes.UINT),
        ("nMin", ctypes.c_int),
        ("nMax", ctypes.c_int),
        ("nPage", wintypes.UINT),
        ("nPos", ctypes.c_int),
        ("nTrackPos", ctypes.c_int),
    ]


class GUITHREADINFO(ctypes.Structure):
    _fields_ = [
        ("cbSize", wintypes.DWORD),
        ("flags", wintypes.DWORD),
        ("hwndActive", wintypes.HWND),
        ("hwndFocus", wintypes.HWND),
        ("hwndCapture", wintypes.HWND),
        ("hwndMenuOwner", wintypes.HWND),
        ("hwndMoveSize", wintypes.HWND),
        ("hwndCaret", wintypes.HWND),
        ("rcCaret", wintypes.RECT),
    ]


def make_wparam(control_id: int, notification: int = BN_CLICKED) -> int:
    return (notification << 16) | (control_id & 0xFFFF)


def hwnd_string(hwnd: int) -> str:
    return f"0x{int(hwnd):X}"


def class_name(hwnd: int) -> str:
    value = ctypes.create_unicode_buffer(128)
    user32.GetClassNameW(hwnd, value, len(value))
    return value.value


def window_pid(hwnd: int) -> int:
    process_id = wintypes.DWORD()
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(process_id))
    return int(process_id.value)


def client_rect(hwnd: int) -> tuple[int, int, int, int]:
    rect = wintypes.RECT()
    if not user32.GetClientRect(hwnd, ctypes.byref(rect)):
        raise AssertionError(f"GetClientRect failed for {hwnd_string(hwnd)}")
    return int(rect.left), int(rect.top), int(rect.right), int(rect.bottom)


def window_rect_in_parent(hwnd: int, parent: int) -> tuple[int, int, int, int]:
    rect = wintypes.RECT()
    if not user32.GetWindowRect(hwnd, ctypes.byref(rect)):
        raise AssertionError(f"GetWindowRect failed for {hwnd_string(hwnd)}")
    top_left = wintypes.POINT(rect.left, rect.top)
    bottom_right = wintypes.POINT(rect.right, rect.bottom)
    if not user32.ScreenToClient(parent, ctypes.byref(top_left)):
        raise AssertionError("ScreenToClient failed for control top-left")
    if not user32.ScreenToClient(parent, ctypes.byref(bottom_right)):
        raise AssertionError("ScreenToClient failed for control bottom-right")
    return (
        int(top_left.x),
        int(top_left.y),
        int(bottom_right.x),
        int(bottom_right.y),
    )


def enumerate_settings_windows(pid: int) -> list[tuple[int, int]]:
    found: list[tuple[int, int]] = []

    @gui.EnumWindowsProc
    def callback(hwnd: int, _: int) -> bool:
        if window_pid(hwnd) != pid or not user32.IsWindow(hwnd):
            return True
        if class_name(hwnd) != "QiewerSettingsWindow":
            return True
        found.append((int(hwnd), int(user32.GetWindow(hwnd, GW_OWNER) or 0)))
        return True

    user32.EnumWindows(callback, 0)
    return found


def enumerate_direct_children(parent: int) -> list[int]:
    found: list[int] = []

    @EnumChildProc
    def callback(hwnd: int, _: int) -> bool:
        if int(user32.GetParent(hwnd) or 0) == parent:
            found.append(int(hwnd))
        return True

    user32.EnumChildWindows(parent, callback, 0)
    return found


def send_message_timeout(hwnd: int, message: int, wparam: int = 0, lparam: int = 0,
                         timeout_ms: int = 2000) -> int:
    result = gui.ULONG_PTR()
    ok = user32.SendMessageTimeoutW(
        hwnd,
        message,
        wparam,
        lparam,
        SMTO_ABORTIFHUNG,
        timeout_ms,
        ctypes.byref(result),
    )
    if not ok:
        raise AssertionError(
            f"message 0x{message:X} timed out for {hwnd_string(hwnd)}"
        )
    return int(result.value)


def wait_until(predicate, label: str, timeout: float = WINDOW_TIMEOUT_SECONDS,
               process=None, deadline: float | None = None) -> None:
    end = time.monotonic() + timeout
    if deadline is not None:
        end = min(end, deadline)
    while time.monotonic() < end:
        if process is not None and process.poll() is not None:
            raise AssertionError(
                f"Qiewer exited with {process.returncode} while waiting for {label}"
            )
        if predicate():
            return
        time.sleep(0.05)
    raise AssertionError(f"timeout waiting for {label}")


def read_ini_value(path: Path, section: str, key: str) -> str:
    """Read one safe scalar through the profile API without inspecting secrets."""
    buffer = ctypes.create_unicode_buffer(128)
    length = kernel32.GetPrivateProfileStringW(
        section,
        key,
        "",
        buffer,
        len(buffer),
        str(path),
    )
    return buffer.value[: int(length)]


def resolve_const(source: str, name: str, source_path: Path) -> tuple[int, int]:
    pattern = re.compile(
        rf"(?m)^\s*constexpr\s+(?:UINT|int)\s+{re.escape(name)}\s*=\s*(\d+)\s*;"
    )
    match = pattern.search(source)
    if not match:
        raise AssertionError(f"source ID {name} not found in {source_path}")
    line = source.count("\n", 0, match.start()) + 1
    return int(match.group(1)), line


def verified_source_ids() -> dict[str, int]:
    main_path = PROJECT_DIR / "src" / "main.cpp"
    settings_path = PROJECT_DIR / "src" / "settings.cpp"
    main_source = main_path.read_text(encoding="utf-8")
    settings_source = settings_path.read_text(encoding="utf-8")

    command_id, command_line = resolve_const(main_source, "kButtonSettings", main_path)
    if "case kButtonSettings:" not in main_source:
        raise AssertionError("kButtonSettings has no production WM_COMMAND case")
    if "OpenSettings()" not in main_source:
        raise AssertionError("kButtonSettings source does not route to OpenSettings")

    names = {
        "general_tab": "kIdSettingsTabGeneral",
        "viewing_tab": "kIdSettingsTabViewing",
        "editing_tab": "kIdSettingsTabEditing",
        "files_tab": "kIdSettingsTabFiles",
        "shortcuts_tab": "kIdSettingsTabShortcuts",
        "help_tab": "kIdSettingsTabHelp",
        "save": "kIdSave",
        "cancel": "kIdCancel",
        "wheel_combo": "kIdWheelBehavior",
        "ocr_combo": "kIdOcrEngine",
        "ocr_secret_id": "kIdOcrSecretId",
        "ocr_secret_key": "kIdOcrSecretKey",
        "show_mode_help": "kIdShowModeHelpButton",
        "jpeg_quality": "kIdJpegQuality",
        "shortcut_base": "kIdShortcutBase",
        "help_nav_base": "kIdHelpNavBase",
    }
    values: dict[str, int] = {"settings_command": command_id}
    lines: dict[str, tuple[Path, int]] = {
        "settings_command": (main_path, command_line),
    }
    for key, name in names.items():
        value, line = resolve_const(settings_source, name, settings_path)
        values[key] = value
        lines[key] = (settings_path, line)

    nav_ids = [values[name] for name in (
        "general_tab", "viewing_tab", "editing_tab", "files_tab", "shortcuts_tab", "help_tab"
    )]
    if len(set(nav_ids)) != len(nav_ids):
        raise AssertionError(f"duplicate Settings navigation IDs: {nav_ids}")
    if values["wheel_combo"] in nav_ids or values["help_tab"] == values["wheel_combo"]:
        raise AssertionError("Settings navigation and wheel combo IDs collide")

    for key in ("settings_command", *names.keys()):
        path, line = lines[key]
        print(f"[SOURCE] {key}={values[key]} ({path.relative_to(PROJECT_DIR)}:{line})")
    return values


def direct_child_for_id(parent: int, control_id: int) -> int:
    hwnd = int(user32.GetDlgItem(parent, control_id) or 0)
    if not hwnd or not user32.IsWindow(hwnd):
        raise AssertionError(
            f"Settings child ID {control_id} is missing from {hwnd_string(parent)}"
        )
    if window_pid(hwnd) != window_pid(parent):
        raise AssertionError(f"Settings child ID {control_id} is not owned by Qiewer")
    return hwnd


def switch_state(hwnd: int) -> int:
    value = user32.GetPropW(hwnd, "Qiewer.SettingsSwitchState")
    return int(value or 0)


def capture_settings(settings: int, path: Path) -> None:
    # Drain the invalidation caused by scroll/reflow before capturing native
    # children; HWND geometry assertions alone do not prove they have painted.
    user32.RedrawWindow(settings, None, None, 0x0001 | 0x0004 | 0x0080 | 0x0100)
    time.sleep(0.2)
    ImageGrab.grab(window=settings).save(path)


def post_settings_button(settings: int, control_id: int, control_hwnd: int,
                         process, deadline: float) -> None:
    send_message_timeout(settings, WM_COMMAND, make_wparam(control_id), control_hwnd, 3000)
    wait_until(lambda: not user32.IsWindow(settings) or gui.responsive(settings, 1200), "Settings message drain",
               timeout=3.0, process=process, deadline=deadline)


def check_footer(settings: int, ids: dict[str, int], label: str) -> None:
    client = client_rect(settings)
    for name in ("cancel", "save"):
        hwnd = direct_child_for_id(settings, ids[name])
        if not user32.IsWindowVisible(hwnd):
            raise AssertionError(f"{label}: {name} button is hidden")
        rect = window_rect_in_parent(hwnd, settings)
        if rect[2] <= 0 or rect[3] <= 0 or rect[0] >= client[2] or rect[1] >= client[3]:
            raise AssertionError(f"{label}: {name} button is outside the client")
    dpi = int(_get_dpi_for_window(settings) or 96)
    footer_top = client[3] - round(58 * dpi / 96)
    for name in ("general_tab", "viewing_tab", "editing_tab", "files_tab", "shortcuts_tab", "help_tab"):
        rect = window_rect_in_parent(direct_child_for_id(settings, ids[name]), settings)
        if rect[1] < 0 or rect[3] > footer_top:
            raise AssertionError(f"{label}: {name} navigation overlaps fixed footer or leaves the client")


def check_navigation(settings: int, ids: dict[str, int], process, deadline: float) -> None:
    cases = (
        ("general", "general_tab", ids["start_maximized"]),
        ("viewing", "viewing_tab", ids["wheel_combo"]),
        ("editing_ocr", "editing_tab", ids["jpeg_quality"]),
        ("files_system", "files_tab", ids["prefer_raster"]),
        ("shortcuts", "shortcuts_tab", ids["shortcut_base"]),
        ("help", "help_tab", ids["help_nav_base"]),
    )
    nav_hwnds = [
        direct_child_for_id(settings, ids[name])
        for name in ("general_tab", "viewing_tab", "editing_tab", "files_tab", "shortcuts_tab", "help_tab")
    ]
    for name, nav_name, content_id in cases:
        nav_id = ids[nav_name]
        nav_hwnd = direct_child_for_id(settings, nav_id)
        content_hwnd = direct_child_for_id(settings, content_id)
        post_settings_button(settings, nav_id, nav_hwnd, process, deadline)
        wait_until(
            lambda: bool(user32.IsWindowVisible(nav_hwnd)) and bool(user32.IsWindowVisible(content_hwnd)),
            f"navigation page {name}",
            timeout=4.0,
            process=process,
            deadline=deadline,
        )
        if not all(user32.IsWindowVisible(hwnd) for hwnd in nav_hwnds):
            raise AssertionError(f"navigation page {name}: a navigation button disappeared")
    print("[PASS] six Settings navigation sections and representative controls")


def get_thread_focus(parent: int) -> int:
    target_thread = user32.GetWindowThreadProcessId(parent, None)
    info = GUITHREADINFO()
    info.cbSize = ctypes.sizeof(GUITHREADINFO)
    if target_thread and user32.GetGUIThreadInfo(target_thread, ctypes.byref(info)):
        return int(info.hwndFocus or 0)
    current_thread = kernel32.GetCurrentThreadId()
    attached = False
    if target_thread and target_thread != current_thread:
        attached = bool(user32.AttachThreadInput(current_thread, target_thread, True))
    try:
        return int(user32.GetFocus() or 0)
    finally:
        if attached:
            user32.AttachThreadInput(current_thread, target_thread, False)


def focus_control(parent: int, target: int, deadline: float) -> None:
    target_thread = user32.GetWindowThreadProcessId(parent, None)
    current_thread = kernel32.GetCurrentThreadId()
    attached = False
    if target_thread and target_thread != current_thread:
        attached = bool(user32.AttachThreadInput(current_thread, target_thread, True))
    try:
        user32.SetForegroundWindow(parent)
        user32.SetActiveWindow(parent)
        user32.SetFocus(target)
        # The dialog is a custom modal loop, so WM_NEXTDLGCTL is a useful
        # fallback when SetFocus is rejected during an activation transition.
        if int(user32.GetFocus() or 0) != target:
            send_message_timeout(parent, WM_NEXTDLGCTL, target, 1, 1200)
    finally:
        if attached:
            user32.AttachThreadInput(current_thread, target_thread, False)
    wait_until(lambda: get_thread_focus(parent) == target, "focused OCR field",
               timeout=3.0, deadline=deadline)


def resize_settings(settings: int, width: int, height: int, process, deadline: float) -> None:
    if not user32.SetWindowPos(
        settings,
        0,
        0,
        0,
        width,
        height,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW,
    ):
        raise AssertionError(f"SetWindowPos failed for {hwnd_string(settings)}")
    wait_until(lambda: gui.responsive(settings, 1200), "Settings resize drain",
               timeout=3.0, process=process, deadline=deadline)
    wait_until(
        lambda: client_rect(settings)[2] > 0 and client_rect(settings)[3] > 0,
        "resized Settings client",
        timeout=3.0,
        process=process,
        deadline=deadline,
    )


def scroll_info(hwnd: int, bar: int) -> SCROLLINFO:
    info = SCROLLINFO()
    info.cbSize = ctypes.sizeof(SCROLLINFO)
    info.fMask = SIF_ALL
    user32.GetScrollInfo(hwnd, bar, ctypes.byref(info))
    return info


def check_no_visible_content_outside_viewport(settings: int, ids: dict[str, int]) -> int:
    client = client_rect(settings)
    tab_rects = [
        window_rect_in_parent(direct_child_for_id(settings, ids[name]), settings)
        for name in ("general_tab", "viewing_tab", "editing_tab", "files_tab", "shortcuts_tab", "help_tab")
    ]
    tab_right = max(rect[2] for rect in tab_rects)
    dpi = int(_get_dpi_for_window(settings) or 96) if _get_dpi_for_window else 96
    content_left = tab_right + max(1, round(18 * dpi / 96))
    content_top = max(1, round(12 * dpi / 96))
    footer_top = max(content_top + round(80 * dpi / 96), client[3] - round(58 * dpi / 96))
    fixed = {
        direct_child_for_id(settings, ids[name])
        for name in ("general_tab", "viewing_tab", "editing_tab", "files_tab", "shortcuts_tab", "help_tab", "save", "cancel")
    }
    violations: list[tuple[int, str, tuple[int, int, int, int]]] = []
    considered = 0
    for hwnd in enumerate_direct_children(settings):
        if hwnd in fixed or not user32.IsWindowVisible(hwnd):
            continue
        rect = window_rect_in_parent(hwnd, settings)
        cls = class_name(hwnd).lower()
        # The separator and the opaque fixed chrome intentionally occupy the
        # navigation/footer areas; they are not scrollable content controls.
        if cls.startswith("tooltips"):
            continue
        if cls == "static" and rect[2] - rect[0] <= 2 and rect[0] < content_left:
            continue
        if rect[0] <= 1 and rect[2] <= content_left and rect[3] - rect[1] > client[3] // 2:
            continue
        if rect[0] <= 1 and rect[1] >= footer_top - 2:
            continue
        considered += 1
        fully_outside = (
            rect[2] <= content_left
            or rect[0] >= client[2]
            or rect[3] <= content_top
            or rect[1] >= footer_top
        )
        if fully_outside:
            violations.append((hwnd, cls, rect))
    if violations:
        details = ", ".join(
            f"{hwnd_string(hwnd)}/{cls}={rect}" for hwnd, cls, rect in violations[:4]
        )
        raise AssertionError(f"visible content control fully outside viewport: {details}")
    return considered


def open_combo(combo: int, label: str, deadline: float) -> None:
    scroll_control_into_view(int(user32.GetParent(combo)), combo, deadline)
    send_message_timeout(combo, CB_SHOWDROPDOWN, 1, 0, 1200)
    wait_until(
        lambda: bool(send_message_timeout(combo, CB_GETDROPPEDSTATE, 0, 0, 1200)),
        f"{label} combo dropdown open",
        timeout=3.0,
        deadline=deadline,
    )


def scroll_control_into_view(settings: int, control: int, deadline: float) -> None:
    # Drive the production scrollbar rather than forcing a hidden child visible.
    send_message_timeout(settings, WM_VSCROLL, SB_TOP, 0, 1200)
    for _ in range(80):
        if time.monotonic() >= deadline:
            raise AssertionError("Settings scroll exceeded suite timeout")
        if user32.IsWindowVisible(control):
            return
        before = scroll_info(settings, SB_VERT).nPos
        send_message_timeout(settings, WM_VSCROLL, SB_LINEDOWN, 0, 1200)
        if scroll_info(settings, SB_VERT).nPos == before:
            break
    raise AssertionError(f"Settings control {user32.GetDlgCtrlID(control)} cannot scroll into view")


def wait_combo_closed(combo: int, label: str, deadline: float) -> None:
    wait_until(
        lambda: not bool(send_message_timeout(combo, CB_GETDROPPEDSTATE, 0, 0, 1200)),
        f"{label} combo dropdown close",
        timeout=3.0,
        deadline=deadline,
    )


def close_settings(settings: int, ids: dict[str, int], process, deadline: float) -> None:
    if not settings or not user32.IsWindow(settings):
        return
    if not user32.PostMessageW(settings, WM_CLOSE, 0, 0):
        raise AssertionError(f"could not post Settings WM_CLOSE to {hwnd_string(settings)}")
    try:
        wait_until(lambda: not user32.IsWindow(settings), "Settings close",
                   timeout=6.0, process=process, deadline=deadline)
    except AssertionError:
        # Cancel is still reversible and reaches the dialog's normal cleanup
        # branch if WM_CLOSE was queued behind a native combo popup.
        cancel = direct_child_for_id(settings, ids["cancel"])
        user32.PostMessageW(settings, WM_COMMAND, make_wparam(ids["cancel"]), cancel)
        wait_until(lambda: not user32.IsWindow(settings), "Settings cancel close",
                   timeout=4.0, process=process, deadline=deadline)


def open_settings_dialog(main_hwnd: int, process, ids: dict[str, int], deadline: float) -> int:
    if not user32.PostMessageW(
        main_hwnd,
        WM_COMMAND,
        make_wparam(ids["settings_command"]),
        0,
    ):
        raise AssertionError("could not reopen the Settings WM_COMMAND")
    wait_until(
        lambda: bool(enumerate_settings_windows(process.pid)),
        "reopened owned QiewerSettingsWindow",
        timeout=WINDOW_TIMEOUT_SECONDS,
        process=process,
        deadline=deadline,
    )
    owned = enumerate_settings_windows(process.pid)
    matches = [hwnd for hwnd, owner in owned if owner == main_hwnd]
    if len(matches) != 1:
        raise AssertionError(f"expected one reopened Settings window, got {matches}")
    settings = matches[0]
    if class_name(settings) != "QiewerSettingsWindow":
        raise AssertionError("reopened Settings HWND class changed")
    wait_until(lambda: bool(user32.IsWindowVisible(user32.GetDlgItem(settings, ids["save"]))) and
               bool(user32.IsWindowVisible(user32.GetDlgItem(settings, ids["cancel"]))),
               "reopened Settings controls created", timeout=8.0,
               process=process, deadline=deadline)
    return settings


def report_ocr_direct_entry_pending() -> None:
    main_source = (PROJECT_DIR / "src" / "main.cpp").read_text(encoding="utf-8")
    if "OpenSettingsToOcrConfiguration" in main_source and "EnsureOcrConfigured" in main_source:
        print(
            "[PENDING] OCR direct-entry GUI route: source reaches OpenSettingsToOcrConfiguration "
            "from OCR prompt/failure; this smoke test does not trigger OCR or authentication."
        )
    else:
        print("[PENDING] OCR direct-entry GUI route is not source-verifiable in this candidate")


def prepare_fixture(root: Path) -> tuple[Path, Path]:
    case = root / f"pr66-settings-gui-{os.getpid()}"
    case.mkdir(parents=True, exist_ok=False)
    image = case / "settings-fixture.bmp"
    gui.write_bmp(image, 640, 420, 37)
    controlled_root = case / "controlled"
    controlled_root.mkdir()
    # Engine=1 only enables the empty Secret fields for focus/visibility
    # testing. The fixture contains no credentials; Save only publishes this
    # project-local settings file.
    (controlled_root / "settings.ini").write_text(
        "[Viewing]\r\nShowModeHelpButton=1\r\n"
        "[OCR]\r\nEngine=1\r\nSecretId=\r\nSecretKey=\r\n"
        "[Window]\r\nStartMaximized=0\r\n",
        encoding="ascii",
    )
    return case, image


def run(exe: Path, artifact_root: Path) -> int:
    exe = exe.resolve()
    artifact_root = artifact_root.resolve()
    if not artifact_root.is_relative_to(PROJECT_DIR):
        raise ValueError("artifacts must stay inside this project")
    artifact_root.mkdir(parents=True, exist_ok=True)
    case, image = prepare_fixture(artifact_root)
    controlled_root = case / "controlled"

    os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
    os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    os.environ["QIEWER_TEST_SKIP_STARTUP_PREDECODE"] = "1"
    os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(controlled_root)
    os.environ["TEMP"] = str(case)
    os.environ["TMP"] = str(case)

    ids = verified_source_ids()
    ids["start_maximized"] = resolve_const(
        (PROJECT_DIR / "src" / "settings.cpp").read_text(encoding="utf-8"),
        "kIdStartMaximized",
        PROJECT_DIR / "src" / "settings.cpp",
    )[0]
    ids["prefer_raster"] = resolve_const(
        (PROJECT_DIR / "src" / "settings.cpp").read_text(encoding="utf-8"),
        "kIdPreferRaster",
        PROJECT_DIR / "src" / "settings.cpp",
    )[0]

    deadline = time.monotonic() + RUN_TIMEOUT_SECONDS
    settings = 0
    print(f"[FIXTURE] {case.relative_to(PROJECT_DIR)}")
    with viewer(exe, image) as (process, main_hwnd):
        try:
            if process.poll() is not None or not gui.responsive(main_hwnd, 1500):
                raise AssertionError("Qiewer main window did not become responsive")
            print(
                f"[WINDOW] Qiewer pid={process.pid} main={hwnd_string(main_hwnd)} "
                f"class={class_name(main_hwnd)}"
            )

            # This is the only production command posted by the script.  The
            # ID was parsed from src/main.cpp above, rather than copied from a
            # stale test constant.
            if not user32.PostMessageW(
                main_hwnd,
                WM_COMMAND,
                make_wparam(ids["settings_command"]),
                0,
            ):
                raise AssertionError("could not post the Settings WM_COMMAND")
            wait_until(
                lambda: bool(enumerate_settings_windows(process.pid)),
                "owned QiewerSettingsWindow",
                timeout=WINDOW_TIMEOUT_SECONDS,
                process=process,
                deadline=deadline,
            )
            owned = enumerate_settings_windows(process.pid)
            print(
                "[WINDOW] owned Settings HWNDs="
                + ", ".join(
                    f"{hwnd_string(hwnd)} owner={hwnd_string(owner) if owner else '0'}"
                    for hwnd, owner in owned
                )
            )
            matches = [hwnd for hwnd, owner in owned if owner == main_hwnd]
            if len(matches) != 1:
                raise AssertionError(
                    f"expected one Settings window owned by main {hwnd_string(main_hwnd)}, got {matches}"
                )
            settings = matches[0]
            if class_name(settings) != "QiewerSettingsWindow":
                raise AssertionError("owned Settings HWND class changed")
            actual_dpi = int(_get_dpi_for_window(settings) or 96) if _get_dpi_for_window else 96
            print(f"[INFO] Settings native DPI={actual_dpi}; no cross-monitor DPI simulation")
            wait_until(lambda: bool(user32.IsWindowVisible(user32.GetDlgItem(settings, ids["save"]))) and
                       bool(user32.IsWindowVisible(user32.GetDlgItem(settings, ids["cancel"]))),
                       "Settings controls created", timeout=8.0,
                       process=process, deadline=deadline)

            # Verify all source-declared native children exist, without reading
            # text from the OCR Secret fields or invoking any immediate action.
            for key in (
                "general_tab", "viewing_tab", "editing_tab", "files_tab",
                "shortcuts_tab", "help_tab", "save", "cancel", "wheel_combo",
                "ocr_combo", "ocr_secret_id", "ocr_secret_key",
                "show_mode_help", "shortcut_base", "help_nav_base", "start_maximized", "prefer_raster",
            ):
                direct_child_for_id(settings, ids[key])
            check_footer(settings, ids, "initial")
            check_navigation(settings, ids, process, deadline)
            capture_settings(settings, case / "settings-navigation.png")

            # Focus a harmless empty OCR SecretKey field while it is visible;
            # the following resize and vertical scroll must return focus to
            # the active navigation button when LayoutSettingsControls hides it.
            editing_tab = direct_child_for_id(settings, ids["editing_tab"])
            post_settings_button(settings, ids["editing_tab"], editing_tab, process, deadline)
            secret_key = direct_child_for_id(settings, ids["ocr_secret_key"])
            scroll_control_into_view(settings, secret_key, deadline)
            wait_until(lambda: bool(user32.IsWindowVisible(secret_key)), "visible OCR SecretKey",
                       timeout=4.0, process=process, deadline=deadline)
            focus_control(settings, secret_key, deadline)
            resize_settings(settings, 520, 420, process, deadline)
            send_message_timeout(settings, WM_VSCROLL, SB_TOP, 0, 1200)
            wait_until(lambda: gui.responsive(settings, 1200), "post-resize vertical scroll",
                       timeout=3.0, process=process, deadline=deadline)
            editing_focus = direct_child_for_id(settings, ids["editing_tab"])
            focused = get_thread_focus(settings)
            if focused == secret_key or focused == ids["ocr_secret_key"]:
                raise AssertionError("hidden OCR SecretKey retained keyboard focus")
            if focused != editing_focus:
                raise AssertionError(
                    f"hidden OCR SecretKey focus did not return to Editing/OCR nav: {hwnd_string(focused)}"
                )
            if user32.IsWindowVisible(secret_key):
                rect = window_rect_in_parent(secret_key, settings)
                client = client_rect(settings)
                if rect[1] < client[3] and rect[3] > 0:
                    raise AssertionError("OCR SecretKey remained visible after narrow scroll")
            check_footer(settings, ids, "small client")
            considered = check_no_visible_content_outside_viewport(settings, ids)
            print(f"[PASS] small-client resize, hidden OCR focus retirement, viewport scan ({considered} children)")
            capture_settings(settings, case / "settings-narrow.png")

            # Native combo popups must close before a page switch and before a
            # second resize.  Only wheel/OCR combo messages are sent here.
            viewing_tab = direct_child_for_id(settings, ids["viewing_tab"])
            post_settings_button(settings, ids["viewing_tab"], viewing_tab, process, deadline)
            wheel = direct_child_for_id(settings, ids["wheel_combo"])
            open_combo(wheel, "wheel", deadline)
            post_settings_button(settings, ids["general_tab"],
                                 direct_child_for_id(settings, ids["general_tab"]), process, deadline)
            wait_combo_closed(wheel, "wheel after section switch", deadline)

            post_settings_button(settings, ids["editing_tab"], editing_tab, process, deadline)
            ocr_combo = direct_child_for_id(settings, ids["ocr_combo"])
            open_combo(ocr_combo, "OCR", deadline)
            post_settings_button(settings, ids["general_tab"],
                                 direct_child_for_id(settings, ids["general_tab"]), process, deadline)
            wait_combo_closed(ocr_combo, "OCR after section switch", deadline)

            post_settings_button(settings, ids["viewing_tab"], viewing_tab, process, deadline)
            wheel = direct_child_for_id(settings, ids["wheel_combo"])
            open_combo(wheel, "wheel", deadline)
            resize_settings(settings, 300, 360, process, deadline)
            wait_combo_closed(wheel, "wheel after resize", deadline)
            check_footer(settings, ids, "second small client")
            print("[PASS] wheel and OCR combo dropdowns close on section switch and resize")

            # Try the horizontal fallback range when the small client exposes
            # one.  The current one-column layout may legitimately have no
            # range; in that case report the bounded check as vacuous rather
            # than pretending a GUI proof exists.
            horizontal = scroll_info(settings, SB_HORZ)
            max_horizontal = max(0, horizontal.nMax - int(horizontal.nPage) + 1)
            if max_horizontal > 0:
                for _ in range(8):
                    user32.PostMessageW(settings, WM_HSCROLL, SB_PAGERIGHT, 0)
                wait_until(
                    lambda: scroll_info(settings, SB_HORZ).nPos > 0,
                    "horizontal Settings scroll",
                    timeout=3.0,
                    process=process,
                    deadline=deadline,
                )
                check_no_visible_content_outside_viewport(settings, ids)
                print(f"[PASS] horizontal viewport hides fully scrolled content (max={max_horizontal})")
            else:
                print("[PENDING] horizontal fallback range was not exposed at this DPI/size")

            # Prove the newly persisted showModeHelpButton through the real
            # Settings dialog without touching any system integration action:
            # toggle the draft, close as Cancel/WM_CLOSE, then save the same
            # draft to the isolated controlled INI and reopen it.  The profile
            # API reads only this scalar and never exposes OCR fields.
            show_help = direct_child_for_id(settings, ids["show_mode_help"])
            if switch_state(show_help) != 2:
                raise AssertionError("fixture did not load ShowModeHelpButton=1")
            initial_disk_value = read_ini_value(controlled_root / "settings.ini", "Viewing", "ShowModeHelpButton")
            if initial_disk_value != "1":
                raise AssertionError(f"unexpected initial ShowModeHelpButton disk value: {initial_disk_value!r}")
            post_settings_button(settings, ids["show_mode_help"], show_help, process, deadline)
            wait_until(lambda: switch_state(show_help) == 1, "showModeHelpButton draft toggle",
                       timeout=3.0, process=process, deadline=deadline)
            close_settings(settings, ids, process, deadline)
            settings = 0
            if read_ini_value(controlled_root / "settings.ini", "Viewing", "ShowModeHelpButton") != "1":
                raise AssertionError("Cancel/WM_CLOSE leaked showModeHelpButton draft to disk")
            print("[PASS] showModeHelpButton Cancel leaves isolated INI unchanged")

            settings = open_settings_dialog(main_hwnd, process, ids, deadline)
            post_settings_button(settings, ids["viewing_tab"],
                                 direct_child_for_id(settings, ids["viewing_tab"]), process, deadline)
            show_help = direct_child_for_id(settings, ids["show_mode_help"])
            if switch_state(show_help) != 2:
                raise AssertionError("reopened Settings did not load ShowModeHelpButton=1")
            post_settings_button(settings, ids["show_mode_help"], show_help, process, deadline)
            wait_until(lambda: switch_state(show_help) == 1, "showModeHelpButton save draft",
                       timeout=3.0, process=process, deadline=deadline)
            save = direct_child_for_id(settings, ids["save"])
            post_settings_button(settings, ids["save"], save, process, deadline)
            wait_until(lambda: not user32.IsWindow(settings), "Settings Save close",
                       timeout=8.0, process=process, deadline=deadline)
            settings = 0
            wait_until(lambda: read_ini_value(controlled_root / "settings.ini", "Viewing", "ShowModeHelpButton") == "0",
                       "debounced Settings Save publication", timeout=5.0,
                       process=process, deadline=deadline)
            saved_disk_value = read_ini_value(controlled_root / "settings.ini", "Viewing", "ShowModeHelpButton")
            if saved_disk_value != "0":
                raise AssertionError(f"Save did not persist ShowModeHelpButton=0: {saved_disk_value!r}")

            settings = open_settings_dialog(main_hwnd, process, ids, deadline)
            post_settings_button(settings, ids["viewing_tab"],
                                 direct_child_for_id(settings, ids["viewing_tab"]), process, deadline)
            show_help = direct_child_for_id(settings, ids["show_mode_help"])
            if switch_state(show_help) != 1:
                raise AssertionError("reopened Settings did not load saved ShowModeHelpButton=0")
            print("[PASS] showModeHelpButton Save/Load round-trip in isolated INI")

            report_ocr_direct_entry_pending()
            print("PASS: bounded PR66 Settings native shell checks")
            return 0
        finally:
            if settings:
                close_settings(settings, ids, process, deadline)


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: test_pr66_settings_gui.py <Qiewer.exe> <project-artifact-directory>")
        return 2
    try:
        return run(Path(sys.argv[1]), Path(sys.argv[2]))
    except (AssertionError, OSError, ValueError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
