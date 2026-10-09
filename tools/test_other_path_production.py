"""Bounded production-entry repair checks; artifacts/settings stay in the project."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import sys
import time
import threading

import test_gui_stress as gui
from test_progressive_draft_delivery import viewer, wait_for


@contextmanager
def expected_restore_save_dialog(process, owner):
    """Dismiss only the exact failure prompt owned by this test-created Viewer."""
    stop = threading.Event()
    dismissed = set()
    errors = []

    def monitor():
        desktop = gui.user32.OpenInputDesktop(0, False, 0x01FF)
        if desktop:
            gui.user32.SetThreadDesktop(desktop)
        user = ctypes.WinDLL("user32", use_last_error=True)
        callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        user.EnumWindows.argtypes = [callback, wintypes.LPARAM]
        user.EnumChildWindows.argtypes = [wintypes.HWND, callback, wintypes.LPARAM]
        user.GetWindow.argtypes = [wintypes.HWND, wintypes.UINT]
        user.GetWindow.restype = wintypes.HWND
        user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        user.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        user.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        user.CloseDesktop.argtypes = [wintypes.HANDLE]

        @callback
        def inspect(window, _):
            pid = wintypes.DWORD()
            user.GetWindowThreadProcessId(window, ctypes.byref(pid))
            if pid.value != process.pid or user.GetWindow(window, 4) != owner:
                return True
            kind = ctypes.create_unicode_buffer(32)
            user.GetClassNameW(window, kind, len(kind))
            if kind.value != "#32770" or window in dismissed:
                return True
            matches = []
            buttons = []

            @callback
            def inspect_child(child, _):
                message = ctypes.create_unicode_buffer(4096)
                user.GetWindowTextW(child, message, len(message))
                if "自动优化未成功完成" in message.value:
                    matches.append(True)
                kind = ctypes.create_unicode_buffer(32)
                user.GetClassNameW(child, kind, len(kind))
                if kind.value == "Button":
                    buttons.append(child)
                return True

            user.EnumChildWindows(window, inspect_child, 0)
            # The actual MessageBox control ID is platform-dependent. Click
            # its sole button rather than assuming an IDOK command value.
            if matches and len(buttons) == 1 and user.PostMessageW(buttons[0], 0x00F5, 0, 0):
                dismissed.add(window)
            return True

        try:
            deadline = time.monotonic() + 60
            while not stop.wait(0.025) and process.poll() is None and time.monotonic() < deadline:
                user.EnumWindows(inspect, 0)
        except Exception as error:
            errors.append(error)
        finally:
            if desktop:
                user.CloseDesktop(desktop)

    thread = threading.Thread(target=monitor, name="expected-restore-save-dialog")
    thread.start()
    try:
        yield dismissed
    finally:
        stop.set()
        thread.join(timeout=2)
        if thread.is_alive() or errors:
            raise AssertionError(f"expected dialog monitor did not finish: {errors}")


def main() -> int:
    if len(sys.argv) not in (3, 4, 5):
        print("usage: test_other_path_production.py <Qiewer.exe> <artifact-dir> [case-number] [real-handoff-sample]")
        return 2
    exe = Path(sys.argv[1]).resolve()
    root = Path(sys.argv[2]).resolve()
    project = Path(__file__).resolve().parents[1]
    if not root.is_relative_to(project):
        raise ValueError("artifacts must stay inside the project")
    root.mkdir(parents=True, exist_ok=False)
    case = int(sys.argv[3]) if len(sys.argv) >= 4 else 8
    if len(sys.argv) == 5:
        case = int(sys.argv[3])
        if case != 14:
            raise ValueError("an alternate real sample is supported only for handoff case 14")
    handoff_sample = Path(sys.argv[4]).resolve() if len(sys.argv) == 5 else None
    tags = {
        8: "PUBLICATION_TEST",
        9: "EDITOR_DETECTION_TEST",
        10: "ASYNC_TERMINAL_TEST",
        11: "RESTORE_PRODUCTION_TEST",
        12: "SEQUENCE_QUALITY_TEST",
        13: "PREFETCH_ALIAS_TEST",
        14: "PREFETCH_HANDOFF_TEST",
    }
    if case not in tags:
        raise ValueError("supported production cases: 8, 9, 10, 11, 12, 13, 14")
    samples = project / "_deps/opencv-4.13.0/opencv/sources/samples/data"
    # Existing OpenCV photographic corpus, copied without changing source files.
    # Alpha edge cases are covered separately by the image/transaction tests.
    if case == 8:
        fixture_sources = {"fruits.jpg": "fruits.jpg", "basketball1.png": "basketball1.png"}
        fixtures = tuple(fixture_sources)
    elif case == 13:
        fixture_sources = {"fruits.jpg": "fruits.jpg", "alias.jpg": "aloeL.jpg", "replacement.jpg": "aloeR.jpg"}
        fixtures = ("fruits.jpg",)
    elif case == 12:
        # Keep the numbered sequence in one format so the real production
        # detector can own it. aloeL is 1282x1110 (large enough to expose a
        # 512 -> viewport-edge quality upgrade); fruits is a real small native
        # source used to prove the terminal-quality path.
        fixture_sources = {
            "sequence001.jpg": "aloeL.jpg",
            "sequence002.jpg": "aloeL.jpg",
            "sequence003.jpg": "aloeL.jpg",
            "native001.jpg": "fruits.jpg",
            "native002.jpg": "fruits.jpg",
        }
        fixtures = ("sequence001.jpg",)
    else:
        fixture_sources = {"fruits.jpg": "fruits.jpg"}
        fixtures = ("fruits.jpg",)
    for index, name in enumerate(fixtures):
        run = root / str(index)
        run.mkdir()
        for output_name, sample_name in fixture_sources.items():
            shutil.copyfile(samples / sample_name, run / output_name)
        if handoff_sample:
            # Both paths refer to the same real photographic bytes. The second
            # path makes a real A→B→A interruption available to the UI test.
            if not handoff_sample.is_file():
                raise FileNotFoundError(handoff_sample)
            shutil.copyfile(handoff_sample, run / "fruits.jpg")
            shutil.copyfile(handoff_sample, run / "foldback.jpg")
        raw_source = Path(r"H:\照片\20260327皖南\_DSC0001.ARW") if case == 13 else None
        if raw_source:
            if not raw_source.is_file():
                raise FileNotFoundError(f"existing real RAW fixture is unavailable: {raw_source}")
            shutil.copyfile(raw_source, run / "alias.ARW")
        source = run / name
        (run / "provenance.txt").write_text(
            "\n".join(f"{output_name} <- {samples / sample_name}"
                      for output_name, sample_name in fixture_sources.items()) +
            (f"\nalias.ARW <- {raw_source}" if raw_source else ""),
            encoding="utf-8")
        if handoff_sample:
            with (run / "provenance.txt").open("a", encoding="utf-8") as evidence:
                evidence.write(f"\nfruits.jpg, foldback.jpg <- {handoff_sample}\n")
        (run / "settings.ini").write_text(
            "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n"
            "[Session]\nOpenLastOnStartup=0\n", encoding="utf-8")
        os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
        os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
        os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(run)
        if handoff_sample:
            # Fit proxies intentionally use a single upload. This existing
            # benchmark mode requests Native so the real multi-chunk path runs.
            os.environ["QIEWER_BENCHMARK_DIRECT_NATIVE"] = "1"
        if case in (12, 13):
            os.environ["QIEWER_TEST_SKIP_STARTUP_PREDECODE"] = "1"
        os.environ["TEMP"] = str(run)
        os.environ["TMP"] = str(run)
        log = run / "Logs/Qiewer.log"
        with viewer(exe, source) as (process, hwnd):
            time.sleep(2)
            result = gui.ULONG_PTR()
            started = time.monotonic()
            message_timeout_ms = 60000 if case in (11, 12, 13, 14) else 30000
            def execute():
                if not gui.user32.SendMessageTimeoutW(hwnd, 0x8000 + 77, case, 0,
                        gui.SMTO_ABORTIFHUNG, message_timeout_ms, ctypes.byref(result)):
                    raise AssertionError(
                        f"production case {case} exceeded {message_timeout_ms} milliseconds")
            if case == 11:
                with expected_restore_save_dialog(process, hwnd) as dismissed:
                    # A sent test message encloses the real modal error prompt.
                    # Post it so the test host can enforce its own wall-clock
                    # deadline while the Viewer's normal modal loop runs.
                    if not gui.user32.PostMessageW(hwnd, 0x8000 + 77, case, 0):
                        raise AssertionError("could not post Restore production test")
                    wait_for(process, log, "[RESTORE_PRODUCTION_TEST]", timeout=5)
                    wait_for(process, log, "COMPLETE failures=", timeout=60)
                if len(dismissed) != 1:
                    raise AssertionError(f"expected exactly one owned Restore save failure prompt, got {len(dismissed)}")
            else:
                execute()
            tag = tags[case]
            text = wait_for(process, log, "COMPLETE failures=", timeout=5)
            failures = [line for line in text.splitlines() if tag and f"[{tag}]" in line and "FAIL " in line]
            if result.value or failures or not any(
                    f"[{tag}]" in line and "COMPLETE failures=0" in line for line in text.splitlines()):
                raise AssertionError(f"case {case}: result={result.value}\n" + "\n".join(failures))
            if handoff_sample:
                for assertion in (
                    "tap settle retains real cooperative upload without a new ticket",
                    "immediate foldback retires obsolete upload and owns the returned target",
                    "real cooperative upload completes within bounded test",
                ):
                    if not any(f"[{tag}]" in line and "PASS " in line and
                               assertion in line for line in text.splitlines()):
                        raise AssertionError(f"real Native fixture did not exercise: {assertion}")
            tested_sample = "alias.ARW+alias.jpg" if case == 13 else name
            print(f"PASS case={case} real_sample={tested_sample} elapsed={time.monotonic() - started:.3f}s")
        print(f"PASS test-created Viewer exited; artifacts={run}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
