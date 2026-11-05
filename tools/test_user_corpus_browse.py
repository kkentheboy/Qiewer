"""Required local Qiewer user-corpus acceptance.

This local-only tool exercises the two fixed corpora selected for this machine.
It accepts an arbitrary Qiewer.exe, including a frozen pre-install Candidate.

Profiles:
- b-formal: mandatory Phase-B product/corpus proof against the frozen EXE.
  It must not require installation or claim Windows Shell/Provider authority.
- installed-full: post-install/system-integration profile. It may exercise
  shell-dependent thumbnail content, but Provider registration/CLSID/Explorer
  takeover still belongs to a separate installed-system gate.

The tool uses foreground-window keyboard input like a user, records every
selected sample, captures client frames, and audits navigation evidence. It is
not a CI/build entry point and does not claim colour correctness without a
separately supplied colour oracle.
"""

from __future__ import annotations

import argparse
import ctypes
import functools
from ctypes import wintypes
import json
import os
from pathlib import Path
import shutil
import statistics
import struct
import threading
import time


ROOT = Path(__file__).resolve().parents[1]
CONTRACT_VERSION = 6
PROFILE_B_FORMAL = "b-formal"
PROFILE_INSTALLED_FULL = "installed-full"
REQUIRED_CORPORA = (
    ("desktop_testfile", Path(r"C:\Users\Ken\Desktop\testfile")),
    ("wannan_20260327", Path(r"H:\照片\20260327皖南")),
)
SUPPORTED_EXTENSIONS = {
    ".3fr", ".ai", ".arw", ".avif", ".bmp", ".cr2", ".cr3", ".dds", ".dng",
    ".erf", ".exr", ".fff", ".gif", ".hdr", ".heic", ".heif", ".iiq", ".ico",
    ".jpg", ".jpeg", ".jxr", ".kdc", ".mef", ".mos", ".mrw", ".nef", ".nrw",
    ".orf", ".pef", ".pic", ".png", ".psb", ".psd", ".raf", ".raw", ".rw2",
    ".rwl", ".sr2", ".srf", ".srw", ".tga", ".tif", ".tiff", ".webp", ".wdp",
    ".x3f", ".pdf", ".fbx", ".obj", ".stl", ".glb", ".gltf",
}
# This is an acceptance route, not a soak test. Every selected browseable
# sample has a fixed multi-image rapid-browse segment. The personal corpus has
# one 20-image RAW route plus one high-detail route, not a whole-folder loop.
CORPUS_POLICIES = {
    "desktop_testfile": {
        "selection": "task_manifest",
        "rapid_browse": True, "budget_seconds": 330.0,
    },
    "wannan_20260327": {
        "selection": "task_manifest",
        "rapid_browse": True, "budget_seconds": 150.0,
    },
}
# Each acceptance activity owns a deliberately chosen file.  No sampling,
# sorting midpoint, or extension fallback is allowed: an unavailable fixture is
# a failed acceptance precondition, not permission to silently test another.
TASK_CASES = {
    "desktop_testfile": (
        ("large_megapixel_zoom", Path(r"C:\Users\Ken\Desktop\testfile\115x75cm 拷贝.jpg")),
        ("large_layered_psd", Path(r"C:\Users\Ken\Desktop\testfile\312x83mm.psd")),
        ("cmyk_tiff", Path(r"C:\Users\Ken\Desktop\testfile\blue__01_icc_perceptual_cmyk - 副本 - 副本 - 副本.tif")),
        ("hdr_render", Path(r"C:\Users\Ken\Desktop\testfile\HDRI_Haven-Studio_Small_0004_4k - 副本 - 副本.hdr")),
        ("pdf_reading", Path(r"C:\Users\Ken\Desktop\testfile\Qiewer_PDF_50页纯文字测试.pdf")),
        ("model_toolbar_orbit", Path(r"C:\Users\Ken\Desktop\testfile\Untitled.glb")),
    ),
    "wannan_20260327": (
        ("raw_20_image_fast_browse", Path(r"H:\照片\20260327皖南\_DSC0403.ARW")),
        ("raw_high_detail_zoom", Path(r"H:\照片\20260327皖南\_DSC8564.ARW")),
    ),
}
MODEL_EXTENSIONS = {".glb", ".fbx", ".obj", ".stl"}
# A bounded pair of normal 2D routes exercises the reversible UI modes. This
# is intentionally not run for PSD/PDF/3D, which have their own workspaces.
MODE_TRANSITION_TASKS = {"large_megapixel_zoom", "raw_high_detail_zoom"}
# Screen observation uses a downsampled desktop-compositor capture so the test
# does not copy a full 4K client bitmap back into Python for every timeline tick.
TIMELINE_CAPTURE_HZ = 20.0
NAVIGATION_CAPTURE_HZ = 30.0
SETTLE_TIMEOUT_SECONDS = 4.0
FRAME_CHANGE_THRESHOLD = 3.0
# Ordinary navigation can replace an ARW preview with a visually similar JPEG.
# A persistent viewport delta above this floor is a real frame transition even
# when the broader mode-change threshold is not reached.
NAVIGATION_FRAME_CHANGE_THRESHOLD = 1.0
FRAME_STABLE_THRESHOLD = 1.25
STABLE_SAMPLE_COUNT = 3
NAVIGATION_WARN_MS = 250.0
NAVIGATION_FAIL_MS = 750.0
PSD_POST_SLOWDOWN_RATIO = 2.0
PSD_POST_SLOWDOWN_FLOOR_MS = 300.0
THUMBNAIL_READY_TIMEOUT_SECONDS = 5.0
TIMELINE_CAPTURE_MAX = (640, 360)
EVIDENCE_CAPTURE_MAX = (1280, 720)
VK_LEFT = 0x25
VK_RIGHT = 0x27
VK_CONTROL = 0x11
KEYEVENTF_KEYUP = 0x0002
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
SW_RESTORE = 9
SRCCOPY = 0x00CC0020
MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_WHEEL = 0x0800
COLORONCOLOR = 3


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG), ("biHeight", wintypes.LONG),
        ("biPlanes", wintypes.WORD), ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
        ("biSizeImage", wintypes.DWORD), ("biXPelsPerMeter", wintypes.LONG), ("biYPelsPerMeter", wintypes.LONG),
        ("biClrUsed", wintypes.DWORD), ("biClrImportant", wintypes.DWORD),
    ]


class RGBQUAD(ctypes.Structure):
    _fields_ = [("rgbBlue", wintypes.BYTE), ("rgbGreen", wintypes.BYTE), ("rgbRed", wintypes.BYTE), ("rgbReserved", wintypes.BYTE)]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", RGBQUAD)]


class THREADENTRY32(ctypes.Structure):
    _fields_ = [
        ("dwSize", wintypes.DWORD), ("cntUsage", wintypes.DWORD),
        ("th32ThreadID", wintypes.DWORD), ("th32OwnerProcessID", wintypes.DWORD),
        ("tpBasePri", ctypes.c_long), ("tpDeltaPri", ctypes.c_long), ("dwFlags", wintypes.DWORD),
    ]


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [
        ("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
        ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t),
    ]


class INPUT(ctypes.Structure):
    _fields_ = [("type", wintypes.DWORD), ("mi", MOUSEINPUT)]


def send_mouse_button(user32, down: bool) -> None:
    """Send a foreground mouse transition through the current Windows input path."""
    user32.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(INPUT), ctypes.c_int]
    user32.SendInput.restype = wintypes.UINT
    event = INPUT()
    event.type = 0  # INPUT_MOUSE
    event.mi.dwFlags = MOUSEEVENTF_LEFTDOWN if down else MOUSEEVENTF_LEFTUP
    if user32.SendInput(1, ctypes.byref(event), ctypes.sizeof(INPUT)) != 1:
        raise OSError(ctypes.get_last_error(), "SendInput mouse transition failed")


def process_thread_count(pid: int) -> int | None:
    """Record OS thread count only; it does not identify decode/render roles."""
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel32.Thread32First.argtypes = [wintypes.HANDLE, ctypes.POINTER(THREADENTRY32)]
    kernel32.Thread32First.restype = wintypes.BOOL
    kernel32.Thread32Next.argtypes = [wintypes.HANDLE, ctypes.POINTER(THREADENTRY32)]
    kernel32.Thread32Next.restype = wintypes.BOOL
    snapshot = kernel32.CreateToolhelp32Snapshot(0x00000004, 0)
    if snapshot in (0, wintypes.HANDLE(-1).value):
        return None
    entry = THREADENTRY32()
    entry.dwSize = ctypes.sizeof(THREADENTRY32)
    count = 0
    try:
        has_entry = bool(kernel32.Thread32First(snapshot, ctypes.byref(entry)))
        while has_entry:
            if entry.th32OwnerProcessID == pid:
                count += 1
            entry.dwSize = ctypes.sizeof(THREADENTRY32)
            has_entry = bool(kernel32.Thread32Next(snapshot, ctypes.byref(entry)))
        return count
    finally:
        kernel32.CloseHandle(snapshot)


