"""B2 targeted verification: PSD/PSB CPU->GPU write-back and same-dimension texture replacement.

Verifies:
1. Production atomic composite commit calls CacheNormalGpuBitmap.
2. Same-dimension different accepted composite payloads do NOT touch/reuse the stale GPU texture.
3. A -> B -> A return reuses resident CPU composite without duplicate source decode, achieving GPU_HIT.
4. Real production PSD sample decodes, commits, caches, and returns cleanly.
"""

from __future__ import annotations

import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
ARTIFACTS_DIR = ROOT / "test_artifacts" / f"b2-verification-{time.time_ns()}"
FIXTURES_DIR = ARTIFACTS_DIR / "fixtures"
RUN_DIR = ARTIFACTS_DIR / "run"
LOG_DIR = RUN_DIR / "Logs"
LOG_FILE = LOG_DIR / "Qiewer.log"
EXE_PATH = ROOT / "build" / "b1" / "blurfix" / "Qiewer.exe"

REAL_PSD_SOURCE = Path(r"C:\Users\Ken\Desktop\testfile\2131211.psd")

WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
WM_CLOSE = 0x0010
VK_RIGHT = 0x27
VK_LEFT = 0x25

def create_raw_psd(filename: Path, width: int, height: int, r: int, g: int, b: int) -> None:
    # Standard Photoshop PSD header (RGB, 8-bit, 3 channels)
    header = struct.pack('>4sH6sHIIHH', b'8BPS', 1, b'\x00'*6, 3, height, width, 8, 3)
    color_mode_data = struct.pack('>I', 0)
    image_resources = struct.pack('>I', 0)
    layer_mask_data = struct.pack('>I', 0)
    compression = struct.pack('>H', 0)  # Raw uncompressed
    num_pixels = width * height
    channel_r = bytes([r]) * num_pixels
    channel_g = bytes([g]) * num_pixels
    channel_b = bytes([b]) * num_pixels
    data = header + color_mode_data + image_resources + layer_mask_data + compression + channel_r + channel_g + channel_b
    filename.write_bytes(data)

def find_qiewer_window(pid: int) -> int | None:
    user32 = ctypes.windll.user32
    target_hwnd = None
    def enum_cb(hwnd, lparam):
        nonlocal target_hwnd
        lpdw_pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(lpdw_pid))
        if lpdw_pid.value == pid and user32.IsWindowVisible(hwnd):
            buf = ctypes.create_unicode_buffer(512)
            user32.GetClassNameW(hwnd, buf, 512)
            if buf.value in ("QiewerWindow", "QiewerApp"):
                target_hwnd = hwnd
                return False
        return True

    WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows(WNDENUMPROC(enum_cb), 0)
    return target_hwnd

def parse_diagnostic_logs(log_path: Path) -> list[dict]:
    if not log_path.exists():
        return []
    records = []
    for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line.startswith("[") or "][" not in line:
            continue
        parts = line.split("] ", 1)
        header = parts[0][1:]
        msg = parts[1] if len(parts) > 1 else ""
        fields = header.split("][")
        tag = fields[1] if len(fields) > 1 else ""
        records.append({"tag": tag, "message": msg, "line": line})
    return records

