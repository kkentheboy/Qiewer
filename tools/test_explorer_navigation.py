"""Bounded viewer navigation with an owned Explorer, including the real Open dialog.

The PowerShell host owns sorting/cleanup; all settings and artifacts stay local.
Startup HWND injection exercises the production reader, not the parent-process adapter.
"""
from __future__ import annotations

import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import subprocess
import sys
import time

import test_gui_stress as gui


def main() -> int:
    exe, root, images = (Path(value).resolve() for value in sys.argv[1:4])
    if not root.is_relative_to(Path(__file__).resolve().parents[1]):
        raise ValueError("artifacts must remain in the project")
    run = root / "run"
    run.mkdir()
    env = os.environ.copy()
    env.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_VERBOSE_DIAGNOSTICS="1",
               QIEWER_CONTROLLED_GUI_TEST_ROOT=str(run), TEMP=str(root), TMP=str(root))
    process = subprocess.Popen([str(exe), str(images / "0003.jpg")], env=env)
    log = run / "Logs/Qiewer.log"
    hwnd = 0
    worst_response_ms = 0.0
    try:
        hwnd = gui.find_window(process.pid)

        def text():
            assert process.poll() is None, f"viewer exited {process.returncode}"
            return log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""

        def wait(predicate, description, timeout=20):
            nonlocal worst_response_ms
            until = time.monotonic() + timeout
            while time.monotonic() < until:
                value = text()
                started = time.monotonic()
                assert gui.responsive(hwnd), f"UI unresponsive while waiting for {description}"
                worst_response_ms = max(worst_response_ms, (time.monotonic() - started) * 1000)
                if predicate(value):
                    return value
                time.sleep(0.03)
            raise AssertionError(f"timeout: {description}; {log}")

        def step(key, target, resident_first_frame=False):
            time.sleep(0.35)
            before = len(text())
            gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, key, 0)
            gui.user32.PostMessageW(hwnd, 0x0101, key, 0)
            value = wait(lambda value: "[NAV_INPUT]" in value[before:], "accepted navigation")
            lines = [line for line in value[before:].splitlines() if "[NAV_INPUT]" in line]
            assert lines[-1].endswith(target), f"wrong neighbour: {lines[-1]} expected {target}"
            if resident_first_frame:
                value = wait(lambda value: any("cooperative foreground staging" in line and target in line
                                              for line in value[before:].splitlines()), "resident upload starts")
                assert not any("[NAV_FIRST_PRESENT]" in line and target in line
                               for line in value[before:].splitlines()), "upload already completed before settle test"
                # Deliver the real settle timer while the current presentation is
                # staged, so timer/upload overlap does not depend on machine speed.
                gui.user32.PostMessageW(hwnd, 0x0113, 106, 0)
                wait(lambda value: any("settle retains cooperative upload" in line and target in line
                                      for line in value[before:].splitlines()), "settle retains current staging owner")
                value = wait(lambda value: any(target in line and (
                    "[NAV_FIRST_PRESENT]" in line or
                    ("[NAV_FEEDBACK]" in line and "present generation=" in line and "current=1" in line))
                    for line in value[before:].splitlines()), "resident target first presentation")
                first = next(line for line in value[before:].splitlines() if target in line and (
                    "[NAV_FIRST_PRESENT]" in line or
                    ("[NAV_FEEDBACK]" in line and "present generation=" in line and "current=1" in line)))
                assert "[NAV_FIRST_PRESENT]" in first and "viewportReady=1" in first, (
                    f"already predecoded neighbour first presented low-quality feedback: {first}")
                assert not any("[SOURCE_DECODE]" in line and "background=0" in line and target in line
                               for line in value[before:].splitlines()), "resident hit restarted source decode"
                assert any("cooperative foreground staging" in line and target in line
                           for line in value[before:].splitlines()), "large resident upload protection was not exercised"
                assert sum("cooperative foreground staging" in line and target in line
                           for line in value[before:].splitlines()) == 1, "settle restarted the same resident upload"
            wait(lambda value: any("[VIEWPORT_READY]" in line and target in line
                                  for line in value[before:].splitlines()), "target viewport ready")
            assert gui.responsive(hwnd)

        serial = 0

        def sort(direction):
            nonlocal serial
            serial += 1
            (root / "sort-request.json").write_text(json.dumps({"serial": serial, "direction": direction}), encoding="utf-8")
            until = time.monotonic() + 10
            while time.monotonic() < until:
                reply = root / "sort-complete.txt"
                if reply.exists() and reply.read_text(encoding="utf-8-sig").strip() == str(serial):
                    return
                time.sleep(0.03)
            raise AssertionError("host did not apply owned Explorer sort")

        wait(lambda value: "[VIEWPORT_READY]" in value and "[ORDER_WINDOW_HIT]" in value, "verified initial source")
        wait(lambda value: all(any("[NEIGHBOUR_READY]" in line and name in line
                                  for line in value.splitlines()) for name in ("0002.jpg", "0004.jpg")),
             "both immediate real JPEG neighbours predecoded")
        step(gui.VK_RIGHT, "0004.jpg", resident_first_frame=True)
        # Interrupt an actual CPU-resident/GPU-cold neighbour upload. The prior
        # complete frame must remain usable and an obsolete staging ticket must
        # never become a later presentation after the return navigation.
        wait(lambda value: any("[NEIGHBOUR_READY]" in line and "0005.jpg" in line
                              for line in value.splitlines()), "next CPU-resident large neighbour")
        time.sleep(0.35)
        before = len(text())
        gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, gui.VK_RIGHT, 0)
        gui.user32.PostMessageW(hwnd, 0x0101, gui.VK_RIGHT, 0)
        value = wait(lambda value: any("cooperative foreground staging" in line and "0005.jpg" in line
                                      for line in value[before:].splitlines()), "large neighbour staging starts")
        assert not any("[NAV_FIRST_PRESENT]" in line and "0005.jpg" in line
                       for line in value[before:].splitlines()), "upload finished before cancellation was exercised"
        gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, gui.VK_LEFT, 0)
        gui.user32.PostMessageW(hwnd, 0x0101, gui.VK_LEFT, 0)
        value = wait(lambda value: any("[NAV_FIRST_PRESENT]" in line and "0004.jpg" in line and "viewportReady=1" in line
                                      for line in value[before:].splitlines()), "return supersedes pending upload")
        time.sleep(0.4)
        lines = text()[before:].splitlines()
        accepted_return = next(i for i, line in enumerate(lines) if "[NAV_INPUT]" in line and "0004.jpg" in line)
        assert not any("0005.jpg" in line and ("[NAV_COMMIT]" in line or "[NAV_FIRST_PRESENT]" in line)
                       for line in lines[accepted_return + 1:]), "cancelled upload presented stale neighbour"
        sort("descending")
        step(gui.VK_RIGHT, "0003.jpg")
        step(gui.VK_LEFT, "0004.jpg")
        sort("ascending")
        step(gui.VK_RIGHT, "0005.jpg")

        # Use the actual software Open action and native file dialog. Explorer's
        # selected item stays 0003; the dialog opens a different item (0001).
        gui.user32.PostMessageW(hwnd, 0x0111, 1008, 0)
        dialog = 0
        until = time.monotonic() + 10
        while time.monotonic() < until and not dialog:
            @gui.EnumWindowsProc
            def find_dialog(handle, _):
                nonlocal dialog
                pid = wintypes.DWORD()
                gui.user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
                name = ctypes.create_unicode_buffer(64)
                gui.user32.GetClassNameW(handle, name, len(name))
                if pid.value == process.pid and name.value == "#32770":
                    dialog = handle
                    return False
                return True
            gui.user32.EnumWindows(find_dialog, 0)
            time.sleep(0.03)
        assert dialog, "Open action did not produce a native dialog"
        time.sleep(0.6)
        gui.user32.GetDlgCtrlID.argtypes = [wintypes.HWND]
        gui.user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        gui.user32.EnumChildWindows.argtypes = [wintypes.HWND, gui.EnumWindowsProc, wintypes.LPARAM]
        controls = []
        @gui.EnumWindowsProc
        def inspect_control(handle, _):
            name = ctypes.create_unicode_buffer(128)
            title = ctypes.create_unicode_buffer(512)
            gui.user32.GetClassNameW(handle, name, len(name))
            gui.user32.GetWindowTextW(handle, title, len(title))
            controls.append([handle, gui.user32.GetDlgCtrlID(handle), name.value, title.value])
            return True
        gui.user32.EnumChildWindows(dialog, inspect_control, 0)
        (root / "dialog-controls.json").write_text(json.dumps(controls, ensure_ascii=False, indent=2), encoding="utf-8")
        filename = next((handle for handle, identifier, kind, _ in controls
                         if identifier == 1148 and kind == "Edit"), 0)
        assert filename, "filename Edit control unavailable"
        gui.user32.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
        gui.user32.GetDlgItem.restype = wintypes.HWND
        gui.user32.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        gui.user32.SendMessageW.restype = wintypes.LPARAM
        value = ctypes.create_unicode_buffer(str(images / "0001.jpg"))
        assert gui.user32.SendMessageW(filename, 0x000C, 0, ctypes.cast(value, ctypes.c_void_p).value), "filename text rejected"
        button = gui.user32.GetDlgItem(dialog, 1)
        assert button, "Open dialog button unavailable"
        time.sleep(0.2)
        before = len(text())
        gui.user32.PostMessageW(button, 0x00F5, 0, 0)  # BM_CLICK on its own native Open button.
        wait(lambda value: any("[VIEWPORT_READY]" in line and "0001.jpg" in line
                              for line in value[before:].splitlines()) and "[ORDER_WINDOW_HIT]" in value[before:],
             "internal Open bound to external directory order")
        step(gui.VK_RIGHT, "0002.jpg")
        sort("descending")
        step(gui.VK_RIGHT, "0001.jpg")
        step(gui.VK_LEFT, "0002.jpg")
        assert text().count("[ORDER_WINDOW_REFRESH]") >= 3, "sort reversals did not refresh"
        (root / "result.json").write_text(json.dumps({"result": "PASS", "startup_sort_reversal": True,
            "resident_neighbour_first_frame_viewport_ready": True,
            "resident_neighbour_no_foreground_redecode": True,
            "cooperative_upload_cancelled_by_navigation": True,
            "settle_during_cooperative_upload_preserves_owner": True,
            "worst_sampled_ui_response_ms": worst_response_ms,
            "actual_internal_open_dialog": True, "internal_open_sort_reversal": True,
            "viewport_ready_each_target": True, "user_visual_acceptance": "NOT_RUN"}, indent=2), encoding="utf-8")
        print("PASS: actual Open dialog and both-direction navigation follow Explorer sort reversals; viewport targets ready")
    finally:
        if process.poll() is None:
            if not hwnd:
                hwnd = gui.find_window(process.pid)
            gui.close_process(process, hwnd)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
