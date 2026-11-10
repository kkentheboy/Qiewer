"""Bounded paired-format UI/multi-host regression using a real RAW/JPEG pair."""
from __future__ import annotations

from contextlib import ExitStack
import ctypes
import os
from pathlib import Path
import shutil
import sys
import time

from PIL import ImageGrab
import test_gui_stress as gui
from test_progressive_draft_delivery import viewer

MESSAGE = 0x8000 + 77


def probe(hwnd: int, phase: int) -> int:
    result = gui.ULONG_PTR()
    if not gui.user32.SendMessageTimeoutW(hwnd, MESSAGE, 28, phase,
            gui.SMTO_ABORTIFHUNG, 2000, ctypes.byref(result)):
        raise AssertionError(f"viewer probe {phase} timed out")
    return result.value


def wait_state(process, hwnd: int, expected: int, log: Path, target: str = "",
               since: int = 0) -> None:
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AssertionError(f"viewer exited: {process.returncode}")
        text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
        painted = not target or any("[NAV_TARGET_VISUAL_ACK]" in line and
            line.casefold().endswith("path=" + target.casefold())
            for line in text[since:].splitlines())
        if probe(hwnd, 101) == expected and painted:
            return
        time.sleep(0.1)
    raise AssertionError(f"state != {expected}, observed={probe(hwnd, 101)}: {text[-4000:]}")


def click_format(hwnd: int) -> None:
    point = probe(hwnd, 102)
    if not point:
        raise AssertionError("format button has no painted bounds")
    # Deliver actual pointer messages to the owned window without moving the
    # user's global mouse. This exercises the production WndProc/dispatch path.
    for message, flags in ((0x0201, 1), (0x0202, 0)):
        result = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(hwnd, message, flags, point,
                gui.SMTO_ABORTIFHUNG, 5000, ctypes.byref(result)):
            raise AssertionError("format-button pointer delivery failed")


def press_key(hwnd: int, key: int) -> None:
    for message in (0x0100, 0x0101):
        if not gui.user32.PostMessageW(hwnd, message, key, 0):
            raise AssertionError("viewer key delivery failed")


def main() -> int:
    if len(sys.argv) != 5:
        print("usage: test_raw_jpeg_session_gui.py <exe> <new project output dir> <real RAW> <real JPEG>")
        return 2
    exe, root, raw, jpeg = (Path(value).resolve() for value in sys.argv[1:])
    project = Path(__file__).resolve().parents[1]
    if not root.is_relative_to(project) or not raw.is_file() or not jpeg.is_file():
        raise ValueError("output must be project-local and both real input samples must exist")
    root.mkdir(parents=True, exist_ok=False)
    gui.user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
    gui.user32.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
    if not gui.user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4)):
        raise OSError("cannot align the test thread with the viewer's physical pixels")
    os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
    os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    os.environ["QIEWER_TEST_RAW_JPEG_SESSION"] = f"multi-{os.getpid()}-{time.monotonic_ns()}"

    def open_view(stack: ExitStack, name: str, open_raw: bool):
        run = root / name
        run.mkdir()
        for stem in ("alias", "bravo"):
            shutil.copyfile(raw, run / (stem + raw.suffix))
            shutil.copyfile(jpeg, run / (stem + ".jpg"))
        (run / "settings.ini").write_text(
            "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n"
            "[General]\nDefaultsRevision=530\nRawJpegGroupBrowse=0\n"
            "[Session]\nOpenLastOnStartup=0\n", encoding="utf-8")
        (run / "provenance.txt").write_text(f"RAW <- {raw}\nJPEG <- {jpeg}\n", encoding="utf-8")
        os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(run)
        os.environ["TEMP"] = str(run)
        os.environ["TMP"] = str(run)
        image = run / ("alias" + (raw.suffix if open_raw else ".jpg"))
        process, hwnd = stack.enter_context(viewer(exe, image))
        return process, hwnd, run / "Logs/Qiewer.log", run

    with ExitStack() as a, ExitStack() as b, ExitStack() as c:
        pa, ha, la, ra = open_view(a, "a", True)
        wait_state(pa, ha, 25, la)  # JPG + single-line + enabled, RAW preference off.
        ImageGrab.grab(window=ha).save(ra / "jpg-button.png")
        click_format(ha)
        wait_state(pa, ha, 30, la)
        ImageGrab.grab(window=ha).save(ra / "raw-button.png")

        pb, hb, lb, rb = open_view(b, "b", False)
        wait_state(pb, hb, 30, lb)
        a.close()  # The host that selected RAW exits first.
        wait_state(pb, hb, 30, lb)
        since = len(lb.read_text(encoding="utf-8", errors="replace"))
        press_key(hb, 0x27)
        wait_state(pb, hb, 30, lb, str(rb / ("bravo" + raw.suffix)), since)

        pc, hc, lc, rc = open_view(c, "c", False)
        wait_state(pc, hc, 30, lc)
        press_key(hb, ord("J"))
        wait_state(pb, hb, 25, lb)
        # C keeps its visible RAW, then follows the new JPG preference on navigation.
        wait_state(pc, hc, 26, lc)
        since = len(lc.read_text(encoding="utf-8", errors="replace"))
        press_key(hc, 0x27)
        wait_state(pc, hc, 25, lc, str(rc / "bravo.jpg"), since)
        click_format(hc)
        wait_state(pc, hc, 30, lc)  # End the session on RAW, then prove reset below.
        b.close()
        c.close()

    with ExitStack() as d:
        pd, hd, ld, _ = open_view(d, "d", True)
        wait_state(pd, hd, 25, ld)
    print("PASS: real pointer and J shortcut switches, RAW/JPG startup substitution, paired navigation, "
          "multi-host inheritance, originator exit, shared JPG switch, all-host exit reset")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
