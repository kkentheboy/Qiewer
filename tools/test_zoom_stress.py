from __future__ import annotations

import ctypes
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from test_gui_stress import close_process, launch, process_metrics, responsive, user32, write_bmp


WM_MOUSEWHEEL = 0x020A
WHEEL_DELTA = 120


def wheel_wparam(delta: int) -> int:
    return (delta & 0xFFFF) << 16


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: test_zoom_stress.py <Qiewer.exe> [wheel_messages]")
        return 2
    exe = Path(sys.argv[1]).resolve()
    if not exe.is_file():
        print(f"[ERROR] Qiewer executable not found: {exe}")
        return 2
    message_count = int(sys.argv[2]) if len(sys.argv) >= 3 else 500

    with tempfile.TemporaryDirectory(prefix="qiewer_zoom_stress_") as temp_dir:
        image = Path(temp_dir) / "zoom_stress.bmp"
        write_bmp(image, 1024, 768, 23)
        process, hwnd = launch(exe, image)
        initial_ws, _, initial_handles = process_metrics(process.pid)
        try:
            for index in range(message_count):
                delta = WHEEL_DELTA if ((index // 20) % 2 == 0) else -WHEEL_DELTA
                ctypes.set_last_error(0)
                if not user32.PostMessageW(hwnd, WM_MOUSEWHEEL, wheel_wparam(delta), 0):
                    raise AssertionError(
                        f"WM_MOUSEWHEEL PostMessage failed at {index}: winerror={ctypes.get_last_error()}"
                    )
                time.sleep(0.006)
                if index % 50 == 49 and not responsive(hwnd, 3000):
                    raise AssertionError(f"Qiewer became unresponsive after {index + 1} wheel messages")

            deadline = time.monotonic() + 8.0
            while time.monotonic() < deadline and not responsive(hwnd, 1200):
                time.sleep(0.2)
            if not responsive(hwnd, 1200):
                raise AssertionError("Qiewer remained unresponsive after zoom stress")

            working_set, peak_ws, handles = process_metrics(process.pid)
            if working_set > 1536 * 1024 * 1024:
                raise AssertionError(f"working set runaway after zoom: {working_set / 1048576:.1f} MiB")
            if initial_handles and handles > initial_handles + 1500:
                raise AssertionError(f"handle count runaway after zoom: {initial_handles} -> {handles}")
            close_process(process, hwnd)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=5)

    print(
        f"[OK] Zoom stress passed: {message_count} wheel messages; "
        f"WS={working_set / 1048576:.1f} MiB peak={peak_ws / 1048576:.1f} MiB handles={handles}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
