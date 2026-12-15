"""Bounded production-route check; artifacts and settings stay in the project."""
from __future__ import annotations

from contextlib import contextmanager
import os
from pathlib import Path
import random
import sys
import threading
import time

from PIL import Image, ImageGrab

import test_gui_stress as gui
from gui_test_lifecycle import UnexpectedOwnedModal, monitor_forbidden_modals


def wait_for(process, log: Path, token: str, timeout: float = 30.0) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AssertionError(f"unexpected exit {process.returncode} waiting for {token}")
        text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
        if token in text:
            return text
        time.sleep(0.05)
    raise AssertionError(f"timeout waiting for {token}; log={log}")



@contextmanager
def viewer(exe: Path, image: Path | str, *additional_arguments: Path | str,
           forbid_modal: bool = False):
    # Real dialog tests opt in to their own explicit handling. For cases that
    # must not show a modal, a monitor aborts the owned child on an unexpected
    # native dialog rather than silently saving/discarding or waiting for CC.
    process = gui.subprocess.Popen(
        [str(exe), str(image), *map(str, additional_arguments)],
        stdout=gui.subprocess.DEVNULL, stderr=gui.subprocess.DEVNULL
    )
    hwnd = 0
    stop = threading.Event()
    errors = []
    monitor = None
    failed = False

    def watch():
        try:
            with gui.input_protocol._input_desktop(gui.input_protocol.USER32):
                monitor_forbidden_modals(
                    process, stop, lambda: gui.owned_modal_dialogs(process.pid, hwnd))
        except Exception as error:
            errors.append(error)
            print(f"[FAIL] Viewer modal monitor: {error}", file=sys.stderr)

    def check_monitor():
        if errors:
            raise AssertionError(str(errors[0])) from errors[0]

    try:
        with gui.input_protocol._input_desktop(gui.input_protocol.USER32):
            hwnd = gui.find_window(process.pid, timeout=8.0)
            if not gui.responsive(hwnd):
                raise AssertionError("Viewer is unresponsive after startup")
            if forbid_modal:
                monitor = threading.Thread(target=watch, name="owned-viewer-modal-monitor", daemon=True)
                monitor.start()
            yield process, hwnd
            check_monitor()
    except BaseException as error:
        failed = True
        if errors:
            raise AssertionError(str(errors[0])) from error
        raise
    finally:
        stop.set()
        if monitor is not None:
            monitor.join(timeout=2)
        try:
            with gui.input_protocol._input_desktop(gui.input_protocol.USER32):
                if process.poll() is None:
                    if hwnd:
                        gui.close_process(process, hwnd)
                    else:
                        process.kill()  # Only this test-created process.
                        process.wait(timeout=3)
            if monitor is not None and monitor.is_alive():
                raise AssertionError("owned Viewer modal monitor did not finish")
            check_monitor()
        except Exception as cleanup_error:
            if not failed:
                raise
            print(f"[FAIL] Viewer cleanup: {cleanup_error}", file=sys.stderr)


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: test_progressive_draft_delivery.py <Qiewer.exe> <project-artifact-directory>")
        return 2
    exe = Path(sys.argv[1]).resolve()
    root = Path(sys.argv[2]).resolve()
    project = Path(__file__).resolve().parents[1]
    if not root.is_relative_to(project):
        raise ValueError("artifacts must stay inside this project")
    root.mkdir(parents=True, exist_ok=False)
    image = root / "progressive.jpg"
    # Transport regression, not a color/format acceptance fixture.
    pixels = random.Random(41).randbytes(4096 * 3072 * 3)
    Image.frombytes("RGB", (4096, 3072), pixels).save(image, quality=92, progressive=True)
    del pixels
    os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
    os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    os.environ["QIEWER_TEST_SKIP_STARTUP_PREDECODE"] = "1"
    os.environ.pop("QIEWER_TEST_FAIL_DRAFT_POST", None)
    os.environ["TEMP"] = str(root)
    os.environ["TMP"] = str(root)

    normal = root / "normal"
    normal.mkdir()
    os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(normal)
    with viewer(exe, image) as (process, hwnd):
        log = normal / "Logs" / "Qiewer.log"
        wait_for(process, log, "progressive draft committed:")
        text = wait_for(process, log, "atomic detail upgrade committed")
        if text.index("progressive draft committed:") >= text.index("atomic detail upgrade committed"):
            raise AssertionError("draft did not precede detail commit")
        # Fit is complete at Viewport Ready; this transport check does not need
        # a separate unsolicited Native dispatch.
        wait_for(process, log, "[VIEWPORT_READY]")
        time.sleep(0.4)
        before = ImageGrab.grab(window=hwnd)
        before.save(normal / "after-upgrade.png")
        # A late id after Close, a duplicate Take, or a missing id must all be
        # harmless. Exercise the actual ViewerApp WndProc with a missing id.
        for _ in range(8):
            if not gui.user32.PostMessageW(hwnd, 0x8000 + 72, 0, 0):
                raise AssertionError("could not post missing draft id")
        if not gui.responsive(hwnd):
            raise AssertionError("window did not drain missing ids")
        time.sleep(0.2)
        after = ImageGrab.grab(window=hwnd)
        # Center excludes toolbar/title/ticker animation. Compare actual pixels.
        w, h = before.size
        box = (w // 3, h // 3, w * 2 // 3, h * 2 // 3)
        center_before = before.crop(box)
        if len(set(center_before.getdata())) < 16:
            raise AssertionError("capture does not contain the presented image")
        if after.size != before.size or center_before.tobytes() != after.crop(box).tobytes():
            raise AssertionError("missing draft id changed the committed canvas")
        after.save(normal / "after-missing-ids.png")


    # Repeated immediate close while foreground decode may be producing drafts.
    # Lifetime counts are proved separately by the production mailbox tests.
    for cycle in range(4):
        case = root / f"close-{cycle}"
        case.mkdir()
        os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(case)
        with viewer(exe, image):
            pass

    failed = root / "post-failure"
    failed.mkdir()
    os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(failed)
    os.environ["QIEWER_TEST_FAIL_DRAFT_POST"] = "1"
    with viewer(exe, image) as (process, hwnd):
        log = failed / "Logs" / "Qiewer.log"
        wait_for(process, log, "controlled draft post failure")
        # The terminal foreground result must still present normally.
        text = wait_for(process, log, "reason=normal-foreground")
        if "progressive draft committed:" in text:
            raise AssertionError("failed draft post changed presentation")


    print("PASS: production Draft -> detail, failed post, missing-id canvas preservation, and 4 bounded decode/close cycles")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
