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
import json
from pathlib import Path
import os
import re
import sys
import time
from PIL import ImageGrab, ImageChops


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
WM_GETTEXT = 0x000D
WM_GETTEXTLENGTH = 0x000E
WM_VSCROLL = 0x0115
WM_HSCROLL = 0x0114
WM_MOUSEWHEEL = 0x020A
WM_NEXTDLGCTL = 0x0028
WM_SETREDRAW = 0x000B
BN_CLICKED = 0
CB_SHOWDROPDOWN = 0x014F
CB_GETDROPPEDSTATE = 0x0157
SB_PAGERIGHT = 3
SB_BOTTOM = 7
SB_TOP = 6
SB_LINEUP = 0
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

# RedrawWindow flags. The scroll measurement deliberately flushes the
# production invalidation through USER32 before recording a sample. This is
# synchronous message/update completion evidence; it is not a display refresh
# rate or an FPS measurement.
RDW_INVALIDATE = 0x0001
RDW_ERASE = 0x0004
RDW_ALLCHILDREN = 0x0080
RDW_UPDATENOW = 0x0100
RDW_ERASENOW = 0x0200

DEFAULT_SCROLL_SAMPLES = 12
MAX_SCROLL_SAMPLES = 32
HELP_TOPIC_SCAN_LIMIT = 32
EM_GETSEL = 0x00B0
EM_LINEFROMCHAR = 0x00C9
EM_GETFIRSTVISIBLELINE = 0x00CE

RUN_TIMEOUT_SECONDS = 90.0
WINDOW_TIMEOUT_SECONDS = 10.0


EnumChildProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

user32 = gui.user32
kernel32 = gui.kernel32
user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
user32.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
user32.RedrawWindow.argtypes = [wintypes.HWND, ctypes.c_void_p, ctypes.c_void_p, wintypes.UINT]
user32.RedrawWindow.restype = wintypes.BOOL
user32.UpdateWindow.argtypes = [wintypes.HWND]
user32.UpdateWindow.restype = wintypes.BOOL
user32.GetUpdateRect.argtypes = [wintypes.HWND, ctypes.c_void_p, wintypes.BOOL]
user32.GetUpdateRect.restype = wintypes.BOOL
user32.GetWindowTextLengthW.argtypes = [wintypes.HWND]
user32.GetWindowTextLengthW.restype = ctypes.c_int
user32.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.SendMessageW.restype = ctypes.c_ssize_t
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
user32.GetCursorPos.argtypes = [ctypes.POINTER(wintypes.POINT)]
user32.GetCursorPos.restype = wintypes.BOOL
user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
user32.SetCursorPos.restype = wintypes.BOOL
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


class SCROLLBARINFO(ctypes.Structure):
    _fields_ = [("cbSize", wintypes.DWORD), ("rcScrollBar", wintypes.RECT),
                ("dxyLineButton", ctypes.c_int), ("xyThumbTop", ctypes.c_int),
                ("xyThumbBottom", ctypes.c_int), ("reserved", ctypes.c_int),
                ("rgstate", wintypes.DWORD * 6)]


user32.GetScrollBarInfo.argtypes = [wintypes.HWND, wintypes.LONG, ctypes.POINTER(SCROLLBARINFO)]
user32.GetScrollBarInfo.restype = wintypes.BOOL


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


def window_text(hwnd: int) -> str:
    length = max(0, int(user32.GetWindowTextLengthW(hwnd)))
    if length == 0:
        # RichEdit controls do not consistently expose their buffer through
        # GetWindowTextLengthW across Msftedit versions.  WM_GETTEXT is still
        # a read-only query on the live child and keeps the fallback EDIT path
        # equivalent.
        length = max(0, int(user32.SendMessageW(hwnd, WM_GETTEXTLENGTH, 0, 0)))
    buffer = ctypes.create_unicode_buffer(length + 1)
    if length:
        copied = user32.SendMessageW(
            hwnd,
            WM_GETTEXT,
            len(buffer),
            ctypes.cast(buffer, ctypes.c_void_p).value,
        )
        if copied >= 0:
            return buffer.value
    user32.GetWindowTextW(hwnd, buffer, len(buffer))
    return buffer.value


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


