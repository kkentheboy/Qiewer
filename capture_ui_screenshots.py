"""Automated maximized UI screenshot capture script for Qiewer.

Captures all major Qiewer views, workspace modes, editor tool sub-pages, and
main Settings tabs as 75% quality JPEGs, then packages them into a ZIP archive
(defaulting to Qiewer_UI_Screenshots.zip in the repository root).

Usage:
    python capture_ui_screenshots.py
    python capture_ui_screenshots.py --exe build/Qiewer.exe --quality 75
"""
from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import subprocess
import sys
import time
import zipfile

from PIL import Image, ImageGrab

if sys.platform != "win32":
    raise SystemExit("capture_ui_screenshots.py requires Windows.")

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

# Per-monitor DPI aware v2 so GetWindowRect / ImageGrab match physical pixels.
user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))

WM_COMMAND = 0x0111
WM_CLOSE = 0x0010
WM_NULL = 0x0000
BN_CLICKED = 0
SW_MAXIMIZE = 3
GW_OWNER = 4
SMTO_ABORTIFHUNG = 0x0002
HWND_TOPMOST = ctypes.c_void_p(-1)
SWP_NOMOVE = 0x0002
SWP_NOSIZE = 0x0001
SWP_SHOWWINDOW = 0x0040

EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
EnumChildProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

user32.EnumWindows.argtypes = [EnumWindowsProc, wintypes.LPARAM]
user32.EnumWindows.restype = wintypes.BOOL
user32.EnumChildWindows.argtypes = [wintypes.HWND, EnumChildProc, wintypes.LPARAM]
user32.EnumChildWindows.restype = wintypes.BOOL
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.GetWindowThreadProcessId.restype = wintypes.DWORD
user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetClassNameW.restype = ctypes.c_int
user32.IsWindow.argtypes = [wintypes.HWND]
user32.IsWindow.restype = wintypes.BOOL
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.IsWindowVisible.restype = wintypes.BOOL
user32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
user32.ShowWindow.restype = wintypes.BOOL
user32.SetWindowPos.argtypes = [
    wintypes.HWND, ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
    ctypes.c_int, ctypes.c_int, wintypes.UINT,
]
user32.SetWindowPos.restype = wintypes.BOOL
user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
user32.SetCursorPos.restype = wintypes.BOOL
user32.SetForegroundWindow.argtypes = [wintypes.HWND]
user32.SetForegroundWindow.restype = wintypes.BOOL
user32.GetForegroundWindow.argtypes = []
user32.GetForegroundWindow.restype = wintypes.HWND
user32.AttachThreadInput.argtypes = [wintypes.DWORD, wintypes.DWORD, wintypes.BOOL]
user32.AttachThreadInput.restype = wintypes.BOOL
kernel32.GetCurrentThreadId.argtypes = []
kernel32.GetCurrentThreadId.restype = wintypes.DWORD
user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user32.GetWindowRect.restype = wintypes.BOOL
user32.GetWindow.argtypes = [wintypes.HWND, wintypes.UINT]
user32.GetWindow.restype = wintypes.HWND
user32.GetDlgCtrlID.argtypes = [wintypes.HWND]
user32.GetDlgCtrlID.restype = ctypes.c_int
user32.SendMessageTimeoutW.argtypes = [
    wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
    wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t),
]
user32.SendMessageTimeoutW.restype = wintypes.LPARAM
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.PostMessageW.restype = wintypes.BOOL

REPO_ROOT = Path(__file__).resolve().parent

# Command IDs from src/main.cpp and src/settings.cpp
CMD_SETTINGS = 1011
CMD_AUTO_OPTIMIZE = 1014
CMD_CHROMA_EXIT = 1018
CMD_THUMBNAIL_LIST = 1028
CMD_COMPARE_EXIT = 1032
CMD_COMPRESSION_CANCEL = 1037
CMD_SPLIT_CANCEL = 1052
CMD_REDACT_EXIT = 1064

CMD_OP_CHROMA = 1121
CMD_OP_COMPARE = 1122
CMD_OP_COMPRESS = 1123
CMD_OP_SPLIT = 1129
CMD_OP_REDACT = 1130
CMD_OP_COLLAGE = 1134
CMD_OP_BATCH_CONVERT = 1899

CMD_EDITOR_AUTO_OPTIMIZE = 1180
CMD_EDITOR_COLOR = 1181
CMD_EDITOR_CROP = 1182
CMD_EDITOR_MASK = 1183
CMD_EDITOR_ANNOTATION = 1184
CMD_EDITOR_EXIT = 1185

