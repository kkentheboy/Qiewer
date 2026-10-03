"""Exercise cached Shell feedback followed by a real settled raster decode.

Uses existing cache entries only; it never generates or clears the system cache.
Run with a real start image whose fourth next image has an Explorer cached thumbnail.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import sys
import time

from PIL import ImageChops, ImageGrab, ImageStat
import test_gui_stress as gui


def main() -> int:
    exe, root, image = (Path(value).resolve() for value in sys.argv[1:4])
    project = Path(__file__).resolve().parents[1]
    if not root.is_relative_to(project):
        raise ValueError("artifacts must stay in the project")
    root.mkdir(parents=True, exist_ok=False)
    run = root / "run"
    run.mkdir()
    env = os.environ.copy()
    env.update(QIEWER_CONTROLLED_GUI_TEST="1", QIEWER_VERBOSE_DIAGNOSTICS="1",
               QIEWER_CONTROLLED_GUI_TEST_ROOT=str(run), TEMP=str(root), TMP=str(root))
    process = subprocess.Popen([str(exe), str(image)], env=env)
    hwnd = 0
    log = run / "Logs/Qiewer.log"
    try:
        hwnd = gui.find_window(process.pid)

        def text():
            if process.poll() is not None:
                raise AssertionError(f"unexpected viewer exit: {process.returncode}")
            return log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""

        def wait(predicate, description, timeout=20):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                value = text()
                if predicate(value):
                    return value
                time.sleep(0.025)
            raise AssertionError(f"timeout: {description}; {log}")

        wait(lambda value: "[VIEWPORT_READY]" in value, "initial source ready")
        time.sleep(0.5)
        before = len(text())
        for _ in range(4):
            gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, gui.VK_RIGHT, 0)
            gui.user32.PostMessageW(hwnd, 0x0101, gui.VK_RIGHT, 0)
            time.sleep(0.07)
        value = wait(lambda value: len([line for line in value[before:].splitlines()
                     if "[NAV_INPUT]" in line]) == 4, "four accepted navigation inputs")
        final_input = [line for line in value[before:].splitlines() if "[NAV_INPUT]" in line][-1]
        target = final_input.split(" path=", 1)[1]
        feedback = wait(lambda value: any("[NAV_FEEDBACK]" in line and "current=1" in line
                        and "source=explorer-cache-only" in line and target in line
                        for line in value[before:].splitlines()), "real cached Shell feedback")
        ImageGrab.grab(window=hwnd).save(root / "feedback.png")
        value = wait(lambda value: any("[VIEWPORT_READY]" in line and target in line
                     for line in value[before:].splitlines()), "cached thumbnail reaches source quality")
        lines = value[before:].splitlines()
        assert any("[NAV_PROXY]" in line and target in line for line in lines), "no settled promotion"
        assert any("[SOURCE_DECODE]" in line and "background=0" in line and target in line
                   and "edge=0 " not in line and "edge=720 " not in line for line in lines), "no bounded source decode"
        assert any("atomic detail upgrade committed" in line and target in line for line in lines)
        time.sleep(0.3)
        reference = ImageGrab.grab(window=hwnd).convert("RGB")
        reference.save(root / "settled.png")
        # Both directions and returning to the repaired target must keep quality.
        for key in (gui.VK_LEFT, gui.VK_RIGHT):
            before = len(text())
            gui.user32.PostMessageW(hwnd, gui.WM_KEYDOWN, key, 0)
            gui.user32.PostMessageW(hwnd, 0x0101, key, 0)
            def target_presented(value):
                lines = value[before:].splitlines()
                inputs = [line for line in lines if "[NAV_INPUT]" in line]
                if not inputs:
                    return False
                destination = inputs[-1].split(" path=", 1)[1]
                if any("[VIEWPORT_READY]" in line and destination in line for line in lines):
                    return True
                # Diagnostics intentionally drop lines rather than block the UI.
                # For return to the already-verified source, require both a cache
                # hit and an actual presented-frame event; confirm pixels below.
                return destination == target and any("[NAV_CACHE]" in line and "hit=1" in line
                    and destination in line for line in lines) and any("[NAV_PRESENT]" in line
                    and destination in line for line in lines)

            value = wait(target_presented, "reverse and return ready")
            assert gui.responsive(hwnd)
            time.sleep(0.4)
        returned = ImageGrab.grab(window=hwnd).convert("RGB")
        returned.save(root / "returned.png")
        width, height = reference.size
        region = (width // 4, height // 4, 3 * width // 4, 3 * height // 4)
        delta = ImageChops.difference(reference.crop(region), returned.crop(region))
        returned_pixel_error = max(ImageStat.Stat(delta).mean)
        assert returned_pixel_error <= 1.0, f"return lost the verified settled quality: pixel error {returned_pixel_error}"
        (root / "result.json").write_text(json.dumps({"result": "PASS", "target": target,
            "existing_explorer_cache_exercised": True, "settled_source_decode": True,
            "reverse_and_return_ready": True, "returned_mean_pixel_error": returned_pixel_error,
            "user_visual_acceptance": "NOT_RUN"},
            ensure_ascii=False, indent=2), encoding="utf-8")
        print("PASS: real Explorer cached thumbnail promotes to source viewport quality; left/right return ready")
    finally:
        if process.poll() is None:
            if not hwnd:
                hwnd = gui.find_window(process.pid)
            gui.close_process(process, hwnd)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
