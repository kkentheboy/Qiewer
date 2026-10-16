"""Bounded pixel regression for the navigation ribbon's final cleanup.

The normal entry point is an explicitly requested, owned-window GUI run.  The
``--self-test`` path is deliberately pure Python so it can validate the BMP,
mask, and baseline-difference helpers without importing Windows modules or
starting Qiewer.  This file is a developer tool, not a validation gate.
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading
import time
from typing import Any, Callable


PROJECT_ROOT = Path(__file__).resolve().parents[1]
ORANGE_MIN_RED = 150
ORANGE_MAX_GREEN = 205
ORANGE_MAX_BLUE = 145
ORANGE_MIN_RED_GREEN_DELTA = 65
ORANGE_MIN_RED_BLUE_DELTA = 90

WM_CLOSE = 0x0010
WM_COMMAND = 0x0111
BN_CLICKED = 0
K_BUTTON_SETTINGS = 1011
K_ID_SAVE = 2017
K_ID_CANCEL = 2018
K_ID_UI_ANIMATIONS = 2077
SETTINGS_SWITCH_ON = 2


def _rect_in_bounds(rect: tuple[int, int, int, int], width: int, height: int) -> tuple[int, int, int, int]:
    left = max(0, min(width, int(rect[0])))
    top = max(0, min(height, int(rect[1])))
    right = max(left, min(width, int(rect[2])))
    bottom = max(top, min(height, int(rect[3])))
    if right <= left or bottom <= top:
        raise ValueError(f"empty rectangle {rect} for {width}x{height}")
    return left, top, right, bottom


def hud_rect(width: int, height: int) -> tuple[int, int, int, int]:
    """Return a broad lower HUD corridor in client coordinates.

    The fixture is grayscale, so the orange mask cannot mistake image content
    for the ribbon.  The broad corridor intentionally includes the old and new
    metadata widths and positions, which catches stale pixels left behind when
    the metadata band narrows or moves.
    """
    return _rect_in_bounds((width // 8, height // 2, width, height), width, height)


def write_gray_bmp(path: Path, width: int = 640, height: int = 480) -> None:
    """Write a deterministic, varied grayscale 24-bit BMP without Pillow."""
    if width < 2 or height < 2:
        raise ValueError("fixture dimensions must be at least 2x2")
    row_bytes = ((width * 3 + 3) // 4) * 4
    pixel_bytes = row_bytes * height
    header = struct.pack(
        "<2sIHHI", b"BM", 54 + pixel_bytes, 0, 0, 54
    ) + struct.pack(
        "<IiiHHIIiiII", 40, width, height, 1, 24, 0, pixel_bytes,
        2835, 2835, 0, 0,
    )
    pixels = bytearray(pixel_bytes)
    # BMP rows are bottom-up.  Keep both fixtures byte-for-byte equal while
    # retaining enough texture to prove the application presented the image.
    for y in range(height):
        row = y * row_bytes
        for x in range(width):
            shade = 36 + ((x * 7 + y * 11 + (x ^ (y * 3))) % 184)
            offset = row + x * 3
            pixels[offset:offset + 3] = bytes((shade, shade, shade))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + pixels)


def read_bmp_rgb(path: Path) -> tuple[int, int, bytes]:
    """Read uncompressed 24/32-bit BMP pixels as top-down RGB bytes."""
    raw = path.read_bytes()
    if len(raw) < 54 or raw[:2] != b"BM":
        raise ValueError(f"not a BMP: {path}")
    pixel_offset = struct.unpack_from("<I", raw, 10)[0]
    dib_size = struct.unpack_from("<I", raw, 14)[0]
    if dib_size < 40 or len(raw) < 14 + dib_size:
        raise ValueError(f"unsupported BMP DIB: {path}")
    width, signed_height, planes, bits, compression = struct.unpack_from(
        "<iiHHI", raw, 18
    )
    if width <= 0 or signed_height == 0 or planes != 1 or bits not in (24, 32) or compression != 0:
        raise ValueError(
            f"unsupported BMP layout {width}x{signed_height} {planes=} {bits=} {compression=}"
        )
    height = abs(signed_height)
    bytes_per_pixel = bits // 8
    stride = ((width * bits + 31) // 32) * 4
    if pixel_offset + stride * height > len(raw):
        raise ValueError(f"truncated BMP pixels: {path}")
    rgb = bytearray(width * height * 3)
    for visual_y in range(height):
        source_y = visual_y if signed_height < 0 else height - 1 - visual_y
        source_row = pixel_offset + source_y * stride
        target_row = visual_y * width * 3
        for x in range(width):
            source = source_row + x * bytes_per_pixel
            target = target_row + x * 3
            blue, green, red = raw[source:source + 3]
            rgb[target:target + 3] = bytes((red, green, blue))
    return width, height, bytes(rgb)


def _is_orange(red: int, green: int, blue: int) -> bool:
    return (
        red >= ORANGE_MIN_RED
        and green <= ORANGE_MAX_GREEN
        and blue <= ORANGE_MAX_BLUE
        and red - green >= ORANGE_MIN_RED_GREEN_DELTA
        and red - blue >= ORANGE_MIN_RED_BLUE_DELTA
    )


def orange_pixels(
    rgb: bytes,
    width: int,
    height: int,
    rect: tuple[int, int, int, int] | None = None,
) -> set[int]:
    if len(rgb) != width * height * 3:
        raise ValueError(f"RGB buffer has {len(rgb)} bytes for {width}x{height}")
    left, top, right, bottom = _rect_in_bounds(
        rect if rect is not None else (0, 0, width, height), width, height
    )
    found: set[int] = set()
    for y in range(top, bottom):
        row = y * width * 3
        for x in range(left, right):
            offset = row + x * 3
            if _is_orange(rgb[offset], rgb[offset + 1], rgb[offset + 2]):
                found.add(y * width + x)
    return found


def new_orange_pixels(
    baseline: bytes,
    final: bytes,
    width: int,
    height: int,
    rect: tuple[int, int, int, int] | None = None,
) -> set[int]:
    """Find orange pixels that appeared since the settled baseline.

    Static orange UI (for example, a format badge) is present in both frames
    and therefore excluded.  The RGB delta check also avoids treating an
    unchanged mask result as a newly painted pixel.
    """
    if len(baseline) != len(final) or len(final) != width * height * 3:
        raise ValueError("baseline/final RGB dimensions differ")
    before = orange_pixels(baseline, width, height, rect)
    after = orange_pixels(final, width, height, rect)
    changed: set[int] = set()
    for pixel in after - before:
        offset = pixel * 3
        if max(
            abs(final[offset + channel] - baseline[offset + channel])
            for channel in range(3)
        ) >= 8:
            changed.add(pixel)
    return changed


def _assert_grayscale(rgb: bytes) -> None:
    if any(rgb[index] != rgb[index + 1] or rgb[index] != rgb[index + 2]
           for index in range(0, len(rgb), 3)):
        raise AssertionError("fixture is not grayscale")


def run_self_test() -> int:
    """Exercise all pure helpers without importing or starting a GUI."""
    scratch = PROJECT_ROOT / "test_artifacts"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="qiewer-ribbon-self-test-", dir=scratch) as temp:
        root = Path(temp)
        first = root / "00_wide.bmp"
        second = root / "01_narrow.bmp"
        write_gray_bmp(first)
        write_gray_bmp(second)
        if first.read_bytes() != second.read_bytes():
            raise AssertionError("identical grayscale fixtures differ")
        width, height, pixels = read_bmp_rgb(first)
        if (width, height) != (640, 480):
            raise AssertionError(f"unexpected fixture size {(width, height)}")
        _assert_grayscale(pixels)

        synthetic_width, synthetic_height = 20, 12
        baseline = bytearray(synthetic_width * synthetic_height * 3)
        final = bytearray(baseline)

        def paint(buffer: bytearray, x: int, y: int, color: tuple[int, int, int]) -> None:
            offset = (y * synthetic_width + x) * 3
            buffer[offset:offset + 3] = bytes(color)

        static_orange = (244, 122, 8)
        dynamic_orange = (255, 92, 0)
        paint(baseline, 18, 10, static_orange)
        paint(final, 18, 10, static_orange)
        paint(final, 11, 8, dynamic_orange)
        rect = hud_rect(synthetic_width, synthetic_height)
        if len(orange_pixels(bytes(baseline), synthetic_width, synthetic_height, rect)) != 1:
            raise AssertionError("baseline orange mask did not find static UI")
        added = new_orange_pixels(
            bytes(baseline), bytes(final), synthetic_width, synthetic_height, rect
        )
        if len(added) != 1 or (11, 8) not in {(pixel % synthetic_width, pixel // synthetic_width) for pixel in added}:
            raise AssertionError(f"baseline difference did not isolate dynamic pixel: {added}")
        if new_orange_pixels(
            bytes(final), bytes(final), synthetic_width, synthetic_height, rect
        ):
            raise AssertionError("identical frames reported new orange pixels")
        if hud_rect(2, 2) != (0, 1, 2, 2):
            raise AssertionError(f"HUD rectangle was not clamped: {hud_rect(2, 2)}")
    print("PASS: navigation ribbon cleanup helpers")
    return 0


def _require_project_path(value: Path, label: str, *, must_exist: bool = False) -> Path:
    resolved = value.expanduser().resolve()
    if not resolved.is_relative_to(PROJECT_ROOT):
        raise ValueError(f"{label} must stay inside the project: {resolved}")
    if must_exist and not resolved.is_file():
        raise FileNotFoundError(f"{label} does not exist: {resolved}")
    return resolved


def _wait_for_log(process: Any, log: Path, token: str, timeout: float) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"Qiewer exited with {process.returncode} waiting for {token}")
        text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
        if token in text:
            return text
        time.sleep(0.05)
    raise TimeoutError(f"timeout waiting for {token}; log={log}")


def _wait_until(
    predicate: Callable[[], bool],
    process: Any,
    label: str,
    timeout: float,
) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"Qiewer exited with {process.returncode} waiting for {label}")
        if predicate():
            return
        time.sleep(0.05)
    raise TimeoutError(f"timeout waiting for {label}")


def _window_pid(user32: Any, hwnd: int) -> int:
    process_id = wintypes.DWORD()
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(process_id))
    return int(process_id.value)


def _class_name(user32: Any, hwnd: int) -> str:
    value = ctypes.create_unicode_buffer(128)
    user32.GetClassNameW(hwnd, value, len(value))
    return value.value


def _owned_settings_window(user32: Any, pid: int, owner: int) -> int | None:
    matches: list[int] = []

    enum_windows_proc = ctypes.WINFUNCTYPE(
        wintypes.BOOL, wintypes.HWND, wintypes.LPARAM
    )

    @enum_windows_proc
    def callback(hwnd: int, _: int) -> bool:
        if not user32.IsWindow(hwnd) or _window_pid(user32, hwnd) != pid:
            return True
        if _class_name(user32, hwnd) != "QiewerSettingsWindow":
            return True
        if owner and int(user32.GetWindow(hwnd, 4) or 0) != owner:  # GW_OWNER
            return True
        matches.append(int(hwnd))
        return False

    user32.EnumWindows(callback, 0)
    return matches[0] if matches else None


def _make_wparam(control_id: int) -> int:
    return (BN_CLICKED << 16) | (control_id & 0xFFFF)


def _descendant_control(user32: Any, parent: int, control_id: int) -> int:
    # Settings content lives in its scroll host, while footer buttons are
    # direct children. GetDlgItem alone cannot locate both kinds.
    matches: list[int] = []
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumChildWindows.argtypes = [wintypes.HWND, callback_type, wintypes.LPARAM]
    user32.EnumChildWindows.restype = wintypes.BOOL
    user32.GetDlgCtrlID.argtypes = [wintypes.HWND]
    user32.GetDlgCtrlID.restype = ctypes.c_int

    @callback_type
    def inspect(child: int, _: int) -> bool:
        if user32.GetDlgCtrlID(child) == control_id:
            matches.append(int(child))
            return False
        return True

    user32.EnumChildWindows(parent, inspect, 0)
    return matches[0] if matches else 0


def _configure_animation_off(user32: Any, process: Any, main_hwnd: int) -> dict[str, int]:
    """Turn off UiAnimations through the owned production Settings dialog."""
    if not user32.PostMessageW(main_hwnd, WM_COMMAND, _make_wparam(K_BUTTON_SETTINGS), 0):
        raise OSError(ctypes.get_last_error(), "could not open owned Settings dialog")
    settings = 0
    try:
        _wait_until(
            lambda: bool(_owned_settings_window(user32, process.pid, main_hwnd)),
            process, "owned Settings dialog", 6.0,
        )
        settings = int(_owned_settings_window(user32, process.pid, main_hwnd) or 0)
        _wait_until(lambda: all(_descendant_control(user32, settings, item)
            for item in (K_ID_UI_ANIMATIONS, K_ID_SAVE, K_ID_CANCEL)),
            process, "owned Settings controls ready", 5.0)
        switch = _descendant_control(user32, settings, K_ID_UI_ANIMATIONS)
        save = _descendant_control(user32, settings, K_ID_SAVE)
        cancel = _descendant_control(user32, settings, K_ID_CANCEL)
        if not switch or not save or not cancel:
            raise RuntimeError("owned Settings controls for UiAnimations/save/cancel are missing")
        current = int(user32.GetPropW(switch, "Qiewer.SettingsSwitchState") or 0)
        if current != SETTINGS_SWITCH_ON:
            raise RuntimeError(f"expected UiAnimations to be enabled before toggle, state={current}")
        if not user32.PostMessageW(settings, WM_COMMAND, _make_wparam(K_ID_UI_ANIMATIONS), switch):
            raise OSError(ctypes.get_last_error(), "could not toggle owned UiAnimations switch")
        _wait_until(
            lambda: int(user32.GetPropW(switch, "Qiewer.SettingsSwitchState") or 0) != SETTINGS_SWITCH_ON,
            process, "UiAnimations switch off", 3.0,
        )
        if not user32.PostMessageW(settings, WM_COMMAND, _make_wparam(K_ID_SAVE), save):
            raise OSError(ctypes.get_last_error(), "could not save owned UiAnimations change")
        _wait_until(
            lambda: not bool(user32.IsWindow(settings)), process, "Settings dialog close", 6.0
        )
        return {"settings_hwnd": settings, "switch_hwnd": switch}
    except BaseException:
        if settings and user32.IsWindow(settings):
            user32.PostMessageW(settings, WM_CLOSE, 0, 0)
        raise


def _capture_frame(
    viewer: Any,
    user32: Any,
    gdi32: Any,
    hwnd: int,
    path: Path,
    *,
    activate: bool,
) -> tuple[int, int, bytes]:
    if not user32.IsWindow(hwnd):
        raise RuntimeError("owned Qiewer window disappeared before capture")
    if activate:
        viewer.activate_window(user32, hwnd)
        if int(user32.GetForegroundWindow() or 0) != int(hwnd):
            raise RuntimeError("owned Qiewer window did not receive foreground focus")
    viewer.capture_client_frame(user32, gdi32, hwnd, path, prefer_compositor=True)
    return read_bmp_rgb(path)


def _run_scenario(
    *,
    name: str,
    mode: str,
    key: int,
    process: Any,
    hwnd: int,
    root: Path,
    viewer: Any,
    input_protocol: Any,
    user32: Any,
    gdi32: Any,
    disable_animations: bool,
    hold_ms: float,
    repeat_interval_ms: float,
    focus_loss: bool = False,
) -> dict[str, Any]:
    baseline_path = root / f"{name}.baseline.bmp"
    during_path = root / f"{name}.during.bmp"
    final_path = root / f"{name}.final.bmp"
    late_path = root / f"{name}.late.bmp"
    baseline_width, baseline_height, baseline = _capture_frame(
        viewer, user32, gdi32, hwnd, baseline_path, activate=True
    )
    region = hud_rect(baseline_width, baseline_height)
    result: dict[str, Any] = {
        "name": name,
        "input_mode": mode,
        "natural_release_observation": not focus_loss and not disable_animations,
        "final_capture_reactivates_window": bool(
            focus_loss or disable_animations
        ),
        "key": key,
        "hud_rect": list(region),
        "baseline": str(baseline_path.relative_to(root)),
        "during": str(during_path.relative_to(root)),
        "final": str(final_path.relative_to(root)),
        "late": str(late_path.relative_to(root)),
    }
    input_result: dict[str, Any] = {}
    input_error: list[BaseException] = []

    def send_input() -> None:
        try:
            input_result.update(input_protocol.send_navigation_input(
                hwnd,
                key,
                mode,
                hold_ms=hold_ms,
                repeat_interval_ms=repeat_interval_ms,
                focus_loss_after_ms=hold_ms * 0.65 if focus_loss else None,
            ))
        except BaseException as exc:  # propagate after the owned thread joins
            input_error.append(exc)

    if mode == input_protocol.INPUT_MODE_REAL_HELD:
        # real-held refuses to inject unless this test-owned window is already
        # foreground.  The capture above also leaves it activated.
        viewer.activate_window(user32, hwnd)
    worker = threading.Thread(target=send_input, name=f"ribbon-input-{name}")
    started = time.monotonic()
    worker.start()
    during_count = 0
    during_dimensions: tuple[int, int] | None = None
    try:
        # Poll only during the owned input sequence.  This keeps the screenshot
        # cadence independent of the input helper and usually catches the active
        # ribbon before the 520 ms hold phase retires.
        # Do not capture the starting frame before the first accepted key. Reading
        # and analyzing a full screenshot can itself consume most of a short hold.
        time.sleep(min(0.15, hold_ms / 4000.0))
        observe_deadline = started + min(0.95, max(0.25, hold_ms / 1000.0 * 0.6))
        while time.monotonic() < observe_deadline:
            if process.poll() is not None:
                raise RuntimeError(f"Qiewer exited during {name}: {process.returncode}")
            width, height, during = _capture_frame(
                viewer, user32, gdi32, hwnd, during_path,
                activate=False,
            )
            during_dimensions = (width, height)
            if (width, height) != (baseline_width, baseline_height):
                raise RuntimeError(f"client size changed during {name}: {(width, height)}")
            during_count = len(new_orange_pixels(
                baseline, during, width, height, region
            ))
            if during_count:
                break
            time.sleep(0.065)

        if disable_animations:
            if mode != input_protocol.INPUT_MODE_HELD_MESSAGE:
                raise ValueError("--disable-animations is supported only with held-message")
            _configure_animation_off(user32, process, hwnd)
            result["animation_toggle"] = "UiAnimations off through owned Settings"
    finally:
        # The shared input protocol owns its key-down and releases it from its
        # own finally block.  Always join that thread before closing Qiewer, so
        # a capture/settings failure cannot strand a real foreground key.
        worker.join(timeout=max(8.0, hold_ms / 1000.0 + 7.0))
        if worker.is_alive():
            raise TimeoutError(f"owned navigation input thread did not finish: {name}")
    if input_error:
        raise RuntimeError(f"navigation input failed in {name}: {input_error[0]}") from input_error[0]
    if not input_result.get("posted"):
        raise RuntimeError(
            f"navigation input incomplete in {name}: "
            f"{input_result.get('protocol_error')}; "
            f"last_events={input_result.get('events', [])[-3:]}"
        )
    # Give the production ticker/fade a natural interval, then take one extra
    # late frame to catch cleanup that only happens after a first repaint.
    time.sleep(1.15)
    final_reactivates = bool(
        focus_loss or disable_animations
    )
    if not final_reactivates and int(user32.GetForegroundWindow() or 0) != int(hwnd):
        raise RuntimeError(
            f"natural release path lost owned foreground before final capture: {name}"
        )
    final_width, final_height, final = _capture_frame(
        viewer, user32, gdi32, hwnd, final_path, activate=final_reactivates
    )
    time.sleep(0.35)
    if not final_reactivates and int(user32.GetForegroundWindow() or 0) != int(hwnd):
        raise RuntimeError(
            f"natural release path lost owned foreground before late capture: {name}"
        )
    late_width, late_height, late = _capture_frame(
        viewer, user32, gdi32, hwnd, late_path, activate=final_reactivates
    )
    if (final_width, final_height) != (baseline_width, baseline_height) or \
            (late_width, late_height) != (baseline_width, baseline_height):
        raise RuntimeError(f"client size changed after {name}")
    final_count = len(new_orange_pixels(baseline, final, final_width, final_height, region))
    late_count = len(new_orange_pixels(baseline, late, late_width, late_height, region))
    result.update({
        "input": input_result,
        "input_elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
        "during_orange_new_pixels": during_count,
        "final_orange_residual_pixels": final_count,
        "late_orange_residual_pixels": late_count,
        "during_dimensions": list(during_dimensions or (baseline_width, baseline_height)),
        "final_dimensions": [final_width, final_height],
        "capture_method": "DesktopCompositorStretchBlt",
    })
    if not during_count:
        raise AssertionError(
            f"{name} did not observe an orange ribbon pixel above the settled baseline"
        )
    if final_count or late_count:
        raise AssertionError(
            f"{name} left orange ribbon pixels in HUD: final={final_count}, late={late_count}"
        )
    return result


def run_windows(args: argparse.Namespace) -> int:
    if sys.platform != "win32":
        print("[SKIP] real navigation ribbon cleanup requires Windows; use --self-test here")
        return 2
    exe = _require_project_path(Path(args.exe), "--exe", must_exist=True)
    root = _require_project_path(Path(args.root), "--root")
    if root.exists():
        raise FileExistsError(f"--root must be a new project-local directory: {root}")
    root.parent.mkdir(parents=True, exist_ok=True)
    root.mkdir()
    fixtures = root / "fixtures"
    controlled = root / "controlled"
    fixtures.mkdir()
    controlled.mkdir()
    first = fixtures / "00_ribbon_metadata_wide_fixture_long_name.bmp"
    second = fixtures / "01_ribbon.bmp"
    write_gray_bmp(first)
    write_gray_bmp(second)
    if first.read_bytes() != second.read_bytes():
        raise AssertionError("production fixtures are not byte-for-byte identical")
    (controlled / "settings.ini").write_text(
        "[Window]\r\nStartMaximized=0\r\n"
        "[Viewing]\r\nUiAnimations=1\r\n"
        "[Session]\r\nOpenLastOnStartup=0\r\n",
        encoding="ascii",
    )
    log = controlled / "Logs" / "Qiewer.log"
    report: dict[str, Any] = {
        "tool": "test_navigation_ribbon_cleanup.py",
        "fixtures": {
            "first": str(first.relative_to(root)),
            "second": str(second.relative_to(root)),
            "identical_bytes": first.read_bytes() == second.read_bytes(),
        },
        "input_mode_requested": args.input_mode,
        "disable_animations_requested": bool(args.disable_animations),
        "scenarios": [],
        "visual_acceptance": "FAIL",
    }
    process: Any | None = None
    hwnd = 0
    cleanup_error: BaseException | None = None
    previous_dpi_context = None
    try:
        # Lazy imports keep --self-test free of Win32 GUI side effects.
        import test_gui_stress as gui
        import navigation_test_input as input_protocol
        import test_user_corpus_browse as viewer

        user32 = ctypes.WinDLL("user32", use_last_error=True)
        gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)
        user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
        user32.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
        previous_dpi_context = user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
        if not previous_dpi_context:
            raise ctypes.WinError(ctypes.get_last_error())
        user32.GetForegroundWindow.restype = wintypes.HWND
        user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        user32.PostMessageW.restype = wintypes.BOOL
        user32.GetWindow.argtypes = [wintypes.HWND, wintypes.UINT]
        user32.GetWindow.restype = wintypes.HWND
        user32.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
        user32.GetDlgItem.restype = wintypes.HWND
        user32.GetPropW.argtypes = [wintypes.HWND, wintypes.LPCWSTR]
        user32.GetPropW.restype = wintypes.HANDLE

        env = os.environ.copy()
        env.update({
            "QIEWER_CONTROLLED_GUI_TEST": "1",
            "QIEWER_VERBOSE_DIAGNOSTICS": "1",
            "QIEWER_CONTROLLED_GUI_TEST_ROOT": str(controlled),
            "TEMP": str(root),
            "TMP": str(root),
        })
        with input_protocol._input_desktop(input_protocol.USER32):
            process = subprocess.Popen(
                [str(exe), str(first)],
                cwd=str(exe.parent),
                env=env,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        hwnd = gui.find_window(process.pid, timeout=12.0)
        if not gui.responsive(hwnd, timeout_ms=3000):
            raise RuntimeError("owned Qiewer window did not become responsive")
        _wait_for_log(process, log, "[VIEWPORT_READY]", 30.0)
        # The first frame is deliberately settled before any input.  This is
        # the per-scenario baseline for static orange UI and old metadata bounds.
        time.sleep(0.35)
        mode_specs: list[tuple[str, str, int, bool, bool]] = []
        if args.disable_animations and args.input_mode == "real-held":
            raise ValueError("--disable-animations needs a held-message scenario")
        # Run the focus-loss path first when both paths are requested, because
        # the animation-off path intentionally persists UiAnimations=0 for the
        # remainder of this owned process.
        if args.input_mode in ("real-held", "both"):
            mode_specs.append((
                "release-real-right",
                input_protocol.INPUT_MODE_REAL_HELD,
                input_protocol.VK_RIGHT,
                False,
                False,
            ))
            mode_specs.append((
                "focus-loss-real-left",
                input_protocol.INPUT_MODE_REAL_HELD,
                input_protocol.VK_LEFT,
                False,
                True,
            ))
        if args.input_mode in ("held-message", "both"):
            mode_specs.append((
                "release-held-right",
                input_protocol.INPUT_MODE_HELD_MESSAGE,
                input_protocol.VK_RIGHT,
                False,
                False,
            ))
            if args.disable_animations:
                mode_specs.append((
                    "animation-off-held-left",
                    input_protocol.INPUT_MODE_HELD_MESSAGE,
                    input_protocol.VK_LEFT,
                    True,
                    False,
                ))
        for name, mode, key, toggle, loses_focus in mode_specs:
            report["scenarios"].append(_run_scenario(
                name=name,
                mode=mode,
                key=key,
                process=process,
                hwnd=hwnd,
                root=root,
                viewer=viewer,
                input_protocol=input_protocol,
                user32=user32,
                gdi32=gdi32,
                disable_animations=toggle,
                hold_ms=float(args.hold_ms),
                repeat_interval_ms=float(args.repeat_interval_ms),
                focus_loss=loses_focus,
            ))
        report["visual_acceptance"] = "PASS"
        print("PASS: navigation ribbon entered and fully cleared in all requested scenarios")
        return 0
    except BaseException as exc:
        report["error"] = f"{type(exc).__name__}: {exc}"
        print(f"[FAIL] {report['error']}")
        return 1
    finally:
        if process is not None and process.poll() is None:
            try:
                if hwnd:
                    gui.close_process(process, hwnd)  # type: ignore[name-defined]
                else:
                    process.kill()
                    process.wait(timeout=3)
            except BaseException as exc:
                cleanup_error = exc
                report["cleanup_error"] = f"{type(exc).__name__}: {exc}"
                print(f"[FAIL] owned Qiewer cleanup: {report['cleanup_error']}")
        if cleanup_error is not None:
            report["visual_acceptance"] = "FAIL"
        if previous_dpi_context:
            user32.SetThreadDpiAwarenessContext(previous_dpi_context)
        (root / "result.json").write_text(
            json.dumps(report, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
        if cleanup_error is not None:
            return 1


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true", help="run pure BMP/mask helper checks")
    parser.add_argument("--exe", type=Path, help="project-local Qiewer.exe for the bounded GUI run")
    parser.add_argument("--root", type=Path, help="new project-local artifact directory")
    parser.add_argument(
        "--input-mode",
        choices=("held-message", "real-held", "both"),
        default="held-message",
        help="synthetic message hold, real foreground hold/focus loss, or both",
    )
    parser.add_argument(
        "--disable-animations",
        action="store_true",
        help="turn off UiAnimations through the owned Settings dialog during a hold",
    )
    parser.add_argument("--hold-ms", type=float, default=900.0)
    parser.add_argument("--repeat-interval-ms", type=float, default=55.0)
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(list(sys.argv[1:] if argv is None else argv))
    if args.self_test:
        return run_self_test()
    if args.exe is None or args.root is None:
        print("usage error: real GUI mode requires --exe and --root; use --self-test for pure checks")
        return 2
    if args.hold_ms <= 0.0 or args.repeat_interval_ms <= 0.0:
        print("usage error: --hold-ms and --repeat-interval-ms must be positive")
        return 2
    return run_windows(args)


if __name__ == "__main__":
    raise SystemExit(main())