CMD_TRANSFORM_TAB_FIXED_SIZE = 2029
CMD_TRANSFORM_TAB_EXPAND = 2030

SETTINGS_TABS = [
    ("20_settings_general", 2036),
    ("21_settings_viewing", 2085),
    ("22_settings_editing", 2037),
    ("23_settings_files", 2038),
    ("24_settings_shortcuts", 2086),
    ("25_settings_help", 2039),
]


def make_wparam(lo: int, hi: int = 0) -> int:
    return ((hi & 0xFFFF) << 16) | (lo & 0xFFFF)


def class_name(hwnd: int) -> str:
    buf = ctypes.create_unicode_buffer(256)
    n = user32.GetClassNameW(hwnd, buf, 256)
    return buf.value[:n] if n > 0 else ""


def window_pid(hwnd: int) -> int:
    pid = wintypes.DWORD(0)
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    return int(pid.value)


def responsive(hwnd: int, timeout_ms: int = 1500) -> bool:
    if not user32.IsWindow(hwnd):
        return False
    res = ctypes.c_size_t(0)
    ok = user32.SendMessageTimeoutW(
        hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, timeout_ms, ctypes.byref(res)
    )
    return bool(ok)


def find_main_window(pid: int, timeout: float = 15.0) -> int:
    deadline = time.monotonic() + timeout
    ignored = {
        "QiewerSettingsWindow",
        "QiewerBatchConversionDialog",
        "tooltips_class32",
        "IME",
        "MSCTFIME UI",
    }
    while time.monotonic() < deadline:
        found: list[int] = []

        @EnumWindowsProc
        def cb(hwnd: int, _: int) -> bool:
            if (
                window_pid(hwnd) == pid
                and user32.IsWindowVisible(hwnd)
                and not user32.GetWindow(hwnd, GW_OWNER)
                and class_name(hwnd) not in ignored
            ):
                rect = wintypes.RECT()
                user32.GetWindowRect(hwnd, ctypes.byref(rect))
                if (rect.right - rect.left) >= 200 and (rect.bottom - rect.top) >= 200:
                    found.append(hwnd)
            return True

        user32.EnumWindows(cb, 0)
        if found:
            return found[0]
        time.sleep(0.1)
    raise TimeoutError(f"Main window not found for pid {pid}")


def find_window_by_class(pid: int, target_class: str, timeout: float = 10.0) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        found: list[int] = []

        @EnumWindowsProc
        def cb(hwnd: int, _: int) -> bool:
            if (
                window_pid(hwnd) == pid
                and user32.IsWindowVisible(hwnd)
                and class_name(hwnd) == target_class
            ):
                found.append(hwnd)
            return True

        user32.EnumWindows(cb, 0)
        if found:
            return found[0]
        time.sleep(0.1)
    raise TimeoutError(f"Window class {target_class} not found for pid {pid}")


def bring_to_front(hwnd: int, owned_hwnd: int = 0) -> None:
    """Force hwnd (and optional owned dialog) to the very top of Z-order."""
    fg = user32.GetForegroundWindow()
    fg_tid = user32.GetWindowThreadProcessId(fg, None) if fg else 0
    cur_tid = kernel32.GetCurrentThreadId()
    attached = False
    if fg_tid and fg_tid != cur_tid:
        attached = bool(user32.AttachThreadInput(cur_tid, fg_tid, True))
    try:
        user32.SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW)
        user32.SetForegroundWindow(hwnd)
        if owned_hwnd and user32.IsWindow(owned_hwnd):
            user32.SetWindowPos(owned_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW)
            user32.SetForegroundWindow(owned_hwnd)
    finally:
        if attached:
            user32.AttachThreadInput(cur_tid, fg_tid, False)


def maximize_and_focus(hwnd: int) -> None:
    user32.ShowWindow(hwnd, SW_MAXIMIZE)
    bring_to_front(hwnd)
    time.sleep(0.4)


def reveal_bottom_toolbar(hwnd: int) -> None:
    bring_to_front(hwnd)
    left, top, right, bottom = get_clamped_window_bbox(hwnd)
    cx = (left + right) // 2
    mid_y = (top + bottom) // 2
    cy = max(top + 20, bottom - 50)
    # Move outside the reveal zone first to clear toolbarRevealBlockedUntilZoneExit_,
    # then move into the bottom toolbar trigger zone.
    user32.SetCursorPos(cx, mid_y)
    time.sleep(0.08)
    user32.SetCursorPos(cx, cy)
    time.sleep(0.7)


