"""Bounded paired-format UI/multi-host regression using a real RAW/JPEG pair."""
from __future__ import annotations

from contextlib import ExitStack
import ctypes
import os
from pathlib import Path
import re
import shutil
import sys
import time

from PIL import ImageGrab
from local_test_corpus import desktop_sample
import test_gui_stress as gui
import test_pr66_settings_gui as settings_gui
from test_progressive_draft_delivery import viewer

MESSAGE = 0x8000 + 77
TDM_CLICK_BUTTON = 0x0400 + 102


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
    if len(sys.argv) not in (3, 5):
        print("usage: test_raw_jpeg_session_gui.py <exe> <new project output dir> [<real RAW> <real JPEG>]")
        return 2
    exe, root = (Path(value).resolve() for value in sys.argv[1:3])
    if len(sys.argv) == 5:
        raw, jpeg = (Path(value).resolve() for value in sys.argv[3:])
    else:
        raw, jpeg = desktop_sample("_DSC4131.ARW"), desktop_sample("_DSC3885.JPG")
    project = Path(__file__).resolve().parents[1]
    if not root.is_relative_to(project):
        raise ValueError("output must be project-local")
    for sample in (raw, jpeg):
        if not sample.is_file():
            raise FileNotFoundError(sample)
    root.mkdir(parents=True, exist_ok=False)
    gui.user32.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
    gui.user32.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
    if not gui.user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4)):
        raise OSError("cannot align the test thread with the viewer's physical pixels")
    os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
    os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    os.environ["QIEWER_TEST_RAW_JPEG_SESSION"] = f"multi-{os.getpid()}-{time.monotonic_ns()}"

    def open_view(stack: ExitStack, name: str, open_raw: bool, *, notice_seen: bool = True):
        run = root / name
        if not run.exists():
            run.mkdir()
            for stem in ("alias", "bravo"):
                shutil.copyfile(raw, run / (stem + raw.suffix))
                shutil.copyfile(jpeg, run / (stem + ".jpg"))
            (run / "settings.ini").write_text(
                "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n"
                "[General]\nDefaultsRevision=530\nRawJpegGroupBrowse=0\n"
                f"RawJpegPreviewNoticeShown={int(notice_seen)}\n"
                "[Session]\nOpenLastOnStartup=0\n", encoding="utf-8")
            (run / "provenance.txt").write_text(f"RAW <- {raw}\nJPEG <- {jpeg}\n", encoding="utf-8")
        os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(run)
        os.environ["TEMP"] = str(run)
        os.environ["TMP"] = str(run)
        image = run / ("alias" + (raw.suffix if open_raw else ".jpg"))
        process, hwnd = stack.enter_context(viewer(exe, image))
        return process, hwnd, run / "Logs/Qiewer.log", run

    def find_notice(process, owner: int) -> int:
        notices = []

        @gui.EnumWindowsProc
        def collect(hwnd, _):
            if (settings_gui.window_pid(hwnd) == process.pid and
                settings_gui.user32.GetWindow(hwnd, settings_gui.GW_OWNER) == owner and
                settings_gui.class_name(hwnd) == "#32770" and
                settings_gui.window_text(hwnd) == "Qiewer"):
                notices.append(hwnd)
            return True

        gui.user32.EnumWindows(collect, 0)
        return notices[0] if notices else 0

    def click_notice(process, owner: int, command: int, screenshot: Path) -> None:
        settings_gui.wait_until(lambda: find_notice(process, owner), "RAW/JPG notice",
                                timeout=15, process=process)
        notice = find_notice(process, owner)
        ImageGrab.grab(window=notice).save(screenshot)
        # Native TaskDialog buttons are DirectUI elements, without HWNDs.
        if not gui.user32.PostMessageW(notice, TDM_CLICK_BUTTON, command, 0):
            raise AssertionError("RAW/JPG notice button delivery failed")
        settings_gui.wait_until(lambda: not gui.user32.IsWindow(notice), "RAW/JPG notice closed",
                                timeout=10, process=process)

    for command, case in ((1, "notice-ok"), (100, "notice-settings")):
        with ExitStack() as first:
            process, hwnd, log, run = open_view(first, case, False, notice_seen=False)
            wait_state(process, hwnd, 25, log)
            if find_notice(process, hwnd):
                raise AssertionError("An explicit JPG open showed the RAW substitution notice")
        with ExitStack() as first_raw:
            process, hwnd, log, run = open_view(first_raw, case, True)
            click_notice(process, hwnd, command, run / "notice.png")
            if settings_gui.read_ini_value(run / "settings.ini", "General", "RawJpegPreviewNoticeShown") != "1":
                raise AssertionError("RAW/JPG notice was not durably recorded")
            if case == "notice-settings":
                deadline = time.monotonic() + 15
                def owned_settings():
                    return next((window for window, owner in
                        settings_gui.enumerate_settings_windows(process.pid) if owner == hwnd), 0)

                settings_gui.wait_until(owned_settings,
                    "Settings opened from RAW/JPG notice", timeout=15, process=process, deadline=deadline)
                settings = owned_settings()
                source = (project / "src/settings.cpp").read_text(encoding="utf-8")
                toggle_id = int(re.search(r"kIdOpenPreferredRawJpegMember = (\d+)", source)[1])
                save_id = int(re.search(r"kIdSave = (\d+)", source)[1])
                settings_gui.wait_until(lambda: settings_gui.user32.GetDlgItem(settings, toggle_id),
                    "Settings toggle created", timeout=5, process=process, deadline=deadline)
                toggle = settings_gui.direct_child_for_id(settings, toggle_id)
                settings_gui.wait_until(lambda: settings_gui.get_thread_focus(settings) == toggle,
                    "focused direct-open toggle", timeout=5, process=process, deadline=deadline)
                if not settings_gui.user32.IsWindowVisible(toggle) or settings_gui.switch_state(toggle) != 2:
                    raise AssertionError("RAW/JPG direct-open toggle is not visible and enabled")
                ImageGrab.grab(window=settings).save(run / "notice-settings-focus.png")
                settings_gui.post_settings_button(settings, toggle_id, toggle, process, deadline)
                settings_gui.post_settings_button(settings, save_id,
                    settings_gui.direct_child_for_id(settings, save_id), process, deadline)
                settings_gui.wait_until(lambda: not gui.user32.IsWindow(settings), "Settings saved",
                    timeout=5, process=process, deadline=deadline)
                settings_gui.wait_until(lambda: settings_gui.read_ini_value(
                    run / "settings.ini", "General", "OpenPreferredRawJpegMember") == "0",
                    "direct-open toggle persisted", timeout=5, process=process, deadline=deadline)
            wait_state(process, hwnd, 25, log)
        with ExitStack() as later_raw:
            process, hwnd, log, _ = open_view(later_raw, case, True)
            expected = 26 if case == "notice-settings" else 25
            wait_state(process, hwnd, expected, log)
            if find_notice(process, hwnd):
                raise AssertionError("The RAW/JPG notice appeared again after restart")
            if expected == 26:
                click_format(hwnd)
                wait_state(process, hwnd, 25, log)
                click_format(hwnd)
                wait_state(process, hwnd, 30, log)
                with ExitStack() as explicit_jpeg:
                    peer, peer_hwnd, peer_log, _ = open_view(explicit_jpeg, case, False)
                    wait_state(peer, peer_hwnd, 29, peer_log)  # Real JPG despite the shared RAW preference.
    print("PASS: one-time RAW preview notice, both buttons, Settings focus and persistence, exact opens and manual switch")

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
