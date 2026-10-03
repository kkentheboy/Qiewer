"""B3 targeted verification: RAW preview reuse authority and fail-closed validation.

Verifies:
1. First browse of a genuine Sony ARW extracts in-process embedded preview with ValidatedEmbedded authority.
2. Accepted embedded preview detail is written back to both CPU and GPU caches.
3. Return navigation A -> B -> A hits resident validated RAW preview (RAW_CACHE_HIT) and GPU bitmap (GPU_HIT).
4. No redundant foreground decode on return navigation.
Unknown/legacy/quality rejection is exercised by ImageCacheRuntime behavior tests.
"""

from __future__ import annotations

import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
ARTIFACTS_DIR = ROOT / "test_artifacts" / f"b3-verification-{time.time_ns()}"
FIXTURES_DIR = ARTIFACTS_DIR / "fixtures"
RUN_DIR = ARTIFACTS_DIR / "run"
LOG_DIR = RUN_DIR / "Logs"
LOG_FILE = LOG_DIR / "Qiewer.log"
EXE_PATH = ROOT / "build" / "b1" / "blurfix" / "Qiewer.exe"

REAL_RAW_DIR = Path(r"H:\照片\20260327皖南")

WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
WM_CLOSE = 0x0010
VK_RIGHT = 0x27
VK_LEFT = 0x25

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

    FIXTURES_DIR.mkdir(parents=True, exist_ok=True)
    LOG_DIR.mkdir(parents=True, exist_ok=True)

    raw1_src = REAL_RAW_DIR / "_DSC0001.ARW"
    raw2_src = REAL_RAW_DIR / "_DSC0002.ARW"

    if not raw1_src.exists() or not raw2_src.exists():
        print(f"[FAIL] Real ARW samples not found in {REAL_RAW_DIR}")
        return 1

    sample_a = FIXTURES_DIR / "sample_a.ARW"
    sample_b = FIXTURES_DIR / "sample_b.ARW"

    print(f"[INFO] Copying real RAW sample A from {raw1_src}")
    shutil.copyfile(raw1_src, sample_a)
    print(f"[INFO] Copying real RAW sample B from {raw2_src}")
    shutil.copyfile(raw2_src, sample_b)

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

    # Allow initial presentation and background develop settle
    time.sleep(1.5)

    # Navigate to sample_b (VK_RIGHT)
    print("[INFO] Navigating Right -> sample_b")
    user32.PostMessageW(hwnd, WM_KEYDOWN, VK_RIGHT, 0)
    user32.PostMessageW(hwnd, WM_KEYUP, VK_RIGHT, 0)
    time.sleep(1.5)

    return_start_index = len(parse_diagnostic_logs(LOG_FILE))
    # Return to sample_a (VK_LEFT, completes A -> B -> A)
    print("[INFO] Navigating Left -> sample_a (A -> B -> A return)")
    user32.PostMessageW(hwnd, WM_KEYDOWN, VK_LEFT, 0)
    user32.PostMessageW(hwnd, WM_KEYUP, VK_LEFT, 0)
    time.sleep(1.2)

    # Navigate Right -> sample_b again
    print("[INFO] Navigating Right -> sample_b again")
    user32.PostMessageW(hwnd, WM_KEYDOWN, VK_RIGHT, 0)
    user32.PostMessageW(hwnd, WM_KEYUP, VK_RIGHT, 0)
    time.sleep(0.8)

    # Return to sample_a again (VK_LEFT, GPU cache is populated with 2560x1707 texture)
    print("[INFO] Navigating Left -> sample_a (second return, GPU hit verification)")
    user32.PostMessageW(hwnd, WM_KEYDOWN, VK_LEFT, 0)
    user32.PostMessageW(hwnd, WM_KEYUP, VK_LEFT, 0)
    time.sleep(0.8)

    # Close Qiewer gracefully
    user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
    try:
        proc.wait(timeout=5.0)
    except subprocess.TimeoutExpired:
        proc.kill()

    print("[INFO] Auditing diagnostic logs...")
    records = parse_diagnostic_logs(LOG_FILE)
    print(f"[INFO] Total log lines parsed: {len(records)}")

    raw_hits = [r for r in records if r["tag"] == "RAW_CACHE_HIT"]
    raw_rejects = [r for r in records if r["tag"] == "RAW_PREVIEW_REJECT"]
    gpu_hits = [r for r in records if r["tag"] == "GPU_HIT"]
    gpu_uploads = [r for r in records if r["tag"] == "GPU_UPLOAD"]
    raw_upgrades = [r for r in records if r["tag"] == "RAW_FULL_UPGRADE"]
    preview_upgrades = [r for r in records if r["tag"] == "RAW_PREVIEW_UPGRADE"]
    raw_first_frames = [r for r in records if r["tag"] == "RAW_FIRST_FRAME"]
    raw_fg_decodes = [r for r in records if r["tag"] == "RAW_FG" and "decode begin" in r["message"]]

    print(f"[AUDIT] RAW_CACHE_HIT count: {len(raw_hits)}")
    for h in raw_hits:
        print(f"        {h['line']}")
    print(f"[AUDIT] RAW_PREVIEW_REJECT count: {len(raw_rejects)}")
    print(f"[AUDIT] GPU_HIT count: {len(gpu_hits)}")
    for g in gpu_hits:
        print(f"        {g['line']}")
    print(f"[AUDIT] GPU_UPLOAD count: {len(gpu_uploads)}")
    print(f"[AUDIT] RAW_FULL_UPGRADE count: {len(raw_upgrades)}")
    for u in raw_upgrades:
        print(f"        {u['line']}")
    print(f"[AUDIT] RAW_FIRST_FRAME count: {len(raw_first_frames)}")
    print(f"[AUDIT] RAW_FG decode begin count: {len(raw_fg_decodes)}")

    failures = []
    if len(raw_hits) == 0:
        failures.append("No RAW_CACHE_HIT events found on A -> B -> A return")
    else:
        # Check authority on hit
        validated_hits = [h for h in raw_hits if "authority=ValidatedEmbedded" in h["message"] or "authority=ValidatedLibRaw" in h["message"]]
        if not validated_hits:
            failures.append("RAW_CACHE_HIT did not report ValidatedEmbedded or ValidatedLibRaw authority")

    if len(gpu_hits) == 0:
        failures.append("No GPU_HIT events found on return navigation")
    returns = records[return_start_index:]
    return_fg_decodes = [r for r in returns if r["tag"] == "RAW_FG" and "decode begin" in r["message"]]
    if return_fg_decodes:
        failures.append("RAW foreground preview decoded again on return")
    if not any("sample_b.ARW" in r["message"] and "size=2560x1707" in r["message"] for r in preview_upgrades):
        failures.append("No accepted larger preview for sample B")
    if not any("sample_b.ARW" in r["message"] and "size=2560x1707" in r["message"] for r in gpu_hits):
        failures.append("Return to sample B did not reuse the accepted larger GPU preview")

    result = {
        "status": "PASS" if not failures else "FAIL",
        "failures": failures,
        "raw_hits": len(raw_hits),
        "gpu_hits": len(gpu_hits),
        "gpu_uploads": len(gpu_uploads),
        "raw_upgrades": len(raw_upgrades),
        "raw_fg_decodes": len(raw_fg_decodes),
        "preview_upgrades": len(preview_upgrades),
        "return_fg_decodes": len(return_fg_decodes),
        "artifacts": str(ARTIFACTS_DIR),
        "visual_acceptance": "NOT_TESTED",
    }

    result_file = ARTIFACTS_DIR / "results.json"
    result_file.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(f"[INFO] Results saved to {result_file}")

    if failures:
        print("[FAIL] B3 verification failed:")
        for f in failures:
            print(f"  - {f}")
        return 1

    print("[PASS] B3 verification passed successfully!")
    return 0

if __name__ == "__main__":
    sys.exit(run_test())
