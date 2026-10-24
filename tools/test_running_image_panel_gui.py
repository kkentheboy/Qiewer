"""Observe the actual in-app running-image cards in two test-owned processes."""
from contextlib import ExitStack
import ctypes
import json
import os
from pathlib import Path
import re
import shutil
import sys
import time
from PIL import ImageGrab, ImageStat
import test_gui_stress as gui
from test_progressive_draft_delivery import viewer, wait_for


def main():
    project = Path(__file__).resolve().parents[1]
    exe, root = (Path(p).resolve() for p in sys.argv[1:])
    if not root.is_relative_to(project):
        raise ValueError("artifacts must stay in the project")
    root.mkdir(parents=True, exist_ok=False)
    gui.user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
    gui.user32.GetWindowRect.argtypes = [gui.wintypes.HWND, ctypes.POINTER(gui.wintypes.RECT)]
    gui.user32.ClientToScreen.argtypes = [gui.wintypes.HWND, ctypes.POINTER(gui.wintypes.POINT)]
    gui.user32.SetWindowPos.argtypes = [gui.wintypes.HWND, gui.wintypes.HWND,
        ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, gui.wintypes.UINT]
    os.environ.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_VERBOSE_DIAGNOSTICS="1",
                      QIEWER_TEST_RUNNING_IMAGE_PANEL="1", QIEWER_TEST_RUNNING_PANEL_FAIL_POST="1",
                      TEMP=str(root), TMP=str(root))
    observations = []
    windows = []
    with ExitStack() as stack:
        for i, name in enumerate(("tools/test_assets/jpeg_exif/left01.jpg",
                                  "tools/test_assets/batch_conversion/basketball1.png")):
            run = root / str(i)
            run.mkdir()
            sample = run / Path(name).name
            shutil.copy2(project / name, sample)
            os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(run)
            started = time.monotonic()
            process, hwnd = stack.enter_context(viewer(exe, sample))
            windows.append((process, hwnd, run))
            wait_for(process, run / "Logs/Qiewer.log", "startup_initial_image", timeout=30)
        second_started = started
        for process, hwnd, run in reversed(windows):
            gui.user32.ShowWindow(hwnd, 9)
            gui.user32.SetForegroundWindow(hwnd)
            gui.user32.SetWindowPos(hwnd, -1, 0, 0, 0, 0, 0x43)
            deadline = time.monotonic() + 8
            status = gui.ULONG_PTR(1)
            while time.monotonic() < deadline:
                if not gui.user32.SendMessageTimeoutW(hwnd, 0x8000 + 77, 36, 0,
                        gui.SMTO_ABORTIFHUNG, 1000, ctypes.byref(status)):
                    raise AssertionError("owned panel host is unresponsive")
                if status.value == 0:
                    break
                time.sleep(0.02)
            if status.value:
                raise AssertionError(f"resident peer cards unavailable: {status.value}, {run}")
            ready_ms = (time.monotonic() - second_started) * 1000
            log = (run / "Logs/Qiewer.log").read_text(encoding="utf-8", errors="replace")
            match = re.findall(r"\[RUNNING_PANEL_TEST\].*ready cards=([0-9,;\-]+)", log)[-1]
            cards = [tuple(map(int, row.split(","))) for row in match.split(";") if row]
            def capture():
                rect = gui.wintypes.RECT()
                origin = gui.wintypes.POINT()
                assert gui.user32.GetWindowRect(hwnd, ctypes.byref(rect))
                assert gui.user32.ClientToScreen(hwnd, ctypes.byref(origin))
                # PrintWindow can return white for a D2D target. Read the
                # actual visible desktop pixels and align to client coordinates.
                return ImageGrab.grab(bbox=(origin.x, origin.y, rect.right, rect.bottom),
                    all_screens=True).convert("RGB")
            def probe(argument):
                result = gui.ULONG_PTR(0)
                assert gui.user32.SendMessageTimeoutW(hwnd, 0x8000 + 77, 36, argument,
                    gui.SMTO_ABORTIFHUNG, 1000, ctypes.byref(result))
                return result.value

            uploads = probe(1)
            time.sleep(3.4)  # Two normal refresh rounds; unchanged pixels need no new upload.
            assert probe(1) == uploads, "unchanged cards re-uploaded during periodic refresh"
            peer = cards[1]
            region = (peer[0] + 15, peer[1] + 15, peer[2] - 15, peer[3] - 15)
            before = capture().crop(region)
            probe(2)  # The production receiver-local monochrome toggle.
            time.sleep(0.2)
            after = capture().crop(region)
            from PIL import ImageChops
            assert ImageChops.difference(before, after).getbbox() is None, \
                "receiver monochrome mode changed peer card pixels"
            probe(2)
            probe(3)  # Exercise the production bitmap recreation path.
            time.sleep(0.2)
            assert probe(0) == 0, "peer card failed bitmap recreation"
            frame = capture()
            frame.save(run / "actual-window.png")
            for i, (left, top, right, bottom) in enumerate(cards):
                # Exclude the card border, selection outline and status dot.
                image = frame.crop((left + 10, top + 12, right - 10, bottom - 12))
                image.save(run / f"actual-card-{i}.png")
                if sum(ImageStat.Stat(image).stddev) < 8:
                    raise AssertionError(f"blank actual card: {run}, {i}")
            observations.append(dict(pid=process.pid, resident_ready_ms_since_second_launch=ready_ms,
                                     cards=cards, actual_card_pixels="nonblank",
                                     unchanged_refresh_uploads=uploads,
                                     receiver_monochrome_peer_pixels="unchanged",
                                     bitmap_recreation="ready"))
    (root / "summary.json").write_text(json.dumps(dict(status="PASS", observations=observations), indent=2), encoding="utf-8")
    print(f"PASS actual in-app peer/self cards; observations={observations}; artifacts={root}")


if __name__ == "__main__":
    main()
