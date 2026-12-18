#!/usr/bin/env python3
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
main = read_viewer_app_main_body(ROOT)
worker_h = (ROOT / "src" / "raw_worker.h").read_text(encoding="utf-8-sig")
worker_cpp = (ROOT / "src" / "raw_worker.cpp").read_text(encoding="utf-8-sig")
analyzer = (ROOT / "tools" / "analyze_raw_preview_diagnostics.py").read_text(encoding="utf-8-sig")

checks = {
    "worker process-create timing exposed": "processCreateMs" in worker_h and "createStarted" in worker_cpp,
    "worker wait timing exposed": "workerWaitMs" in worker_h and "result.workerWaitMs" in worker_cpp,
    "worker output-read timing exposed": "outputReadMs" in worker_h and "outputReadStarted" in worker_cpp,
    "worker total timing exposed": "totalElapsedMs" in worker_h and "isolatedStarted" in worker_cpp,
    "persistent cache hit exposed": "persistentCacheHit" in worker_h and "result.persistentCacheHit = true" in worker_cpp,
    "RAW end log includes chosen timeout": 'L" chosenTimeoutMs="' in main,
    "RAW bounded adaptive foreground timeout": "SelectRawForegroundTimeoutMs" in main and "kRawForegroundTimeoutCapMs = 8000" in (ROOT / "src/runtime_tuning.h").read_text(encoding="utf-8"),
    "RAW end log includes file size": 'L" fileBytes="' in main,
    "RAW end log includes worker stage timings": all(token in main for token in (
        'L" processCreateMs="', 'L" workerWaitMs="', 'L" outputReadMs="', 'L" workerTotalMs="')),
    "analyzer preserves R3 MP buckets": all(token in analyzer for token in (
        '"<24MP"', '"24-45MP"', '"45-80MP"', '"80-120MP"', '"120MP+"')),
    "analyzer candidate is bounded": "max(3200, min(8000" in analyzer,
    "analyzer does not edit product tuning": "runtime_tuning.h" not in analyzer,
}

failed = [name for name, ok in checks.items() if not ok]
for name, ok in checks.items():
    print(("PASS" if ok else "FAIL") + "|" + name)
if failed:
    raise SystemExit("RAW preview diagnostics contract failed: " + ", ".join(failed))
