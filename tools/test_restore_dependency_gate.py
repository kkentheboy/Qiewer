#!/usr/bin/env python3
"""Static dependency-direction gate for the Restore/Auto Optimize split."""

from pathlib import Path
import re
import sys

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8-sig", errors="replace")


failures = []
edit_session = read("src/edit_session.cpp")
edit_session_h = read("src/edit_session.h")
main = read_viewer_app_main_body(ROOT)
restore_engine = read("src/restore_engine.cpp")
restore_header = read("src/restore_engine.h")
adapter = read("src/auto_optimize_restore_adapter.cpp")
cmake = read("CMakeLists.txt")

if re.search(r'#include\s+[<"]restore_engine\.h[>"]', edit_session):
    failures.append("edit_session.cpp directly includes Restore SDK execution header")
if "ProcessRestoreSdkBgr8(" in edit_session or "ProcessRestoreSdkBgr8(" in main:
    failures.append("edit state/UI directly calls ProcessRestoreSdkBgr8")
if "static RestoreSdkRuntime" in restore_engine or re.search(r'\bRuntime\s*\(\s*\)', restore_engine):
    failures.append("restore_engine.cpp still exposes process-global Runtime() ownership")
if "class RestoreExecutionService final" not in restore_header:
    failures.append("RestoreExecutionService public owner boundary is missing")
if "restoreExecutionService_" not in main:
    failures.append("ViewerApp does not own RestoreExecutionService")
if "RestoreExecutionService& service" not in adapter:
    failures.append("adapter does not receive an explicit RestoreExecutionService")
if re.search(r"RestoreExecutionService\s+scopedService|new\s+RestoreExecutionService|static\s+RestoreExecutionService", adapter):
    failures.append("production Restore adapter constructs a hidden/scoped service")
if "src/restore_artifact_cache.cpp" not in cmake:
    failures.append("RestoreArtifactCache is not part of the configured build")
if "RestoreDiagnostics" not in edit_session_h or "restoreArtifact" not in edit_session_h:
    failures.append("edit state lacks explicit artifact/diagnostics boundary")
if "QiewerReleaseValidationTargets" not in cmake:
    failures.append("Release validation target aggregate is missing")

if failures:
    for failure in failures:
        print(f"FAIL: {failure}")
    sys.exit(1)
print("RESTORE DEPENDENCY GATE: PASS")
