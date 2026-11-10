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


def check_transfer_completion(windows, fail_close_post):
    sender, sender_hwnd, sender_root = windows[0]
    peer, peer_hwnd, peer_root = windows[1]
    deadline = time.monotonic() + 10
    unavailable = ctypes.c_size_t(-1).value
    while time.monotonic() < deadline:
        result = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(
                sender_hwnd, 0x8000 + 77, 46, peer_hwnd, gui.SMTO_ABORTIFHUNG, 20_000, ctypes.byref(result)):
            raise AssertionError("Compare transfer sender did not settle")
        if result.value != unavailable:
            break
        time.sleep(0.1)
    else:
        raise AssertionError("owned Compare peer was not discovered")
    expected = 2 if fail_close_post else 0
    if result.value != expected:
        raise AssertionError(f"Compare transfer result={result.value}, expected={expected}")
    wait_for(sender, sender_root / "Logs/Qiewer.log", "[COMPARE_TRANSFER_COMPLETION_TEST]", timeout=4)
    if fail_close_post:
        wait_for(peer, peer_root / "Logs/Qiewer.log", "event=close-post-failed lease=released", timeout=3)
        if peer.poll() is not None or not gui.user32.IsWindowEnabled(peer_hwnd) or not gui.responsive(peer_hwnd):
            raise AssertionError("peer did not immediately release its transfer lease after the failed close post")
        print("PASS peer close post failed, lease released, and sender cleared busy without a posted completion")
    else:
        peer.wait(timeout=10)
        if peer.returncode:
            raise AssertionError(f"committed peer exited with {peer.returncode}")
        print("PASS peer closed and sender imported the committed path without a posted completion")


def main():
    project = Path(__file__).resolve().parents[1]
    exe, root = (Path(p).resolve() for p in sys.argv[1:3])
    mode = sys.argv[3] if len(sys.argv) == 4 else None
    hdr_source = Path(sys.argv[4]).resolve() if len(sys.argv) == 5 and sys.argv[3] == "--hdr-source" else None
    if hdr_source and (not hdr_source.is_relative_to(project) or
                       hdr_source.suffix.lower() not in (".hdr", ".exr", ".pic") or not hdr_source.is_file()):
        raise ValueError("HDR card testing requires a real HDR/EXR/PIC sample inside the project")
    if mode not in (None, "--transfer", "--transfer-close-post-fail"):
        raise ValueError(f"unsupported mode: {mode}")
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
        for i, path in enumerate((hdr_source or project / "tools/test_assets/jpeg_exif/left01.jpg",
                                  project / "tools/test_assets/batch_conversion/basketball1.png")):
            run = root / str(i)
            run.mkdir()
            sample = run / path.name
            shutil.copy2(path, sample)
            os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(run)
            if i == 1 and mode == "--transfer-close-post-fail":
                os.environ["QIEWER_TEST_FAIL_COMPARE_CLOSE_POST"] = "1"
            started = time.monotonic()
            process, hwnd = stack.enter_context(viewer(exe, sample))
            windows.append((process, hwnd, run))
            ready = "source=previewcore2d" if i == 0 and hdr_source else "startup_initial_image"
            wait_for(process, run / "Logs/Qiewer.log", ready, timeout=30)
        if mode:
            check_transfer_completion(windows, mode == "--transfer-close-post-fail")
            return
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
            if hdr_source:
                # Sample the opaque image at the card center. A panoramic
                # preview has translucent letterbox padding above and below.
                center_y = (peer[1] + peer[3]) // 2
                region = (peer[0] + 30, center_y - 8, peer[2] - 30, center_y + 8)
            before = capture().crop(region)
            probe(2)  # The production receiver-local monochrome toggle.
            # Its 900 ms toast can overlap the cropped panoramic card.
            time.sleep(1.1 if hdr_source else 0.2)
            after = capture().crop(region)
            from PIL import ImageChops
            if ImageChops.difference(before, after).getbbox() is not None:
                before.save(run / "peer-before.png")
                after.save(run / "peer-after.png")
                raise AssertionError("receiver monochrome mode changed peer card pixels")
            probe(2)
            probe(3)  # Exercise the production bitmap recreation path.
            time.sleep(1.1 if hdr_source else 0.2)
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