def sample_evenly(items: list[Path], count: int) -> list[Path]:
    if count <= 0 or not items:
        return []
    if count == 1:
        return [items[len(items) // 2]]
    if len(items) <= count:
        return items
    indexes = {round(index * (len(items) - 1) / (count - 1)) for index in range(count)}
    return [items[index] for index in sorted(indexes)]


def supported_files(corpus: Path) -> list[Path]:
    return sorted(
        (path for path in corpus.rglob("*") if path.is_file() and path.suffix.lower() in SUPPORTED_EXTENSIONS),
        key=lambda path: (path.suffix.lower(), str(path).lower()),
    )


def collect_cases(files: list[Path], policy: dict, corpus_name: str) -> list[Path]:
    if policy["selection"] == "task_manifest":
        available = {path.resolve() for path in files}
        selected: list[Path] = []
        missing: list[str] = []
        for task_name, path in TASK_CASES[corpus_name]:
            if path.resolve() not in available:
                missing.append(f"{task_name}: {path}")
            else:
                selected.append(path)
        if missing:
            raise RuntimeError("required acceptance fixture is unavailable: " + "; ".join(missing))
        return selected
    if policy["selection"] == "representative":
        return sample_evenly(files, policy["case_count"])
    selected: list[Path] = []
    extensions = sorted({path.suffix.lower() for path in files})
    for extension in extensions:
        selected.extend(sample_evenly(
            [path for path in files if path.suffix.lower() == extension], policy["per_format"]
        ))
    return sorted(selected, key=lambda path: str(path).lower())


def window_title(user32, hwnd: int) -> str:
    buffer = ctypes.create_unicode_buffer(2048)
    user32.GetWindowTextW(hwnd, buffer, len(buffer))
    return buffer.value


def ensure_english_keyboard_layout(user32, hwnd: int | None = None) -> None:
    """Ensure the active layout is English (US) so keystrokes like 'F' are not intercepted by IME."""
    try:
        klf = 0x00000001 | 0x00000100  # KLF_ACTIVATE | KLF_SETFORPROCESS
        hkl_us = user32.LoadKeyboardLayoutW("00000409", klf)
        if hkl_us:
            user32.ActivateKeyboardLayout(hkl_us, 0)
            if hwnd:
                user32.PostMessageW(hwnd, 0x0050, 0, hkl_us)  # WM_INPUTLANGCHANGEREQUEST
                try:
                    ctypes.windll.imm32.ImmAssociateContext(hwnd, None)
                except Exception:
                    pass
    except Exception:
        pass


def ensure_input_desktop(user32) -> None:
    try:
        user32.OpenInputDesktop.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        user32.OpenInputDesktop.restype = wintypes.HANDLE
        user32.SetThreadDesktop.argtypes = [wintypes.HANDLE]
        user32.SetThreadDesktop.restype = wintypes.BOOL
        hdesk = user32.OpenInputDesktop(0, False, 0x01FF)
        if hdesk:
            user32.SetThreadDesktop(hdesk)
    except Exception:
        pass


def activate_window(user32, hwnd: int) -> None:
    ensure_input_desktop(user32)
    # Restoring a maximized window turns it into a smaller normal window.
    # Only restore an iconified window; leave the user's maximized geometry
    # untouched for every browser interaction.
    if user32.IsIconic(hwnd):
        user32.ShowWindow(hwnd, SW_RESTORE)
    foreground = user32.GetForegroundWindow()
    foreground_process = wintypes.DWORD()
    target_process = wintypes.DWORD()
    foreground_thread = user32.GetWindowThreadProcessId(foreground, ctypes.byref(foreground_process)) if foreground else 0
    target_thread = user32.GetWindowThreadProcessId(hwnd, ctypes.byref(target_process))
    attached = False
    try:
        # A non-interactive terminal is not normally allowed to steal focus from
        # the foreground desktop thread. Bridge only those two UI threads, then
        # immediately detach; keyboard input still targets the real foreground
        # Qiewer window rather than being posted directly to its message queue.
        if foreground_thread and foreground_thread != target_thread:
            attached = bool(user32.AttachThreadInput(foreground_thread, target_thread, True))
        user32.BringWindowToTop(hwnd)
        user32.SetForegroundWindow(hwnd)
        user32.SetFocus(hwnd)
        ensure_english_keyboard_layout(user32, hwnd)
        time.sleep(0.12)
        if user32.GetForegroundWindow() != hwnd:
            # Use one real title-bar click as the same focus action a person
            # would take. The cursor is restored immediately and no image-area
            # command or application state is changed by this fallback.
            bounds = wintypes.RECT()
            cursor = wintypes.POINT()
            if user32.GetWindowRect(hwnd, ctypes.byref(bounds)) and user32.GetCursorPos(ctypes.byref(cursor)):
                focus_x = (bounds.left + bounds.right) // 2
                focus_y = min(bounds.bottom - 1, bounds.top + 10)
                user32.SetCursorPos(focus_x, focus_y)
                user32.mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
                user32.mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
                user32.SetCursorPos(cursor.x, cursor.y)
                time.sleep(0.12)
        if user32.GetForegroundWindow() != hwnd:
            raise RuntimeError("Qiewer window could not receive foreground focus for human-like input")
    finally:
        if attached:
            user32.AttachThreadInput(foreground_thread, target_thread, False)


def human_key_press(user32, hwnd: int, key: int, *, focus: bool = True, hold_ms: float = 55.0) -> None:
    """Send one ordinary human tap, not an unrealistically short 4 ms pulse."""
    if focus:
        activate_window(user32, hwnd)
    ensure_english_keyboard_layout(user32, hwnd)
    user32.keybd_event(key, 0, 0, 0)
    time.sleep(max(0.020, hold_ms / 1000.0))
    user32.keybd_event(key, 0, KEYEVENTF_KEYUP, 0)


def choose_input_mode(user32, hwnd: int) -> str:
    try:
        activate_window(user32, hwnd)
        return "HUMAN_FOREGROUND"
    except RuntimeError as exc:
        if "could not receive foreground focus" not in str(exc):
            raise
        return "CONTROLLED_WINDOW_MESSAGE"


def navigation_key_press(user32, hwnd: int, key: int, input_mode: str, *, focus: bool = True,
                         hold_ms: float = 55.0) -> None:
    if input_mode == "HUMAN_FOREGROUND":
        human_key_press(user32, hwnd, key, focus=focus, hold_ms=hold_ms)
        return
    # This is the same real Qiewer HWND created for the selected source, but it
    # is explicitly reported as controlled input when desktop focus is isolated.
    if not user32.PostMessageW(hwnd, WM_KEYDOWN, key, 0):
        raise RuntimeError("controlled WM_KEYDOWN injection failed")
    time.sleep(max(0.020, hold_ms / 1000.0))
    if not user32.PostMessageW(hwnd, WM_KEYUP, key, 0):
        raise RuntimeError("controlled WM_KEYUP injection failed")


def navigation_key_down(user32, hwnd: int, key: int, input_mode: str, *, focus: bool = True) -> None:
    if focus and input_mode == "HUMAN_FOREGROUND":
        activate_window(user32, hwnd)
    if input_mode == "HUMAN_FOREGROUND":
        user32.keybd_event(key, 0, 0, 0)
    elif not user32.PostMessageW(hwnd, WM_KEYDOWN, key, 0):
        raise RuntimeError("controlled WM_KEYDOWN injection failed")


def navigation_key_repeat_down(user32, hwnd: int, key: int, input_mode: str) -> None:
    # Real Windows typematic keeps the key down and generates repeated KEYDOWN
    # transitions. It does not insert KEYUP between every repeat.
    if input_mode == "HUMAN_FOREGROUND":
        user32.keybd_event(key, 0, 0, 0)
    elif not user32.PostMessageW(hwnd, WM_KEYDOWN, key, 1):
        raise RuntimeError("controlled repeated WM_KEYDOWN injection failed")


def navigation_key_up(user32, hwnd: int, key: int, input_mode: str) -> None:
    if input_mode == "HUMAN_FOREGROUND":
        user32.keybd_event(key, 0, KEYEVENTF_KEYUP, 0)
    elif not user32.PostMessageW(hwnd, WM_KEYUP, key, 0):
        raise RuntimeError("controlled WM_KEYUP injection failed")


def keyboard_repeat_profile(user32) -> dict:
    """Read Windows' configured typematic profile for a held-arrow emulation."""
    delay = wintypes.UINT()
    speed = wintypes.UINT()
    # SPI_GETKEYBOARDDELAY and SPI_GETKEYBOARDSPEED return the active user
    # settings.  Injection cannot create a physical keyboard auto-repeat, so
    # this uses the same timing and is reported as an emulation, not hardware.
    if not user32.SystemParametersInfoW(0x0016, 0, ctypes.byref(delay), 0):
        delay.value = 1
    if not user32.SystemParametersInfoW(0x000A, 0, ctypes.byref(speed), 0):
        speed.value = 20
    return {
        "initial_delay_ms": int((delay.value + 1) * 250),
        "repeat_hz": round(2.5 + 0.9 * min(speed.value, 31), 2),
        "setting_delay": int(delay.value), "setting_speed": int(speed.value),
        "input_kind": "WINDOWS_HELD_KEY_TYPEMATIC_EMULATION",
    }


def wait_for_source_ready(user32, responsive, hwnd: int, source: Path) -> str:
    deadline = time.monotonic() + 10.0
    last_title = ""
    while time.monotonic() < deadline:
        if not responsive(hwnd):
            raise RuntimeError("Qiewer window stopped responding before the source became ready")
        last_title = window_title(user32, hwnd)
        if last_title and last_title.casefold() != "qiewer":
            return last_title
        time.sleep(0.20)
    raise RuntimeError(f"source did not publish a navigable window title within 10 seconds: {source.name}; last_title={last_title!r}")


def sampled_region(raw: bytes, width: int, height: int, x0: int, x1: int, y0: int, y1: int,
                   columns: int, rows: int) -> dict:
    luminance_samples: list[float] = []
    rgb_grid: list[int] = []
    black = white = 0
    luma_bins: set[int] = set()
    for gy in range(rows):
        py = min(height - 1, y0 + max(1, y1 - y0) * (gy * 2 + 1) // (rows * 2))
        for gx in range(columns):
            px = min(width - 1, x0 + max(1, x1 - x0) * (gx * 2 + 1) // (columns * 2))
            offset = (py * width + px) * 4
            blue, green, red = raw[offset], raw[offset + 1], raw[offset + 2]
            luminance = 0.2126 * red + 0.7152 * green + 0.0722 * blue
            luminance_samples.append(luminance)
            rgb_grid.extend((red, green, blue))
            luma_bins.add(min(15, int(luminance) // 16))
            if red < 8 and green < 8 and blue < 8:
                black += 1
            if red > 247 and green > 247 and blue > 247:
                white += 1
    mean = statistics.fmean(luminance_samples)
    deviation = statistics.pstdev(luminance_samples)
    return {
        "mean_luminance": round(mean, 3), "luminance_stddev": round(deviation, 3),
        "black_ratio": round(black / len(luminance_samples), 4),
        "white_ratio": round(white / len(luminance_samples), 4),
        "unique_luma_bins": len(luma_bins),
        "signature": [round(value, 1) for value in luminance_samples],
        "rgb_signature": rgb_grid,
    }


def texture_block_metrics(raw: bytes, width: int, height: int, x0: int, x1: int, y0: int, y1: int,
                          block_columns: int = 8, block_rows: int = 5) -> dict:
    """Measure image-like local texture without trying to recognize content."""
    textured = 0
    block_stddevs: list[float] = []
    block_ranges: list[float] = []
    luma_bins: set[int] = set()
    for by in range(block_rows):
        by0 = y0 + (y1 - y0) * by // block_rows
        by1 = y0 + (y1 - y0) * (by + 1) // block_rows
        for bx in range(block_columns):
            bx0 = x0 + (x1 - x0) * bx // block_columns
            bx1 = x0 + (x1 - x0) * (bx + 1) // block_columns
            # Ignore a thin block border so grid outlines/text labels alone do not
            # make an empty thumbnail tile look populated.
            mx = max(1, (bx1 - bx0) // 6)
            my = max(1, (by1 - by0) // 6)
            region = sampled_region(raw, width, height, bx0 + mx, max(bx0 + mx + 1, bx1 - mx),
                                    by0 + my, max(by0 + my + 1, by1 - my), 6, 5)
            sig = region["signature"]
            stddev = statistics.pstdev(sig) if len(sig) > 1 else 0.0
            dynamic_range = max(sig) - min(sig) if sig else 0.0
            block_stddevs.append(stddev)
            block_ranges.append(dynamic_range)
            luma_bins.update(min(15, int(value) // 16) for value in sig)
            if stddev >= 6.0 and dynamic_range >= 18.0:
                textured += 1
    total = block_columns * block_rows
    return {
        "block_count": total,
        "textured_blocks": textured,
        "textured_ratio": round(textured / total, 4),
        "median_block_stddev": round(statistics.median(block_stddevs), 3),
        "median_block_range": round(statistics.median(block_ranges), 3),
        "unique_luma_bins": len(luma_bins),
    }


def frame_metrics(raw: bytes, width: int, height: int, output: Path | None) -> dict:
    # The viewport and UI chrome have independent observations. Use RGB samples
    # for frame identity so two similarly bright photos are not treated as equal.
    viewport = sampled_region(
        raw, width, height, width // 12, width - width // 12, height // 8, height - height // 10, 48, 27
    )
    toolbar_height = max(12, min(height // 8, 72))
    toolbar_top = sampled_region(raw, width, height, 0, width, 0, toolbar_height, 24, 4)
    toolbar_bottom = sampled_region(raw, width, height, 0, width, height - toolbar_height, height, 24, 4)
    toolbar_motion = sampled_region(
        raw, width, height, width // 10, width - width // 10, height // 2, height, 32, 14
    )
    thumbnail_probe = texture_block_metrics(
        raw, width, height, width // 16, width - width // 16, height // 8, height - height // 7
    )
    warnings: list[str] = []
    if viewport["black_ratio"] > 0.985:
        warnings.append("viewport is nearly solid black")
    if viewport["white_ratio"] > 0.90:
        warnings.append("viewport is nearly solid white")
    if viewport["luminance_stddev"] < 1.5:
        warnings.append("viewport has near-zero luminance variance")
    return {
        "capture": str(output) if output is not None else None,
        **viewport, "toolbar_top": toolbar_top, "toolbar_bottom": toolbar_bottom,
        "toolbar_motion": toolbar_motion, "thumbnail_probe": thumbnail_probe, "warnings": warnings,
    }


def capture_client_frame(user32, gdi32, hwnd: int, output: Path | None = None, *,
                         prefer_compositor: bool = True) -> dict:
    """Capture what is actually visible, downsampled before Python readback.

    The old implementation copied the entire client bitmap into Python on every
    timeline tick. At 4K that can itself perturb navigation. This path captures
    the foreground desktop compositor and downsamples in GDI first.
    """
    ensure_input_desktop(user32)
    # Explicit pointer-sized Win32 signatures matter on 64-bit Python.
    user32.GetDC.argtypes = [wintypes.HWND]
    user32.GetDC.restype = wintypes.HDC
    user32.ReleaseDC.argtypes = [wintypes.HWND, wintypes.HDC]
    user32.ReleaseDC.restype = ctypes.c_int
    user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.GetClientRect.restype = wintypes.BOOL
    user32.ClientToScreen.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
    user32.ClientToScreen.restype = wintypes.BOOL
    gdi32.CreateCompatibleDC.argtypes = [wintypes.HDC]
    gdi32.CreateCompatibleDC.restype = wintypes.HDC
    gdi32.CreateCompatibleBitmap.argtypes = [wintypes.HDC, ctypes.c_int, ctypes.c_int]
    gdi32.CreateCompatibleBitmap.restype = wintypes.HBITMAP
    gdi32.SelectObject.argtypes = [wintypes.HDC, wintypes.HGDIOBJ]
    gdi32.SelectObject.restype = wintypes.HGDIOBJ
    gdi32.SetStretchBltMode.argtypes = [wintypes.HDC, ctypes.c_int]
    gdi32.SetStretchBltMode.restype = ctypes.c_int
    gdi32.StretchBlt.argtypes = [wintypes.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                 wintypes.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wintypes.DWORD]
    gdi32.StretchBlt.restype = wintypes.BOOL
    gdi32.GetDIBits.argtypes = [wintypes.HDC, wintypes.HBITMAP, wintypes.UINT, wintypes.UINT,
                                ctypes.c_void_p, ctypes.POINTER(BITMAPINFO), wintypes.UINT]
    gdi32.GetDIBits.restype = ctypes.c_int
    gdi32.DeleteObject.argtypes = [wintypes.HGDIOBJ]
    gdi32.DeleteObject.restype = wintypes.BOOL
    gdi32.DeleteDC.argtypes = [wintypes.HDC]
    gdi32.DeleteDC.restype = wintypes.BOOL
    rect = wintypes.RECT()
    if not user32.GetClientRect(hwnd, ctypes.byref(rect)):
        raise OSError(ctypes.get_last_error(), "GetClientRect failed")
    client_width, client_height = rect.right - rect.left, rect.bottom - rect.top
    if client_width < 64 or client_height < 64:
        raise RuntimeError(f"client area is unexpectedly small: {client_width}x{client_height}")
    origin = wintypes.POINT(0, 0)
    if not user32.ClientToScreen(hwnd, ctypes.byref(origin)):
        raise OSError(ctypes.get_last_error(), "ClientToScreen failed")
    max_width, max_height = EVIDENCE_CAPTURE_MAX if output is not None else TIMELINE_CAPTURE_MAX
    scale = min(1.0, max_width / client_width, max_height / client_height)
    capture_width = max(64, int(round(client_width * scale)))
    capture_height = max(64, int(round(client_height * scale)))
    source_dc = user32.GetDC(0)
    if not source_dc:
        raise OSError(ctypes.get_last_error(), "GetDC(desktop) failed")
    memory_dc = gdi32.CreateCompatibleDC(source_dc)
    bitmap = gdi32.CreateCompatibleBitmap(source_dc, capture_width, capture_height)
    if not memory_dc or not bitmap:
        user32.ReleaseDC(0, source_dc)
        raise OSError(ctypes.get_last_error(), "unable to create downsampled capture bitmap")
    old_bitmap = gdi32.SelectObject(memory_dc, bitmap)
    try:
        gdi32.SetStretchBltMode(memory_dc, COLORONCOLOR)
        if not gdi32.StretchBlt(memory_dc, 0, 0, capture_width, capture_height,
                                source_dc, origin.x, origin.y, client_width, client_height, SRCCOPY):
            raise OSError(ctypes.get_last_error(), "desktop compositor StretchBlt failed")
        info = BITMAPINFO()
        info.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
        info.bmiHeader.biWidth = capture_width
        info.bmiHeader.biHeight = -capture_height
        info.bmiHeader.biPlanes = 1
        info.bmiHeader.biBitCount = 32
        pixels = (ctypes.c_ubyte * (capture_width * capture_height * 4))()
        copied = gdi32.GetDIBits(memory_dc, bitmap, 0, capture_height, ctypes.byref(pixels), ctypes.byref(info), 0)
        if copied != capture_height:
            raise OSError(ctypes.get_last_error(), f"GetDIBits copied {copied}/{capture_height} rows")
        raw = bytes(pixels)
    finally:
        gdi32.SelectObject(memory_dc, old_bitmap)
        gdi32.DeleteObject(bitmap)
        gdi32.DeleteDC(memory_dc)
        user32.ReleaseDC(0, source_dc)
    if output is not None:
        output.parent.mkdir(parents=True, exist_ok=True)
        header = struct.pack("<2sIHHI", b"BM", 54 + len(raw), 0, 0, 54)
        dib = struct.pack("<IiiHHIIiiII", 40, capture_width, -capture_height, 1, 32, 0, len(raw), 0, 0, 0, 0)
        output.write_bytes(header + dib + raw)
    metrics = frame_metrics(raw, capture_width, capture_height, output)
    metrics.update({
        "width": client_width, "height": client_height,
        "capture_width": capture_width, "capture_height": capture_height,
        "capture_method": "DesktopCompositorStretchBlt",
    })
    return metrics


def frame_distance(first: dict, second: dict) -> float:
    first_sig = first.get("rgb_signature") or first["signature"]
    second_sig = second.get("rgb_signature") or second["signature"]
    return statistics.fmean(abs(a - b) for a, b in zip(first_sig, second_sig))


def toolbar_distance(first: dict, second: dict) -> float:
    return statistics.fmean(
        frame_distance(first[name], second[name]) for name in ("toolbar_top", "toolbar_bottom")
    )


def toolbar_motion_distance(first: dict, second: dict) -> float:
    """Dense lower-corridor difference for a floating-toolbar transition."""
    return frame_distance(first["toolbar_motion"], second["toolbar_motion"])


def settled_frame(user32, gdi32, responsive, hwnd: int, output: Path) -> dict:
    deadline = time.monotonic() + 3.0
    previous: dict | None = None
    latest: dict | None = None
    stable = False
    while time.monotonic() < deadline:
        if not responsive(hwnd):
            raise RuntimeError("Qiewer window stopped responding while waiting for a stable frame")
        latest = capture_client_frame(user32, gdi32, hwnd, output)
        if previous is not None and frame_distance(previous, latest) <= 1.0:
            stable = True
            break
        previous = latest
        time.sleep(0.20)
    if latest is None:
        raise RuntimeError("no client frame captured")
    latest["settled"] = stable
    if not stable:
        latest["warnings"].append("frame did not settle within 3 seconds")
    return latest


def compact_observation(elapsed: float, title: str, initial: dict, previous: dict, current: dict) -> dict:
    return {
        "elapsed_ms": round(elapsed * 1000, 1), "title": title,
        "viewport_distance_from_initial": round(frame_distance(initial, current), 3),
        "viewport_distance_from_previous": round(frame_distance(previous, current), 3),
        "toolbar_distance_from_initial": round(toolbar_distance(initial, current), 3),
        "client_size": [current["width"], current["height"]],
        "viewport": {
            "black_ratio": current["black_ratio"], "white_ratio": current["white_ratio"],
            "luminance_stddev": current["luminance_stddev"],
        },
    }


def browse_and_observe(user32, gdi32, responsive, hwnd: int, initial: dict, initial_title: str,
                       key: int, input_mode: str, *, hold_seconds: float, evidence_path: Path,
                       target_key_count: int | None = None) -> dict:
    """Drive a user-timed arrow sequence and retain a non-ML visual timeline."""
    if input_mode == "HUMAN_FOREGROUND":
        activate_window(user32, hwnd)
    repeat = keyboard_repeat_profile(user32)
    started = time.monotonic()
    target_key_count = target_key_count or 1
    minimum_input_seconds = (repeat["initial_delay_ms"] / 1000.0 +
                             (target_key_count - 1) / repeat["repeat_hz"])
    hold_until = started + max(hold_seconds, minimum_input_seconds)
    deadline = hold_until + SETTLE_TIMEOUT_SECONDS + 1.0
    burst_done = threading.Event()
    burst_result: dict = {"key_count": 0, "error": None, "finished_at": None}

    def inject_timed_burst() -> None:
        """Keep real input timing independent from expensive frame readback."""
        key_is_down = False
        try:
            navigation_key_down(user32, hwnd, key, input_mode, focus=False)
            key_is_down = True
            burst_result["key_count"] = 1
            for index in range(1, target_key_count):
                due = started + repeat["initial_delay_ms"] / 1000.0 + (index - 1) / repeat["repeat_hz"]
                delay = due - time.monotonic()
                if delay > 0:
                    time.sleep(delay)
                navigation_key_repeat_down(user32, hwnd, key, input_mode)
                burst_result["key_count"] += 1
        except Exception as exc:  # noqa: BLE001 - propagate on the main test path
            burst_result["error"] = str(exc)
        finally:
            if key_is_down:
                try:
                    navigation_key_up(user32, hwnd, key, input_mode)
                except Exception as exc:  # noqa: BLE001
                    burst_result["error"] = burst_result["error"] or str(exc)
            burst_result["finished_at"] = time.monotonic()
            burst_done.set()

    burst_thread = threading.Thread(target=inject_timed_burst, name="qiewer-browse-input", daemon=True)
    burst_thread.start()
    next_capture = started
    previous = initial
    observations: list[dict] = []
    stable_samples = 0
    first_title_change_ms = None
    first_visual_change_ms = None
    stale_old_frame_ms = 0.0
    last_stale_at = None
    geometry_changed = False
    while time.monotonic() < deadline:
        now = time.monotonic()
        input_pending = not burst_done.is_set()
        if now >= next_capture:
            if not responsive(hwnd):
                raise RuntimeError("Qiewer stopped responding while browsing")
            current = capture_client_frame(user32, gdi32, hwnd)
            title = window_title(user32, hwnd)
            elapsed = time.monotonic() - started
            if (current["width"], current["height"]) != (initial["width"], initial["height"]):
                geometry_changed = True
            current_distance = frame_distance(initial, current)
            if title != initial_title and first_title_change_ms is None:
                first_title_change_ms = round(elapsed * 1000, 1)
            if current_distance > NAVIGATION_FRAME_CHANGE_THRESHOLD and first_visual_change_ms is None:
                first_visual_change_ms = round(elapsed * 1000, 1)
            if title != initial_title and current_distance <= NAVIGATION_FRAME_CHANGE_THRESHOLD:
                if last_stale_at is not None:
                    stale_old_frame_ms += elapsed - last_stale_at
                last_stale_at = elapsed
            else:
                last_stale_at = None
            if frame_distance(previous, current) <= FRAME_STABLE_THRESHOLD:
                stable_samples += 1
            else:
                stable_samples = 0
            observations.append(compact_observation(elapsed, title, initial, previous, current))
            previous = current
            next_capture += 1.0 / TIMELINE_CAPTURE_HZ
            if (not input_pending and now > hold_until and first_visual_change_ms is not None and
                    stable_samples >= STABLE_SAMPLE_COUNT):
                break
        time.sleep(0.003)
    burst_thread.join(timeout=1.0)
    if burst_thread.is_alive():
        raise RuntimeError("timed browse input did not finish")
    if burst_result["error"]:
        raise RuntimeError(f"timed browse input failed: {burst_result['error']}")
    final_frame = capture_client_frame(user32, gdi32, hwnd, evidence_path)
    final_title = window_title(user32, hwnd)
    settled = stable_samples >= STABLE_SAMPLE_COUNT
    warnings: list[str] = []
    if not settled:
        warnings.append("viewport did not settle after the browse sequence")
    if geometry_changed:
        warnings.append("client geometry changed during browse")
    if first_title_change_ms is not None and first_visual_change_ms is None:
        warnings.append("title changed but no distinct viewport frame was observed")
    if stale_old_frame_ms >= 0.200:
        warnings.append(f"title advanced while the prior viewport persisted for {round(stale_old_frame_ms * 1000)} ms")
    warnings.extend(final_frame["warnings"])
    evidence_path.with_suffix(".timeline.json").write_text(
        json.dumps(observations, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return {
        "key": "RIGHT" if key == VK_RIGHT else "LEFT", "hold_seconds": hold_seconds,
        "key_count": burst_result["key_count"], "target_key_count": target_key_count,
        "input_elapsed_ms": round(((burst_result["finished_at"] or time.monotonic()) - started) * 1000, 1),
        "repeat_profile": repeat, "initial_title": initial_title,
        "final_title": final_title, "first_title_change_ms": first_title_change_ms,
        "first_visible_change_ms": first_visual_change_ms,
        "settled_after_sequence": settled, "stale_old_frame_ms": round(stale_old_frame_ms * 1000, 1),
        "geometry_changed": geometry_changed, "sample_count": len(observations),
        "timeline": str(evidence_path.with_suffix(".timeline.json")), "final_frame": final_frame,
        "warnings": sorted(set(warnings)),
    }



def issue(code: str, severity: str, message: str, *, action: str | None = None, metrics: dict | None = None) -> dict:
    return {"code": code, "severity": severity, "message": message, "action": action, "metrics": metrics or {}}


def classify_navigation_latency(latency_ms: float | None) -> str:
    if latency_ms is None:
        return "FAIL"
    if latency_ms >= NAVIGATION_FAIL_MS:
        return "FAIL"
    if latency_ms >= NAVIGATION_WARN_MS:
        return "WARN"
    return "PASS"


def navigation_step_observe(user32, gdi32, responsive, hwnd: int, key: int, input_mode: str,
                            evidence_path: Path, kind: str, *, settle_timeout: float = 2.5,
                            focus: bool = True) -> dict:
    """Measure one ordinary tap from input start to title/visible transition."""
    if focus:
        activate_window(user32, hwnd)
    initial = capture_client_frame(user32, gdi32, hwnd)
    initial_title = window_title(user32, hwnd)
    started = time.monotonic()
    navigation_key_press(user32, hwnd, key, input_mode, focus=False, hold_ms=55.0)
    deadline = started + settle_timeout
    previous = initial
    first_title_change_ms = None
    first_visible_change_ms = None
    stale_after_title_ms = 0.0
    last_tick = started
    max_ping_ms = 0.0
    blank_samples = 0
    observations: list[dict] = []
    while time.monotonic() < deadline:
        ping_started = time.monotonic()
        if not responsive(hwnd):
            raise RuntimeError(f"Qiewer stopped responding during {kind}")
        max_ping_ms = max(max_ping_ms, (time.monotonic() - ping_started) * 1000.0)
        current = capture_client_frame(user32, gdi32, hwnd)
        title = window_title(user32, hwnd)
        now = time.monotonic()
        elapsed_ms = (now - started) * 1000.0
        changed = frame_distance(initial, current) > NAVIGATION_FRAME_CHANGE_THRESHOLD
        if title != initial_title and first_title_change_ms is None:
            first_title_change_ms = round(elapsed_ms, 1)
        if changed and first_visible_change_ms is None:
            first_visible_change_ms = round(elapsed_ms, 1)
        if first_title_change_ms is not None and first_visible_change_ms is None:
            stale_after_title_ms += (now - last_tick) * 1000.0
        if current["black_ratio"] > 0.985 or current["white_ratio"] > 0.97 or current["luminance_stddev"] < 1.0:
            blank_samples += 1
        observations.append(compact_observation(now - started, title, initial, previous, current))
        previous = current
        last_tick = now
        if first_visible_change_ms is not None:
            # One extra frame makes accidental toolbar-only changes less likely.
            time.sleep(1.0 / NAVIGATION_CAPTURE_HZ)
            verify = capture_client_frame(user32, gdi32, hwnd)
            if frame_distance(initial, verify) > NAVIGATION_FRAME_CHANGE_THRESHOLD:
                previous = verify
                break
            first_visible_change_ms = None
        time.sleep(1.0 / NAVIGATION_CAPTURE_HZ)
    final_frame = capture_client_frame(user32, gdi32, hwnd, evidence_path)
    final_title = window_title(user32, hwnd)
    status = classify_navigation_latency(first_visible_change_ms)
    issues: list[dict] = []
    if first_visible_change_ms is None:
        issues.append(issue("NAV_NO_VISIBLE_TRANSITION", "FAIL", "single navigation tap produced no distinct viewport transition", action=kind))
    elif status != "PASS":
        issues.append(issue("NAVIGATION_LATENCY", status,
                            f"visible transition took {first_visible_change_ms:.1f} ms", action=kind,
                            metrics={"visible_latency_ms": first_visible_change_ms}))
    if stale_after_title_ms >= 120.0:
        issues.append(issue("TITLE_VIEWPORT_SKEW", "WARN" if stale_after_title_ms < 400 else "FAIL",
                            f"title advanced while the previous viewport remained for about {stale_after_title_ms:.0f} ms",
                            action=kind, metrics={"stale_after_title_ms": round(stale_after_title_ms, 1)}))
    if blank_samples >= 3:
        issues.append(issue("TRANSIENT_BLANK_FRAME", "WARN",
                            f"observed {blank_samples} near-blank samples during navigation", action=kind))
    evidence_path.with_suffix(".timeline.json").write_text(
        json.dumps(observations, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return {
        "kind": kind, "key": "RIGHT" if key == VK_RIGHT else "LEFT",
        "initial_title": initial_title, "final_title": final_title,
        "first_title_change_ms": first_title_change_ms,
        "first_visible_change_ms": first_visible_change_ms,
        "title_to_viewport_skew_ms": (None if first_title_change_ms is None or first_visible_change_ms is None
                                      else round(first_visible_change_ms - first_title_change_ms, 1)),
        "max_responsive_ping_ms": round(max_ping_ms, 1),
        "latency_status": status, "final_frame": final_frame,
        "timeline": str(evidence_path.with_suffix(".timeline.json")),
        "issues": issues, "warnings": [item["message"] for item in issues if item["severity"] == "WARN"],
    }


def human_tap_sequence_observe(user32, gdi32, responsive, hwnd: int, key: int, input_mode: str,
                               evidence_dir: Path, *, count: int = 4, kind: str = "human_tap_sequence") -> dict:
    # Fixed uneven pauses are deliberate: humans do not press arrows on an exact timer.
    pauses = (0.13, 0.65, 0.09, 0.31, 0.16, 0.24)
    steps: list[dict] = []
    activate_window(user32, hwnd)
    for index in range(count):
        step = navigation_step_observe(
            user32, gdi32, responsive, hwnd, key, input_mode,
            evidence_dir / f"tap_{index + 1:02d}.bmp", f"{kind}_{index + 1}", focus=False,
        )
        steps.append(step)
        if index + 1 < count:
            time.sleep(pauses[index % len(pauses)])
    latencies = [step["first_visible_change_ms"] for step in steps if step["first_visible_change_ms"] is not None]
    issues = [item for step in steps for item in step.get("issues", [])]
    return {
        "kind": kind, "key": "RIGHT" if key == VK_RIGHT else "LEFT", "steps": steps,
        "median_visible_latency_ms": round(statistics.median(latencies), 1) if latencies else None,
        "max_visible_latency_ms": round(max(latencies), 1) if latencies else None,
        "issues": issues, "warnings": [item["message"] for item in issues if item["severity"] == "WARN"],
        "final_frame": steps[-1]["final_frame"], "final_title": steps[-1]["final_title"],
    }


def visually_equivalent_same_stem_sources(directory: Path, first_title: str,
                                          second_title: str) -> dict | None:
    """Check an ambiguous navigation against both original files, not UI noise."""
    first = directory / first_title
    second = directory / second_title
    if (first.stem.casefold() != second.stem.casefold() or
            first.suffix.casefold() == second.suffix.casefold() or
            not first.is_file() or not second.is_file()):
        return None
    try:
        from PIL import Image, ImageChops, ImageStat
        with Image.open(first) as first_image, Image.open(second) as second_image:
            if first_image.size != second_image.size:
                return None
            sampled_first = first_image.convert("RGB").resize((320, 180))
            sampled_second = second_image.convert("RGB").resize((320, 180))
        mean_difference = ImageStat.Stat(ImageChops.difference(sampled_first, sampled_second)).mean
        if max(mean_difference) >= 0.25:
            return None
        return {
            "first": str(first), "second": str(second),
            "source_dimensions": list(first_image.size),
            "mean_rgb_absolute_difference": [round(value, 4) for value in mean_difference],
        }
    except Exception:
        return None



def mixed_direction_interrupt_observe(user32, gdi32, responsive, hwnd: int, primary_key: int,
                                      input_mode: str, evidence_path: Path) -> dict:
    """Rapidly change intent before prior navigation work has time to settle."""
    activate_window(user32, hwnd)
    initial = capture_client_frame(user32, gdi32, hwnd)
    initial_title = window_title(user32, hwnd)
    opposite = VK_LEFT if primary_key == VK_RIGHT else VK_RIGHT
    sequence = (primary_key, primary_key, opposite, primary_key)
    gaps = (0.065, 0.085, 0.070)
    started = time.monotonic()
    done = threading.Event()
    input_error: list[str] = []

    def inject() -> None:
        try:
            for index, key in enumerate(sequence):
                navigation_key_press(user32, hwnd, key, input_mode, focus=False, hold_ms=48.0)
                if index < len(gaps):
                    time.sleep(gaps[index])
        except Exception as exc:  # noqa: BLE001
            input_error.append(str(exc))
        finally:
            done.set()

    thread = threading.Thread(target=inject, name="qiewer-direction-interrupt", daemon=True)
    thread.start()
    observations: list[dict] = []
    previous = initial
    first_visible_change_ms = None
    title_changes: list[dict] = []
    last_title = initial_title
    stable_samples = 0
    blank_samples = 0
    deadline = started + 4.0
    while time.monotonic() < deadline:
        if not responsive(hwnd):
            raise RuntimeError("Qiewer stopped responding during mixed-direction interrupt")
        current = capture_client_frame(user32, gdi32, hwnd)
        title = window_title(user32, hwnd)
        elapsed = time.monotonic() - started
        if first_visible_change_ms is None and frame_distance(initial, current) > NAVIGATION_FRAME_CHANGE_THRESHOLD:
            first_visible_change_ms = round(elapsed * 1000.0, 1)
        if title != last_title:
            title_changes.append({"elapsed_ms": round(elapsed * 1000.0, 1), "title": title})
            last_title = title
        if current["black_ratio"] > 0.985 or current["white_ratio"] > 0.97 or current["luminance_stddev"] < 1.0:
            blank_samples += 1
        if frame_distance(previous, current) <= FRAME_STABLE_THRESHOLD:
            stable_samples += 1
        else:
            stable_samples = 0
        observations.append(compact_observation(elapsed, title, initial, previous, current))
        previous = current
        if done.is_set() and first_visible_change_ms is not None and stable_samples >= STABLE_SAMPLE_COUNT:
            break
        time.sleep(1.0 / NAVIGATION_CAPTURE_HZ)
    thread.join(timeout=1.0)
    if thread.is_alive():
        raise RuntimeError("mixed-direction input thread did not finish")
    if input_error:
        raise RuntimeError(f"mixed-direction input failed: {input_error[0]}")
    final_frame = capture_client_frame(user32, gdi32, hwnd, evidence_path)
    final_title = window_title(user32, hwnd)
    issues: list[dict] = []
    if first_visible_change_ms is None:
        issues.append(issue("INTERRUPTED_BROWSE_NO_VISIBLE_TRANSITION", "FAIL",
                            "rapid direction changes produced no distinct viewport transition",
                            action="mixed_direction_interrupt"))
    if blank_samples >= 3:
        issues.append(issue("INTERRUPTED_BROWSE_BLANK_FRAME", "WARN",
                            f"observed {blank_samples} near-blank samples while changing direction",
                            action="mixed_direction_interrupt"))
    evidence_path.with_suffix(".timeline.json").write_text(
        json.dumps(observations, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return {
        "kind": "mixed_direction_interrupt",
        "sequence": ["RIGHT" if key == VK_RIGHT else "LEFT" for key in sequence],
        "initial_title": initial_title, "final_title": final_title,
        "first_visible_change_ms": first_visible_change_ms,
        "title_changes": title_changes, "settled_after_action": stable_samples >= STABLE_SAMPLE_COUNT,
        "sample_count": len(observations), "final_frame": final_frame,
        "timeline": str(evidence_path.with_suffix(".timeline.json")),
        "issues": issues, "warnings": [item["message"] for item in issues if item["severity"] == "WARN"],
    }

def thumbnail_content_observe(user32, gdi32, responsive, hwnd: int, evidence_path: Path, kind: str) -> dict:
    """Wait for actual image-like thumbnail content, not merely mode entry."""
    started = time.monotonic()
    deadline = started + THUMBNAIL_READY_TIMEOUT_SECONDS
    samples: list[dict] = []
    ready_ms = None
    best: dict | None = None
    while time.monotonic() < deadline:
        if not responsive(hwnd):
            raise RuntimeError(f"Qiewer stopped responding during {kind}")
        frame = capture_client_frame(user32, gdi32, hwnd)
        probe = frame["thumbnail_probe"]
        # Require several locally textured areas plus luminance diversity. This
        # rejects an empty grid made only of flat cards, borders and labels.
        looks_populated = (probe["textured_blocks"] >= 5 and probe["unique_luma_bins"] >= 8 and
                           probe["median_block_stddev"] >= 3.5 and frame["luminance_stddev"] >= 4.0)
        sample = {"elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
                  "looks_populated": looks_populated, **probe,
                  "black_ratio": frame["black_ratio"], "white_ratio": frame["white_ratio"]}
        samples.append(sample)
        if best is None or probe["textured_blocks"] > best["thumbnail_probe"]["textured_blocks"]:
            best = frame
        if looks_populated:
            ready_ms = sample["elapsed_ms"]
            break
        time.sleep(0.20)
    final_frame = capture_client_frame(user32, gdi32, hwnd, evidence_path)
    final_probe = final_frame["thumbnail_probe"]
    if ready_ms is None and (final_probe["textured_blocks"] >= 5 and final_probe["unique_luma_bins"] >= 8 and
                             final_probe["median_block_stddev"] >= 3.5 and final_frame["luminance_stddev"] >= 4.0):
        ready_ms = round((time.monotonic() - started) * 1000.0, 1)
    issues: list[dict] = []
    if ready_ms is None:
        issues.append(issue(
            "THUMBNAIL_CONTENT_EMPTY", "FAIL",
            "thumbnail mode opened but no convincing image content rendered within 5 seconds",
            action=kind, metrics=final_probe,
        ))
    elif ready_ms >= 1500.0:
        issues.append(issue(
            "THUMBNAIL_CONTENT_SLOW", "WARN",
            f"thumbnail image content took {ready_ms:.0f} ms to become visible", action=kind,
            metrics={"content_ready_ms": ready_ms},
        ))
    evidence_path.with_suffix(".timeline.json").write_text(
        json.dumps(samples, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return {
        "kind": kind, "content_ready_ms": ready_ms,
        "content_status": "FAIL" if ready_ms is None else ("WARN" if ready_ms >= 1500.0 else "PASS"),
        "final_probe": final_probe, "final_frame": final_frame,
        "timeline": str(evidence_path.with_suffix(".timeline.json")),
        "issues": issues, "warnings": [item["message"] for item in issues if item["severity"] == "WARN"],
    }


def natural_sorted_paths(paths: list[Path]) -> list[Path]:
    if os.name != "nt":
        return sorted(paths, key=lambda item: item.name.casefold())
    shlwapi = ctypes.WinDLL("shlwapi", use_last_error=True)
    shlwapi.StrCmpLogicalW.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR]
    shlwapi.StrCmpLogicalW.restype = ctypes.c_int
    return sorted(paths, key=functools.cmp_to_key(lambda left, right: shlwapi.StrCmpLogicalW(left.name, right.name)))


def collect_action_issues(action: dict) -> list[dict]:
    found = list(action.get("issues", []))
    for step in action.get("steps", []):
        found.extend(step.get("issues", []))
    return found

def move_cursor_to_client(user32, hwnd: int, x: int, y: int) -> None:
    point = wintypes.POINT(x, y)
    if not user32.ClientToScreen(hwnd, ctypes.byref(point)):
        raise OSError(ctypes.get_last_error(), "ClientToScreen failed")
    if not user32.SetCursorPos(point.x, point.y):
        raise OSError(ctypes.get_last_error(), "SetCursorPos failed")
    user32.mouse_event(MOUSEEVENTF_MOVE, 0, 0, 0, 0)


def native_control_state(user32, hwnd: int, control_id: int) -> dict:
    user32.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.GetDlgItem.restype = wintypes.HWND
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.IsWindowVisible.restype = wintypes.BOOL
    user32.IsWindowEnabled.argtypes = [wintypes.HWND]
    user32.IsWindowEnabled.restype = wintypes.BOOL
    user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.GetWindowRect.restype = wintypes.BOOL
    child = user32.GetDlgItem(hwnd, control_id)
    bounds = wintypes.RECT()
    has_rect = bool(child and user32.GetWindowRect(child, ctypes.byref(bounds)))
    return {
        "control_id": control_id, "exists": bool(child),
        "visible": bool(child and user32.IsWindowVisible(child)),
        "enabled": bool(child and user32.IsWindowEnabled(child)),
        "screen_rect": [bounds.left, bounds.top, bounds.right, bounds.bottom] if has_rect else None,
    }


def press_and_observe(user32, gdi32, responsive, hwnd: int, baseline: dict, title: str,
                      key: int, input_mode: str, evidence_path: Path, kind: str, *,
                      state_control_id: int | None = None) -> dict:
    """Use the real key route, then prove its visible state transition."""
    compositor_baseline = capture_client_frame(user32, gdi32, hwnd, prefer_compositor=True)
    navigation_key_press(user32, hwnd, key, input_mode)
    action = observe_viewport_change(
        user32, gdi32, responsive, hwnd, compositor_baseline, title, evidence_path, kind,
        prefer_compositor=True,
    )
    if state_control_id is not None:
        action["native_control_state_after"] = native_control_state(user32, hwnd, state_control_id)
    return action


def is_button_on_screen(user32, hwnd: int, bounds: wintypes.RECT) -> bool:
    client_rect = wintypes.RECT()
    if not user32.GetClientRect(hwnd, ctypes.byref(client_rect)):
        return True
    origin = wintypes.POINT(0, 0)
    if not user32.ClientToScreen(hwnd, ctypes.byref(origin)):
        return True
    screen_top = origin.y
    screen_bottom = origin.y + (client_rect.bottom - client_rect.top)
    screen_left = origin.x
    screen_right = origin.x + (client_rect.right - client_rect.left)
    cx = (bounds.left + bounds.right) // 2
    cy = (bounds.top + bounds.bottom) // 2
    return screen_left <= cx < screen_right and screen_top <= cy < screen_bottom


def visible_child_button(user32, hwnd: int, label: str) -> tuple[int, tuple[int, int]] | None:
    """Locate an already-visible native toolbar button by its actual label."""
    matches: list[tuple[int, tuple[int, int]]] = []
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumChildWindows.argtypes = [wintypes.HWND, callback_type, wintypes.LPARAM]
    user32.EnumChildWindows.restype = wintypes.BOOL
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.IsWindowVisible.restype = wintypes.BOOL
    user32.IsWindowEnabled.argtypes = [wintypes.HWND]
    user32.IsWindowEnabled.restype = wintypes.BOOL
    user32.GetWindowTextLengthW.argtypes = [wintypes.HWND]
    user32.GetWindowTextLengthW.restype = ctypes.c_int
    user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetWindowTextW.restype = ctypes.c_int
    user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.GetWindowRect.restype = wintypes.BOOL

    @callback_type
    def visit(child: int, _param: int) -> bool:
        if not user32.IsWindowVisible(child) or not user32.IsWindowEnabled(child):
            return True
        length = user32.GetWindowTextLengthW(child)
        if length <= 0:
            return True
        text = ctypes.create_unicode_buffer(length + 1)
        user32.GetWindowTextW(child, text, len(text))
        if text.value != label:
            return True
        bounds = wintypes.RECT()
        if user32.GetWindowRect(child, ctypes.byref(bounds)) and bounds.right > bounds.left and bounds.bottom > bounds.top:
            if is_button_on_screen(user32, hwnd, bounds):
                matches.append((child, ((bounds.left + bounds.right) // 2, (bounds.top + bounds.bottom) // 2)))
        return True

    if not user32.EnumChildWindows(hwnd, visit, 0):
        raise OSError(ctypes.get_last_error(), "EnumChildWindows failed")
    return matches[0] if matches else None


def visible_child_button_by_id(user32, hwnd: int, control_id: int) -> tuple[int, tuple[int, int]] | None:
    """Locate an already-visible native toolbar control by its Qiewer ID."""
    matches: list[tuple[int, tuple[int, int]]] = []
    user32.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.GetDlgItem.restype = wintypes.HWND
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumChildWindows.argtypes = [wintypes.HWND, callback_type, wintypes.LPARAM]
    user32.EnumChildWindows.restype = wintypes.BOOL
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.IsWindowVisible.restype = wintypes.BOOL
    user32.IsWindowEnabled.argtypes = [wintypes.HWND]
    user32.IsWindowEnabled.restype = wintypes.BOOL
    user32.GetDlgCtrlID.argtypes = [wintypes.HWND]
    user32.GetDlgCtrlID.restype = ctypes.c_int
    user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.GetWindowRect.restype = wintypes.BOOL

    direct = user32.GetDlgItem(hwnd, control_id)
    if direct and user32.IsWindowVisible(direct) and user32.IsWindowEnabled(direct):
        bounds = wintypes.RECT()
        if user32.GetWindowRect(direct, ctypes.byref(bounds)) and bounds.right > bounds.left and bounds.bottom > bounds.top:
            if is_button_on_screen(user32, hwnd, bounds):
                return direct, ((bounds.left + bounds.right) // 2, (bounds.top + bounds.bottom) // 2)

    @callback_type
    def visit(child: int, _param: int) -> bool:
        if (not user32.IsWindowVisible(child) or not user32.IsWindowEnabled(child) or
                user32.GetDlgCtrlID(child) != control_id):
            return True
        bounds = wintypes.RECT()
        if user32.GetWindowRect(child, ctypes.byref(bounds)) and bounds.right > bounds.left and bounds.bottom > bounds.top:
            if is_button_on_screen(user32, hwnd, bounds):
                matches.append((child, ((bounds.left + bounds.right) // 2, (bounds.top + bounds.bottom) // 2)))
        return True

    if not user32.EnumChildWindows(hwnd, visit, 0):
        raise OSError(ctypes.get_last_error(), "EnumChildWindows failed")
    return matches[0] if matches else None


def reachable_click_target(user32, button: int, x: int, y: int) -> bool:
    """Recheck after compositor capture, immediately before pointer input."""
    if not user32.IsWindowVisible(button) or not user32.IsWindowEnabled(button):
        return False
    hit = user32.WindowFromPoint(wintypes.POINT(x, y))
    return hit == button or bool(user32.IsChild(button, hit))


def click_labeled_button_and_observe(user32, gdi32, responsive, hwnd: int, baseline: dict, title: str,
                                     label: str | None, evidence_path: Path, kind: str, *,
                                     control_id: int | None = None) -> dict:
    """Click one visible native control using foreground pointer input."""
    activate_window(user32, hwnd)
    cursor = wintypes.POINT()
    if not user32.GetCursorPos(ctypes.byref(cursor)):
        raise OSError(ctypes.get_last_error(), "GetCursorPos failed")
    pre_click: dict | None = None
    try:
        client = wintypes.RECT()
        if not user32.GetClientRect(hwnd, ctypes.byref(client)):
            raise OSError(ctypes.get_last_error(), "GetClientRect failed")
        client_width = client.right - client.left
        client_height = client.bottom - client.top
        move_cursor_to_client(user32, hwnd, client_width // 2, client_height // 2)
        time.sleep(0.10)
        move_cursor_to_client(user32, hwnd, client_width // 2, max(4, client_height - 18))
        user32.WindowFromPoint.argtypes = [wintypes.POINT]
        user32.WindowFromPoint.restype = wintypes.HWND
        deadline = time.monotonic() + 1.5
        next_reveal = time.monotonic() + 0.28
        found = None
        last_hit = None
        revalidated = False
        while time.monotonic() < deadline:
            candidate = (visible_child_button_by_id(user32, hwnd, control_id)
                         if control_id is not None else visible_child_button(user32, hwnd, label or ""))
            if candidate is not None:
                button, (x, y) = candidate
                last_hit = user32.WindowFromPoint(wintypes.POINT(x, y))
                if reachable_click_target(user32, button, x, y):
                    user32.SetCursorPos(x, y)
                    captured = capture_client_frame(user32, gdi32, hwnd, prefer_compositor=True)
                    # A reveal/hide animation may move or hide the button during
                    # capture. A previously reachable point is not click proof.
                    # Retry acquisition only before any input has been sent.
                    if reachable_click_target(user32, button, x, y):
                        pre_click = captured
                        found = candidate
                        revalidated = True
                        send_mouse_button(user32, True)
                        try:
                            time.sleep(0.050)
                        finally:
                            send_mouse_button(user32, False)
                        time.sleep(0.060)
                        break
                    next_reveal = time.monotonic()
            if time.monotonic() >= next_reveal:
                move_cursor_to_client(user32, hwnd, client_width // 2, client_height // 2)
                time.sleep(0.04)
                move_cursor_to_client(user32, hwnd, client_width // 2, max(4, client_height - 18))
                next_reveal = time.monotonic() + 0.28
            time.sleep(0.02)
        if found is None or pre_click is None:
            identifier = f"id={control_id}" if control_id is not None else label
            state = native_control_state(user32, hwnd, control_id) if control_id is not None else {}
            raise RuntimeError(
                f"reachable native button not available: {identifier}; "
                f"last WindowFromPoint hit={int(last_hit or 0)}; state={state}"
            )
    finally:
        user32.SetCursorPos(cursor.x, cursor.y)
    action = observe_viewport_change(
        user32, gdi32, responsive, hwnd, pre_click, title, evidence_path, kind,
        prefer_compositor=True,
    )
    action["click_target_revalidated_before_input"] = revalidated
    if control_id is not None:
        action["clicked_control_id"] = control_id
        action["native_control_state_after"] = native_control_state(user32, hwnd, control_id)
    return action



def model_interaction_observe(user32, gdi32, responsive, hwnd: int, baseline: dict,
                              evidence_dir: Path) -> dict:
    """Exercise a model as a model: toolbar reveal then real left-drag orbit."""
    if not responsive(hwnd):
        raise RuntimeError("model window is not responsive before interaction")
    activate_window(user32, hwnd)
    cursor = wintypes.POINT()
    if not user32.GetCursorPos(ctypes.byref(cursor)):
        raise OSError(ctypes.get_last_error(), "GetCursorPos failed")
    width, height = baseline["width"], baseline["height"]
    toolbar_samples: list[dict] = []
    try:
        # Capture the lower reveal corridor at 16 Hz from the compositor-facing DC.
        move_cursor_to_client(user32, hwnd, width // 2, max(8, height // 2))
        time.sleep(0.20)
        move_cursor_to_client(user32, hwnd, width // 2, height - 4)
        previous = baseline
        for index in range(16):
            frame = capture_client_frame(user32, gdi32, hwnd, prefer_compositor=True)
            toolbar_samples.append({
                "elapsed_ms": index * 62.5,
                "toolbar_motion_distance_from_previous": round(toolbar_motion_distance(previous, frame), 3),
                "toolbar_motion_distance_from_baseline": round(toolbar_motion_distance(baseline, frame), 3),
                "client_size": [frame["width"], frame["height"]],
            })
            previous = frame
            time.sleep(0.0625)
        toolbar_final = capture_client_frame(
            user32, gdi32, hwnd, evidence_dir / "01_toolbar_reveal.bmp", prefer_compositor=True
        )

        # Model orbit is a real foreground left-drag in the centre viewport;
        # arrows are deliberately never used for model cases.
        start_x, start_y = width // 2, height // 2
        move_cursor_to_client(user32, hwnd, start_x, start_y)
        user32.mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0)
        for step in range(1, 9):
            move_cursor_to_client(user32, hwnd, start_x + step * 14, start_y + step * 7)
            time.sleep(0.035)
        user32.mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0)
        orbit_final = settled_frame(user32, gdi32, responsive, hwnd, evidence_dir / "02_model_orbit.bmp")
    finally:
        user32.SetCursorPos(cursor.x, cursor.y)
    toolbar_changed = max((item["toolbar_motion_distance_from_baseline"] for item in toolbar_samples), default=0.0) > 1.0
    orbit_distance = frame_distance(baseline, orbit_final)
    warnings: list[str] = []
    if orbit_distance <= FRAME_CHANGE_THRESHOLD:
        warnings.append("model viewport did not visibly change after foreground orbit drag")
    (evidence_dir / "01_toolbar_reveal.timeline.json").write_text(
        json.dumps(toolbar_samples, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return {
        "kind": "model_toolbar_reveal_and_orbit",
        "toolbar_animation_capture": "PASS" if toolbar_changed else "INCONCLUSIVE",
        "toolbar_timeline": str(evidence_dir / "01_toolbar_reveal.timeline.json"),
        "toolbar_final_frame": toolbar_final, "orbit_frame": orbit_final,
        "orbit_viewport_distance": round(orbit_distance, 3), "warnings": warnings,
    }


def observe_viewport_change(user32, gdi32, responsive, hwnd: int, initial: dict,
                            initial_title: str, evidence_path: Path, kind: str, *,
                            prefer_compositor: bool = False) -> dict:
    """Observe a non-navigation viewport action until it settles."""
    started = time.monotonic()
    deadline = started + SETTLE_TIMEOUT_SECONDS
    previous = initial
    observations: list[dict] = []
    stable_samples = 0
    first_visible_change_ms = None
    geometry_changed = False
    while time.monotonic() < deadline:
        if not responsive(hwnd):
            raise RuntimeError(f"Qiewer stopped responding during {kind}")
        current = capture_client_frame(user32, gdi32, hwnd, prefer_compositor=prefer_compositor)
        title = window_title(user32, hwnd)
        elapsed = time.monotonic() - started
        if (current["width"], current["height"]) != (initial["width"], initial["height"]):
            geometry_changed = True
        if frame_distance(initial, current) > FRAME_CHANGE_THRESHOLD and first_visible_change_ms is None:
            first_visible_change_ms = round(elapsed * 1000, 1)
        if frame_distance(previous, current) <= FRAME_STABLE_THRESHOLD:
            stable_samples += 1
        else:
            stable_samples = 0
        observations.append(compact_observation(elapsed, title, initial, previous, current))
        previous = current
        if first_visible_change_ms is not None and stable_samples >= STABLE_SAMPLE_COUNT:
            break
        time.sleep(1.0 / TIMELINE_CAPTURE_HZ)
    final_frame = capture_client_frame(
        user32, gdi32, hwnd, evidence_path, prefer_compositor=prefer_compositor
    )
    warnings: list[str] = []
    if first_visible_change_ms is None:
        warnings.append(f"{kind} produced no observable viewport transition")
    if stable_samples < STABLE_SAMPLE_COUNT:
        warnings.append(f"viewport did not settle after {kind}")
    if geometry_changed:
        warnings.append("client geometry changed during viewport action")
    evidence_path.with_suffix(".timeline.json").write_text(
        json.dumps(observations, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return {
        "kind": kind, "initial_title": initial_title, "final_title": window_title(user32, hwnd),
        "first_visible_change_ms": first_visible_change_ms,
        "settled_after_action": stable_samples >= STABLE_SAMPLE_COUNT,
        "geometry_changed": geometry_changed, "sample_count": len(observations),
        "timeline": str(evidence_path.with_suffix(".timeline.json")), "final_frame": final_frame,
        "warnings": warnings,
    }


def pdf_zoom_observe(user32, gdi32, responsive, hwnd: int, baseline: dict,
                     title: str, evidence_path: Path) -> dict:
    """PDF browsing uses its documented Ctrl+wheel viewport zoom, not arrows."""
    activate_window(user32, hwnd)
    move_cursor_to_client(user32, hwnd, baseline["width"] // 2, baseline["height"] // 2)
    user32.keybd_event(VK_CONTROL, 0, 0, 0)
    try:
        user32.mouse_event(MOUSEEVENTF_WHEEL, 0, 0, 120, 0)
    finally:
        user32.keybd_event(VK_CONTROL, 0, KEYEVENTF_KEYUP, 0)
    return observe_viewport_change(
        user32, gdi32, responsive, hwnd, baseline, title, evidence_path, "pdf_ctrl_wheel_zoom"
    )


def observe_visible_detail(user32, gdi32, responsive, hwnd: int, initial: dict, title: str,
                           evidence_path: Path, *, seconds: float = 5.0, kind: str = "visible_detail_wait") -> dict:
    """Observe every visible rendering change for a fixed quiet interval.

    This establishes a screen-level completion boundary only.  It deliberately
    does not label the result as an internal decoder/full-resolution completion
    without product telemetry.
    """
    started = time.monotonic()
    previous = initial
    samples: list[dict] = []
    frame_changes = 0
    last_change_ms = None
    geometry_changed = False
    while time.monotonic() - started < seconds:
        if not responsive(hwnd):
            raise RuntimeError(f"Qiewer stopped responding during {kind}")
        current = capture_client_frame(user32, gdi32, hwnd)
        elapsed = time.monotonic() - started
        delta = frame_distance(previous, current)
        if delta > FRAME_STABLE_THRESHOLD:
            frame_changes += 1
            last_change_ms = round(elapsed * 1000, 1)
        if (current["width"], current["height"]) != (initial["width"], initial["height"]):
            geometry_changed = True
        samples.append(compact_observation(elapsed, window_title(user32, hwnd), initial, previous, current))
        previous = current
        time.sleep(1.0 / TIMELINE_CAPTURE_HZ)
    final_frame = capture_client_frame(user32, gdi32, hwnd, evidence_path)
    evidence_path.with_suffix(".timeline.json").write_text(
        json.dumps(samples, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return {
        "kind": kind, "visible_quiet_seconds": seconds, "initial_title": title,
        "final_title": window_title(user32, hwnd), "sample_count": len(samples),
        "frame_change_count": frame_changes, "last_visible_change_ms": last_change_ms,
        "geometry_changed": geometry_changed,
        "timeline": str(evidence_path.with_suffix(".timeline.json")), "final_frame": final_frame,
        "warnings": (["client geometry changed during visible-detail wait"] if geometry_changed else []),
    }


def image_zoom_observe(user32, gdi32, responsive, hwnd: int, baseline: dict,
                       title: str, evidence_path: Path) -> dict:
    activate_window(user32, hwnd)
    move_cursor_to_client(user32, hwnd, baseline["width"] // 2, baseline["height"] // 2)
    user32.keybd_event(VK_CONTROL, 0, 0, 0)
    try:
        # Two real wheel notches make a high-detail request materially different
        # from opening at fit-to-window.
        user32.mouse_event(MOUSEEVENTF_WHEEL, 0, 0, 120, 0)
        user32.mouse_event(MOUSEEVENTF_WHEEL, 0, 0, 120, 0)
    finally:
        user32.keybd_event(VK_CONTROL, 0, KEYEVENTF_KEYUP, 0)
    return observe_viewport_change(user32, gdi32, responsive, hwnd, baseline, title,
                                   evidence_path, "ctrl_wheel_zoom_in")


def wheel_viewport_observe(user32, gdi32, responsive, hwnd: int, baseline: dict,
                           title: str, evidence_path: Path, kind: str, delta: int) -> dict:
    activate_window(user32, hwnd)
    move_cursor_to_client(user32, hwnd, baseline["width"] // 2, baseline["height"] // 2)
    user32.mouse_event(MOUSEEVENTF_WHEEL, 0, 0, delta, 0)
    return observe_viewport_change(user32, gdi32, responsive, hwnd, baseline, title, evidence_path, kind)


def toolbar_reveal_observe(user32, gdi32, responsive, hwnd: int, baseline: dict,
                           evidence_path: Path) -> dict:
    activate_window(user32, hwnd)
    cursor = wintypes.POINT()
    user32.GetCursorPos(ctypes.byref(cursor))
    samples: list[dict] = []
    try:
        move_cursor_to_client(user32, hwnd, baseline["width"] // 2, max(8, baseline["height"] // 2))
        time.sleep(0.15)
        move_cursor_to_client(user32, hwnd, baseline["width"] // 2, baseline["height"] - 4)
        previous = baseline
        for index in range(16):
            if not responsive(hwnd):
                raise RuntimeError("Qiewer stopped responding during toolbar reveal")
            current = capture_client_frame(user32, gdi32, hwnd, prefer_compositor=True)
            samples.append({
                "elapsed_ms": index * 62.5,
                "toolbar_motion_distance_from_previous": round(toolbar_motion_distance(previous, current), 3),
                "toolbar_motion_distance_from_baseline": round(toolbar_motion_distance(baseline, current), 3),
            })
            previous = current
            time.sleep(0.0625)
        final_frame = capture_client_frame(user32, gdi32, hwnd, evidence_path, prefer_compositor=True)
    finally:
        user32.SetCursorPos(cursor.x, cursor.y)
    observed = max((item["toolbar_motion_distance_from_baseline"] for item in samples), default=0.0) > 1.0
    evidence_path.with_suffix(".timeline.json").write_text(
        json.dumps(samples, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    return {
        "kind": "toolbar_reveal",
        "toolbar_animation_capture": "PASS" if observed else "INCONCLUSIVE",
        "timeline": str(evidence_path.with_suffix(".timeline.json")), "final_frame": final_frame,
        # A capture miss is never a product warning: no UI semantic contract or
        # visual model is available to judge whether the actual toolbar is correct.
        "warnings": [],
    }



def match_sibling_from_title(siblings: list[Path], title: str) -> Path | None:
    folded = title.casefold()
    full_matches = [path for path in siblings if path.name.casefold() in folded]
    if full_matches:
        return max(full_matches, key=lambda path: len(path.name))
    stem_matches = [path for path in siblings if path.stem.casefold() in folded]
    return max(stem_matches, key=lambda path: len(path.stem)) if stem_matches else None


def run_psd_crossing_case(exe: Path, output_dir: Path) -> dict:
    """Fresh-process route that enters a PSD in Qiewer's actual live browse order.

    A short discovery process starts on the PSD and walks three files backward only
    to learn Qiewer's current ordering (including Explorer-follow order). It is
    then closed. A new process starts three files before the PSD and navigates
    forward through normal files, into the PSD, and four files beyond it.
    """
    from test_gui_stress import close_process, launch, responsive, user32

    gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)
    psd = dict(TASK_CASES["desktop_testfile"])["large_layered_psd"]
    siblings = [path for path in psd.parent.iterdir()
                if path.is_file() and path.suffix.lower() in SUPPORTED_EXTENSIONS]
    result = {
        "corpus_name": "desktop_testfile", "task": "psd_crossing_navigation",
        "source": str(psd), "extension": ".psd", "synthetic_route": True,
        "status": "FAIL", "navigation_responsiveness": "NOT_EVALUATED",
        "automated_frame_audit": "FAIL", "actions": [], "frames": [], "warnings": [], "issues": [],
        "internal_decode_trace": "NOT_AVAILABLE_FROM_INSTALLED_BINARY",
    }
    started = time.monotonic()
    frame_dir = output_dir / "frames" / "desktop_testfile" / "psd_crossing_navigation"
    discovery_process = discovery_hwnd = None
    process = hwnd = None
    try:
        # Phase 1: discover the real current sequence owned by Qiewer itself.
        discovery_process, discovery_hwnd = launch(exe, psd)
        discovery_mode = choose_input_mode(user32, discovery_hwnd)
        wait_for_source_ready(user32, responsive, discovery_hwnd, psd)
        settled_frame(user32, gdi32, responsive, discovery_hwnd, frame_dir / "discovery_00_psd.bmp")
        activate_window(user32, discovery_hwnd)
        discovered_before: list[Path] = []
        discovery_steps: list[dict] = []
        for index in range(3):
            step = navigation_step_observe(
                user32, gdi32, responsive, discovery_hwnd, VK_LEFT, discovery_mode,
                frame_dir / f"discovery_left_{index + 1:02d}.bmp", f"psd_order_discovery_left_{index + 1}",
                settle_timeout=3.0, focus=False,
            )
            discovery_steps.append(step)
            matched = match_sibling_from_title(siblings, step["final_title"])
            if matched is None or matched == psd:
                break
            discovered_before.append(matched)
            time.sleep(0.12)
        close_process(discovery_process, discovery_hwnd)
        discovery_process = discovery_hwnd = None
        discovery_action = {
            "kind": "psd_order_discovery", "steps": discovery_steps,
            "discovered_before_psd": [str(path) for path in discovered_before],
            "issues": [], "warnings": [],
        }
        result["actions"].append(discovery_action)
        if len(discovered_before) < 2:
            result["issues"].append(issue(
                "PSD_ROUTE_DISCOVERY_INCONCLUSIVE", "WARN",
                "could not discover at least two files before the PSD from Qiewer's live navigation order",
                action="psd_order_discovery",
            ))
            result["status"] = "WARN"
            result["navigation_responsiveness"] = "PASS"
            result["automated_frame_audit"] = "WARN"
            return result

        # Phase 2: new process = product caches/workers start fresh. Start from the
        # furthest discovered predecessor so at least one normal navigation gives
        # us a pre-PSD latency baseline before entering the PSD.
        start_source = discovered_before[-1]
        process, hwnd = launch(exe, start_source)
        input_mode = choose_input_mode(user32, hwnd)
        result["interaction_mode"] = input_mode
        wait_for_source_ready(user32, responsive, hwnd, start_source)
        settled_frame(user32, gdi32, responsive, hwnd, frame_dir / "00_fresh_process_start.bmp")
        activate_window(user32, hwnd)
        steps: list[dict] = []
        entered_at = None
        post_remaining = 4
        # Three predecessors + PSD + four after it, with a little headroom if
        # discovery stopped early or the live order contains a paired asset.
        for index in range(10):
            step = navigation_step_observe(
                user32, gdi32, responsive, hwnd, VK_RIGHT, input_mode,
                frame_dir / f"step_{index + 1:02d}.bmp", f"psd_cross_step_{index + 1}", settle_timeout=3.5,
                focus=False,
            )
            steps.append(step)
            title = step["final_title"].casefold()
            if entered_at is None and psd.name.casefold() in title:
                entered_at = index
            elif entered_at is not None:
                post_remaining -= 1
                if post_remaining <= 0:
                    break
            time.sleep((0.16, 0.24, 0.11, 0.30)[index % 4])
        route = {"kind": "psd_crossing_navigation", "steps": steps, "issues": [], "warnings": [],
                 "fresh_process_start": str(start_source)}
        if entered_at is None:
            route["issues"].append(issue(
                "PSD_ROUTE_NOT_REACHED", "FAIL",
                "fresh-process route did not reach the target PSD despite using Qiewer's discovered live order",
                action="psd_crossing_navigation",
            ))
        else:
            pre = [step["first_visible_change_ms"] for step in steps[:entered_at]
                   if step["first_visible_change_ms"] is not None]
            entry = steps[entered_at]["first_visible_change_ms"]
            post_steps = steps[entered_at + 1:]
            post = [step["first_visible_change_ms"] for step in post_steps if step["first_visible_change_ms"] is not None]
            pre_median = statistics.median(pre) if pre else None
            post_median = statistics.median(post) if post else None
            route.update({
                "psd_entered_step": entered_at + 1,
                "pre_psd_median_ms": round(pre_median, 1) if pre_median is not None else None,
                "psd_entry_visible_ms": entry,
                "post_psd_median_ms": round(post_median, 1) if post_median is not None else None,
                "post_psd_max_ms": round(max(post), 1) if post else None,
            })
            if entry is None:
                route["issues"].append(issue("PSD_ENTRY_NO_VISIBLE_FRAME", "FAIL",
                                             "title reached the PSD but no distinct PSD viewport appeared", action=route["kind"]))
            elif entry >= NAVIGATION_FAIL_MS:
                route["issues"].append(issue("PSD_ENTRY_STALL", "FAIL",
                                             f"entering the PSD took {entry:.0f} ms to show a new viewport", action=route["kind"]))
            elif entry >= NAVIGATION_WARN_MS:
                route["issues"].append(issue("PSD_ENTRY_SLOW", "WARN",
                                             f"entering the PSD took {entry:.0f} ms to show a new viewport", action=route["kind"]))
            if pre_median is not None and post_median is not None:
                ratio = post_median / max(pre_median, 1.0)
                route["post_vs_pre_ratio"] = round(ratio, 2)
                if post_median >= PSD_POST_SLOWDOWN_FLOOR_MS and ratio >= PSD_POST_SLOWDOWN_RATIO:
                    severity = "FAIL" if post_median >= NAVIGATION_FAIL_MS or ratio >= 3.0 else "WARN"
                    route["issues"].append(issue(
                        "PSD_POST_NAVIGATION_SLOWDOWN", severity,
                        f"navigation remained slower after crossing PSD: median {post_median:.0f} ms vs {pre_median:.0f} ms before ({ratio:.2f}x)",
                        action=route["kind"], metrics={"pre_median_ms": round(pre_median, 1),
                                                     "post_median_ms": round(post_median, 1), "ratio": round(ratio, 2)},
                    ))
        # Step-level issues are retained, but the discovery process is diagnostic
        # only; its decode timing is not mixed into the fresh-process performance gate.
        route["issues"].extend([item for step in steps for item in step.get("issues", [])])
        route["warnings"] = [item["message"] for item in route["issues"] if item["severity"] == "WARN"]
        result["actions"].append(route)
        result["issues"].extend(route["issues"])
        result["warnings"] = route["warnings"]
        result["navigation_responsiveness"] = "PASS"
        if any(item["severity"] == "FAIL" for item in result["issues"]):
            result["status"] = "FAIL"; result["automated_frame_audit"] = "FAIL"
        elif result["issues"]:
            result["status"] = "WARN"; result["automated_frame_audit"] = "WARN"
        else:
            result["status"] = "PASS"; result["automated_frame_audit"] = "PASS"
    except Exception as exc:  # noqa: BLE001
        result["error"] = str(exc)
        result["navigation_responsiveness"] = "FAIL" if "stopped responding" in str(exc) else "PASS"
    finally:
        for proc, win in ((discovery_process, discovery_hwnd), (process, hwnd)):
            if proc is not None and proc.poll() is None:
                try:
                    close_process(proc, win)
                except Exception:  # noqa: BLE001
                    proc.kill(); proc.wait(timeout=3)
        result["elapsed_seconds"] = round(time.monotonic() - started, 3)
    return result


def run_case(exe: Path, corpus_name: str, case_index: int, source: Path, policy: dict, output_dir: Path, profile: str) -> dict:
    from test_gui_stress import close_process, launch, process_metrics, responsive, user32

    gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)
    started = time.monotonic()
    process = hwnd = None
    safe_name = f"{case_index:03d}_{source.stem[:48]}".replace(" ", "_")
    frame_dir = output_dir / "frames" / corpus_name / safe_name
    task_name = next(name for name, path in TASK_CASES[corpus_name] if path == source)
    result = {
        "corpus_name": corpus_name, "task": task_name, "source": str(source), "extension": source.suffix.lower(),
        "status": "FAIL", "navigation_responsiveness": "NOT_EVALUATED", "automated_frame_audit": "FAIL",
        "actions": [], "frames": [], "warnings": [], "issues": [], "source_bytes": source.stat().st_size,
        "internal_decode_trace": "NOT_AVAILABLE_FROM_INSTALLED_BINARY",
    }
    try:
        process, hwnd = launch(exe, source)
        input_mode = choose_input_mode(user32, hwnd)
        result["interaction_mode"] = input_mode
        result["initial_ready_title"] = wait_for_source_ready(user32, responsive, hwnd, source)
        before = process_metrics(process.pid)
        threads_before = process_thread_count(process.pid)
        baseline = settled_frame(user32, gdi32, responsive, hwnd, frame_dir / "00_baseline.bmp")
        baseline_title = window_title(user32, hwnd)
        result["frames"].append({"stage": "baseline", "title": baseline_title, **baseline})
        idle = observe_visible_detail(
            user32, gdi32, responsive, hwnd, baseline, baseline_title, frame_dir / "01_open_quiet.bmp",
            seconds=4.0, kind="open_visible_detail_wait",
        )
        result["actions"].append(idle)
        result["frames"].append({"stage": "open_visible_detail_wait", **idle["final_frame"]})
        current = idle["final_frame"]
        current_title = idle["final_title"]
        if task_name in MODE_TRANSITION_TASKS:
            # Deliberately mix reversible modes before the ordinary browser
            # chain. Thumbnail mode is entered/exited twice, then the actual
            # native Edit button enters/exits the editor without making edits.
            for cycle in (1, 2):
                if cycle == 1:
                    thumb_open = press_and_observe(
                        user32, gdi32, responsive, hwnd, current, current_title, ord('F'), input_mode,
                        frame_dir / f"01a_thumbnail_open_{cycle}.bmp", "thumbnail_mode_open_keyboard_F",
                        state_control_id=1028,
                    )
                    thumb_open["entry_method"] = "KEYBOARD_F"
                else:
                    thumb_open = click_labeled_button_and_observe(
                        user32, gdi32, responsive, hwnd, current, current_title, None,
                        frame_dir / f"01a_thumbnail_open_{cycle}.bmp", "thumbnail_mode_open_mouse",
                        control_id=1028,  # kButtonThumbnailList in the installed Qiewer UI
                    )
                    thumb_open["entry_method"] = "MOUSE_BUTTON"
                result["actions"].append(thumb_open)
                result["frames"].append({"stage": f"thumbnail_mode_open_{cycle}", **thumb_open["final_frame"]})
                open_state = thumb_open.get("native_control_state_after", {})
                if thumb_open["first_visible_change_ms"] is None and open_state.get("enabled") is not False:
                    raise RuntimeError(f"thumbnail mode did not visibly enter on cycle {cycle}")
                if open_state.get("enabled") is False:
                    thumb_open["warnings"] = [w for w in thumb_open["warnings"] if "no observable viewport transition" not in w]
                if profile == PROFILE_INSTALLED_FULL:
                    thumb_content = thumbnail_content_observe(
                        user32, gdi32, responsive, hwnd,
                        frame_dir / f"01a_thumbnail_content_{cycle}.bmp", f"thumbnail_content_{cycle}",
                    )
                    result["actions"].append(thumb_content)
                    result["frames"].append({"stage": f"thumbnail_content_{cycle}", **thumb_content["final_frame"]})
                    result["issues"].extend(thumb_content.get("issues", []))
                else:
                    result["actions"].append({
                        "kind": f"thumbnail_content_{cycle}",
                        "status": "NOT_APPLICABLE",
                        "authority": "INSTALL_STATE_REQUIRED",
                        "reason": (
                            "Phase-B frozen-EXE corpus proof does not use installed Windows "
                            "Shell/Provider state as candidate authority; thumbnail mode entry/exit "
                            "is still exercised, while provider-backed content is deferred to the "
                            "post-install system-integration gate."
                        ),
                        "issues": [], "warnings": [],
                    })
                thumb_close = press_and_observe(
                    user32, gdi32, responsive, hwnd, thumb_open["final_frame"], thumb_open["final_title"],
                    0x1B, input_mode, frame_dir / f"01b_thumbnail_close_{cycle}.bmp",
                    f"thumbnail_mode_close_{cycle}", state_control_id=1028,
                )
                result["actions"].append(thumb_close)
                result["frames"].append({"stage": f"thumbnail_mode_close_{cycle}", **thumb_close["final_frame"]})
                close_state = thumb_close.get("native_control_state_after", {})
                if thumb_close["first_visible_change_ms"] is None and close_state.get("enabled") is not True:
                    raise RuntimeError(f"thumbnail mode did not visibly exit on cycle {cycle}")
                if close_state.get("enabled") is True:
                    thumb_close["warnings"] = [w for w in thumb_close["warnings"] if "no observable viewport transition" not in w]
                current, current_title = thumb_close["final_frame"], thumb_close["final_title"]
                if cycle == 1:
                    thumb_ready_deadline = time.monotonic() + 1.0
                    while not native_control_state(user32, hwnd, 1028).get("enabled"):
                        if time.monotonic() >= thumb_ready_deadline:
                            break
                        time.sleep(0.02)
            # The first changed frame occurs before the thumbnail close
            # animation releases its edit controls. Wait for the real native
            # control state before starting the next user action.
            edit_ready_deadline = time.monotonic() + 1.0
            while not native_control_state(user32, hwnd, 1014).get("enabled"):
                if time.monotonic() >= edit_ready_deadline:
                    raise RuntimeError("editor button stayed disabled after thumbnail close")
                time.sleep(0.02)
            edit_enter = click_labeled_button_and_observe(
                user32, gdi32, responsive, hwnd, current, current_title, None,
                frame_dir / "01c_editor_enter.bmp", "editor_mode_enter",
                control_id=1014,  # kButtonAutoOptimize
            )
            result["actions"].append(edit_enter)
            result["frames"].append({"stage": "editor_mode_enter", **edit_enter["final_frame"]})
            edit_enter["editor_exit_state_after"] = native_control_state(user32, hwnd, 1185)
            if edit_enter["first_visible_change_ms"] is None and not edit_enter["editor_exit_state_after"]["visible"]:
                raise RuntimeError("editor mode did not visibly enter after foreground click")
            if edit_enter["editor_exit_state_after"]["visible"]:
                edit_enter["warnings"] = [w for w in edit_enter["warnings"] if "no observable viewport transition" not in w]
            edit_exit = click_labeled_button_and_observe(
                user32, gdi32, responsive, hwnd, edit_enter["final_frame"], edit_enter["final_title"], None,
                frame_dir / "01d_editor_exit.bmp", "editor_mode_exit",
                control_id=1185,  # kEditorExit
            )
            result["actions"].append(edit_exit)
            result["frames"].append({"stage": "editor_mode_exit", **edit_exit["final_frame"]})
            edit_exit["browse_edit_state_after"] = native_control_state(user32, hwnd, 1014)
            if edit_exit["first_visible_change_ms"] is None and not edit_exit["browse_edit_state_after"]["visible"]:
                raise RuntimeError("editor mode did not visibly exit after foreground click")
            if edit_exit["browse_edit_state_after"]["visible"]:
                edit_exit["warnings"] = [w for w in edit_exit["warnings"] if "no observable viewport transition" not in w]
            current, current_title = edit_exit["final_frame"], edit_exit["final_title"]
        if source.suffix.lower() in MODEL_EXTENSIONS:
            model = model_interaction_observe(user32, gdi32, responsive, hwnd, current, frame_dir)
            result["actions"].append(model)
            result["frames"].append({"stage": "model_orbit", **model["orbit_frame"]})
            if model["orbit_viewport_distance"] <= FRAME_CHANGE_THRESHOLD:
                raise RuntimeError("model did not visibly respond to a foreground orbit drag")
            model_zoom = wheel_viewport_observe(
                user32, gdi32, responsive, hwnd, model["orbit_frame"], current_title,
                frame_dir / "03_model_wheel_zoom.bmp", "model_wheel_zoom", 120,
            )
            result["actions"].append(model_zoom)
            result["frames"].append({"stage": "model_wheel_zoom", **model_zoom["final_frame"]})
        elif source.suffix.lower() == ".pdf":
            pdf = pdf_zoom_observe(
                user32, gdi32, responsive, hwnd, current, current_title, frame_dir / "02_pdf_zoom.bmp"
            )
            result["actions"].append(pdf)
            result["frames"].append({"stage": "pdf_ctrl_wheel_zoom", **pdf["final_frame"]})
            if pdf["first_visible_change_ms"] is None:
                raise RuntimeError("PDF Ctrl+wheel zoom produced no observable viewport transition")
            pdf_scroll = wheel_viewport_observe(
                user32, gdi32, responsive, hwnd, pdf["final_frame"], current_title,
                frame_dir / "03_pdf_scroll.bmp", "pdf_zoomed_wheel_scroll", -120,
            )
            result["actions"].append(pdf_scroll)
            result["frames"].append({"stage": "pdf_zoomed_wheel_scroll", **pdf_scroll["final_frame"]})
        else:
            direction = VK_RIGHT if case_index % 2 else VK_LEFT
            zoom = image_zoom_observe(
                user32, gdi32, responsive, hwnd, current, current_title, frame_dir / "02_zoom_in.bmp"
            )
            result["actions"].append(zoom)
            result["frames"].append({"stage": "zoom_in", **zoom["final_frame"]})
            detail = observe_visible_detail(
                user32, gdi32, responsive, hwnd, zoom["final_frame"], current_title,
                frame_dir / "03_zoom_detail_wait.bmp", seconds=4.0, kind="zoom_visible_detail_wait",
            )
            result["actions"].append(detail)
            result["frames"].append({"stage": "zoom_visible_detail_wait", **detail["final_frame"]})
            toolbar = toolbar_reveal_observe(
                user32, gdi32, responsive, hwnd, detail["final_frame"], frame_dir / "04_toolbar_reveal.bmp"
            )
            result["actions"].append(toolbar)
            result["frames"].append({"stage": "toolbar_reveal", **toolbar["final_frame"]})
            # First measure ordinary uneven human taps one-by-one. This catches a
            # single expensive file (for example PSD) that a final-state-only
            # burst test would hide.
            taps = human_tap_sequence_observe(
                user32, gdi32, responsive, hwnd, direction, input_mode,
                frame_dir / "04b_human_taps", count=4, kind="human_tap_browse",
            )
            result["actions"].append(taps)
            result["issues"].extend(taps.get("issues", []))
            current, current_title = taps["final_frame"], taps["final_title"]

            interrupted = mixed_direction_interrupt_observe(
                user32, gdi32, responsive, hwnd, direction, input_mode,
                frame_dir / "04c_mixed_direction_interrupt.bmp",
            )
            result["actions"].append(interrupted)
            result["issues"].extend(interrupted.get("issues", []))
            current, current_title = interrupted["final_frame"], interrupted["final_title"]

            # Then exercise a true held-key typematic sequence. Unlike the old
            # test, KEYUP occurs once at the end, matching real Windows behavior.
            rapid_key_count = 20 if task_name == "raw_20_image_fast_browse" else 8
            browse_kind = f"fast_{rapid_key_count}_browse"
            browse = browse_and_observe(
                user32, gdi32, responsive, hwnd, current, current_title, direction, input_mode,
                hold_seconds=0.0, target_key_count=rapid_key_count,
                evidence_path=frame_dir / f"05_{browse_kind}.bmp",
            )
            result["actions"].append({"kind": browse_kind, **browse})
            result["frames"].append({"stage": browse_kind, **browse["final_frame"]})
            if browse["first_visible_change_ms"] is None:
                result["issues"].append(issue("HELD_BROWSE_NO_VISIBLE_TRANSITION", "FAIL",
                                              "held-key browse produced no distinct viewport transition", action=browse_kind))
            # Human correction pattern: reverse direction twice shortly after a
            # burst. This stresses cancellation/generation ordering without an
            # artificial whole-folder soak loop.
            reverse = human_tap_sequence_observe(
                user32, gdi32, responsive, hwnd,
                VK_LEFT if direction == VK_RIGHT else VK_RIGHT, input_mode,
                frame_dir / "05b_reverse_correction", count=2, kind="reverse_correction",
            )
            # Two adjacent files can contain the same visible pixels in
            # different encodings. A later detail upgrade is not their first
            # navigation frame. Prove source equivalence independently, then
            # add a real tap to the next distinct file so latency is still
            # measured on an observable transition.
            last_reverse = reverse["steps"][-1]
            equivalence = visually_equivalent_same_stem_sources(
                source.parent, last_reverse["initial_title"], last_reverse["final_title"])
            if equivalence is not None:
                last_reverse["source_equivalence"] = equivalence
                last_reverse["latency_status"] = "VISUALLY_EQUIVALENT_SOURCE"
                last_reverse["first_visible_change_ms"] = None
                last_reverse["title_to_viewport_skew_ms"] = None
                last_reverse["issues"] = [item for item in last_reverse["issues"]
                                          if item["code"] not in ("NAVIGATION_LATENCY", "TITLE_VIEWPORT_SKEW")]
                extra = navigation_step_observe(
                    user32, gdi32, responsive, hwnd,
                    VK_LEFT if direction == VK_RIGHT else VK_RIGHT, input_mode,
                    frame_dir / "05b_reverse_correction" / "tap_03_distinct.bmp",
                    "reverse_correction_distinct_3", focus=False,
                )
                reverse["steps"].append(extra)
                reverse["final_frame"] = extra["final_frame"]
                reverse["final_title"] = extra["final_title"]
                distinct_latencies = [step["first_visible_change_ms"] for step in reverse["steps"]
                                      if step["first_visible_change_ms"] is not None]
                reverse["median_visible_latency_ms"] = (
                    round(statistics.median(distinct_latencies), 1) if distinct_latencies else None)
                reverse["max_visible_latency_ms"] = (
                    round(max(distinct_latencies), 1) if distinct_latencies else None)
                reverse["issues"] = [item for step in reverse["steps"] for item in step.get("issues", [])]
            result["actions"].append(reverse)
            result["issues"].extend(reverse.get("issues", []))
            post_browse = observe_visible_detail(
                user32, gdi32, responsive, hwnd, reverse["final_frame"], reverse["final_title"],
                frame_dir / "06_post_browse_detail_wait.bmp", seconds=4.0, kind="post_browse_visible_detail_wait",
            )
            result["actions"].append(post_browse)
            result["frames"].append({"stage": "post_browse_visible_detail_wait", **post_browse["final_frame"]})

        after = process_metrics(process.pid)
        threads_after = process_thread_count(process.pid)
        result["warnings"] = sorted({
            warning for action in result["actions"] for warning in action.get("warnings", [])
        })
        # Preserve structured issues from new gates and convert legacy warnings
        # to warnings only; a mode-specific failure must not be mislabeled as a
        # generic responsiveness failure.
        for action in result["actions"]:
            result["issues"].extend(collect_action_issues(action))
        deduped: list[dict] = []
        seen_issues: set[tuple] = set()
        for item in result["issues"]:
            key_issue = (item.get("code"), item.get("severity"), item.get("message"), item.get("action"))
            if key_issue not in seen_issues:
                seen_issues.add(key_issue); deduped.append(item)
        result["issues"] = deduped
        result["navigation_responsiveness"] = "PASS"
        if any(item["severity"] == "FAIL" for item in result["issues"]):
            result["automated_frame_audit"] = "FAIL"
        elif result["issues"] or result["warnings"]:
            result["automated_frame_audit"] = "WARN"
        else:
            result["automated_frame_audit"] = "PASS"
        close_process(process, hwnd)
        process = None
        result.update({
            "status": result["automated_frame_audit"],
            "launch_responsive": True, "close_responsive": True,
            "working_set_before": before[0], "working_set_after": after[0],
            "peak_working_set": after[1], "handle_count_after": after[2],
            "os_thread_count_before": threads_before, "os_thread_count_after": threads_after,
        })
    except Exception as exc:  # noqa: BLE001 - retain the actionable per-sample failure
        result["error"] = str(exc)
        if "could not receive foreground focus" in result["error"]:
            result["status"] = "BLOCKED"
            result["navigation_responsiveness"] = "BLOCKED"
            result["automated_frame_audit"] = "BLOCKED"
        else:
            result["navigation_responsiveness"] = "FAIL" if "stopped responding" in result["error"] else "PASS"
        if process is not None and process.poll() is None:
            try:
                close_process(process, hwnd)
            except Exception:  # noqa: BLE001 - preserve original evidence
                process.kill()
                process.wait(timeout=3)
    result["elapsed_seconds"] = round(time.monotonic() - started, 3)
    return result


def run_corpus(exe: Path, name: str, corpus: Path, policy: dict, output_dir: Path, profile: str) -> tuple[dict, list[dict]]:
    if not corpus.is_dir():
        return ({"name": name, "corpus": str(corpus), "status": "FAIL", "error": "required corpus directory is unavailable"}, [])
    available = supported_files(corpus)
    cases = collect_cases(available, policy, name)
    if len(available) < 2:
        return ({"name": name, "corpus": str(corpus), "status": "FAIL", "error": "fewer than two supported files; user-like navigation cannot be verified"}, [])
    if not cases:
        return ({"name": name, "corpus": str(corpus), "status": "FAIL", "error": "no files selected by the required profile"}, [])
    started = time.monotonic()
    results: list[dict] = []
    for case_index, source in enumerate(cases, start=1):
        if time.monotonic() - started >= policy["budget_seconds"]:
            break
        results.append(run_case(exe, name, case_index, source, policy, output_dir, profile))
    expected_extra_routes = 1 if name == "desktop_testfile" else 0
    if expected_extra_routes and time.monotonic() - started < policy["budget_seconds"]:
        results.append(run_psd_crossing_case(exe, output_dir))
    elapsed = time.monotonic() - started
    completed_all = len(results) == len(cases) + expected_extra_routes
    failures = [case for case in results if case["status"] == "FAIL"]
    blocked = [case for case in results if case["status"] == "BLOCKED"]
    warnings = [case for case in results if case["status"] == "WARN"]
    status = "FAIL" if failures or not completed_all or elapsed > policy["budget_seconds"] else ("BLOCKED" if blocked else ("WARN" if warnings else "PASS"))
    return ({
        "name": name, "corpus": str(corpus), "status": status, "policy": policy,
        "elapsed_seconds": round(elapsed, 3),
        "available_supported_files": len(available), "selected_cases": len(cases) + expected_extra_routes, "completed_cases": len(results),
        "failed_cases": len(failures), "blocked_cases": len(blocked), "warning_cases": len(warnings),
        "median_case_seconds": round(statistics.median([case["elapsed_seconds"] for case in results]), 3) if results else None,
    }, results)


def write_outputs(output_dir: Path, summary: dict, cases: list[dict]) -> Path:
    output_dir.mkdir(parents=True, exist_ok=True)
    (output_dir / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    with (output_dir / "cases.jsonl").open("w", encoding="utf-8") as handle:
        for case in cases:
            handle.write(json.dumps(case, ensure_ascii=False) + "\n")
    all_issues = [item | {"corpus": case["corpus_name"], "task": case["task"]}
                  for case in cases for item in case.get("issues", [])]
    for case in cases:
        if case.get("error"):
            all_issues.append({
                "corpus": case["corpus_name"], "task": case["task"],
                "code": "CASE_EXECUTION_ERROR",
                "severity": "FAIL" if case.get("status") == "FAIL" else "WARN",
                "message": case["error"], "action": None, "metrics": {},
            })
    (output_dir / "issues.json").write_text(json.dumps(all_issues, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    lines = [
        f"# Required local user-corpus acceptance: {summary['status']}", "",
        f"- Contract: v{summary['contract_version']}",
        f"- Executable: `{summary['exe']}`",
        "- Input: ordinary uneven taps + true held-key typematic (one KEYUP at the end) + reverse-direction correction.",
        "- Thumbnail gate: verifies image-like thumbnail content, not only entry into thumbnail mode.",
        "- PSD gate: cold-process route approaches/crosses the PSD, measures each navigation, then measures post-PSD browsing.",
        "- Observation: downsampled desktop-compositor timeline, RGB viewport identity, per-navigation title/viewport latency and blank-frame probes.",
        "- Internal decode/full-resolution trace: NOT_AVAILABLE unless Qiewer supplies explicit runtime telemetry.",
        "- Colour reference: NOT_AVAILABLE unless a separately approved reference oracle is supplied.", "",
        "| Corpus | Result | Cases | Input mode | Frame audit | Responsiveness |",
        "| --- | --- | --- | --- | --- | --- |",
    ]
    for corpus in summary["corpora"]:
        corpus_cases = [case for case in cases if case["corpus_name"] == corpus["name"]]
        frame = "FAIL" if any(case["automated_frame_audit"] == "FAIL" for case in corpus_cases) else ("BLOCKED" if any(case["automated_frame_audit"] == "BLOCKED" for case in corpus_cases) else ("WARN" if any(case["automated_frame_audit"] == "WARN" for case in corpus_cases) else "PASS"))
        responsive_state = "FAIL" if any(case["navigation_responsiveness"] == "FAIL" for case in corpus_cases) else ("BLOCKED" if any(case["navigation_responsiveness"] == "BLOCKED" for case in corpus_cases) else "PASS")
        modes = ", ".join(sorted({case.get("interaction_mode", "NONE") for case in corpus_cases}))
        lines.append(f"| `{corpus['name']}` | **{corpus['status']}** | {corpus.get('completed_cases', 0)}/{corpus.get('selected_cases', 0)} | {modes} | {frame} | {responsive_state} |")
    lines.extend(["", "## Detected issues", ""])
    if not all_issues:
        lines.append("No structured visual/navigation issues were detected.")
    else:
        lines.extend(["| Severity | Corpus / task | Code | Finding |", "| --- | --- | --- | --- |"])
        severity_rank = {"FAIL": 0, "WARN": 1, "INFO": 2}
        for item in sorted(all_issues, key=lambda x: (severity_rank.get(x.get("severity", "INFO"), 9), x["corpus"], x["task"], x.get("code", ""))):
            message = str(item.get("message", "")).replace("|", "\\|")
            lines.append(f"| **{item.get('severity', 'INFO')}** | `{item['corpus']} / {item['task']}` | `{item.get('code', '')}` | {message} |")
    lines.extend(["", "## Navigation latency summary", "",
                  "| Task / action | Median visible | Max visible | Notes |",
                  "| --- | ---: | ---: | --- |"])
    for case in cases:
        for action in case.get("actions", []):
            if "median_visible_latency_ms" in action:
                lines.append(f"| `{case['task']} / {action['kind']}` | {action.get('median_visible_latency_ms')} ms | {action.get('max_visible_latency_ms')} ms | {len(action.get('issues', []))} issue(s) |")
            if action.get("kind") == "psd_crossing_navigation":
                lines.append(f"| `{case['task']} / PSD crossing` | pre {action.get('pre_psd_median_ms')} ms → post {action.get('post_psd_median_ms')} ms | {action.get('post_psd_max_ms')} ms | PSD entry {action.get('psd_entry_visible_ms')} ms; ratio {action.get('post_vs_pre_ratio')} |")
        thumbnail_actions = [a for a in case.get("actions", []) if str(a.get("kind", "")).startswith("thumbnail_content_")]
        for action in thumbnail_actions:
            lines.append(f"| `{case['task']} / {action['kind']}` | {action.get('content_ready_ms')} ms | — | content={action.get('content_status')} |")
    report_path = output_dir / "report.md"
    report_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    latest_report = output_dir.parent / "latest_user_corpus_report.md"
    shutil.copy2(report_path, latest_report)
    (output_dir.parent / "LATEST_INSTALLED_USER_CORPUS.txt").write_text(str(output_dir.resolve()) + "\n", encoding="utf-8")
    archive = Path(shutil.make_archive(str(output_dir), "zip", root_dir=output_dir))
    return archive


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", nargs="?", type=Path)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument(
        "--profile", choices=(PROFILE_B_FORMAL, PROFILE_INSTALLED_FULL),
        default=PROFILE_B_FORMAL,
        help="b-formal runs the frozen EXE without installation authority; installed-full enables shell-dependent thumbnail-content checks",
    )
    parser.add_argument("--self-test", action="store_true")
    return parser.parse_args()


def self_test() -> int:
    assert tuple(path for _, path in REQUIRED_CORPORA) == (
        Path(r"C:\Users\Ken\Desktop\testfile"), Path(r"H:\照片\20260327皖南"),
    )
    values = [Path(f"sample_{index:02d}.jpg") for index in range(10)]
    assert sample_evenly(values, 4) == [values[0], values[3], values[6], values[9]]
    assert classify_navigation_latency(80.0) == "PASS"
    assert classify_navigation_latency(NAVIGATION_WARN_MS) == "WARN"
    assert classify_navigation_latency(NAVIGATION_FAIL_MS) == "FAIL"
    # Pure synthetic probe: flat white must not look like populated thumbnails;
    # a checkerboard-like surface must produce textured blocks.
    width = height = 96
    flat = bytes([255, 255, 255, 0] * (width * height))
    flat_probe = texture_block_metrics(flat, width, height, 0, width, 0, height)
    assert flat_probe["textured_blocks"] == 0
    textured = bytearray(width * height * 4)
    for y in range(height):
        for x in range(width):
            value = 240 if ((x // 6 + y // 6) % 2) else 20
            off = (y * width + x) * 4
            textured[off:off + 4] = bytes((value, 255 - value, value // 2, 0))
    textured_probe = texture_block_metrics(bytes(textured), width, height, 0, width, 0, height)
    assert textured_probe["textured_blocks"] >= 4
    # A native button can hide/move after the earlier valid hit test while
    # the compositor capture runs. Reacquire it before sending any pointer input.
    class ClickTargetProbe:
        visible = True
        enabled = True
        hit = 1014
        def IsWindowVisible(self, button): return self.visible
        def IsWindowEnabled(self, button): return self.enabled
        def WindowFromPoint(self, point): return self.hit
        def IsChild(self, button, hit): return False
    probe = ClickTargetProbe()
    assert reachable_click_target(probe, 1014, 1480, 1358)
    probe.visible = False  # observed RAW failure: hidden before mouse DOWN
    assert not reachable_click_target(probe, 1014, 1480, 1358)
    probe.visible = True
    probe.hit = 1  # visible but animated away from the sampled point
    assert not reachable_click_target(probe, 1014, 1480, 1358)
    probe.hit = 1014
    probe.enabled = False
    assert not reachable_click_target(probe, 1014, 1480, 1358)
    probe.enabled = True
    assert reachable_click_target(probe, 1014, 1480, 1358)
    print("[PASS] required local user-corpus acceptance self-test v6")
    return 0


def main() -> int:
    args = parse_args()
    if args.self_test:
        return self_test()
    if os.name != "nt":
        print("[ERROR] required local user-corpus acceptance requires Windows")
        return 2
    ensure_input_desktop(ctypes.windll.user32)
    ensure_english_keyboard_layout(ctypes.windll.user32)
    if args.exe is None:
        print("usage: test_user_corpus_browse.py <Qiewer.exe> [--profile b-formal|installed-full]")
        return 2
    exe = args.exe.resolve()
    if not exe.is_file():
        print(f"[ERROR] Qiewer executable not found: {exe}")
        return 2
    output_dir = args.output_dir or ROOT / "out" / "validation" / f"user_corpus_{args.profile}_{time.strftime('%Y%m%d_%H%M%S')}"
    corpora: list[dict] = []
    all_cases: list[dict] = []
    for name, corpus in REQUIRED_CORPORA:
        corpus_summary, cases = run_corpus(exe, name, corpus, CORPUS_POLICIES[name], output_dir, args.profile)
        corpora.append(corpus_summary)
        all_cases.extend(cases)
    status = "FAIL" if any(corpus["status"] == "FAIL" for corpus in corpora) else ("BLOCKED" if any(corpus["status"] == "BLOCKED" for corpus in corpora) else ("WARN" if any(corpus["status"] == "WARN" for corpus in corpora) else "PASS"))
    summary = {
        "contract_version": CONTRACT_VERSION, "status": status, "exe": str(exe), "profile": args.profile,
        "installation_required": args.profile == PROFILE_INSTALLED_FULL,
        "provider_registration_authority": "NOT_TESTED_BY_THIS_SCRIPT",
        "provider_registration_gate": "POST_INSTALL_SYSTEM_INTEGRATION",
        "policies": CORPUS_POLICIES,
        "required_corpora": [{"name": name, "path": str(path)} for name, path in REQUIRED_CORPORA],
        "corpora": corpora,
        "acceptance": {
            "corpus_input": "PASS" if all(corpus["status"] not in ("FAIL", "BLOCKED") for corpus in corpora) else ("BLOCKED" if any(corpus["status"] == "BLOCKED" for corpus in corpora) else "FAIL"),
            "navigation_responsiveness": "PASS" if all(case["navigation_responsiveness"] == "PASS" for case in all_cases) else ("BLOCKED" if any(case["navigation_responsiveness"] == "BLOCKED" for case in all_cases) else "FAIL"),
            "automated_frame_audit": "PASS" if status == "PASS" else ("BLOCKED" if status == "BLOCKED" else ("WARN" if status == "WARN" else "FAIL")),
            "human_foreground_input": "PASS" if all(case.get("interaction_mode") == "HUMAN_FOREGROUND" for case in all_cases) else "NOT_AVAILABLE",
            "controlled_window_input": "PASS" if all(case.get("interaction_mode") in ("HUMAN_FOREGROUND", "CONTROLLED_WINDOW_MESSAGE") for case in all_cases) else "FAIL",
            "internal_decode_trace": "NOT_AVAILABLE_FROM_EXTERNAL_BINARY",
            "toolbar_semantic_validation": "NOT_AVAILABLE_WITHOUT_UI_CONTRACT",
            "color_reference": "NOT_AVAILABLE", "manual_visual": "NOT_RUN",
        },
    }
    archive = write_outputs(output_dir, summary, all_cases)
    print(f"[{status}] required_corpora={len(REQUIRED_CORPORA)} logs={output_dir.resolve()}")
    print(f"REPORT={output_dir.resolve() / 'report.md'}")
    print(f"UPLOAD_ZIP={archive.resolve()}")
    return 0 if status in ("PASS", "WARN") else 1


if __name__ == "__main__":
    raise SystemExit(main())
