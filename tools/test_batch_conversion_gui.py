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
Callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user.EnumWindows.argtypes = [Callback, wintypes.LPARAM]
user.EnumChildWindows.argtypes = [wintypes.HWND, Callback, wintypes.LPARAM]
user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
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
user.ClientToScreen.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
user.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
user.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
user.RedrawWindow.argtypes = [wintypes.HWND, ctypes.c_void_p, wintypes.HRGN, wintypes.UINT]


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
def dialog(exe, arguments, run):
    env = os.environ.copy()
    env.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_VERBOSE_DIAGNOSTICS="1",
        QIEWER_CONTROLLED_GUI_TEST_ROOT=str(run),
        TEMP=str(run), TMP=str(run))
    process = subprocess.Popen([str(exe), *map(str, arguments)], env=env)
    hwnd = 0
    try:
        hwnd = wait(process, lambda: next(iter(windows(process.pid)), 0), "batch window")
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


def check_layout(hwnd, empty=False):
    clear = bounds(control(hwnd, 6208))
    notice = bounds(control(hwnd, 6216))
    assert notice.left > clear.right, "format explanation overlaps Clear"
    header = send(control(hwnd, 6209), 0x101F)  # LVM_GETHEADER
    assert send(header, 0x1200) == 8, "all eight task columns must remain visible in the header"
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
        "正在后台处理" not in text(control(hwnd, 6211)), expected)


def capture(hwnd, path):
    if os.environ.get("QIEWER_BATCH_SCREENSHOTS") == "1":
        from PIL import ImageGrab
        user.RedrawWindow(hwnd, None, None, 0x181)
        time.sleep(0.1)
        ImageGrab.grab(window=hwnd).save(path)


def check_row_repaint(hwnd, count, run):
    """Inspect presented pixels after native hover/selection invalidations.

    Do not call RedrawWindow or PrintWindow before sampling: a full repaint
    hides the partial-paint regression that previously erased task rows.
    """
    from PIL import ImageGrab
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
        image = ImageGrab.grab(bbox=(table_rect.left, top, table_rect.right,
                                    top + count * row_height), all_screens=True)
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
    from PIL import ImageGrab
    dpi = user.GetDpiForWindow(hwnd) or 96
    origin = client_origin(hwnd)
    x = origin.x + 300 * dpi // 96  # Exclude the section heading and accent.
    y = origin.y + 26 * dpi // 96
    right = bounds(control(hwnd, 6209)).right - 4 * dpi // 96
    area = ImageGrab.grab(bbox=(x, y, right, y + 3), all_screens=True)
    if any(min(pixel) < 250 for pixel in area.convert("RGB").getdata()):
        rect = bounds(hwnd)
        ImageGrab.grab(bbox=(rect.left, rect.top, rect.right, rect.bottom),
                       all_screens=True).save(run / "stale-card-edge.png")
        raise AssertionError("maximized card retains its old rounded edge/background")


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: test_batch_conversion_gui.py <exe> <project output directory>")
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
        dpi = user.GetDpiForWindow(hwnd) or 96
        user.MoveWindow(hwnd, 50, 50, 900 * dpi // 96, 620 * dpi // 96, True)
        send(hwnd, 0x0F)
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
        wait(process, lambda: "正在后台处理" not in text(control(hwnd, 6211)), "cancel settles")
        summary = text(control(hwnd, 6211))
        assert "已取消 0；" not in summary, summary
        assert len(list(cancelled_output.glob("*.png"))) < len(cancellation_sources)
        assert not list(cancelled_output.glob(".qiewer_*"))
    assert all(path.read_bytes() == originals[jpg] for path in cancellation_sources)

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


if __name__ == "__main__":
    raise SystemExit(main())
