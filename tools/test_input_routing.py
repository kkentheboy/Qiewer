"""Bounded production WndProc/subclass tests with project-local fixtures/settings."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import subprocess
import sys
import time

from PIL import Image

import test_gui_stress as gui
from test_progressive_draft_delivery import viewer, wait_for


class GuiThreadInfo(ctypes.Structure):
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


def check_keyboard_menu_routing(hwnd: int) -> None:
    wm_syscommand = 0x0112
    wm_cancelmode = 0x001F
    sc_keymenu = 0xF100
    gui_inmenumode = 0x0004
    thread = gui.user32.GetWindowThreadProcessId(hwnd, None)
    get_thread_info = gui.user32.GetGUIThreadInfo
    get_thread_info.argtypes = [wintypes.DWORD, ctypes.POINTER(GuiThreadInfo)]
    get_thread_info.restype = wintypes.BOOL

    def menu_is_active() -> bool:
        info = GuiThreadInfo()
        info.cbSize = ctypes.sizeof(info)
        if not get_thread_info(thread, ctypes.byref(info)):
            raise ctypes.WinError()
        return bool(info.flags & gui_inmenumode) and info.hwndMenuOwner == hwnd

    try:
        # DefWindowProc sends this command with no mnemonic after standalone Alt.
        result = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(
            hwnd, wm_syscommand, sc_keymenu, 0, gui.SMTO_ABORTIFHUNG, 1000, ctypes.byref(result)
        ) or menu_is_active():
            raise AssertionError("standalone Alt entered the native menu loop")

        if not gui.user32.PostMessageW(hwnd, wm_syscommand, sc_keymenu, ord(" ")):
            raise ctypes.WinError()
        deadline = time.monotonic() + 2
        while not menu_is_active():
            if time.monotonic() >= deadline:
                raise AssertionError("Alt+Space did not open the native system menu")
            time.sleep(0.02)
    finally:
        gui.user32.SendMessageTimeoutW(
            hwnd, wm_cancelmode, 0, 0, gui.SMTO_ABORTIFHUNG, 1000, ctypes.byref(gui.ULONG_PTR())
        )
    print("PASS standalone Alt bypasses the menu loop; Alt+Space opens the system menu")


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: test_input_routing.py <Qiewer.exe> <project-artifact-directory>")
        return 2
    exe = Path(sys.argv[1]).resolve()
    root = Path(sys.argv[2]).resolve()
    project = Path(__file__).resolve().parents[1]
    if not root.is_relative_to(project):
        raise ValueError("artifacts must stay inside this project")
    root.mkdir(parents=True, exist_ok=False)
    (root / "visible-child").mkdir()
    for name, color in (("A.png", "red"), ("B.png", "green"), ("C.png", "blue")):
        Image.new("RGB", (240, 160), color).save(root / name)
    (root / "settings.ini").write_text(
        "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n[Session]\nOpenLastOnStartup=0\n",
        encoding="utf-8",
    )
    os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
    os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(root)
    os.environ["TEMP"] = str(root)
    os.environ["TMP"] = str(root)
    log = root / "Logs" / "Qiewer.log"
    with viewer(exe, root / "A.png") as (process, hwnd):
        # Let actual initialization/load/scan lanes settle before seeding cases.
        time.sleep(2)
        check_keyboard_menu_routing(hwnd)
        result = gui.ULONG_PTR()
        started = time.monotonic()
        ok = gui.user32.SendMessageTimeoutW(
            hwnd, 0x8000 + 77, 0, 0, gui.SMTO_ABORTIFHUNG, 20000, ctypes.byref(result)
        )
        if not ok:
            raise AssertionError("production input suite timed out after 20 seconds")
        text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
        failures = [line for line in text.splitlines() if "[INPUT_TEST]" in line and "FAIL " in line]
        if result.value or failures:
            raise AssertionError(f"input failures result={result.value}:\n" + "\n".join(failures))
        complete = [line for line in text.splitlines() if "COMPLETE checks=" in line]
        if complete:
            print(complete[0])
        else:
            # The WM_APP+77 return value is the authoritative check-failure
            # count; best-effort diagnostics may drop the final marker under
            # worker log contention.
            print(f"PASS INPUT_TEST handler result={result.value}; completion marker absent (best-effort diagnostics)")
        # Wait beyond the actual 1000 ms debounce interval. The retired draft
        # must not be recommitted by a queued or newly scheduled timer.
        time.sleep(1.2)
        timer_result = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(hwnd, 0x8000 + 77, 1, 0, gui.SMTO_ABORTIFHUNG, 2000, ctypes.byref(timer_result)) or timer_result.value:
            raise AssertionError("draft/query/debounce state changed after the actual debounce interval")
        delete_result = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(
            hwnd, 0x8000 + 77, 42, 0, gui.SMTO_ABORTIFHUNG, 15000, ctypes.byref(delete_result)
        ) or delete_result.value:
            raise AssertionError(f"browse quality, context reuse, or post-delete refresh failed: {delete_result.value}")
        print("PASS foreground quality retains the viewport transform after a cheap first frame")
        print("PASS thumbnail and Compare handoffs reuse the directory; verified file changes allow immediate navigation")
        print("PASS post-delete refresh retains image-only selection after animation reset")
        if not gui.responsive(hwnd):
            raise AssertionError("window stopped responding after input suite")
        print(f"PASS production input suite; bounded window execution {time.monotonic() - started:.2f}s")
    with viewer(exe, root / "A.png") as (_, hwnd):
        compare_directory_result = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(
            hwnd, 0x8000 + 77, 47, 0, gui.SMTO_ABORTIFHUNG, 60000, ctypes.byref(compare_directory_result)
        ) or compare_directory_result.value:
            details = log.read_text(encoding="utf-8", errors="replace")
            failures = [line for line in details.splitlines() if "[NATIVE_NAVIGATION_TEST]" in line and "FAIL " in line]
            raise AssertionError(f"Compare directory regression failed: {compare_directory_result.value}\n" + "\n".join(failures))
        print("PASS Compare directory preparation, snapshot reuse, failure and truncation")
    get_prop = gui.user32.GetPropW
    get_prop.argtypes = [wintypes.HWND, wintypes.LPCWSTR]
    get_prop.restype = wintypes.HANDLE
    with viewer(exe, root / "C.png") as (normal_process, normal_hwnd):
        deadline = time.monotonic() + 8.0
        while time.monotonic() < deadline and not get_prop(normal_hwnd, "Qiewer.Compare.NormalHost"):
            if normal_process.poll() is not None:
                raise AssertionError("normal host exited before setting NormalHost property")
            time.sleep(0.05)
        if not get_prop(normal_hwnd, "Qiewer.Compare.NormalHost"):
            raise AssertionError("normal host window never published Qiewer.Compare.NormalHost")
        with viewer(exe, "--compare-files", root / "A.png", root / "B.png") as (compare_process, compare_hwnd):
            deadline = time.monotonic() + 8.0
            while time.monotonic() < deadline and not get_prop(compare_hwnd, "Qiewer.Compare.Master"):
                if compare_process.poll() is not None:
                    raise AssertionError(f"--compare-files exited unexpectedly: {compare_process.returncode}")
                time.sleep(0.05)
            if not get_prop(compare_hwnd, "Qiewer.Compare.Master"):
                raise AssertionError("--compare-files did not create a Compare master window")
            if compare_hwnd == normal_hwnd or get_prop(normal_hwnd, "Qiewer.Compare.Master"):
                raise AssertionError("--compare-files hijacked the existing normal browsing window")
            if normal_process.poll() is not None:
                raise AssertionError("existing normal browsing window closed during --compare-files launch")
            join_result = subprocess.run(
                [str(exe), "--compare-files", str(root / "C.png")],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10,
                check=False,
            )
            if join_result.returncode != 0:
                raise AssertionError(f"single-file --compare-files did not forward to active Compare master: {join_result.returncode}")
        print("PASS --compare-files preserves existing normal windows and joins active Compare master")
    for name in ("A.png", "B.png", "C.png"):
        if not (root / name).is_file():
            raise AssertionError(f"Delete sink did not preserve fixture {name}")
    print(f"PASS test-created process exited; fixture files preserved; artifacts={root}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