def find_help_text_control(settings: int) -> int:
    """Find the runtime help editor without copying its source layout."""
    children = enumerate_direct_children(settings)
    rich_edit = [
        hwnd for hwnd in children
        if class_name(hwnd).lower() in {"richedit50w", "richedit20w"}
    ]
    if len(rich_edit) == 1:
        return rich_edit[0]
    # Msftedit.dll is optional.  The fallback EDIT control is distinguished
    # from the short settings fields by its runtime text length and geometry.
    fallback = [
        hwnd for hwnd in children
        if class_name(hwnd).lower() == "edit" and
        int(user32.GetWindowTextLengthW(hwnd)) > 400
    ]
    if len(fallback) == 1:
        return fallback[0]
    details = ", ".join(
        f"{hwnd_string(hwnd)}/{class_name(hwnd)}/{user32.GetWindowTextLengthW(hwnd)}"
        for hwnd in children
        if class_name(hwnd).lower() in {"richedit50w", "richedit20w", "edit"}
    )
    raise AssertionError(f"could not identify one runtime help text control: {details}")


def help_topic_controls(settings: int, ids: dict[str, int]) -> list[int]:
    """Discover contiguous topic buttons from the live dialog IDs."""
    found: list[int] = []
    for offset in range(HELP_TOPIC_SCAN_LIMIT):
        hwnd = int(user32.GetDlgItem(settings, ids["help_nav_base"] + offset) or 0)
        if not hwnd or not user32.IsWindow(hwnd):
            break
        if class_name(hwnd).lower() != "button":
            raise AssertionError(
                f"help topic ID {ids['help_nav_base'] + offset} is not a Button"
            )
        if not window_text(hwnd).strip():
            raise AssertionError(f"help topic ID {ids['help_nav_base'] + offset} is blank")
        found.append(hwnd)
    if len(found) < 2:
        raise AssertionError(f"expected at least two runtime help topic buttons, got {len(found)}")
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
    # Capture the production invalidation. A synthetic full invalidation/erase
    # can hide stale native-child pixels at the fixed header after page switches.
    flush_settings_frame(settings)
    time.sleep(0.2)
    ImageGrab.grab(window=settings).save(path)


