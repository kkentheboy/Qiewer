"""Bounded production WndProc/subclass tests with project-local fixtures/settings."""
from __future__ import annotations

import ctypes
import os
from pathlib import Path
import sys
import time

from PIL import Image

import test_gui_stress as gui
from test_progressive_draft_delivery import viewer, wait_for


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
        result = gui.ULONG_PTR()
        started = time.monotonic()
        ok = gui.user32.SendMessageTimeoutW(
            hwnd, 0x8000 + 77, 0, 0, gui.SMTO_ABORTIFHUNG, 20000, ctypes.byref(result)
        )
        if not ok:
            raise AssertionError("production input suite timed out after 20 seconds")
        text = wait_for(process, log, "COMPLETE checks=", timeout=5)
        failures = [line for line in text.splitlines() if "[INPUT_TEST]" in line and "FAIL " in line]
        if result.value or failures or "failures=0" not in text:
            raise AssertionError(f"input failures result={result.value}:\n" + "\n".join(failures))
        print(next(line for line in text.splitlines() if "COMPLETE checks=" in line))
        # Wait beyond the actual 1000 ms debounce interval. The retired draft
        # must not be recommitted by a queued or newly scheduled timer.
        time.sleep(1.2)
        timer_result = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(hwnd, 0x8000 + 77, 1, 0, gui.SMTO_ABORTIFHUNG, 2000, ctypes.byref(timer_result)) or timer_result.value:
            raise AssertionError("draft/query/debounce state changed after the actual debounce interval")
        delete_result = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(
            hwnd, 0x8000 + 77, 42, 0, gui.SMTO_ABORTIFHUNG, 5000, ctypes.byref(delete_result)
        ) or delete_result.value:
            raise AssertionError(f"browse quality or post-delete refresh failed: {delete_result.value}")
        print("PASS foreground quality retains the viewport transform after a cheap first frame")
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
    for name in ("A.png", "B.png", "C.png"):
        if not (root / name).is_file():
            raise AssertionError(f"Delete sink did not preserve fixture {name}")
    print(f"PASS test-created process exited; fixture files preserved; artifacts={root}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