def get_clamped_window_bbox(hwnd: int) -> tuple[int, int, int, int]:
    rect = wintypes.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    screen_w = user32.GetSystemMetrics(0)
    screen_h = user32.GetSystemMetrics(1)
    left = max(0, rect.left)
    top = max(0, rect.top)
    right = min(screen_w, rect.right)
    bottom = min(screen_h, rect.bottom)
    return (left, top, right, bottom)


def capture_hwnd(
    hwnd: int,
    out_dir: Path,
    name: str,
    quality: int,
    settle: float = 0.8,
    image_format: str = "jpeg",
    wait_decoded: bool = False,
    reveal_toolbar: bool = True,
    max_width: int = 1920,
) -> Path:
    time.sleep(settle)
    responsive(hwnd, 3000)
    bring_to_front(hwnd)
    if reveal_toolbar:
        reveal_bottom_toolbar(hwnd)
    else:
        time.sleep(0.15)
    bbox = get_clamped_window_bbox(hwnd)
    img = ImageGrab.grab(bbox=bbox, all_screens=True).convert("RGB")
    if wait_decoded:
        # Wait up to 5s if the center canvas is still uniform gray (decoding in progress).
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            cw, ch = img.width // 2, img.height // 2
            crop = img.crop((cw - 200, ch - 200, cw + 200, ch + 200))
            extrema = crop.getextrema()
            if any((hi - lo) > 12 for lo, hi in extrema):
                break
            time.sleep(0.4)
            bring_to_front(hwnd)
            img = ImageGrab.grab(bbox=bbox, all_screens=True).convert("RGB")
    if max_width > 0 and img.width > max_width:
        new_h = max(1, round(img.height * (max_width / img.width)))
        img = img.resize((max_width, new_h), Image.Resampling.LANCZOS)
    if image_format == "jpeg":
        out_path = out_dir / f"{name}.jpg"
        img.save(out_path, format="JPEG", quality=quality, optimize=True)
    else:
        out_path = out_dir / f"{name}.png"
        img.save(out_path, format="PNG")
    size_kb = out_path.stat().st_size / 1024.0
    print(f"[CAPTURED] {out_path.name} ({img.width}x{img.height}, {size_kb:.1f} KB)")
    return out_path


def post_cmd(hwnd: int, cmd_id: int) -> None:
    user32.PostMessageW(hwnd, WM_COMMAND, make_wparam(cmd_id, BN_CLICKED), 0)


def launch_viewer(exe: Path, *args: str | Path) -> tuple[subprocess.Popen, int]:
    cmd = [str(exe), *[str(a) for a in args]]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    hwnd = find_main_window(proc.pid, timeout=15.0)
    maximize_and_focus(hwnd)
    return proc, hwnd


def close_viewer(proc: subprocess.Popen, hwnd: int) -> None:
    if proc.poll() is None:
        user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
        try:
            proc.wait(timeout=5.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3.0)


def wait_for_editor_mode(hwnd: int, timeout: float = 12.0) -> None:
    """Ensure Editor mode is active by polling for the editor tool rail button."""
    deadline = time.monotonic() + timeout
    next_retry = 0.0
    while time.monotonic() < deadline:
        now = time.monotonic()
        if now >= next_retry:
            post_cmd(hwnd, CMD_AUTO_OPTIMIZE)
            next_retry = now + 1.5
        btn = find_child_by_id(hwnd, CMD_EDITOR_COLOR)
        if btn and user32.IsWindowVisible(btn):
            time.sleep(0.4)
            return
        time.sleep(0.15)
    raise TimeoutError("Editor mode did not become visible within timeout")


def find_child_by_id(parent: int, ctrl_id: int) -> int:
    found: list[int] = []

    @EnumChildProc
    def cb(hwnd: int, _: int) -> bool:
        if user32.GetDlgCtrlID(hwnd) == ctrl_id:
            found.append(hwnd)
            return False
        return True

    user32.EnumChildWindows(parent, cb, 0)
    return found[0] if found else 0


def default_exe_path() -> Path:
    build_exe = REPO_ROOT / "build" / "Qiewer.exe"
    if build_exe.exists():
        return build_exe
    dev_exe = Path(os.environ.get("LOCALAPPDATA", "")) / "Programs" / "QiewerDev" / "Qiewer.exe"
    if dev_exe.exists():
        return dev_exe
    return build_exe


