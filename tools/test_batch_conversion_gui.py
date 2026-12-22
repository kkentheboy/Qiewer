"""Bounded production batch-dialog regression; never registers a Shell extension."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
from contextlib import contextmanager
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

from local_test_corpus import desktop_sample, resolve_local_test_input

ROOT = Path(__file__).resolve().parents[1]
user = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
Callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user.EnumWindows.argtypes = [Callback, wintypes.LPARAM]
user.EnumChildWindows.argtypes = [wintypes.HWND, Callback, wintypes.LPARAM]
user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user.GetWindowThreadProcessId.restype = wintypes.DWORD
user.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
user.GetDlgItem.restype = wintypes.HWND
user.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user.SetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPCWSTR]
user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user.SendMessageTimeoutW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM,
    wintypes.LPARAM, wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t)]
user.MoveWindow.argtypes = [wintypes.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wintypes.BOOL]
user.IsWindowEnabled.argtypes = [wintypes.HWND]
user.IsWindowVisible.argtypes = [wintypes.HWND]
user.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
user.GetDpiForWindow.argtypes = [wintypes.HWND]
user.GetDpiForWindow.restype = wintypes.UINT
user.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user.ClientToScreen.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
user.IsWindow.argtypes = [wintypes.HWND]
user.IsWindow.restype = wintypes.BOOL
user.GetForegroundWindow.restype = wintypes.HWND
user.SetForegroundWindow.argtypes = [wintypes.HWND]
user.SetForegroundWindow.restype = wintypes.BOOL
user.BringWindowToTop.argtypes = [wintypes.HWND]
user.BringWindowToTop.restype = wintypes.BOOL
user.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
    ctypes.c_int, ctypes.c_int, wintypes.UINT]
user.WindowFromPoint.argtypes = [wintypes.POINT]
user.WindowFromPoint.restype = wintypes.HWND
user.GetAncestor.argtypes = [wintypes.HWND, wintypes.UINT]
user.GetAncestor.restype = wintypes.HWND
user.AttachThreadInput.argtypes = [wintypes.DWORD, wintypes.DWORD, wintypes.BOOL]
user.AttachThreadInput.restype = wintypes.BOOL
user.GetUpdateRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT), wintypes.BOOL]
user.GetUpdateRect.restype = wintypes.BOOL
user.PeekMessageW.argtypes = [ctypes.POINTER(wintypes.MSG), wintypes.HWND,
    wintypes.UINT, wintypes.UINT, wintypes.UINT]
user.OpenInputDesktop.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
user.OpenInputDesktop.restype = wintypes.HANDLE
user.SetThreadDesktop.argtypes = [wintypes.HANDLE]
user.SetThreadDesktop.restype = wintypes.BOOL
user.CloseDesktop.argtypes = [wintypes.HANDLE]
user.CloseDesktop.restype = wintypes.BOOL
user.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
user.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
user.RedrawWindow.argtypes = [wintypes.HWND, ctypes.c_void_p, wintypes.HRGN, wintypes.UINT]
kernel32.GetCurrentThreadId.restype = wintypes.DWORD

DESKTOP_READOBJECTS = 0x0001
DESKTOP_WRITEOBJECTS = 0x0080
_capture_desktop = None


def send(hwnd, message, wparam=0, lparam=0):
    value = ctypes.c_size_t()
    if not user.SendMessageTimeoutW(hwnd, message, wparam, lparam, 2, 5000, ctypes.byref(value)):
        raise AssertionError(f"window message {message:#x} timed out")
    return value.value


def text(hwnd):
    value = ctypes.create_unicode_buffer(4096)
    user.GetWindowTextW(hwnd, value, len(value))
    return value.value


def set_text(hwnd, value):
    # SetWindowTextW does not send WM_SETTEXT to controls in another process.
    # WM_SETTEXT is a system message, so Windows marshals this buffer safely.
    buffer = ctypes.create_unicode_buffer(value)
    assert send(hwnd, 0x000C, 0, ctypes.addressof(buffer))


def bind_input_desktop():
    """Bind this test thread to the interactive desktop used by its target HWND."""
    global _capture_desktop
    desktop = user.OpenInputDesktop(0, False, DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS)
    if not desktop:
        raise OSError(ctypes.get_last_error(), "OpenInputDesktop failed")
    if not user.SetThreadDesktop(desktop):
        error = ctypes.get_last_error()
        user.CloseDesktop(desktop)
        raise OSError(error, "SetThreadDesktop failed")
    # Keep the handle alive until this short-lived test process exits; closing
    # a desktop handle while the thread is using it is unsafe.
    _capture_desktop = desktop


def focus_capture_target(hwnd):
    """Raise the owned dialog; capture separately verifies crop ownership."""
    assert hwnd and user.IsWindow(hwnd), "capture target HWND is no longer valid"
    # AttachThreadInput requires a message queue on both participating threads.
    # This harness otherwise only sends cross-process messages and may have none.
    pending = wintypes.MSG()
    user.PeekMessageW(ctypes.byref(pending), None, 0, 0, 0)
    current_thread = kernel32.GetCurrentThreadId()
    target_thread = user.GetWindowThreadProcessId(hwnd, None)
    foreground = user.GetForegroundWindow()
    foreground_thread = user.GetWindowThreadProcessId(foreground, None) if foreground else 0
    attached = []
    try:
        for thread in (foreground_thread, target_thread):
            if thread and thread != current_thread and thread not in attached:
                if user.AttachThreadInput(current_thread, thread, True):
                    attached.append(thread)
        user.BringWindowToTop(hwnd)
        user.SetWindowPos(hwnd, -1, 0, 0, 0, 0, 0x43)
        user.SetForegroundWindow(hwnd)
    finally:
        for thread in reversed(attached):
            user.AttachThreadInput(current_thread, thread, False)
    # Foreground activation can be refused while the user interacts with
    # another application. The owned window is topmost, and the capture path
    # still rejects every crop that is outside it or occluded by another HWND.
    time.sleep(0.05)


def wait(process, condition, explanation, timeout=45):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AssertionError(f"process exited {process.returncode}: {explanation}")
        value = condition()
        if value:
            return value
        time.sleep(0.05)
    raise AssertionError(f"timeout: {explanation}")


def windows(pid, class_name="QiewerBatchConversionDialog"):
    result = []
    @Callback
    def visit(hwnd, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        name = ctypes.create_unicode_buffer(128)
        user.GetClassNameW(hwnd, name, len(name))
        if owner.value == pid and name.value == class_name and user.IsWindowVisible(hwnd):
            result.append(hwnd)
        return True
    user.EnumWindows(visit, 0)
    return result


@contextmanager
def dialog(exe, arguments, run, env_overrides=None):
    if _capture_desktop is None:
        bind_input_desktop()
    env = os.environ.copy()
    env.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_VERBOSE_DIAGNOSTICS="1",
        QIEWER_CONTROLLED_GUI_TEST_ROOT=str(run),
        TEMP=str(run), TMP=str(run))
    if env_overrides:
        env.update({key: str(value) for key, value in env_overrides.items()})
    process = subprocess.Popen([str(exe), *map(str, arguments)], env=env)
    hwnd = 0
    try:
        hwnd = wait(process, lambda: next(iter(windows(process.pid)), 0), "batch window")
        focus_capture_target(hwnd)
        yield process, hwnd
    finally:
        if process.poll() is None:
            if hwnd:
                user.PostMessageW(hwnd, 0x10, 0, 0)
            try:
                process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                process.kill()  # Only the test-created process, never user instances.
                process.wait(timeout=5)


def control(hwnd, ident):
    result = user.GetDlgItem(hwnd, ident)
    assert result, f"missing control {ident}"
    return result


def bounds(hwnd):
    rect = wintypes.RECT()
    assert user.GetWindowRect(hwnd, ctypes.byref(rect))
    return rect


def resize_to_minimum_client_width(hwnd):
    window = bounds(hwnd)
    client = wintypes.RECT()
    assert user.GetClientRect(hwnd, ctypes.byref(client))
    frame_width = window.right - window.left - (client.right - client.left)
    dpi = user.GetDpiForWindow(hwnd) or 96
    width = 820 * dpi // 96 + frame_width
    assert user.MoveWindow(hwnd, window.left, window.top, width,
                           window.bottom - window.top, True)


def check_layout(hwnd, empty=False):
    fields = [bounds(control(hwnd, ident)) for ident in (6201, 6202, 6203, 6217)]
    assert all(left.right < right.left for left, right in zip(fields, fields[1:]))
    dpi = user.GetDpiForWindow(hwnd) or 96
    numeric_height = (28 * dpi + 48) // 96
    assert all(field.bottom - field.top == numeric_height for field in fields[1:]), (
        "quality, longest edge and size limit must share the same 28-DIP input height")
    output = bounds(control(hwnd, 6204))
    notice = bounds(control(hwnd, 6216))
    assert max(field.bottom for field in fields) < output.top
    assert output.bottom < notice.top

    actions = [bounds(control(hwnd, ident)) for ident in (6206, 6207, 6208)]
    table = control(hwnd, 6209)
    table_bounds = bounds(table)
    assert all(notice.bottom < action.top and action.bottom < table_bounds.top for action in actions)
    assert all(left.right < right.left for left, right in zip(actions, actions[1:]))
    header = send(table, 0x101F)  # LVM_GETHEADER
    assert send(header, 0x1200) == 9, "all nine task columns must remain visible in the header"
    client = wintypes.RECT()
    assert user.GetClientRect(table, ctypes.byref(client))
    column_widths = [send(table, 0x101D, index) for index in range(9)]  # LVM_GETCOLUMNWIDTH
    assert sum(column_widths) <= client.right - client.left, (
        "operation column must remain inside the list view at its minimum width")
    summary = bounds(control(hwnd, 6211))
    start = bounds(control(hwnd, 1))
    progress = bounds(control(hwnd, 6210))
    assert table_bounds.bottom < summary.top and summary.bottom < start.top
    assert summary.bottom - summary.top >= (36 * dpi + 48) // 96, (
        "task summary must reserve two text lines at minimum width")
    assert progress.right < bounds(control(hwnd, 2)).left < start.left
    if empty:
        labels = []
        @Callback
        def find_empty(child, _):
            if text(child).startswith("还没有图片"):
                labels.append(child)
            return True
        user.EnumChildWindows(hwnd, find_empty, 0)
        assert len(labels) == 1 and bounds(labels[0]).top >= bounds(header).bottom, "empty state covers table header"
    combo = control(hwnd, 6201)
    send(combo, 0x14F, 1)  # CB_SHOWDROPDOWN, real native dropdown.
    assert send(combo, 0x157), "format dropdown failed to open"
    dropdown = wintypes.RECT()
    assert send(combo, 0x152, 0, ctypes.addressof(dropdown))  # CB_GETDROPPEDCONTROLRECT
    assert dropdown.bottom - dropdown.top > bounds(combo).bottom - bounds(combo).top + 30
    send(combo, 0x14F, 0)


def command(hwnd, ident):
    send(hwnd, 0x111, ident, control(hwnd, ident))


def set_format(hwnd, index):
    combo = control(hwnd, 6201)
    send(combo, 0x14E, index)  # CB_SETCURSEL
    send(hwnd, 0x111, 6201 | (1 << 16), combo)


def finished(process, hwnd, expected):
    wait(process, lambda: expected in text(control(hwnd, 6211)) and
        user.IsWindowEnabled(control(hwnd, 1)) and
        "正在后台处理" not in text(control(hwnd, 6211)) and
        "正在取消剩余" not in text(control(hwnd, 6211)), expected)


def wait_exit(process, explanation, timeout=45):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            return
        time.sleep(0.05)
    raise AssertionError(f"timeout: {explanation}")


def capture(hwnd, path):
    if os.environ.get("QIEWER_BATCH_SCREENSHOTS") == "1":
        from PIL import ImageGrab
        focus_capture_target(hwnd)
        user.RedrawWindow(hwnd, None, None, 0x181)
        time.sleep(0.1)
        ImageGrab.grab(window=hwnd).save(path)


def grab_window_region(hwnd, screen_bbox):
    """Capture only the visible region owned by the test HWND."""
    from PIL import ImageGrab
    window_rect = bounds(hwnd)
    left, top, right, bottom = screen_bbox
    # HWND/PrintWindow capture can restore a maximized window and forces a
    # repaint, invalidating both the geometry and the partial-paint evidence.
    # Sample the presented pixels only after proving the crop is wholly inside
    # this owned window and its children.
    if not (window_rect.left <= left < right <= window_rect.right and
            window_rect.top <= top < bottom <= window_rect.bottom):
        raise AssertionError(
            f"capture region escaped test HWND: bbox={screen_bbox}, "
            f"window={(window_rect.left, window_rect.top, window_rect.right, window_rect.bottom)}")
    for x in (left, (left + right) // 2, right - 1):
        for y in (top, (top + bottom) // 2, bottom - 1):
            hit = user.WindowFromPoint(wintypes.POINT(x, y))
            assert hit and user.GetAncestor(hit, 2) == hwnd, "capture region is occluded"
    return ImageGrab.grab(bbox=screen_bbox, all_screens=True)


def check_row_repaint(hwnd, count, run):
    """Inspect presented pixels after native hover/selection invalidations.

    Do not call RedrawWindow or PrintWindow before sampling: a full repaint
    hides the partial-paint regression that previously erased task rows.
    """
    # Activation can settle a newly created dialog's initial placement. Do it
    # before deriving geometry, never inside the pixel capture itself.
    focus_capture_target(hwnd)
    table = control(hwnd, 6209)
    header = send(table, 0x101F)
    # ShowWindow/WM_DPICHANGED can finish layout after the initiating call
    # returns. Settle geometry before deriving pixel crops, without repainting.
    stable = 0
    previous = None
    for _ in range(40):
        geometry = tuple((r.left, r.top, r.right, r.bottom)
                         for r in (bounds(hwnd), bounds(table), bounds(header)))
        if geometry == previous:
            stable += 1
            if stable >= 5:
                break
        else:
            stable = 0
            previous = geometry
        time.sleep(0.05)
    assert stable >= 5, "task layout did not settle"
    dpi = user.GetDpiForWindow(hwnd) or 96
    row_height = 64 * dpi // 96
    first_width = send(table, 0x101D, 0)  # LVM_GETCOLUMNWIDTH
    # A small window may show a clipped third row. Exercise fully visible rows
    # so native EnsureVisible does not scroll mid-click and change the indices.
    count = min(count, send(table, 0x1028),  # LVM_GETCOUNTPERPAGE.
                send(table, 0x1004) - send(table, 0x1027))
    assert count > 0, "no complete task row visible"

    def presented(step):
        time.sleep(0.12)
        table_rect, header_rect = bounds(table), bounds(header)
        top = header_rect.bottom
        image = grab_window_region(hwnd, (table_rect.left, top, table_rect.right,
                                          top + count * row_height))
        for row in range(count):
            # Check both filename and metadata; a row count/accessibility check
            # alone still passes when the actual visible content has vanished.
            for label, left, right in (("filename", row_height + 2, first_width - 4),
                                       ("metadata", first_width + 4, image.width - 8)):
                area = image.crop((left, row * row_height + 3, right,
                                   (row + 1) * row_height - 3)).convert("RGB")
                colors = area.getcolors(area.width * area.height)
                background = max(colors, key=lambda entry: entry[0])[1]
                # Count contrast against the actual row background. A dark
                # selection fill alone must not be mistaken for visible text.
                ink = sum(1 for pixel in area.getdata()
                          if max(abs(a - b) for a, b in zip(pixel, background)) > 64)
                if ink < 30:
                    image.save(run / f"repaint-failure-{step}.png")
                    raise AssertionError(f"{step}: row {row} {label} disappeared ({ink} contrast pixels)")

    presented("initial")
    for cycle in range(2):
        for row in range(count):
            table_rect, header_rect = bounds(table), bounds(header)
            x = min(first_width + 12, table_rect.right - table_rect.left - 12)
            y = header_rect.bottom - table_rect.top + row * row_height + row_height // 2
            point = x | (y << 16)
            index = send(table, 0x1027) + row  # LVM_GETTOPINDEX, before click.
            send(table, 0x0200, 0, point)  # WM_MOUSEMOVE, native hot tracking.
            presented(f"hover-{cycle}-{row}")
            # ListView's button-down may enter its native drag-detection loop;
            # queue both events so it can consume the release while in that loop.
            assert user.PostMessageW(table, 0x0201, 1, point)
            assert user.PostMessageW(table, 0x0202, 0, point)
            presented(f"select-{cycle}-{row}")
            assert send(table, 0x102C, index, 2) & 2, (
                f"select-{cycle}-{row}: expected selected {index}, actual "
                f"{send(table, 0x100C, -1, 2)}, dpi={dpi}, point={x},{y}")
            send(table, 0x1015, index, index)  # LVM_REDRAWITEMS, one row only.
            presented(f"partial-{cycle}-{row}")
        send(table, 0x02A3)  # WM_MOUSELEAVE
        presented(f"leave-{cycle}")


def client_origin(hwnd):
    point = wintypes.POINT()
    assert user.ClientToScreen(hwnd, ctypes.byref(point))
    return point


def check_expanded_card(hwnd, run):
    """The old rounded right edge must disappear when the card expands."""
    dpi = user.GetDpiForWindow(hwnd) or 96
    origin = client_origin(hwnd)
    x = origin.x + 300 * dpi // 96  # Exclude the section heading and accent.
    y = origin.y + 26 * dpi // 96
    right = bounds(control(hwnd, 6209)).right - 4 * dpi // 96
    area = grab_window_region(hwnd, (x, y, right, y + 3))
    if any(min(pixel) < 250 for pixel in area.convert("RGB").getdata()):
        rect = bounds(hwnd)
        grab_window_region(hwnd, (rect.left, rect.top, rect.right, rect.bottom)).save(
            run / "stale-card-edge.png")
        raise AssertionError("maximized card retains its old rounded edge/background")


def check_size_capped_outputs(exe, source, root):
    from PIL import Image

    original = source.read_bytes()
    for format_index, suffix, limit, unit, maximum_bytes in (
        (0, ".jpg", "12", 0, 12_000),
        (1, ".png", "0.02", 1, 20_000),
        (2, ".bmp", "30", 0, 30_000),
    ):
        output_dir = root / f"size-cap-{format_index}"
        output_dir.mkdir()
        with dialog(exe, ["--batch-convert", source], root) as (process, hwnd):
            wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "size-cap inspection")
            set_format(hwnd, format_index)
            set_text(control(hwnd, 6203), "240")
            set_text(control(hwnd, 6204), str(output_dir))
            size_unit = control(hwnd, 6218)
            assert send(size_unit, 0x146) == 2  # CB_GETCOUNT
            assert send(size_unit, 0x14E, unit) == unit  # CB_SETCURSEL
            send(hwnd, 0x111, 6218 | (1 << 16), size_unit)  # CBN_SELCHANGE
            set_text(control(hwnd, 6217), limit)
            command(hwnd, 1)
            finished(process, hwnd, "已完成 1；失败 0")
        outputs = list(output_dir.iterdir())
        assert len(outputs) == 1 and outputs[0].suffix == suffix, outputs
        assert 0 < outputs[0].stat().st_size <= maximum_bytes, outputs[0]
        with Image.open(outputs[0]) as image:
            image.load()
            if format_index == 0:
                assert max(image.size) == 240, "JPEG should reach the cap by reducing quality"
            else:
                assert max(image.size) < 240, f"{suffix} should shrink to reach the cap"
        assert source.read_bytes() == original
    print("PASS: JPEG quality retry and PNG/BMP shrink meet KB and fractional MB limits")


def check_color_preserving_outputs(exe, source, root):
    from PIL import Image, ImageCms, ImageOps

    cmyk_path = root / "cmyk-photo.jpg"
    gray_path = root / "gray-photo.png"
    tagged_path = root / "tagged-photo.png"
    tagged_jpeg = root / "tagged-photo.jpg"
    tagged_alpha = root / "tagged-alpha.png"
    tagged_animation = root / "tagged-animation.png"
    profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    with Image.open(source) as image:
        photo = ImageOps.exif_transpose(image).convert("RGB")
        photo.thumbnail((320, 320))
        photo.convert("CMYK").save(cmyk_path)
        photo.convert("L").save(gray_path)
        photo.save(tagged_path, icc_profile=profile)
        photo.save(tagged_jpeg, icc_profile=profile)
        transparent = photo.convert("RGBA")
        transparent.putalpha(0)
        transparent.paste(photo.crop((photo.width // 2, 0, photo.width, photo.height)),
                          (photo.width // 2, 0))
        transparent.save(tagged_alpha, icc_profile=profile)
        photo.save(tagged_animation, save_all=True, append_images=[ImageOps.mirror(photo)],
                   duration=100, loop=0, icc_profile=profile)

    for name, input_path, format_index, mode, icc in (
        ("cmyk-jpg", cmyk_path, 0, "CMYK", None),
        ("cmyk-tiff", cmyk_path, 3, "CMYK", None),
        ("cmyk-png", cmyk_path, 1, "RGB", None),
        ("gray-jpg", gray_path, 0, "L", None),
        ("tagged-jpg", tagged_path, 0, "RGB", profile),
        ("tagged-png", tagged_path, 1, "RGB", profile),
        ("tagged-jpg-recompress", tagged_jpeg, 0, "RGB", profile),
        ("tagged-alpha-to-jpg", tagged_alpha, 0, "RGB", profile),
        ("tagged-alpha-to-png", tagged_alpha, 1, "RGBA", profile),
    ):
        output_dir = root / name
        output_dir.mkdir()
        with dialog(exe, ["--batch-convert", input_path], root) as (process, hwnd):
            wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "color-preserving inspection")
            set_format(hwnd, format_index)
            set_text(control(hwnd, 6203), "160")
            set_text(control(hwnd, 6204), str(output_dir))
            command(hwnd, 1)
            finished(process, hwnd, "已完成 1；失败 0")
        outputs = list(output_dir.iterdir())
        assert len(outputs) == 1, outputs
        with Image.open(outputs[0]) as image:
            image.load()
            assert image.mode == mode, (name, image.mode)
            assert image.info.get("icc_profile") == icc, name
            assert max(image.size) == 160, (name, image.size)
            if name == "tagged-alpha-to-jpg":
                assert min(image.getpixel((4, 4))) >= 250, "JPEG must matte to white"
            if name == "tagged-alpha-to-png":
                assert image.getchannel("A").getextrema() == (0, 255), "PNG must retain alpha"

    animation_output = root / "tagged-animation-output"
    animation_output.mkdir()
    with dialog(exe, ["--batch-convert", tagged_animation], root) as (process, hwnd):
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "APNG inspection")
        set_text(control(hwnd, 6204), str(animation_output))
        command(hwnd, 1)
        finished(process, hwnd, "已完成 0；失败 1")
    assert not list(animation_output.iterdir()), "APNG must not publish a static first frame"
    print("PASS: color model, RGB ICC, JPEG matte, PNG alpha and APNG rejection")


def click_output_action(hwnd, row=0):
    table = control(hwnd, 6209)
    header = send(table, 0x101F)  # LVM_GETHEADER
    origin = client_origin(table)
    dpi = user.GetDpiForWindow(hwnd) or 96
    widths = [send(table, 0x101D, index) for index in range(9)]
    x = sum(widths[:-1]) + widths[-1] // 2
    row_height = 64 * dpi // 96
    y = bounds(header).bottom - origin.y + row * row_height + row_height // 2
    point = x | (y << 16)
    assert user.PostMessageW(table, 0x0200, 0, point)
    assert user.PostMessageW(table, 0x0201, 1, point)
    assert user.PostMessageW(table, 0x0202, 0, point)


def wait_for_output_error_dialog(process, output_path):
    dialog_hwnd = wait(process,
        lambda: next((window for window in windows(process.pid, "#32770")
                      if text(window) == "转换与导出"), 0),
        "missing output warning")
    labels = []
    @Callback
    def collect_text(child, _):
        value = text(child)
        if value:
            labels.append(value)
        return True
    user.EnumChildWindows(dialog_hwnd, collect_text, 0)
    assert any("输出文件已不存在" in label and str(output_path) in label for label in labels), labels
    send(dialog_hwnd, 0x0010)  # WM_CLOSE for the single-button warning.
    wait(process, lambda: not user.IsWindow(dialog_hwnd), "close missing output warning")


def check_open_output_missing_guard(exe, source, root):
    output_dir = root / "open-output-missing"
    output_dir.mkdir()
    with dialog(exe, ["--batch-convert", source], root) as (process, hwnd):
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "open-action inspection")
        set_format(hwnd, 1)
        set_text(control(hwnd, 6204), str(output_dir))
        command(hwnd, 1)
        finished(process, hwnd, "已完成 1；失败 0")
        outputs = list(output_dir.iterdir())
        assert len(outputs) == 1 and outputs[0].is_file(), outputs
        outputs[0].rename(output_dir / "moved-output.png")

        click_output_action(hwnd)
        wait_for_output_error_dialog(process, outputs[0])

        table = control(hwnd, 6209)
        assert user.PostMessageW(table, 0x0100, 0x0D, 0), "Enter key was not queued"
        wait_for_output_error_dialog(process, outputs[0])
    print("PASS: row Open click and Enter report a missing output without launching a shell app")


def check_explorer_png_conversion(exe, root, env):
    from PIL import Image

    directory = root / "explorer-png-conversion"
    directory.mkdir()
    palette = Image.new("P", (8, 8), 1)
    palette.putpalette([0, 0, 0, 50, 120, 200] + [0] * (768 - 6))
    palette.info["transparency"] = bytes((255, 96))
    cases = (
        ("rgb", Image.new("RGB", (8, 8), (50, 120, 200)), "jpg"),
        ("opaque-rgba", Image.new("RGBA", (8, 8), (50, 120, 200, 255)), "jpg"),
        ("gray", Image.new("L", (8, 8), 100), "jpg"),
        ("transparent-rgba", Image.new("RGBA", (8, 8), (50, 120, 200, 96)), "png"),
        ("transparent-palette", palette, "png"),
    )
    for name, image, extension in cases:
        source = directory / f"{name}.png"
        image.save(source)
        original = source.read_bytes()
        result = subprocess.run([str(exe), "--quick-compress", str(source)], env=env, timeout=45)
        assert result.returncode == 0, (name, result.returncode)
        output = directory / f"{name}_compressed.{extension}"
        assert output.is_file(), (name, list(directory.iterdir()))
        with Image.open(output) as converted:
            assert converted.format == ("JPEG" if extension == "jpg" else "PNG"), name
            assert converted.size == image.size, name
            if extension == "png":
                assert converted.convert("RGBA").getchannel("A").getextrema()[0] < 255, name
        assert source.read_bytes() == original, name
    print("PASS: Explorer PNG conversion selects JPG for opaque pixels and PNG for transparency")


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: test_batch_conversion_gui.py <exe> <project output directory>")
    bind_input_desktop()
    if not user.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4)):
        raise OSError("cannot align test coordinates with the viewer's physical pixels")
    exe, root = (Path(arg).resolve() for arg in sys.argv[1:])
    if not root.is_relative_to(ROOT):
        raise ValueError("test outputs must stay in project")
    root = root / f"run-{time.monotonic_ns()}"
    root.mkdir(parents=True, exist_ok=False)
    print(f"Batch conversion artifacts: {root}", flush=True)
    jpg = root / "中文 photo.jpg"
    png = root / "basketball.png"
    bad = root / "broken.jpg"
    shutil.copyfile(ROOT / "tools/test_assets/jpeg_exif/left01.jpg", jpg)
    shutil.copyfile(ROOT / "tools/test_assets/batch_conversion/basketball1.png", png)
    bad.write_bytes(b"invalid-image-test")
    originals = {path: path.read_bytes() for path in (jpg, png, bad)}
    out = root / "output"
    out.mkdir()

    with dialog(exe, ["--quick-compress", jpg, png, bad, jpg], root) as (process, hwnd):
        assert len(windows(process.pid)) == 1
        wait(process, lambda: send(control(hwnd, 6209), 0x1004) == 3, "deduplicated task rows")
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "inspection finished")
        check_layout(hwnd)
        check_row_repaint(hwnd, 3, root)
        set_format(hwnd, 1)  # PNG, lossless.
        set_text(control(hwnd, 6203), "240")
        set_text(control(hwnd, 6204), str(out))
        capture(hwnd, root / "panel-before.png")
        command(hwnd, 1)
        finished(process, hwnd, "已完成 2；失败 1")
        outputs = list(out.glob("*.png"))
        assert len(outputs) == 2, outputs
        for path in outputs:
            payload = path.read_bytes()
            assert payload[:8] == b"\x89PNG\r\n\x1a\n"
            width, height = struct.unpack(">II", payload[16:24])
            assert max(width, height) == 240 and min(width, height) > 0
        assert all(path.read_bytes() == content for path, content in originals.items())
        log = (root / "Logs/Qiewer.log").read_text(encoding="utf-8", errors="replace")
        retained = re.findall(r"\[BATCH_THUMBNAIL\].*retained=(\d+)x(\d+)", log)
        assert len(retained) >= 2 and all(max(map(int, size)) <= 64 for size in retained), retained
        assert not list(out.glob(".qiewer_*")), "owned stages leaked after normal work"
        snapshot = {path: path.read_bytes() for path in outputs}
        capture(hwnd, root / "panel-after.png")
        resize_to_minimum_client_width(hwnd)
        send(hwnd, 0x0F)
        check_layout(hwnd)
        check_row_repaint(hwnd, 3, root)
        capture(hwnd, root / "panel-small.png")
        user.ShowWindow(hwnd, 3)  # Maximize and restore: both force native relayout.
        check_row_repaint(hwnd, 3, root)
        check_expanded_card(hwnd, root)
        user.ShowWindow(hwnd, 9)
        check_row_repaint(hwnd, 3, root)
        # A retry must leave successful rows/files untouched.
        command(hwnd, 1)
        finished(process, hwnd, "已完成 2；失败 1")
        assert {path: path.read_bytes() for path in out.glob("*.png")} == snapshot
        command(hwnd, 6208)  # Clear; a new batch exercises destination collisions.
        wait(process, lambda: send(control(hwnd, 6209), 0x1004) == 0, "clear tasks")

    # Reusing the same source/output pair must preserve existing results.
    with dialog(exe, ["--batch-convert", jpg, png], root) as (process, hwnd):
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "second inspection")
        set_format(hwnd, 1)
        set_text(control(hwnd, 6203), "240")
        set_text(control(hwnd, 6204), str(out))
        command(hwnd, 1)
        finished(process, hwnd, "已完成 2；失败 0")
        assert len(list(out.glob("*.png"))) == 4
        assert all(path.read_bytes() == content for path, content in snapshot.items())

    # The legacy single-file Shell command must finish without any panel, publish
    # atomically with collision numbering, and preserve CMYK color models.
    from PIL import Image
    env = os.environ.copy()
    env.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_CONTROLLED_GUI_TEST_ROOT=str(root),
        TEMP=str(root), TMP=str(root))
    check_explorer_png_conversion(exe, root, env)
    result = subprocess.run([str(exe), "--quick-compress", str(jpg)], env=env, timeout=45)
    assert result.returncode == 0
    first_quick = root / "中文 photo_compressed.jpg"
    assert first_quick.is_file()
    first_quick_bytes = first_quick.read_bytes()
    result2 = subprocess.run([str(exe), "--quick-compress", str(jpg)], env=env, timeout=45)
    assert result2.returncode == 0
    second_quick = root / "中文 photo_compressed_1.jpg"
    assert second_quick.is_file()
    assert first_quick.read_bytes() == first_quick_bytes
    assert not list(root.glob(".qiewer_*")), "quick-compress leaked an owned stage"
    assert jpg.read_bytes() == originals[jpg]

    cmyk_quick = root / "cmyk_quick.jpg"
    Image.new("CMYK", (16, 16), (30, 150, 220, 10)).save(cmyk_quick, quality=95)
    result_cmyk = subprocess.run([str(exe), "--quick-compress", str(cmyk_quick)], env=env, timeout=45)
    assert result_cmyk.returncode == 0
    cmyk_quick_out = root / "cmyk_quick_compressed.jpg"
    assert cmyk_quick_out.is_file()
    with Image.open(cmyk_quick_out) as cmyk_img:
        assert cmyk_img.mode == "CMYK", cmyk_img.mode
        assert cmyk_img.size == (16, 16), cmyk_img.size
    assert not list(root.glob(".qiewer_*"))

    with dialog(exe, ["--batch-convert"], root) as (process, hwnd):
        assert send(control(hwnd, 6209), 0x1004) == 0
        assert not user.IsWindowEnabled(control(hwnd, 1))
        check_layout(hwnd, empty=True)
        capture(hwnd, root / "panel-empty.png")

    for index, suffix, signature in ((0, ".jpg", b"\xff\xd8"), (2, ".bmp", b"BM"),
                                    (3, ".tiff", b"II\x2a\0")):
        target = root / f"format-{index}"
        target.mkdir()
        with dialog(exe, ["--batch-convert", jpg], root) as (process, hwnd):
            wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "format inspection")
            set_format(hwnd, index)
            set_text(control(hwnd, 6204), str(target))
            command(hwnd, 1)
            finished(process, hwnd, "已完成 1；失败 0")
            files = list(target.glob("*" + suffix))
            assert len(files) == 1 and files[0].read_bytes().startswith(signature)

    check_size_capped_outputs(exe, jpg, root)
    check_color_preserving_outputs(exe, jpg, root)
    check_open_output_missing_guard(exe, jpg, root)

    # Enough independent real inputs to cancel before the whole serial run can finish.
    cancellation_sources = []
    for number in range(32):
        path = root / f"cancel-{number}.jpg"
        shutil.copyfile(jpg, path)
        cancellation_sources.append(path)
    cancelled_output = root / "cancelled-output"
    cancelled_output.mkdir()
    with dialog(exe, ["--batch-convert", *cancellation_sources], root) as (process, hwnd):
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "cancellation inspection")
        table = control(hwnd, 6209)
        send(table, 0x0115, 7)  # WM_VSCROLL / SB_BOTTOM.
        check_row_repaint(hwnd, 3, root)
        send(table, 0x0115, 6)  # SB_TOP.
        check_row_repaint(hwnd, 3, root)
        set_format(hwnd, 1)
        set_text(control(hwnd, 6204), str(cancelled_output))
        command(hwnd, 1)
        command(hwnd, 6213)
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)) and
            "正在后台处理" not in text(control(hwnd, 6211)) and
            "正在取消剩余" not in text(control(hwnd, 6211)), "cancel settles")
        summary = text(control(hwnd, 6211))
        assert "已取消 0；" not in summary, summary
        output_snapshot = sorted((path.name, path.stat().st_size, path.stat().st_mtime_ns)
            for path in cancelled_output.glob("*.png"))
        assert len(output_snapshot) < len(cancellation_sources)
        assert not list(cancelled_output.glob(".qiewer_*"))
        # The timer runs every 50 ms.  A cancelled inspection/convert run must
        # stay settled instead of automatically restarting uninspected rows.
        time.sleep(0.25)
        assert user.IsWindowEnabled(control(hwnd, 1))
        assert "正在后台处理" not in text(control(hwnd, 6211))
        assert "正在取消剩余" not in text(control(hwnd, 6211))
        assert output_snapshot == sorted((path.name, path.stat().st_size, path.stat().st_mtime_ns)
            for path in cancelled_output.glob("*.png"))
    assert all(path.read_bytes() == originals[jpg] for path in cancellation_sources)

    # Cancellation must also retire an inspection run that is cancelled before
    # its first item completes.  Keep enough independent project-local copies
    # to leave the serial worker busy while the command is delivered.
    early_sources = []
    for number in range(96):
        path = root / f"early-cancel-{number}.jpg"
        shutil.copyfile(jpg, path)
        early_sources.append(path)
    with dialog(exe, ["--batch-convert", *early_sources], root) as (process, hwnd):
        command(hwnd, 6213)
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)) and
            "正在后台处理" not in text(control(hwnd, 6211)) and
            "正在取消剩余" not in text(control(hwnd, 6211)),
            "early inspection cancellation settles")
        summary = text(control(hwnd, 6211))
        assert "已取消 0；" not in summary, summary
        assert not list(root.glob("early-cancel-*_converted.jpg")), \
            "inspection cancellation reached conversion"
        settled = summary
        time.sleep(0.25)
        assert text(control(hwnd, 6211)) == settled
        assert not list(root.glob("early-cancel-*_converted.jpg")), \
            "cancelled inspection restarted conversion"
    assert all(path.read_bytes() == originals[jpg] for path in early_sources)

    # Close must cancel the active conversion and wait for its worker before
    # destroying the dialog.  The WM_CLOSE path is the same path used by the
    # title-bar X and Alt+F4; Escape is exercised separately below.
    close_output = root / "close-while-converting-output"
    close_output.mkdir()
    with dialog(exe, ["--batch-convert", *early_sources], root) as (process, hwnd):
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "close-run inspection")
        set_format(hwnd, 1)
        set_text(control(hwnd, 6204), str(close_output))
        command(hwnd, 1)
        wait(process, lambda: list(close_output.glob("*.png")),
            "close-run publishes the current item before close")
        assert user.PostMessageW(hwnd, 0x0010, 0, 0), "WM_CLOSE was not queued"
        wait_exit(process, "close waits for active conversion to settle")
    assert not list(close_output.glob(".qiewer_*")), "close leaked an owned stage"
    assert all(path.read_bytes() == originals[jpg] for path in early_sources)

    escape_output = root / "escape-while-converting-output"
    escape_output.mkdir()
    with dialog(exe, ["--batch-convert", *early_sources], root) as (process, hwnd):
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "escape-run inspection")
        set_format(hwnd, 1)
        set_text(control(hwnd, 6204), str(escape_output))
        command(hwnd, 1)
        assert user.PostMessageW(hwnd, 0x0100, 0x1B, 0), "Escape was not queued"
        wait_exit(process, "Escape waits for active conversion to settle")
    assert not list(escape_output.glob(".qiewer_*")), "Escape leaked an owned stage"
    assert all(path.read_bytes() == originals[jpg] for path in early_sources)

    # PublishNew can report an identity-unknown result after the destination
    # has already become visible.  The UI must count that row as uncertain /
    # failed while retaining the published file for inspection, rather than
    # claiming a successful conversion or deleting the output on close.
    publication_output = root / "publication-unknown-output"
    publication_output.mkdir()
    with dialog(exe, ["--batch-convert", jpg], root,
                {"QIEWER_TEST_PUBLISH_NEW_POST_IDENTITY_FAILURE": "1"}) as (process, hwnd):
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "publication inspection")
        set_format(hwnd, 1)
        set_text(control(hwnd, 6204), str(publication_output))
        command(hwnd, 1)
        finished(process, hwnd, "已完成 0；失败 1")
        outputs = list(publication_output.glob("*.png"))
        assert len(outputs) == 1 and outputs[0].stat().st_size > 0, outputs
        assert not list(publication_output.glob(".qiewer_*")), "publication uncertainty leaked a stage"
        assert jpg.read_bytes() == originals[jpg]

    # The toolbar Tools command enters the same panel and returns to its owner.
    process = subprocess.Popen([str(exe), str(jpg)], env=env)
    main_window = 0
    try:
        main_window = wait(process, lambda: next(iter(windows(process.pid, "QiewerWindow")), 0),
            "viewer window")
        assert user.PostMessageW(main_window, 0x111, 1899, 0)
        panel = wait(process, lambda: next(iter(windows(process.pid)), 0), "Tools batch entry")
        wait(process, lambda: not user.IsWindowEnabled(main_window), "batch owner disabled")
        # The Tools entry is opened from the current ordinary image, so the
        # dialog must seed that source while retaining the same add/remove
        # semantics used by command-line and multi-file launches.
        wait(process, lambda: send(control(panel, 6209), 0x1004) == 1,
            "Tools entry seeds the current image")
        wait(process, lambda: user.IsWindowEnabled(control(panel, 1)),
            "Tools entry inspection")
        check_layout(panel)
        user.PostMessageW(panel, 0x10, 0, 0)
        wait(process, lambda: user.IsWindowEnabled(main_window), "return to viewer")
    finally:
        if process.poll() is None:
            if main_window:
                user.PostMessageW(main_window, 0x10, 0, 0)
            try:
                process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
    print("PASS: real JPEG/PNG batch, Unicode paths, one panel, duplicates, resizing, source retention, "
          "failure continuation, retry, collisions, empty panel, JPEG/PNG/BMP/TIFF, cancellation, "
          "single-file direct route, Tools entry current-image seed and visible hover/selection/scroll/resize repaint")
    return 0


def _build_minimal_gray_icc():
    """Return a minimal valid v2.1 Grayscale ICC profile (wtpt + kTRC gamma 2.2)."""
    wtpt = b"XYZ \x00\x00\x00\x00" + struct.pack(">iii", 63190, 65536, 54061)
    ktrc = b"curv\x00\x00\x00\x00\x00\x00\x00\x01" + struct.pack(">H", 563) + b"\x00\x00"
    cprt = b"text\x00\x00\x00\x00qiewer\x00\x00"
    desc_ascii = b"Gray Gamma 2.2\x00"
    desc = (
        b"desc\x00\x00\x00\x00"
        + struct.pack(">I", len(desc_ascii))
        + desc_ascii
        + b"\x00" * 76
    )
    desc += b"\x00" * ((4 - len(desc) % 4) % 4)
    tags = [(b"cprt", cprt), (b"desc", desc), (b"kTRC", ktrc), (b"wtpt", wtpt)]
    table_start = 128 + 4 + len(tags) * 12
    offset = table_start
    table = bytearray(struct.pack(">I", len(tags)))
    bodies = bytearray()
    for sig, payload in tags:
        table += sig + struct.pack(">II", offset, len(payload))
        bodies += payload
        offset += len(payload)
    total = 128 + len(table) + len(bodies)
    header = bytearray(128)
    struct.pack_into(">I4sI4s4s4s", header, 0, total, b"none", 0x02100000, b"mntr", b"GRAY", b"XYZ ")
    header[36:40] = b"acsp"
    header[40:44] = b"MSFT"
    struct.pack_into(">iii", header, 68, 63190, 65536, 54061)
    return bytes(header + table + bodies)


def _write_psd_fixture(path: Path, version: int, width: int, height: int, channels: int,
                       color_mode: int, plane_bytes: bytes, icc_profile: bytes | None = None,
                       layer_payload: bytes = b"", extra_resources: bytes = b""):
    hdr = b"8BPS" + struct.pack(">H6sHIIHH", version, b"\0" * 6, channels, height, width, 8, color_mode)
    res = bytearray(extra_resources)
    if icc_profile:
        block = b"8BIM" + struct.pack(">H", 1039) + b"\x00\x00" + struct.pack(">I", len(icc_profile)) + icc_profile
        if len(icc_profile) % 2 == 1:
            block += b"\x00"
        res += block
    layer_sec = struct.pack(">I" if version == 1 else ">Q", len(layer_payload)) + layer_payload
    path.write_bytes(
        hdr
        + struct.pack(">I", 0)
        + struct.pack(">I", len(res)) + bytes(res)
        + layer_sec
        + b"\0\0"
        + plane_bytes
    )


def _write_minimal_two_page_ai(path: Path):
    """Build a minimal valid 2-page PDF-compatible .ai file with distinct page boxes and alpha."""
    page1_stream = (
        b"0.1 0.25 0.55 rg 0 0 200 100 re f "
        b"0.95 0.8 0.2 rg 40 20 120 60 re f\n"
    )
    page2_stream = b"0.9 0.2 0.1 rg 15 15 40 40 re f\n"
    objs = {
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Kids [3 0 R 5 0 R] /Count 2 >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 4 0 R /Resources << >> >>",
        4: b"<< /Length " + str(len(page1_stream)).encode() + b" >>\nstream\n" + page1_stream + b"endstream",
        5: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 80] /Contents 6 0 R /Resources << >> >>",
        6: b"<< /Length " + str(len(page2_stream)).encode() + b" >>\nstream\n" + page2_stream + b"endstream",
    }
    pdf = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
    offsets = [0]
    for obj_id in sorted(objs):
        offsets.append(len(pdf))
        pdf += f"{obj_id} 0 obj\n".encode() + objs[obj_id] + b"\nendobj\n"
    xref_pos = len(pdf)
    pdf += f"xref\n0 {len(offsets)}\n0000000000 65535 f \n".encode()
    for off in offsets[1:]:
        pdf += f"{off:010d} 00000 n \n".encode()
    pdf += (
        f"trailer\n<< /Size {len(offsets)} /Root 1 0 R >>\nstartxref\n{xref_pos}\n%%EOF\n".encode()
    )
    path.write_bytes(bytes(pdf))


def psd_export_main():
    """Manual production test: <exe> <project-output> [real PSD/PSB...]."""
    from PIL import Image, ImageChops, ImageStat
    global _capture_desktop
    _capture_desktop = kernel32.GetCurrentThreadId()
    exe, output = (Path(arg).resolve() for arg in sys.argv[2:4])
    if not output.is_relative_to(ROOT):
        raise ValueError("test outputs must stay in project")
    requested = sys.argv[4:] or (desktop_sample("zzz131211.psd"), desktop_sample("312x83mm.psb"))
    originals = [resolve_local_test_input(arg, ROOT) for arg in requested]
    root = output / f"psd-export-{time.monotonic_ns()}"
    root.mkdir(parents=True)
    sources = []
    # Deterministic alpha/channel tests complement the real corpus.
    for version in (1, 2):
        for alpha in (None, bytes((255, 128, 0, 255)), bytes((255,) * 4)):
            tag = "rgb" if alpha is None else ("alpha" if 0 in alpha else "opaque-alpha")
            path = root / f"中文 {tag}.{ 'psd' if version == 1 else 'psb'}"
            header = b"8BPS" + struct.pack(">H6sHIIHH", version, b"\0" * 6,
                3 if alpha is None else 4, 2, 2, 8, 3)
            sections = b"\0" * (12 if version == 1 else 16)
            path.write_bytes(header + sections + b"\0\0" + bytes((180,) * 4) +
                bytes((90,) * 4) + bytes((30,) * 4) + (alpha or b""))
            sources.append((path, ".png" if tag == "alpha" else ".jpg", (2, 2)))
    for index, original in enumerate(originals):
        with original.open("rb") as stream:
            header = stream.read(26)
        assert header[:4] == b"8BPS", original
        _, _, _, height, width, _, _ = struct.unpack(">H6sHIIHH", header[4:])
        path = root / f"real-{index}{original.suffix}"
        shutil.copyfile(original, path)
        sources.append((path, None, (width, height)))
    before = {p: (p.stat().st_size, p.stat().st_mtime_ns) for p, _, _ in sources}
    broken = root / "broken.psd"
    broken.write_bytes(b"8BPS broken")
    broken_ai = root / "broken.ai"
    broken_ai.write_bytes(b"%!PS-Adobe-3.0\n%%BrokenLegacyAiWithoutPrivateVector\n")
    broken_raw = root / "broken.cr3"
    broken_raw.write_bytes(b"NOT_A_VALID_CR3_RAW_FILE")

    # Deterministic CMYK + Grayscale + Gray ICC PSD tests
    cmyk_opaque = root / "cmyk-opaque.psd"
    cmyk_hdr = b"8BPS" + struct.pack(">H6sHIIHH", 1, b"\0" * 6, 4, 2, 2, 8, 4)
    cmyk_secs = b"\0" * 12
    # Ink values: in PSD 8-bit raw/inverted, 255 = 0% ink, 0 = 100% ink
    cmyk_opaque.write_bytes(cmyk_hdr + cmyk_secs + b"\0\0" +
                            bytes((0,) * 4) + bytes((255,) * 4) + bytes((255,) * 4) + bytes((255,) * 4))
    cmyk_alpha = root / "cmyk-alpha.psd"
    cmyk_a_hdr = b"8BPS" + struct.pack(">H6sHIIHH", 1, b"\0" * 6, 5, 2, 2, 8, 4)
    cmyk_alpha.write_bytes(cmyk_a_hdr + cmyk_secs + b"\0\0" +
                           bytes((255,) * 4) + bytes((0,) * 4) + bytes((255,) * 4) + bytes((255,) * 4) +
                           bytes((255, 128, 255, 255)))
    gray_icc = _build_minimal_gray_icc()
    gray_opaque = root / "gray-opaque.psd"
    _write_psd_fixture(gray_opaque, 1, 2, 2, 1, 1, bytes((64, 128, 192, 255)))
    gray_icc_psd = root / "gray-icc.psd"
    _write_psd_fixture(gray_icc_psd, 1, 2, 2, 1, 1, bytes((64, 128, 192, 255)), icc_profile=gray_icc)
    gray_alpha = root / "gray-alpha.psd"
    _write_psd_fixture(gray_alpha, 1, 2, 2, 2, 1, bytes((180,) * 4) + bytes((255, 128, 0, 255)), icc_profile=gray_icc)

    # PSD transparency-channel specification regressions:
    # Only negative layerCount / Mt16 / Mt32 / Mtrn / Lr16(<0) / Lr32(<0) (or flat alpha ID 0)
    # makes channel 3 merged transparency; user alpha/selection channels keep RGB opaque -> JPG.
    rgb_sel_planes = bytes((180,) * 4) + bytes((90,) * 4) + bytes((30,) * 4) + bytes((0,) * 4)
    rgb_trans_planes = bytes((180,) * 4) + bytes((90,) * 4) + bytes((30,) * 4) + bytes((255, 128, 0, 255))
    layered_opaque_selection = root / "layered-opaque-selection.psd"
    _write_psd_fixture(
        layered_opaque_selection, 1, 2, 2, 4, 3, rgb_sel_planes,
        layer_payload=struct.pack(">IhI", 2, 1, 0),
    )
    layered_transparent = root / "layered-transparent.psd"
    _write_psd_fixture(
        layered_transparent, 1, 2, 2, 4, 3, rgb_trans_planes,
        layer_payload=struct.pack(">IhI", 2, -1, 0),
    )
    res_1053 = b"8BIM" + struct.pack(">H", 1053) + b"\x00\x00" + struct.pack(">II", 4, 1)
    flat_extra_alpha_1053 = root / "flat-extra-alpha-1053.psd"
    _write_psd_fixture(
        flat_extra_alpha_1053, 1, 2, 2, 4, 3, rgb_sel_planes,
        extra_resources=res_1053,
    )
    ali_mt16 = b"8BIMMt16" + struct.pack(">I", 0) + b"8BIMLr16" + struct.pack(">Ih", 2, 1)
    layered_mt16_transparent = root / "layered-mt16-transparent.psd"
    _write_psd_fixture(
        layered_mt16_transparent, 1, 2, 2, 4, 3, rgb_trans_planes,
        layer_payload=struct.pack(">II", 0, 0) + ali_mt16,
    )

    for item, ext_expected in ((cmyk_opaque, ".jpg"), (cmyk_alpha, ".png"),
                               (gray_opaque, ".jpg"), (gray_icc_psd, ".jpg"),
                               (gray_alpha, ".png"),
                               (layered_opaque_selection, ".jpg"),
                               (layered_transparent, ".png"),
                               (flat_extra_alpha_1053, ".jpg"),
                               (layered_mt16_transparent, ".png")):
        sources.append((item, ext_expected, (2, 2)))
        before[item] = (item.stat().st_size, item.stat().st_mtime_ns)

    # A rejected row must not prevent the remaining selection from exporting.
    # Run once with unified --export-image and once with legacy compatibility --export-psd.
    for repetition, cli_flag in enumerate(("--export-image", "--export-psd")):
        with dialog(exe, [cli_flag, broken, broken_ai, broken_raw, *(p for p, _, _ in sources)], root) as (process, hwnd):
            assert text(hwnd) == "导出图片"
            assert not user.IsWindowEnabled(control(hwnd, 6201))
            expected = f"已完成 {len(sources)}；失败 3"
            wait(process, lambda: expected in text(control(hwnd, 6211)) and
                "正在后台处理" not in text(control(hwnd, 6211)), expected, timeout=180)
            assert "原尺寸" in text(control(hwnd, 6216))
            if repetition == 0:
                wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "export start/retry settled")
                time.sleep(0.08)
                disabled_ids = (6201, 6202, 6203, 6204, 6205, 6206, 6207, 6208, 6217)
                button_ids = (1, 6213, 2)
                for _ in range(25):
                    for cid in disabled_ids:
                        ctrl = control(hwnd, cid)
                        assert not user.IsWindowEnabled(ctrl), f"disabled control {cid} flipped enabled while idle"
                        assert not user.GetUpdateRect(ctrl, None, False), f"disabled control {cid} invalidated while idle"
                    for cid in button_ids:
                        ctrl = control(hwnd, cid)
                        assert not user.GetUpdateRect(ctrl, None, False), f"button {cid} invalidated while idle"
                    time.sleep(0.01)
        # Verify rejected AI/RAW did NOT produce fallback thumbnail files.
        assert not any(p.stem.startswith(("broken",)) and p.suffix.lower() in (".jpg", ".png")
                       for p in root.iterdir()), "Rejected PSD/AI/RAW produced fallback output!"
        for source, suffix, dimensions in sources:
            stem = source.stem + ("_2" if repetition else "")
            candidates = [root / (stem + ext) for ext in (".png", ".jpg")]
            targets = [p for p in candidates if p.exists()]
            assert len(targets) == 1, candidates
            target = targets[0]
            if suffix:
                assert target.suffix == suffix, target
            with Image.open(target) as image:
                assert image.size == dimensions, (target, image.size, dimensions)
                if source == cmyk_opaque:
                    assert image.mode == "CMYK", (target, image.mode)
                elif source in (gray_opaque, gray_icc_psd):
                    assert image.mode == "L", (target, image.mode)
                    if source == gray_icc_psd:
                        assert image.info.get("icc_profile") == gray_icc, "Grayscale ICC profile stripped"
                else:
                    assert image.mode in ("RGB", "RGBA"), (target, image.mode)
                if source in (layered_opaque_selection, flat_extra_alpha_1053):
                    assert image.mode == "RGB", (target, image.mode)
                    assert all(abs(c - e) <= 3 for c, e in zip(image.getpixel((0, 0)), (180, 90, 30))), (
                        target, image.getpixel((0, 0)))
                if source == cmyk_alpha:
                    assert list(image.getchannel("A").getdata()) == [255, 128, 255, 255]
                elif suffix == ".png":
                    assert list(image.getchannel("A").getdata()) == [255, 128, 0, 255]
            assert (source.stat().st_size, source.stat().st_mtime_ns) == before[source]

    # ManualConvert on Gray ICC PSD -> PNG exercises ConvertEmbeddedIccGrayToSrgb.
    gray_manual_out = root / "gray-manual-png"
    gray_manual_out.mkdir()
    with dialog(exe, ["--batch-convert", gray_icc_psd], root) as (process, hwnd):
        wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "gray ICC inspection")
        set_format(hwnd, 1)  # PNG
        set_text(control(hwnd, 6204), str(gray_manual_out))
        command(hwnd, 1)
        finished(process, hwnd, "已完成 1；失败 0")
    gray_png_out = gray_manual_out / "gray-icc.png"
    assert gray_png_out.is_file()
    with Image.open(gray_png_out) as gimg:
        assert gimg.size == (2, 2)
        assert gimg.mode == "L" or gimg.mode == "RGB", gimg.mode
    # Compare real exports with the established viewer decoder's lossless RGB
    # conversion. This exercises CMYK normalization without using monitor pixels.
    reference = root / "reference"
    reference.mkdir()
    real_sources = [p for p, suffix, _ in sources if suffix is None]
    if real_sources:
        with dialog(exe, ["--batch-convert", *real_sources], root) as (process, hwnd):
            wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "inspection", timeout=180)
            set_format(hwnd, 1)
            set_text(control(hwnd, 6204), str(reference))
            command(hwnd, 1)
            expected = f"已完成 {len(real_sources)}；失败 0"
            wait(process, lambda: expected in text(control(hwnd, 6211)) and
                "正在后台处理" not in text(control(hwnd, 6211)), expected, timeout=180)
        # JPEG is lossy and has no content-independent MAE < 5 guarantee.
        # Encode the independent lossless Viewer reference with the same batch
        # JPEG defaults, then compare decoded pixels rather than relaxing a
        # numerical tolerance. PNG outputs retain exact RGBA comparison.
        jpeg_sources = [p for p in real_sources if p.with_suffix(".jpg").exists()]
        jpeg_reference = root / "reference-jpeg"
        if jpeg_sources:
            jpeg_reference.mkdir()
            with dialog(exe, ["--batch-convert", *(
                    reference / (p.stem + ".png") for p in jpeg_sources)], root) as (process, hwnd):
                wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)), "JPEG reference inspection", timeout=180)
                set_format(hwnd, 0)
                set_text(control(hwnd, 6204), str(jpeg_reference))
                command(hwnd, 1)
                finished(process, hwnd, f"已完成 {len(jpeg_sources)}；失败 0")
        for source in real_sources:
            exported = next(p for p in (source.with_suffix(".jpg"), source.with_suffix(".png")) if p.exists())
            expected_path = ((jpeg_reference / (source.stem + ".jpg"))
                if exported.suffix == ".jpg" else (reference / (source.stem + ".png")))
            mode = "RGB" if exported.suffix == ".jpg" else "RGBA"
            with Image.open(exported) as actual, Image.open(expected_path) as expected:
                difference = ImageChops.difference(actual.convert(mode), expected.convert(mode))
                mean = ImageStat.Stat(difference).mean
                assert all(channel == 0 for channel in mean), (source, mean)
                print(f"Decoder + matching encoder reference: {source.name}: mean absolute error {mean}")

    # The PSD/PSB shell route starts conversion automatically, so cancellation
    # must retire the remaining serial tasks through the same worker path.
    # Use independent project-local copies to avoid the input de-duplication
    # rule and retain every source for the post-close check.
    if real_sources:
        psd_cancel_sources = []
        psd_cancel_before = {}
        for number in range(48):
            source = root / f"psd-cancel-{number}{real_sources[0].suffix}"
            shutil.copyfile(real_sources[0], source)
            psd_cancel_sources.append(source)
            psd_cancel_before[source] = (source.stat().st_size, source.stat().st_mtime_ns)
        with dialog(exe, ["--export-image", *psd_cancel_sources], root) as (process, hwnd):
            command(hwnd, 6213)
            wait(process, lambda: user.IsWindowEnabled(control(hwnd, 1)) and
                "正在后台处理" not in text(control(hwnd, 6211)) and
                "正在取消剩余" not in text(control(hwnd, 6211)),
                "PSD auto-export cancellation settles", timeout=180)
            summary = text(control(hwnd, 6211))
            assert "已取消 0；" not in summary, summary
            outputs = [path for path in root.iterdir()
                if path.stem.startswith("psd-cancel-") and path.suffix.lower() in (".jpg", ".png")]
            assert len(outputs) < len(psd_cancel_sources), (summary, outputs)
            assert not list(root.glob(".qiewer_*")), "PSD cancellation leaked an owned stage"
        assert all((source.stat().st_size, source.stat().st_mtime_ns) == identity
            for source, identity in psd_cancel_before.items())
    print(f"PASS: PSD/PSB automatic export, full dimensions, alpha, RGB output, failure continuation, "
          f"source retention, numbered collisions and automatic-export cancellation. Artifacts: {root}")
    return 0


def in_app_export_main():
    """End-to-end production GUI regression for all 4 in-app AutoExportImage context menus + CMYK/ICC."""
    import math
    from PIL import Image
    if len(sys.argv) < 4:
        raise SystemExit("Usage: test_batch_conversion_gui.py --in-app-export <Qiewer.exe> <test_artifacts_dir>")
    exe, output = (Path(arg).resolve() for arg in sys.argv[2:4])
    if not output.is_relative_to(ROOT):
        raise ValueError("test outputs must stay in project")
    # Stay on the calling process desktop (where subprocess.Popen launches Qiewer)
    # instead of calling bind_input_desktop(), so EnumWindows and dialog() see all windows.
    global _capture_desktop
    _capture_desktop = kernel32.GetCurrentThreadId()
    try:
        user.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
    except Exception:
        pass

    root = output / f"in-app-export-{time.monotonic_ns()}"
    root.mkdir(parents=True)

    user.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user.ScreenToClient.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
    user.GetMenuItemCount.argtypes = [wintypes.HMENU]
    user.GetMenuItemCount.restype = ctypes.c_int
    user.GetMenuItemID.argtypes = [wintypes.HMENU, ctypes.c_int]
    user.GetMenuItemID.restype = wintypes.UINT
    user.GetMenuState.argtypes = [wintypes.HMENU, wintypes.UINT, wintypes.UINT]
    user.GetMenuState.restype = wintypes.UINT
    user.GetMenuStringW.argtypes = [wintypes.HMENU, wintypes.UINT, wintypes.LPWSTR, ctypes.c_int, wintypes.UINT]
    user.GetMenuStringW.restype = ctypes.c_int
    user.GetMenuItemRect.argtypes = [wintypes.HWND, wintypes.HMENU, wintypes.UINT, ctypes.POINTER(wintypes.RECT)]
    user.GetMenuItemRect.restype = wintypes.BOOL
    user.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
    user.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    user.SendMessageW.restype = ctypes.c_ssize_t

    def mul_div_dpi(value, dpi):
        clamped = max(96, dpi)
        return (value * clamped + 48) // 96

    def class_name(hwnd):
        buf = ctypes.create_unicode_buffer(128)
        user.GetClassNameW(hwnd, buf, len(buf))
        return buf.value

    def find_owned_popup(pid, cls_name="QiewerContextPopup"):
        found = []
        @Callback
        def visit(hwnd, _):
            owner_pid = wintypes.DWORD()
            user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner_pid))
            if owner_pid.value == pid and class_name(hwnd) == cls_name and user.IsWindowVisible(hwnd):
                found.append(hwnd)
            return True
        user.EnumWindows(visit, 0)
        return found[0] if found else 0

    def find_win32_menu(pid):
        return find_owned_popup(pid, "#32768")

    def client_size(hwnd):
        r = wintypes.RECT()
        assert user.GetClientRect(hwnd, ctypes.byref(r))
        return r.right - r.left, r.bottom - r.top

    def to_screen(hwnd, cx, cy):
        pt = wintypes.POINT(int(cx), int(cy))
        assert user.ClientToScreen(hwnd, ctypes.byref(pt))
        return pt.x, pt.y

    def post_context_menu(hwnd, cx, cy):
        sx, sy = to_screen(hwnd, cx, cy)
        lp = (sy << 16) | (sx & 0xFFFF)
        assert user.PostMessageW(hwnd, 0x007B, hwnd, lp)

    def open_popup_for_canvas(process, main_hwnd, min_height_dip=140):
        dpi = user.GetDpiForWindow(main_hwnd) or 96
        min_h = mul_div_dpi(min_height_dip, dpi)
        cw, ch = client_size(main_hwnd)
        deadline = time.monotonic() + 25.0
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise AssertionError(f"viewer exited prematurely: {process.returncode}")
            post_context_menu(main_hwnd, cw // 2, ch // 2)
            time.sleep(0.15)
            popup = find_owned_popup(process.pid, "QiewerContextPopup")
            if popup:
                r = bounds(popup)
                if r.bottom - r.top >= min_h:
                    return popup
                # Dismiss incomplete popup (e.g. while initial image load was active)
                user.PostMessageW(popup, 0x0100, 0x1B, 1)  # WM_KEYDOWN VK_ESCAPE
                time.sleep(0.15)
        raise AssertionError("timed out waiting for full canvas QiewerContextPopup")

    def click_popup_row(popup, row_index):
        dpi = user.GetDpiForWindow(popup) or 96
        margin = mul_div_dpi(4, dpi)
        row_h = mul_div_dpi(29, dpi)
        pw, _ = client_size(popup)
        y = margin + row_index * row_h + row_h // 2
        x = pw // 2
        user.PostMessageW(popup, 0x0202, 0, (y << 16) | (x & 0xFFFF))  # WM_LBUTTONUP

    def run_and_close_export_dialog(process, main_hwnd, expected_stem, expected_suffix, expected_size, out_dir):
        panel = wait(process, lambda: next(iter(windows(process.pid)), 0), "in-app export dialog")
        assert text(panel) == "导出图片", f"unexpected dialog title: {text(panel)!r}"
        wait(process, lambda: send(control(panel, 6209), 0x1004) == 1, "dialog row count == 1")
        finished(process, panel, "已完成 1；失败 0")
        assert user.PostMessageW(panel, 0x0010, 0, 0)
        wait(process, lambda: user.IsWindowEnabled(main_hwnd), "main window re-enabled after export dialog")
        candidates = [p for p in out_dir.iterdir()
                      if p.is_file() and p.stem.startswith(expected_stem) and p.suffix.lower() in (".jpg", ".png")]
        assert len(candidates) >= 1, f"expected export for {expected_stem} in {list(out_dir.iterdir())}"
        target = out_dir / (expected_stem + expected_suffix)
        assert target.exists(), f"missing expected output {target}: {candidates}"
        with Image.open(target) as img:
            assert img.size == expected_size, (target, img.size, expected_size)
        return target

    @contextmanager
    def viewer(args):
        env = os.environ.copy()
        env.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_VERBOSE_DIAGNOSTICS="1",
                   QIEWER_CONTROLLED_GUI_TEST_ROOT=str(root),
                   TEMP=str(root), TMP=str(root))
        proc = subprocess.Popen([str(exe), *map(str, args)], env=env)
        hwnd = 0
        try:
            hwnd = wait(proc, lambda: next(iter(windows(proc.pid, "QiewerWindow")), 0), "viewer window")
            focus_capture_target(hwnd)
            yield proc, hwnd
        finally:
            if proc.poll() is None:
                if hwnd:
                    user.PostMessageW(hwnd, 0x0010, 0, 0)
                try:
                    proc.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5)

    # ------------------------------------------------------------------
    # 1. Normal Canvas context menu across PSD, transparent PSD, PSB, AI, RAW, JPG
    # ------------------------------------------------------------------
    import argparse
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--real-psd", nargs="?", const=desktop_sample("zzz131211.psd"))
    parser.add_argument("--real-semi-psd")
    parser.add_argument("--real-psb", nargs="?", const=desktop_sample("312x83mm.psb"))
    parser.add_argument("--real-ai", nargs="?", const=desktop_sample("qiwer_logo2.ai"))
    parser.add_argument("--real-raw", nargs="?", const=desktop_sample("sony_nex3.arw"))
    parser.add_argument("--real-cmyk-psd", nargs="?", const=desktop_sample("312x83mm.psd"))
    opts = parser.parse_args(sys.argv[4:])

    def _validated_real(arg_value):
        if not arg_value:
            return None
        return resolve_local_test_input(arg_value, ROOT)

    def _psd_dimensions(path: Path):
        with path.open("rb") as stream:
            hdr = stream.read(26)
        assert hdr[:4] == b"8BPS", path
        _, _, _, h, w, _, _ = struct.unpack(">H6sHIIHH", hdr[4:])
        return (w, h)

    canvas_dir = root / "canvas"
    canvas_dir.mkdir()
    psd_src = canvas_dir / "sample_psd.psd"
    semi_src = canvas_dir / "sample_semi.psd"
    psb_src = canvas_dir / "sample_psb.psb"
    ai_src = canvas_dir / "sample_ai.ai"
    jpg_src = canvas_dir / "sample_jpg.jpg"

    real_psd = _validated_real(opts.real_psd)
    real_semi_psd = _validated_real(opts.real_semi_psd)
    real_psb = _validated_real(opts.real_psb)
    real_ai = _validated_real(opts.real_ai)
    real_raw = _validated_real(opts.real_raw)
    real_cmyk_psd = _validated_real(opts.real_cmyk_psd)

    if real_psd:
        shutil.copyfile(real_psd, psd_src)
    else:
        _write_psd_fixture(psd_src, 1, 101, 55, 3, 3,
                           bytes((180,) * (101 * 55)) + bytes((90,) * (101 * 55)) + bytes((30,) * (101 * 55)))
    if real_semi_psd:
        shutil.copyfile(real_semi_psd, semi_src)
    else:
        alpha_plane = bytes([0 if (i % 5 == 0) else (128 if i % 3 == 0 else 255) for i in range(40 * 40)])
        _write_psd_fixture(semi_src, 1, 40, 40, 4, 3,
                           bytes((40,) * (40 * 40)) + bytes((160,) * (40 * 40)) + bytes((220,) * (40 * 40)) + alpha_plane)
    if real_psb:
        shutil.copyfile(real_psb, psb_src)
    else:
        _write_psd_fixture(psb_src, 2, 101, 55, 3, 3,
                           bytes((60,) * (101 * 55)) + bytes((140,) * (101 * 55)) + bytes((200,) * (101 * 55)))
    if real_ai:
        shutil.copyfile(real_ai, ai_src)
    else:
        _write_minimal_two_page_ai(ai_src)
    shutil.copyfile(ROOT / "tools/test_assets/jpeg_exif/left01.jpg", jpg_src)
    psd_size = _psd_dimensions(psd_src)
    semi_size = _psd_dimensions(semi_src)
    psb_size = _psd_dimensions(psb_src)
    psd_bytes = psd_src.read_bytes()

    # Measure ordinary JPG menu height and confirm no "导出图片" row exists.
    with viewer([jpg_src]) as (proc, hwnd):
        jpg_popup = open_popup_for_canvas(proc, hwnd, min_height_dip=140)
        jpg_popup_rect = bounds(jpg_popup)
        jpg_popup_h = jpg_popup_rect.bottom - jpg_popup_rect.top
        # Row index 1 on JPG is a separator (9 DIP tall), not "导出图片", so clicking it is ignored.
        click_popup_row(jpg_popup, 1)
        time.sleep(0.25)
        assert not windows(proc.pid), "JPG context menu unexpectedly opened batch conversion"
        if find_owned_popup(proc.pid, "QiewerContextPopup"):
            user.PostMessageW(jpg_popup, 0x0100, 0x1B, 1)

    # PSD: Esc dismissal + stale WM_COMMAND guard + export + collision _2 export.
    with viewer([psd_src]) as (proc, hwnd):
        psd_popup = open_popup_for_canvas(proc, hwnd, min_height_dip=140)
        psd_popup_rect = bounds(psd_popup)
        psd_popup_h = psd_popup_rect.bottom - psd_popup_rect.top
        dpi = user.GetDpiForWindow(hwnd) or 96
        assert psd_popup_h >= jpg_popup_h + mul_div_dpi(20, dpi), (
            f"PSD menu height ({psd_popup_h}) should exceed JPG menu height ({jpg_popup_h}) by ~1 row")
        user.PostMessageW(psd_popup, 0x0100, 0x1B, 1)  # VK_ESCAPE
        wait(proc, lambda: not find_owned_popup(proc.pid), "PSD popup closed by Esc")
        # Stale WM_COMMAND for kContextExportImage (1119) after Esc must be a no-op.
        user.PostMessageW(hwnd, 0x0111, 1119, 0)
        time.sleep(0.25)
        assert not windows(proc.pid), "stale WM_COMMAND 1119 opened export dialog after Esc"

        # Now open again and export via click on item 1 ("导出图片").
        psd_popup = open_popup_for_canvas(proc, hwnd)
        click_popup_row(psd_popup, 1)
        run_and_close_export_dialog(proc, hwnd, "sample_psd", ".jpg", psd_size, canvas_dir)

        # Second export must auto-number to sample_psd_2.jpg and keep source untouched.
        psd_popup = open_popup_for_canvas(proc, hwnd)
        click_popup_row(psd_popup, 1)
        panel = wait(proc, lambda: next(iter(windows(proc.pid)), 0), "second PSD export dialog")
        finished(proc, panel, "已完成 1；失败 0")
        user.PostMessageW(panel, 0x0010, 0, 0)
        wait(proc, lambda: user.IsWindowEnabled(hwnd), "main enabled after second export")
        assert (canvas_dir / "sample_psd_2.jpg").exists(), "collision auto-numbering missing"
        assert psd_src.read_bytes() == psd_bytes

    # Transparent PSD -> PNG, PSB -> JPG, AI -> JPG/PNG (multi-page streaming + 144 DPI).
    for path, stem, suffix, size in (
        (semi_src, "sample_semi", ".png", semi_size),
        (psb_src, "sample_psb", ".jpg", psb_size),
    ):
        with viewer([path]) as (proc, hwnd):
            popup = open_popup_for_canvas(proc, hwnd)
            click_popup_row(popup, 1)
            out = run_and_close_export_dialog(proc, hwnd, stem, suffix, size, canvas_dir)
            if suffix == ".png":
                with Image.open(out) as img:
                    assert img.mode == "RGBA", (out, img.mode)
                    assert min(img.getchannel("A").getdata()) < 255

    with viewer([ai_src]) as (proc, hwnd):
        popup = open_popup_for_canvas(proc, hwnd)
        click_popup_row(popup, 1)
        panel = wait(proc, lambda: next(iter(windows(proc.pid)), 0), "AI in-app export dialog")
        finished(proc, panel, "已完成 1；失败 0")
        user.PostMessageW(panel, 0x0010, 0, 0)
        wait(proc, lambda: user.IsWindowEnabled(hwnd), "main enabled after AI export")
        ai_outputs = [p for p in canvas_dir.iterdir()
                      if p.stem.startswith("sample_ai") and p.suffix.lower() in (".png", ".jpg")]
        assert len(ai_outputs) >= 1, list(canvas_dir.iterdir())
        if not real_ai:
            page1 = canvas_dir / "sample_ai_page_1.jpg"
            page2 = canvas_dir / "sample_ai_page_2.png"
            assert page1.exists() and page2.exists(), ai_outputs
            with Image.open(page1) as img1, Image.open(page2) as img2:
                assert img1.size == (400, 200), img1.size
                assert img2.size == (240, 160), img2.size
                assert all(abs(d - 144) <= 1 for d in img1.info.get("dpi", ())), img1.info
                assert all(abs(d - 144) <= 1 for d in img2.info.get("dpi", ())), img2.info
        else:
            with Image.open(ai_outputs[0]) as img:
                assert min(img.size) >= 100, (ai_outputs[0], img.size)

    if real_raw:
        raw_src = canvas_dir / ("sample_raw" + real_raw.suffix)
        shutil.copyfile(real_raw, raw_src)
        with viewer([raw_src]) as (proc, hwnd):
            popup = open_popup_for_canvas(proc, hwnd)
            click_popup_row(popup, 1)
            panel = wait(proc, lambda: next(iter(windows(proc.pid)), 0), "RAW in-app export dialog")
            wait(proc, lambda: "已完成 1；失败 0" in text(control(panel, 6211)) and
                 "正在后台处理" not in text(control(panel, 6211)), "RAW full export", timeout=120)
            user.PostMessageW(panel, 0x0010, 0, 0)
            wait(proc, lambda: user.IsWindowEnabled(hwnd), "main enabled after RAW export")
            raw_out = canvas_dir / "sample_raw.jpg"
            assert raw_out.exists(), list(canvas_dir.iterdir())
            with Image.open(raw_out) as img:
                assert img.size[0] >= 2000 and img.size[1] >= 1500, (raw_out, img.size)

    # ------------------------------------------------------------------
    # 2. Compare Pane context menu (ShowComparePaneContextMenu)
    # ------------------------------------------------------------------
    compare_dir = root / "compare"
    compare_dir.mkdir()
    cmp_left = compare_dir / "cmp_left.psd"
    cmp_right = compare_dir / "cmp_right.psb"
    shutil.copyfile(psd_src, cmp_left)
    shutil.copyfile(psb_src, cmp_right)

    with viewer(["--compare-files", cmp_left, cmp_right]) as (proc, hwnd):
        cw, ch = client_size(hwnd)
        # Right-click Pane 1 (right half) while Pane 0 is active; retry briefly while
        # Compare startup decode settles, then inspect #32768 menu.
        right_cx, right_cy = (cw * 3) // 4, ch // 2
        menu_win = 0
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline and not menu_win:
            if proc.poll() is not None:
                raise AssertionError(f"compare viewer exited: {proc.returncode}")
            post_context_menu(hwnd, right_cx, right_cy)
            time.sleep(0.25)
            menu_win = find_win32_menu(proc.pid)
        assert menu_win, "Compare pane #32768 menu did not open"
        hmenu = user.SendMessageW(menu_win, 0x01E1, 0, 0)  # MN_GETHMENU
        assert hmenu, "MN_GETHMENU returned null"
        item_count = user.GetMenuItemCount(hmenu)
        export_idx = -1
        for i in range(item_count):
            if user.GetMenuItemID(hmenu, i) == 1159:
                label_buf = ctypes.create_unicode_buffer(64)
                user.GetMenuStringW(hmenu, i, label_buf, len(label_buf), 0x0400)  # MF_BYPOSITION
                state_flags = user.GetMenuState(hmenu, i, 0x0400)
                assert label_buf.value == "导出图片", f"unexpected label {label_buf.value!r}"
                assert (state_flags & 0x0003) == 0, f"expected enabled menu item, flags={state_flags}"
                export_idx = i
                break
        assert export_idx >= 0, "kCompareExportPaneImage (1159) not found in Compare context menu"

        # Move pointer onto Pane 0 while menu stays open to confirm frozen Pane 1 capture!
        left_sx, left_sy = to_screen(hwnd, cw // 4, ch // 2)
        user.SetCursorPos(left_sx, left_sy)
        # Select item index via keyboard messages directly on #32768 so it works even on non-input desktops.
        # Note: Win32 #32768 skips MF_SEPARATOR (0x0800) on VK_DOWN, but still visits MF_GRAYED items.
        down_steps = sum(
            1 for j in range(export_idx + 1)
            if (user.GetMenuState(hmenu, j, 0x0400) & 0x0800) == 0
        )
        for _ in range(down_steps):
            user.PostMessageW(menu_win, 0x0100, 0x28, 1)  # VK_DOWN
            time.sleep(0.03)
        user.PostMessageW(menu_win, 0x0100, 0x0D, 1)  # VK_RETURN
        run_and_close_export_dialog(proc, hwnd, "cmp_right", ".jpg", psb_size, compare_dir)
        assert not (compare_dir / "cmp_left.jpg").exists(), "Pane 0 was unexpectedly exported instead of Pane 1"

        # Now test Pane 0 as well.
        post_context_menu(hwnd, cw // 4, ch // 2)
        menu_win = wait(proc, lambda: find_win32_menu(proc.pid), "Compare pane 0 #32768 menu")
        hmenu = user.SendMessageW(menu_win, 0x01E1, 0, 0)
        export_idx = next(i for i in range(user.GetMenuItemCount(hmenu)) if user.GetMenuItemID(hmenu, i) == 1159)
        down_steps = sum(
            1 for j in range(export_idx + 1)
            if (user.GetMenuState(hmenu, j, 0x0400) & 0x0800) == 0
        )
        for _ in range(down_steps):
            user.PostMessageW(menu_win, 0x0100, 0x28, 1)
            time.sleep(0.03)
        user.PostMessageW(menu_win, 0x0100, 0x0D, 1)
        run_and_close_export_dialog(proc, hwnd, "cmp_left", ".jpg", psd_size, compare_dir)

    # ------------------------------------------------------------------
    # 3. Normal Thumbnail Browser context menu (ShowNormalThumbnailBrowserContextMenu)
    # ------------------------------------------------------------------
    norm_thumb_dir = root / "norm_thumb"
    norm_thumb_dir.mkdir()
    nt_first = norm_thumb_dir / "01_first.jpg"
    nt_second = norm_thumb_dir / "02_second.psd"
    nt_third = norm_thumb_dir / "03_third.psb"
    shutil.copyfile(ROOT / "tools/test_assets/jpeg_exif/left01.jpg", nt_first)
    shutil.copyfile(psd_src, nt_second)
    shutil.copyfile(psb_src, nt_third)

    with viewer([nt_first]) as (proc, hwnd):
        user.MoveWindow(hwnd, 40, 40, 1280, 800, True)
        time.sleep(0.35)
        dpi = user.GetDpiForWindow(hwnd) or 96
        cw, ch = client_size(hwnd)
        # Trigger kButtonThumbnailList (1028) to enter Normal Thumbnail Browser, wait for sidebar transition.
        user.PostMessageW(hwnd, 0x0111, 1028, 0)  # WM_COMMAND BN_CLICKED kButtonThumbnailList
        time.sleep(0.5)
        sidebar_w = mul_div_dpi(280, dpi)
        grid_left = float(sidebar_w)
        avail_w = max(1.0, (cw - grid_left) - 2.0 * (18.0 * dpi / 96.0))
        gap = 18.0 * dpi / 96.0
        pref = min(142.0 * dpi / 96.0, max(82.0 * dpi / 96.0, avail_w / 5.2))
        target_w = max(pref, 90.0 * dpi / 96.0)
        cols = max(1, int(math.floor((avail_w + gap) / (target_w + gap))))
        cell = min(avail_w, max(90.0 * dpi / 96.0, (avail_w - gap * max(0, cols - 1)) / cols))
        cell_h = cell * (4.0 / 3.0)
        content_left = grid_left + 18.0 * dpi / 96.0
        content_top = (82.0 + 18.0) * dpi / 96.0
        card0 = (int(content_left + cell * 0.5), int(content_top + cell_h * 0.5))
        card1 = (int(content_left + cell + gap + cell * 0.5), int(content_top + cell_h * 0.5))

        # Marquee-select Card 0 + Card 1 from empty space below row 0 so
        # normalThumbnailSelection_ contains 2 items, then right-click Card 1
        # (02_second.psd) and confirm ONLY 02_second.psd exports.
        marquee_start = (int(content_left + cell + gap + cell * 0.5), int(content_top + cell_h + 24.0 * dpi / 96.0))
        marquee_end = (card0[0], card0[1])
        user.PostMessageW(hwnd, 0x0201, 0x0001, (marquee_start[1] << 16) | (marquee_start[0] & 0xFFFF))
        time.sleep(0.05)
        user.PostMessageW(hwnd, 0x0200, 0x0001, (marquee_end[1] << 16) | (marquee_end[0] & 0xFFFF))
        time.sleep(0.05)
        user.PostMessageW(hwnd, 0x0202, 0, (marquee_end[1] << 16) | (marquee_end[0] & 0xFFFF))
        time.sleep(0.15)
        post_context_menu(hwnd, card1[0], card1[1])
        thumb_popup = wait(proc, lambda: find_owned_popup(proc.pid, "QiewerContextPopup"),
                           "Normal thumbnail card QiewerContextPopup")
        # Thumbnail card popup only has 2 items (~66 DIP), verifying we did NOT hit canvas menu!
        tp_rect = bounds(thumb_popup)
        assert (tp_rect.bottom - tp_rect.top) < mul_div_dpi(100, dpi), tp_rect
        click_popup_row(thumb_popup, 1)
        run_and_close_export_dialog(proc, hwnd, "02_second", ".jpg", psd_size, norm_thumb_dir)
        assert not (norm_thumb_dir / "03_third.jpg").exists()

    # ------------------------------------------------------------------
    # 4. Compare Thumbnail Browser context menu (ShowCompareThumbnailBrowserContextMenu)
    # ------------------------------------------------------------------
    cmp_thumb_dir = root / "cmp_thumb"
    cmp_thumb_dir.mkdir()
    ct_a = cmp_thumb_dir / "01_a.jpg"
    ct_b = cmp_thumb_dir / "02_b.jpg"
    ct_psd = cmp_thumb_dir / "03_target.psd"
    shutil.copyfile(ROOT / "tools/test_assets/jpeg_exif/left01.jpg", ct_a)
    shutil.copyfile(ROOT / "tools/test_assets/jpeg_exif/left01.jpg", ct_b)
    shutil.copyfile(psd_src, ct_psd)

    with viewer(["--compare-files", ct_a, ct_b]) as (proc, hwnd):
        user.MoveWindow(hwnd, 40, 40, 1400, 800, True)
        time.sleep(0.8)
        dpi = user.GetDpiForWindow(hwnd) or 96
        cw, ch = client_size(hwnd)
        # Click inside Pane 1 (right pane) to make Pane 1 active, then toggle its thumbnail browser.
        pane1_cx, pane1_cy = (cw * 3) // 4, ch // 2
        user.PostMessageW(hwnd, 0x0201, 0x0001, (pane1_cy << 16) | (pane1_cx & 0xFFFF))
        user.PostMessageW(hwnd, 0x0202, 0, (pane1_cy << 16) | (pane1_cx & 0xFFFF))
        time.sleep(0.15)
        user.PostMessageW(hwnd, 0x0111, 1028, 0)  # WM_COMMAND BN_CLICKED kButtonThumbnailList
        time.sleep(0.5)
        pane_left = cw * 0.5
        pane_w = cw * 0.5
        cmp_sidebar = min(238.0 * dpi / 96.0, max(178.0 * dpi / 96.0, pane_w * 0.30))
        c_grid_left = pane_left + cmp_sidebar
        c_avail_w = max(1.0, (cw - c_grid_left) - 2.0 * (12.0 * dpi / 96.0))
        c_gap = 12.0 * dpi / 96.0
        c_pref = min(118.0 * dpi / 96.0, max(74.0 * dpi / 96.0, c_avail_w / 4.4))
        c_target = max(c_pref, 90.0 * dpi / 96.0)
        c_cols = max(1, int(math.floor((c_avail_w + c_gap) / (c_target + c_gap))))
        c_cell = min(c_avail_w, max(90.0 * dpi / 96.0, (c_avail_w - c_gap * max(0, c_cols - 1)) / c_cols))
        c_cell_h = c_cell * (4.0 / 3.0)
        c_content_left = c_grid_left + 12.0 * dpi / 96.0
        c_content_top = (76.0 + 44.0) * dpi / 96.0
        # Card 0 is 02_b.jpg, Card 1 is 03_target.psd (because Original 01_a.jpg is excluded).
        c_card1 = (int(c_content_left + c_cell + c_gap + c_cell * 0.5), int(c_content_top + c_cell_h * 0.5))
        post_context_menu(hwnd, c_card1[0], c_card1[1])
        cthumb_popup = wait(proc, lambda: find_owned_popup(proc.pid, "QiewerContextPopup"),
                            "Compare thumbnail card QiewerContextPopup")
        assert (bounds(cthumb_popup).bottom - bounds(cthumb_popup).top) < mul_div_dpi(100, dpi)
        click_popup_row(cthumb_popup, 1)
        run_and_close_export_dialog(proc, hwnd, "03_target", ".jpg", psd_size, cmp_thumb_dir)

    # ------------------------------------------------------------------
    # 5. Opaque CMYK PSD with REAL embedded CMYK ICC profile (1039) + optional real CMYK PSD
    # ------------------------------------------------------------------
    cmyk_dir = root / "cmyk_icc"
    cmyk_dir.mkdir()
    rswop_path = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32/spool/drivers/color/RSWOP.icm"
    assert rswop_path.exists(), f"missing standard Windows CMYK ICC profile: {rswop_path}"
    rswop_bytes = rswop_path.read_bytes()
    cmyk_icc_psd = cmyk_dir / "cmyk_rswop.psd"
    _write_psd_fixture(
        cmyk_icc_psd, 1, 2, 2, 4, 4,
        bytes((20,) * 4) + bytes((180,) * 4) + bytes((220,) * 4) + bytes((240,) * 4),
        icc_profile=rswop_bytes,
    )
    export_inputs = [cmyk_icc_psd]
    real_cmyk_copy = None
    real_cmyk_size = None
    if real_cmyk_psd:
        real_cmyk_copy = cmyk_dir / "real_cmyk.psd"
        shutil.copyfile(real_cmyk_psd, real_cmyk_copy)
        real_cmyk_size = _psd_dimensions(real_cmyk_copy)
        export_inputs.append(real_cmyk_copy)

    with dialog(exe, ["--export-image", *export_inputs], root) as (proc, hwnd):
        finished(proc, hwnd, f"已完成 {len(export_inputs)}；失败 0")
    out_cmyk_icc = cmyk_dir / "cmyk_rswop.jpg"
    assert out_cmyk_icc.exists(), list(cmyk_dir.iterdir())
    with Image.open(out_cmyk_icc) as img:
        assert img.mode == "CMYK", (out_cmyk_icc, img.mode)
        assert img.size == (2, 2), (out_cmyk_icc, img.size)
        assert img.info.get("icc_profile") == rswop_bytes, "CMYK ICC profile was altered or stripped"
    if real_cmyk_copy is not None:
        out_real_cmyk = cmyk_dir / "real_cmyk.jpg"
        assert out_real_cmyk.exists()
        with Image.open(out_real_cmyk) as img:
            assert img.size == real_cmyk_size, img.size
            assert img.mode == "CMYK", img.mode

    print(f"PASS: In-app canvas, Compare pane, Normal thumbnail, Compare thumbnail AutoExportImage menus + CMYK ICC. Artifacts: {root}")
    return 0


if __name__ == "__main__":
    if len(sys.argv) >= 4 and sys.argv[1] == "--psd-export":
        raise SystemExit(psd_export_main())
    if len(sys.argv) >= 4 and sys.argv[1] == "--in-app-export":
        raise SystemExit(in_app_export_main())
    raise SystemExit(main())