def check_settings_hover(settings: int, ids: dict[str, int], case: Path) -> None:
    topics = help_topic_controls(settings, ids)
    controls = [direct_child_for_id(settings, ids["general_tab"]), topics[-1],
                direct_child_for_id(settings, ids["cancel"]),
                direct_child_for_id(settings, ids["save"])]
    original = wintypes.POINT()
    if not user32.GetCursorPos(ctypes.byref(original)):
        raise AssertionError("cannot preserve cursor for bounded hover check")
    neutral = wintypes.POINT(2, 2)
    user32.ClientToScreen(settings, ctypes.byref(neutral))
    user32.SetForegroundWindow(settings)
    try:
        for index, control in enumerate(controls):
            button_rect = wintypes.RECT()
            if not user32.GetWindowRect(control, ctypes.byref(button_rect)):
                raise AssertionError("hover button geometry unavailable")
            # Pillow's HWND capture is client-only. Use the same client space,
            # rather than subtracting the outer window (caption/frame) origin.
            crop = window_rect_in_parent(control, settings)
            # Native TrackMouseEvent retires a synthetic hover immediately if
            # the real cursor is elsewhere. Exercise actual enter/leave within
            # this owned dialog, without clicking, and restore the cursor below.
            user32.SetCursorPos(neutral.x, neutral.y)
            time.sleep(0.08)
            flush_settings_frame(settings)
            before = ImageGrab.grab(window=settings).crop(crop)
            user32.SetCursorPos((button_rect.left + button_rect.right) // 2,
                                (button_rect.top + button_rect.bottom) // 2)
            time.sleep(0.08)
            flush_settings_frame(settings)
            frame = ImageGrab.grab(window=settings)
            after = frame.crop(crop)
            if ImageChops.difference(before.convert("RGB"), after.convert("RGB")).getbbox() is None:
                raise AssertionError(f"missing painted hover feedback for {window_text(control)}")
            frame.save(case / f"settings-hover-{index}.png")
            user32.SetCursorPos(neutral.x, neutral.y)
            time.sleep(0.08)
            flush_settings_frame(settings)
            retired = ImageGrab.grab(window=settings).crop(crop)
            if ImageChops.difference(after.convert("RGB"), retired.convert("RGB")).getbbox() is None:
                raise AssertionError(f"hover did not retire for {window_text(control)}")
    finally:
        user32.SetCursorPos(original.x, original.y)
    print("[PASS] native navigation/topic/Cancel/Save hover paints and retires")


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


def check_fixed_button_paint(settings: int, ids: dict[str, int], case: Path) -> None:
    """Catch native sibling fragments after the real resize/reflow sequence."""
    flush_settings_frame(settings)
    image = ImageGrab.grab(window=settings).convert("RGB")
    image.save(case / "settings-resize-paint.png")
    for name in ("general_tab", "viewing_tab", "editing_tab", "files_tab",
                 "shortcuts_tab", "help_tab", "cancel", "save"):
        rect = window_rect_in_parent(direct_child_for_id(settings, ids[name]), settings)
        center = (rect[1] + rect[3]) // 2
        band = image.crop((max(0, rect[0] + 8), max(0, center - 2),
                           min(image.width, rect[2] - 4), min(image.height, center + 3)))
        ink = sum(1 for pixel in band.getdata()
                  if (min(pixel) > 235 if name == "save" else max(pixel) < 180))
        if ink < 3:
            sibling = user32.GetWindow(settings, 5)  # GW_CHILD, top of Z order
            while sibling:
                if user32.IsWindowVisible(sibling):
                    print(f"[PAINT] {hwnd_string(sibling)} {class_name(sibling)} "
                          f"id={user32.GetDlgCtrlID(sibling)} "
                          f"rect={window_rect_in_parent(sibling, settings)}")
                sibling = user32.GetWindow(sibling, 2)  # GW_HWNDNEXT
            raise AssertionError(f"resize obscured the painted fixed button {name}")
    print("[PASS] resized navigation and footer captions remain visibly painted")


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


def flush_settings_frame(settings: int, children: tuple[int, ...] = ()) -> float:
    """Force the real Settings paint path and return synchronous flush time.

    The returned interval starts after a caller has sent a production input
    message and ends after USER32 has synchronously processed invalidated
    parent/child paints.  It deliberately does not claim to measure monitor
    presentation, compositor cadence, or user-visible FPS.
    """
    started = time.perf_counter_ns()
    # The production scroll handlers already invalidate only their dirty
    # content rectangle.  Do not invalidate/erase the whole dialog here: that
    # synthetic work would dominate the timing and hide a before/after change.
    flags = RDW_ALLCHILDREN | RDW_UPDATENOW
    if not user32.RedrawWindow(settings, None, None, flags):
        raise AssertionError(f"RedrawWindow failed for {hwnd_string(settings)}")
    # RedrawWindow with RDW_UPDATENOW flushes the parent and all descendants,
    # while UpdateWindow makes the completion intent explicit for the native
    # help editor and gives us a stable boundary for the timing sample.
    user32.UpdateWindow(settings)
    for child in children:
        if child and user32.IsWindow(child):
            user32.UpdateWindow(child)
    if user32.GetUpdateRect(settings, None, False):
        raise AssertionError("Settings still has a pending update after synchronous paint flush")
    elapsed_ms = (time.perf_counter_ns() - started) / 1_000_000.0
    if elapsed_ms < 0.0:
        raise AssertionError("negative Settings paint interval")
    return elapsed_ms


def percentile_ms(samples: list[float], percentile: float) -> float:
    if not samples:
        raise AssertionError("missing scroll timing samples")
    ordered = sorted(samples)
    rank = max(0, min(len(ordered) - 1, int((percentile / 100.0) * len(ordered) + 0.999999) - 1))
    return ordered[rank]


def check_visible_scrollbar(settings: int, artifact_root: Path) -> None:
    bar = SCROLLBARINFO()
    bar.cbSize = ctypes.sizeof(bar)
    if not user32.GetScrollBarInfo(settings, -5, ctypes.byref(bar)) or bar.rgstate[0] & 0x8000:
        raise AssertionError("overflowing Settings has no visible native vertical scrollbar")
    parent = wintypes.RECT()
    user32.GetWindowRect(settings, ctypes.byref(parent))
    flush_settings_frame(settings)
    # The external scrollbar is nonclient; Pillow's HWND mode omits it.
    # Capture only this owned window's screen rectangle after normal painting.
    user32.SetForegroundWindow(settings)
    time.sleep(0.08)
    image = ImageGrab.grab(bbox=(parent.left, parent.top, parent.right, parent.bottom),
                           all_screens=True).convert("RGB")
    image.save(artifact_root / "settings-visible-scrollbar.png")
    left = bar.rcScrollBar.left - parent.left
    right = bar.rcScrollBar.right - parent.left
    y = bar.rcScrollBar.top - parent.top + (bar.xyThumbTop + bar.xyThumbBottom) // 2
    if not (0 <= left < right <= image.width and 0 <= y < image.height):
        raise AssertionError("native scrollbar thumb geometry lies outside captured window")
    row = [image.getpixel((x, y)) for x in range(left, right)]
    dark = sum(1 for pixel in row if max(pixel) < 205)
    if bar.xyThumbBottom <= bar.xyThumbTop or dark < max(2, len(row) // 3):
        raise AssertionError("Settings scrollbar thumb is too faint or narrow to see")
    print(f"[PASS] visible native scrollbar: thumb width ink={dark}/{len(row)}")


def wheel_wparam(delta: int) -> int:
    return (delta & 0xFFFF) << 16


def send_scroll_sample(settings: int, message: int, wparam: int,
                       help_text: int = 0) -> float:
    # SendMessageTimeout executes the production WndProc on the Settings UI
    # thread.  A direct state/geometry helper would not exercise this path.
    started = time.perf_counter_ns()
    send_message_timeout(settings, message, wparam, 0, 3000)
    flush_settings_frame(settings, (help_text,) if help_text else ())
    return (time.perf_counter_ns() - started) / 1_000_000.0


def run_scroll_measurement(settings: int, artifact_root: Path, process, deadline: float,
                           sample_count: int = DEFAULT_SCROLL_SAMPLES) -> dict[str, object]:
    """Measure bounded production Settings scroll messages and paint flushes."""
    sample_count = max(3, min(MAX_SCROLL_SAMPLES, int(sample_count)))
    info = scroll_info(settings, SB_VERT)
    estimated_maximum = max(0, int(info.nMax - max(1, int(info.nPage)) + 1))
    # Ask the production handler for its actual clamped bottom position.  This
    # avoids turning the last sample into a no-op when a platform reports a
    # slightly different SCROLLINFO page convention.
    send_message_timeout(settings, WM_VSCROLL, SB_BOTTOM, 0, 3000)
    flush_settings_frame(settings)
    maximum = int(scroll_info(settings, SB_VERT).nPos)
    send_message_timeout(settings, WM_VSCROLL, SB_TOP, 0, 3000)
    flush_settings_frame(settings)
    if maximum <= 0:
        raise AssertionError(
            "bounded Settings scroll measurement has no vertical range at the controlled size"
        )
    check_visible_scrollbar(settings, artifact_root)

    channels: dict[str, list[float]] = {"WM_VSCROLL": [], "WM_MOUSEWHEEL": []}
    positions: dict[str, list[tuple[int, int]]] = {"WM_VSCROLL": [], "WM_MOUSEWHEEL": []}
    # Start each channel at the same production scroll position.  A line/page
    # command is intentionally sent through the window message route; the
    # resulting position is observed only to prove that a real scroll occurred.
    send_message_timeout(settings, WM_VSCROLL, SB_TOP, 0, 3000)
    flush_settings_frame(settings)
    direction_down = True
    for _ in range(sample_count):
        if time.monotonic() >= deadline:
            raise AssertionError("Settings scroll measurement exceeded suite timeout")
        before = int(scroll_info(settings, SB_VERT).nPos)
        if direction_down and before >= maximum:
            direction_down = False
        elif not direction_down and before <= 0:
            direction_down = True
        command = SB_LINEDOWN if direction_down else SB_LINEUP
        channels["WM_VSCROLL"].append(send_scroll_sample(settings, WM_VSCROLL, command))
        after = int(scroll_info(settings, SB_VERT).nPos)
        positions["WM_VSCROLL"].append((before, after))
        if after == before:
            raise AssertionError(f"WM_VSCROLL sample did not move content at {before}")
        if process.poll() is not None:
            raise AssertionError(
                f"Qiewer exited during WM_VSCROLL measurement: {process.returncode}"
            )

    send_message_timeout(settings, WM_VSCROLL, SB_TOP, 0, 3000)
    flush_settings_frame(settings)
    direction_down = True
    for _ in range(sample_count):
        if time.monotonic() >= deadline:
            raise AssertionError("Settings wheel measurement exceeded suite timeout")
        before = int(scroll_info(settings, SB_VERT).nPos)
        if direction_down and before >= maximum:
            direction_down = False
        elif not direction_down and before <= 0:
            direction_down = True
        delta = -120 if direction_down else 120
        channels["WM_MOUSEWHEEL"].append(
            send_scroll_sample(settings, WM_MOUSEWHEEL, wheel_wparam(delta))
        )
        after = int(scroll_info(settings, SB_VERT).nPos)
        positions["WM_MOUSEWHEEL"].append((before, after))
        if after == before:
            raise AssertionError(f"WM_MOUSEWHEEL sample did not move content at {before}")
        if process.poll() is not None:
            raise AssertionError(
                f"Qiewer exited during WM_MOUSEWHEEL measurement: {process.returncode}"
            )

    report: dict[str, object] = {
        "sample_count": sample_count,
        "vertical_range": maximum,
        "scrollinfo_estimated_range": estimated_maximum,
        "completion_boundary": (
            "SendMessageTimeout production WM_* handler -> "
            "RedrawWindow(RDW_UPDATENOW|RDW_ALLCHILDREN) + UpdateWindow"
        ),
        "not_display_refresh_rate": True,
        "moved_samples": {name: len(values) for name, values in positions.items()},
        "positions": {name: values for name, values in positions.items()},
        "channels": {},
    }
    for name, samples in channels.items():
        values = {
            "samples_ms": [round(value, 4) for value in samples],
            "p50_ms": round(percentile_ms(samples, 50.0), 4),
            "p95_ms": round(percentile_ms(samples, 95.0), 4),
            "total_ms": round(sum(samples), 4),
        }
        report["channels"][name] = values  # type: ignore[index]
        print(
            f"[SCROLL] {name} samples={len(samples)} "
            f"moved={len(positions[name])} "
            f"p50={values['p50_ms']:.3f}ms p95={values['p95_ms']:.3f}ms "
            f"total={values['total_ms']:.3f}ms "
            "(message→synchronous paint flush; not display FPS)"
        )
    output = artifact_root / "settings-scroll-measure.json"
    output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"[PASS] bounded Settings scroll timing report: {output.relative_to(PROJECT_DIR)}")
    # Restore top through the same production path so subsequent layout checks
    # start from a known state and do not depend on test ordering.
    send_message_timeout(settings, WM_VSCROLL, SB_TOP, 0, 3000)
    flush_settings_frame(settings)
    return report


def help_heading_positions(help_text: int, topics: list[int]) -> list[tuple[str, int]]:
    """Return live topic labels and their runtime body offsets."""
    text = window_text(help_text)
    if len(text) < 400:
        raise AssertionError(f"runtime help body is unexpectedly short ({len(text)} chars)")
    positions: list[tuple[str, int]] = []
    search_from = 0
    for topic in topics:
        label = window_text(topic).strip()
        if not label:
            raise AssertionError("runtime Help topic has no label")
        # WM_GETTEXT retains the native text order and is sufficient for
        # ordering checks.  RichEdit's private EM_FINDTEXTW ABI varies between
        # Msftedit builds, so the harness avoids sending that undocumented
        # pointer-bearing query to the production child.
        position = text.find(label, search_from)
        if position < 0:
            raise AssertionError(f"help topic {label!r} is missing from runtime body")
        positions.append((label, position))
        search_from = position + len(label)
    return positions


def help_selection(help_text: int) -> tuple[int, int]:
    start = ctypes.c_long()
    end = ctypes.c_long()
    send_message_timeout(
        help_text,
        EM_GETSEL,
        ctypes.addressof(start),
        ctypes.addressof(end),
        1200,
    )
    return int(start.value), int(end.value)


def body_ink_ratio(settings: int, body_rect: tuple[int, int, int, int]) -> float:
    """Estimate painted body text from a post-flush screenshot.

    This is a lightweight visual sanity check: the body region must contain
    actual dark text pixels after the production paint flush.  It is not an OCR
    or pixel-baseline contract and does not make monitor/compositor claims.
    """
    image = ImageGrab.grab(window=settings).convert("RGB")
    left, top, right, bottom = body_rect
    left = max(0, min(image.width, left))
    top = max(0, min(image.height, top))
    right = max(left + 1, min(image.width, right))
    bottom = max(top + 1, min(image.height, bottom))
    crop = image.crop((left, top, right, bottom))
    pixels = list(crop.getdata())
    if not pixels:
        return 0.0
    ink = sum(1 for red, green, blue in pixels if max(red, green, blue) < 220)
    return ink / float(len(pixels))


def check_help_layout_and_navigation(settings: int, ids: dict[str, int], process,
                                     deadline: float) -> dict[str, object]:
    """Exercise the live Help page geometry, topic jumps, and paint path."""
    help_tab = direct_child_for_id(settings, ids["help_tab"])
    post_settings_button(settings, ids["help_tab"], help_tab, process, deadline)
    wait_until(
        lambda: bool(user32.IsWindowVisible(help_tab)),
        "Help tab visibility",
        timeout=4.0,
        process=process,
        deadline=deadline,
    )
    send_message_timeout(settings, WM_VSCROLL, SB_TOP, 0, 3000)
    help_text = find_help_text_control(settings)
    topics = help_topic_controls(settings, ids)
    if not user32.IsWindowVisible(help_text):
        raise AssertionError("runtime help body is hidden on the Help page")

    # Flush before taking geometry or pixels.  The body rect is the live child
    # window, so the ratio reflects the current reflow rather than source
    # constants or an inferred card width.
    flush_settings_frame(settings, (help_text,))
    client = client_rect(settings)
    body = window_rect_in_parent(help_text, settings)
    topic_rects = [window_rect_in_parent(topic, settings) for topic in topics]
    dpi = int(_get_dpi_for_window(settings) or 96) if _get_dpi_for_window else 96
    content_top = max(1, round(12 * dpi / 96))
    footer_top = max(content_top + round(80 * dpi / 96), client[3] - round(58 * dpi / 96))
    content_left = min(rect[0] for rect in topic_rects)
    content_width = max(1, client[2] - body[0])
    content_height = max(1, footer_top - content_top)
    body_width = max(0, body[2] - body[0])
    body_height = max(0, body[3] - body[1])
    body_area_share = (body_width * body_height) / float(content_width * content_height)
    body_width_share = body_width / float(content_width)
    body_height_share = body_height / float(content_height)

    # Topic rows are measured from their actual HWNDs.  They must fit in the
    # fixed navigation area, have a useful paint height, and avoid excessive
    # gaps that would steal body space on shorter windows.
    for index, rect in enumerate(topic_rects):
        if not user32.IsWindowVisible(topics[index]):
            raise AssertionError(f"Help topic row {index} is hidden")
        if rect[0] < 0 or rect[1] < 0 or rect[2] > client[2] or rect[3] > footer_top:
            raise AssertionError(f"Help topic row {index} leaves fixed navigation viewport: {rect}")
        if rect[2] <= rect[0] or rect[3] <= rect[1]:
            raise AssertionError(f"Help topic row {index} has no paint area: {rect}")
    rows = sorted({rect[1] for rect in topic_rects})
    row_bottoms = [max(rect[3] for rect in topic_rects if rect[1] == top) for top in rows]
    strides = [rows[i + 1] - rows[i] for i in range(len(rows) - 1)]
    gaps = [rows[i + 1] - row_bottoms[i] for i in range(len(rows) - 1)]
    row_heights = [bottom - top for top, bottom in zip(rows, row_bottoms)]
    row_span = max(1, row_bottoms[-1] - rows[0])
    row_fill = sum(row_heights) / float(row_span)
    max_stride = max(strides, default=0)
    max_gap = max(gaps, default=0)
    compact_stride_limit = max(1, round(48 * dpi / 96))
    compact_gap_limit = max(1, round(16 * dpi / 96))
    if max_stride > compact_stride_limit or max_gap > compact_gap_limit or row_fill < 0.65:
        raise AssertionError(
            "Help topic rows are not compact enough: "
            f"max_stride={max_stride} max_gap={max_gap} row_fill={row_fill:.3f}"
        )

    # The body must own a substantial part of the measured content viewport;
    # this detects an oversized topic rail while tolerating DPI/reflow changes.
    if body_width_share < 0.60 or body_height_share < 0.55 or body_area_share < 0.50:
        raise AssertionError(
            "Help body viewport is too small: "
            f"width_share={body_width_share:.3f} height_share={body_height_share:.3f} "
            f"area_share={body_area_share:.3f} client={client} body={body} "
            f"content_left={content_left} footer_top={footer_top}"
        )
    ink_ratio = body_ink_ratio(settings, body)
    if ink_ratio < 0.002:
        raise AssertionError(f"Help body did not paint readable text pixels (ink_ratio={ink_ratio:.5f})")

    positions = help_heading_positions(help_text, topics)
    first_lines: list[int] = []
    previous_selection = -1
    for index, (label, character) in enumerate(positions):
        topic = topics[index]
        post_settings_button(settings, ids["help_nav_base"] + index, topic, process, deadline)
        flush_settings_frame(settings, (help_text,))
        first_line = int(send_message_timeout(help_text, EM_GETFIRSTVISIBLELINE, 0, 0, 1200))
        target_line = int(send_message_timeout(help_text, EM_LINEFROMCHAR, character, 0, 1200))
        selected_start, selected_end = help_selection(help_text)
        print(
            f"[HELP] topic={label!r} target_line={target_line} first_line={first_line} "
            f"selection=({selected_start},{selected_end})"
        )
        # The production jump selects the chosen heading after scrolling.  The
        # exact first visible line is clamped by RichEdit at document ends and
        # is reported for evidence, while the selection/order check remains
        # stable across RichEdit line-wrap differences.
        if selected_end < selected_start or selected_start <= previous_selection:
            raise AssertionError(
                f"Help topic switch {label!r} did not reveal its heading: "
                f"body_order_char={character} selection=({selected_start},{selected_end}) "
                f"previous_selection={previous_selection}"
            )
        previous_selection = selected_start
        first_lines.append(first_line)

    if len(set(first_lines)) < 2:
        raise AssertionError("Help topic buttons all landed on one body position")
    metrics: dict[str, object] = {
        "topic_count": len(topics),
        "topic_row_count": len(rows),
        "topic_labels": [window_text(topic).strip() for topic in topics],
        "topic_max_stride_px": max_stride,
        "topic_max_gap_px": max_gap,
        "topic_row_fill": round(row_fill, 4),
        "body_width_share": round(body_width_share, 4),
        "body_height_share": round(body_height_share, 4),
        "body_area_share": round(body_area_share, 4),
        "body_ink_ratio": round(ink_ratio, 5),
        "switch_first_visible_lines": first_lines,
    }
    print(
        f"[PASS] Help layout body={body_width_share:.1%}w/{body_height_share:.1%}h "
        f"{body_area_share:.1%} area, topic_rows={len(rows)} "
        f"stride≤{max_stride}px gap≤{max_gap}px fill={row_fill:.1%}, "
        f"painted_ink={ink_ratio:.2%}; topic jumps={first_lines}"
    )
    return metrics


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
        if cls == "static" and not window_text(hwnd) and rect[1] == 0 and rect[3] <= content_top:
            continue  # opaque, fixed content-header backdrop
        considered += 1
        fully_outside = (
            rect[2] <= content_left
            or rect[0] >= client[2]
            or rect[3] <= content_top
            or rect[1] >= footer_top
        )
        if fully_outside or rect[1] < content_top or rect[3] > footer_top:
            violations.append((hwnd, cls, rect))
    if violations:
        details = ", ".join(
            f"{hwnd_string(hwnd)}/{cls}={rect}" for hwnd, cls, rect in violations[:4]
        )
        raise AssertionError(f"visible native content crosses the fixed viewport: {details}")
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


def run(exe: Path, artifact_root: Path,
        scroll_sample_count: int = DEFAULT_SCROLL_SAMPLES,
        measurement_only: bool = False) -> int:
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
            if measurement_only:
                # Keep the before/after measurement path independent from
                # layout assertions.  The same production size/message/paint
                # sequence is used by the normal full run below.
                viewing_tab = direct_child_for_id(settings, ids["viewing_tab"])
                post_settings_button(settings, ids["viewing_tab"], viewing_tab, process, deadline)
                resize_settings(settings, 300, 360, process, deadline)
                run_scroll_measurement(
                    settings, case, process, deadline, sample_count=scroll_sample_count
                )
                print("PASS: bounded PR66 Settings scroll measurement-only run")
                return 0
            help_metrics = check_help_layout_and_navigation(settings, ids, process, deadline)
            check_no_visible_content_outside_viewport(settings, ids)
            (case / "settings-help-layout.json").write_text(
                json.dumps(help_metrics, ensure_ascii=False, indent=2) + "\n",
                encoding="utf-8",
            )
            capture_settings(settings, case / "settings-navigation.png")
            topics = help_topic_controls(settings, ids)
            ocr_topic_index = next(index for index, topic in enumerate(topics)
                                   if window_text(topic).strip() == "OCR")
            post_settings_button(settings, ids["help_nav_base"] + ocr_topic_index,
                                 topics[ocr_topic_index], process, deadline)
            capture_settings(settings, case / "settings-help-ocr.png")
            check_settings_hover(settings, ids, case)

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
            check_fixed_button_paint(settings, ids, case)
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

            # Measure the same bounded production message sequence on every
            # before/after candidate.  The artifact contains raw samples and
            # p50/p95/total for both input routes, plus the exact paint-flush
            # boundary used to obtain them.
            _scroll_report = run_scroll_measurement(
                settings, case, process, deadline, sample_count=scroll_sample_count
            )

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
    if len(sys.argv) < 3:
        print(
            "usage: test_pr66_settings_gui.py <Qiewer.exe> <project-artifact-directory> "
            "[--scroll-cycles N] [--measurement-only]"
        )
        return 2
    try:
        sample_count = DEFAULT_SCROLL_SAMPLES
        measurement_only = False
        index = 3
        while index < len(sys.argv):
            option = sys.argv[index]
            if option == "--measurement-only":
                measurement_only = True
                index += 1
                continue
            if option == "--scroll-cycles" and index + 1 < len(sys.argv):
                sample_count = int(sys.argv[index + 1])
                if sample_count < 3 or sample_count > MAX_SCROLL_SAMPLES:
                    raise ValueError(
                        f"--scroll-cycles must be between 3 and {MAX_SCROLL_SAMPLES}"
                    )
                index += 2
                continue
            raise ValueError(f"unknown argument: {option}")
        return run(
            Path(sys.argv[1]), Path(sys.argv[2]), sample_count,
            measurement_only=measurement_only,
        )
    except (AssertionError, OSError, ValueError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