def pick_sample(samples_dir: Path, preferred: str, extensions: tuple[str, ...]) -> Path | None:
    pref = samples_dir / preferred
    if pref.exists():
        return pref
    if samples_dir.exists():
        for ext in extensions:
            matches = sorted(samples_dir.glob(f"*{ext}"))
            if matches:
                return matches[0]
    return None


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Capture maximized Qiewer UI screenshots.")
    parser.add_argument("--exe", type=Path, default=default_exe_path(), help="Path to Qiewer.exe")
    parser.add_argument(
        "--samples-dir",
        type=Path,
        default=Path(os.environ["USERPROFILE"]) / "Desktop" / "testfile",
        help="Directory containing sample JPG/GIF/PDF/FBX files",
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=REPO_ROOT / "out" / "ui_screenshots",
        help="Output directory for captured screenshots",
    )
    parser.add_argument(
        "--zip",
        type=Path,
        default=REPO_ROOT / "Qiewer_UI_Screenshots.zip",
        help="Output ZIP path (default: repo root Qiewer_UI_Screenshots.zip)",
    )
    parser.add_argument("--format", choices=("png", "jpeg"), default="jpeg",
                        help="JPEG (default, compact) or PNG (lossless)")
    parser.add_argument("--quality", type=int, default=75, help="JPEG quality (1-95)")
    parser.add_argument("--max-width", type=int, default=1920,
                        help="Downscale wider captures to this width (0 = native resolution)")
    parser.add_argument("--no-zip", action="store_true", help="Skip creating the ZIP archive")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    exe: Path = args.exe.resolve()
    if not exe.exists():
        raise FileNotFoundError(f"Qiewer.exe not found: {exe}")

    samples_dir: Path = args.samples_dir.resolve()
    out_dir: Path = args.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    screenshots: list[Path] = []

    def capture(window: int, name: str, settle: float = 0.8,
                wait_decoded: bool = False, reveal_toolbar: bool = True) -> None:
        screenshots.append(capture_hwnd(window, out_dir, name, args.quality,
                                        settle=settle, image_format=args.format,
                                        wait_decoded=wait_decoded,
                                        reveal_toolbar=reveal_toolbar,
                                        max_width=args.max_width))

    img1 = pick_sample(samples_dir, "_DSC3882.JPG", (".jpg", ".jpeg", ".png"))
    if img1 is None:
        raise FileNotFoundError(f"No JPG/PNG sample image found in {samples_dir}")
    gif_file = pick_sample(samples_dir, "06.gif", (".gif", ".webp"))
    pdf_file = pick_sample(samples_dir, "【3】哈弗-赛事获奖作品著作许可权协议-三等奖 - 副本.pdf", (".pdf",))
    fbx_file = pick_sample(
        samples_dir,
        "Community Material Pack V5 - 副本 - 副本 - 副本.fbx",
        (".fbx", ".obj", ".glb", ".stl"),
    )
    if fbx_file is None:
        fallback_fbx = REPO_ROOT / "tools" / "test_assets" / "model_stream_fixture.fbx"
        if fallback_fbx.exists():
            fbx_file = fallback_fbx

    # 1. Normal viewer, thumbnail list, Editor tools, and Workspace modes
    proc, hwnd = launch_viewer(exe, img1)
    try:
        time.sleep(3.5)
        capture(hwnd, "01_viewer_normal", settle=0.8, wait_decoded=True)

        post_cmd(hwnd, CMD_THUMBNAIL_LIST)
        capture(hwnd, "02_viewer_thumbnail_strip", settle=1.0)
        post_cmd(hwnd, CMD_THUMBNAIL_LIST)
        time.sleep(0.8)

        wait_for_editor_mode(hwnd)
        post_cmd(hwnd, CMD_EDITOR_AUTO_OPTIMIZE)
        capture(hwnd, "13_editor_auto_optimize", settle=1.0)

        post_cmd(hwnd, CMD_EDITOR_COLOR)
        capture(hwnd, "14_editor_color_adjustment", settle=0.9)

        post_cmd(hwnd, CMD_EDITOR_CROP)
        capture(hwnd, "15_editor_crop_tab", settle=0.9)

        post_cmd(hwnd, CMD_TRANSFORM_TAB_FIXED_SIZE)
        capture(hwnd, "16_editor_transform_fixed_size_tab", settle=0.8)

        post_cmd(hwnd, CMD_TRANSFORM_TAB_EXPAND)
        capture(hwnd, "17_editor_transform_expand_tab", settle=0.8)

        post_cmd(hwnd, CMD_EDITOR_MASK)
        capture(hwnd, "18_editor_mask", settle=0.9)

        post_cmd(hwnd, CMD_EDITOR_ANNOTATION)
        capture(hwnd, "19_editor_annotation", settle=0.9)

        post_cmd(hwnd, CMD_EDITOR_EXIT)
        time.sleep(0.8)

        post_cmd(hwnd, CMD_OP_COMPARE)
        capture(hwnd, "06_mode_compare", settle=1.2)
        post_cmd(hwnd, CMD_COMPARE_EXIT)
        time.sleep(0.6)

        post_cmd(hwnd, CMD_OP_COMPRESS)
        capture(hwnd, "07_mode_compression_compare", settle=3.2)
        post_cmd(hwnd, CMD_COMPRESSION_CANCEL)
        time.sleep(0.6)

        post_cmd(hwnd, CMD_OP_CHROMA)
        capture(hwnd, "08_mode_chroma", settle=1.0)
        post_cmd(hwnd, CMD_CHROMA_EXIT)
        time.sleep(0.6)

        post_cmd(hwnd, CMD_OP_SPLIT)
        capture(hwnd, "09_mode_split", settle=1.0)
        post_cmd(hwnd, CMD_SPLIT_CANCEL)
        time.sleep(0.6)

        post_cmd(hwnd, CMD_OP_COLLAGE)
        capture(hwnd, "10_mode_collage", settle=1.2)
    finally:
        close_viewer(proc, hwnd)

    # 2. Redact, Batch Conversion, Settings
    proc, hwnd = launch_viewer(exe, img1)
    try:
        time.sleep(1.2)
        post_cmd(hwnd, CMD_OP_REDACT)
        capture(hwnd, "11_mode_redact", settle=1.0)
        post_cmd(hwnd, CMD_REDACT_EXIT)
        time.sleep(0.6)

        post_cmd(hwnd, CMD_OP_BATCH_CONVERT)
        batch_hwnd = find_window_by_class(proc.pid, "QiewerBatchConversionDialog", timeout=8.0)
        user32.SetWindowPos(batch_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW)
        capture(batch_hwnd, "12_mode_batch_convert", settle=1.0, reveal_toolbar=False)
        user32.PostMessageW(batch_hwnd, WM_CLOSE, 0, 0)
        time.sleep(0.6)

        post_cmd(hwnd, CMD_SETTINGS)
        settings_hwnd = find_window_by_class(proc.pid, "QiewerSettingsWindow", timeout=8.0)
        user32.SetWindowPos(settings_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW)
        for shot_name, tab_id in SETTINGS_TABS:
            ctrl = find_child_by_id(settings_hwnd, tab_id)
            user32.PostMessageW(settings_hwnd, WM_COMMAND, make_wparam(tab_id, BN_CLICKED), ctrl)
            capture(settings_hwnd, shot_name, settle=0.8, reveal_toolbar=False)
        user32.PostMessageW(settings_hwnd, WM_CLOSE, 0, 0)
        time.sleep(0.5)
    finally:
        close_viewer(proc, hwnd)

    # 3. Sequence / GIF
    if gif_file is not None:
        proc, hwnd = launch_viewer(exe, gif_file)
        try:
            time.sleep(1.2)
            capture(hwnd, "05_viewer_sequence", settle=0.8)
        finally:
            close_viewer(proc, hwnd)

    # 4. PDF reading
    if pdf_file is not None:
        proc, hwnd = launch_viewer(exe, pdf_file)
        try:
            time.sleep(1.8)
            capture(hwnd, "03_viewer_pdf_reading", settle=0.8, wait_decoded=True)
        finally:
            close_viewer(proc, hwnd)

    # 5. 3D Model / Advanced Preview
    if fbx_file is not None:
        proc, hwnd = launch_viewer(exe, fbx_file)
        try:
            time.sleep(2.2)
            capture(hwnd, "04_viewer_3d_model", settle=0.8)
        finally:
            close_viewer(proc, hwnd)

    screenshots.sort()
    if not args.no_zip:
        zip_path: Path = args.zip.resolve()
        zip_path.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for screenshot in screenshots:
                zf.write(screenshot, arcname=screenshot.name)
        zip_mb = zip_path.stat().st_size / (1024.0 * 1024.0)
        print(f"[DONE] Packaged {len(screenshots)} screenshots -> {zip_path} ({zip_mb:.2f} MB)")
    else:
        print(f"[DONE] Saved {len(screenshots)} screenshots in {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