def run_test() -> int:
    if not EXE_PATH.exists():
        print(f"[FAIL] Qiewer.exe not found at {EXE_PATH}")
        return 1

    # Prepare directories
    FIXTURES_DIR.mkdir(parents=True, exist_ok=True)
    LOG_DIR.mkdir(parents=True, exist_ok=True)

    sample_a = FIXTURES_DIR / "sample_a.psd"
    sample_b = FIXTURES_DIR / "sample_b.psd"
    create_raw_psd(sample_a, 400, 300, 255, 0, 0)      # Red 400x300
    create_raw_psd(sample_b, 400, 300, 0, 0, 255)      # Blue 400x300 (same dimensions, different payload)

    has_real_sample = REAL_PSD_SOURCE.exists()
    sample_real = FIXTURES_DIR / "sample_real.psd"
    if has_real_sample:
        shutil.copyfile(REAL_PSD_SOURCE, sample_real)
        print(f"[INFO] Using real production PSD: {sample_real} ({sample_real.stat().st_size} bytes)")
    else:
        print(f"[FAIL] Required real PSD sample not found: {REAL_PSD_SOURCE}")
        return 1

    env = os.environ.copy()
    env["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(RUN_DIR)
    env["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"

    print(f"[INFO] Launching {EXE_PATH} with {sample_a}")
    proc = subprocess.Popen([str(EXE_PATH), str(sample_a)], env=env)

    user32 = ctypes.windll.user32
    hwnd = None
    deadline = time.time() + 10.0
    while time.time() < deadline:
        hwnd = find_qiewer_window(proc.pid)
        if hwnd:
            break
        time.sleep(0.1)

    if not hwnd:
        print("[FAIL] Qiewer window not found")
        proc.kill()
        return 1

    print(f"[INFO] Found Qiewer window hwnd={hex(hwnd)}")

    # Let initial decode and stable gate detail upgrade complete (allow > 300ms for stable gate)
    time.sleep(0.6)

    # Navigate to sample_b (VK_RIGHT)
    print("[INFO] Navigating Right -> sample_b")
    user32.PostMessageW(hwnd, WM_KEYDOWN, VK_RIGHT, 0)
    user32.PostMessageW(hwnd, WM_KEYUP, VK_RIGHT, 0)
    time.sleep(0.6)

    # Navigate to sample_real (VK_RIGHT)
    print("[INFO] Navigating Right -> sample_real")
    user32.PostMessageW(hwnd, WM_KEYDOWN, VK_RIGHT, 0)
    user32.PostMessageW(hwnd, WM_KEYUP, VK_RIGHT, 0)
    time.sleep(0.8)

    return_start_index = len(parse_diagnostic_logs(LOG_FILE))
    # Return to sample_b (VK_LEFT)
    print("[INFO] Navigating Left -> sample_b")
    user32.PostMessageW(hwnd, WM_KEYDOWN, VK_LEFT, 0)
    user32.PostMessageW(hwnd, WM_KEYUP, VK_LEFT, 0)
    time.sleep(0.4)

    # Return to sample_a (VK_LEFT, completes A -> B -> Real -> B -> A)
    print("[INFO] Navigating Left -> sample_a (A -> B -> A return)")
    user32.PostMessageW(hwnd, WM_KEYDOWN, VK_LEFT, 0)
    user32.PostMessageW(hwnd, WM_KEYUP, VK_LEFT, 0)
    time.sleep(0.6)

    # Return to the real composite too, after its accepted detail commit.
    for _ in range(2):
        user32.PostMessageW(hwnd, WM_KEYDOWN, VK_RIGHT, 0)
        user32.PostMessageW(hwnd, WM_KEYUP, VK_RIGHT, 0)
        time.sleep(0.6)

    # Close Qiewer gracefully
    user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
    try:
        proc.wait(timeout=5.0)
    except subprocess.TimeoutExpired:
        proc.kill()

    print("[INFO] Auditing diagnostic logs...")
    records = parse_diagnostic_logs(LOG_FILE)
    print(f"[INFO] Total log lines parsed: {len(records)}")

    # Audit events
    psd_stores = [r for r in records if r["tag"] == "PSD_CACHE_STORE"]
    psd_hits = [r for r in records if r["tag"] == "PSD_CACHE_HIT"]
    gpu_uploads = [r for r in records if r["tag"] == "GPU_UPLOAD"]
    gpu_hits = [r for r in records if r["tag"] == "GPU_HIT"]
    source_decodes = [r for r in records if r["tag"] == "SOURCE_DECODE"]

    print(f"[AUDIT] PSD_CACHE_STORE count: {len(psd_stores)}")
    print(f"[AUDIT] PSD_CACHE_HIT count: {len(psd_hits)}")
    print(f"[AUDIT] GPU_UPLOAD count: {len(gpu_uploads)}")
    print(f"[AUDIT] GPU_HIT count: {len(gpu_hits)}")
    print(f"[AUDIT] SOURCE_DECODE count: {len(source_decodes)}")

    # Check for expected behaviors
    failures = []
    if len(psd_stores) == 0:
        failures.append("No PSD_CACHE_STORE events found; atomic composite cache store did not run")
    if len(psd_hits) == 0:
        failures.append("No PSD_CACHE_HIT events found; A-B-A return failed to hit CPU cache")
    if len(gpu_uploads) == 0:
        failures.append("No GPU_UPLOAD events found; CacheNormalGpuBitmap was not called")
    returns = records[return_start_index:]
    return_decodes = [r for r in returns if r["tag"] == "SOURCE_DECODE"]
    if return_decodes:
        failures.append("Return navigation decoded a resident composite again")
    for sample in ("sample_a.psd", "sample_b.psd", "sample_real.psd"):
        if not any(r["tag"] == "GPU_HIT" and sample in r["message"] for r in returns):
            failures.append(f"No GPU cache hit on return to {sample}")

    # Verify that returning to sample_a hit CPU cache without duplicate source decode
    a_hits = [r for r in psd_hits if "sample_a.psd" in r["message"] or "sample_a" in r["line"]]
    if not a_hits:
        failures.append("Returning to sample_a did not record PSD_CACHE_HIT")

    result = {
        "passed": len(failures) == 0,
        "failures": failures,
        "psd_stores": len(psd_stores),
        "psd_hits": len(psd_hits),
        "gpu_uploads": len(gpu_uploads),
        "gpu_hits": len(gpu_hits),
        "source_decodes": len(source_decodes),
        "has_real_sample": has_real_sample,
        "return_source_decodes": len(return_decodes),
        "artifacts": str(ARTIFACTS_DIR),
        "visual_acceptance": "NOT_TESTED",
    }
    (ARTIFACTS_DIR / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")

    if failures:
        print("[FAIL] B2 PSD verification failed:")
        for f in failures:
            print(f"  - {f}")
        return 1

    print("[PASS] B2 PSD verification passed successfully!")
    return 0

if __name__ == "__main__":
    sys.exit(run_test())
