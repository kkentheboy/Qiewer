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

    # The legacy single-file Shell command must finish without any panel.
    env = os.environ.copy()
    env.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_CONTROLLED_GUI_TEST_ROOT=str(root),
        TEMP=str(root), TMP=str(root))
    result = subprocess.run([str(exe), "--quick-compress", str(jpg)], env=env, timeout=45)
    assert result.returncode == 0
    assert list(root.glob("*_compressed*.jpg"))
    assert jpg.read_bytes() == originals[jpg]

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


def psd_export_main():
    """Explicit manual production test: <exe> <project-output> [real PSD/PSB...]."""
    from PIL import Image, ImageChops, ImageStat
    exe, output = (Path(arg).resolve() for arg in sys.argv[2:4])
    if not output.is_relative_to(ROOT):
        raise ValueError("test outputs must stay in project")
    root = output / f"psd-export-{time.monotonic_ns()}"
    root.mkdir(parents=True)
    sources = []
    # Deterministic alpha/channel tests complement the explicitly supplied real corpus.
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
    for index, arg in enumerate(sys.argv[4:]):
        original = Path(arg).resolve()
        if not original.is_relative_to(ROOT):
            raise ValueError("real fixture must be inside project")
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
    # A rejected row must not prevent the remaining selection from exporting.
    for repetition in range(2):
        with dialog(exe, ["--export-psd", broken, *(p for p, _, _ in sources)], root) as (process, hwnd):
            assert text(hwnd) == "PSD / PSB 导出图片"
            assert not user.IsWindowEnabled(control(hwnd, 6201))
            expected = f"已完成 {len(sources)}；失败 1"
            wait(process, lambda: expected in text(control(hwnd, 6211)) and
                "正在后台处理" not in text(control(hwnd, 6211)), expected, timeout=180)
            assert "原尺寸" in text(control(hwnd, 6216))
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
                assert image.mode in ("RGB", "RGBA"), (target, image.mode)
                if suffix == ".png":
                    assert list(image.getchannel("A").getdata()) == [255, 128, 0, 255]
            assert (source.stat().st_size, source.stat().st_mtime_ns) == before[source]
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
        with dialog(exe, ["--export-psd", *psd_cancel_sources], root) as (process, hwnd):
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


if __name__ == "__main__":
    raise SystemExit(psd_export_main() if len(sys.argv) >= 4 and sys.argv[1] == "--psd-export" else main())
