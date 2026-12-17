#!/usr/bin/env python3
"""Run existing real-raster suites only on a verified interactive desktop.
A blocked desktop is a nonzero result, never a GUI pass. No system changes.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys


def desktop_blockers(snapshot):
    reasons = []
    session = snapshot.get("harness_session")
    if type(session) is not int or session <= 0:
        reasons.append("harness is not in a verified nonzero Windows session")
    # OpenInputDesktop may return the future input desktop of a disconnected
    # session. Matching desktop names alone do not prove an active connection.
    connect_state = snapshot.get("harness_connect_state")
    if type(connect_state) is not int or connect_state != 0:  # WTSActive
        reasons.append("harness session is not verified WTSActive")
    if snapshot.get("window_station_visible") is not True:
        reasons.append("window station is not visible")
    station = snapshot.get("window_station")
    if not isinstance(station, str) or station.casefold() != "winsta0":
        reasons.append("window station is not WinSta0")
    desktop = snapshot.get("input_desktop")
    thread_desktop = snapshot.get("harness_thread_desktop")
    if (not isinstance(desktop, str) or not desktop or
            not isinstance(thread_desktop, str) or desktop.casefold() != thread_desktop.casefold()):
        reasons.append("thread desktop does not match the accessible input desktop")
    elif desktop.casefold() != "default":
        reasons.append("input desktop is not the normal unlocked Default desktop")
    monitors = snapshot.get("monitor_count")
    if type(monitors) is not int or monitors <= 0:
        reasons.append("no verified monitor")
    console = snapshot.get("active_console_session")
    if type(snapshot.get("remote_session")) is not bool:
        reasons.append("remote session status is unavailable")
    if (snapshot.get("remote_session") is not True and
            (type(console) is not int or console != session)):
        reasons.append("local harness is not in the active console session")
    if snapshot.get("probe_error") or snapshot.get("close_input_desktop_error"):
        reasons.append("desktop diagnostic probe failed")
    return reasons


def self_test():
    ready = dict(harness_session=1, active_console_session=1, harness_connect_state=0,
                 window_station_visible=True, window_station="WinSta0",
                 input_desktop="Default", harness_thread_desktop="Default",
                 monitor_count=1, remote_session=False)
    assert not desktop_blockers(ready)
    assert desktop_blockers(dict(ready, harness_session=0, window_station_visible=False,
                                 window_station="Service-0x0-3e7$", input_desktop={"winerror": 1}))
    assert desktop_blockers(dict(ready, input_desktop="Winlogon"))
    assert desktop_blockers(dict(ready, active_console_session=2))
    assert desktop_blockers(dict(ready, probe_error="unavailable"))
    assert not desktop_blockers(dict(ready, harness_session=3, remote_session=True))
    # The old classifier accepted matching names in disconnected RDP and
    # secure desktops. All other values deliberately look ready here.
    remote_ready = dict(ready, harness_session=3, remote_session=True)
    for state in (1, 2, 3, 4, 5, 6, 7, 8, 9, None, False, "0", {"winerror": 5}):
        assert desktop_blockers(dict(remote_ready, harness_connect_state=state))
    missing_state = dict(remote_ready)
    del missing_state["harness_connect_state"]
    assert desktop_blockers(missing_state)
    for name in ("Winlogon", "Screen-saver", "OtherDesktop"):
        assert desktop_blockers(dict(ready, input_desktop=name, harness_thread_desktop=name))
    assert not desktop_blockers(dict(ready, input_desktop="DEFAULT", harness_thread_desktop="default"))
    assert desktop_blockers(dict(ready, remote_session=None))
    assert desktop_blockers(dict(ready, monitor_count=0))
    assert desktop_blockers(dict(ready, close_input_desktop_error=6))
    assert desktop_blockers({})
    print("PASS interactive desktop classification (synthetic snapshots only)")


def main():
    if sys.argv[1:] == ["--self-test"]:
        self_test()
        return 0
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    project = Path(__file__).resolve().parents[1]
    exe, output = args.exe.resolve(), args.output.resolve()
    if sys.platform != "win32" or not exe.is_file() or not exe.is_relative_to(project):
        parser.error("a Windows test-hook Qiewer.exe inside this project is required")
    if not output.is_relative_to(project) or output == project:
        parser.error("output must be a new project-local directory")
    output.mkdir(parents=True, exist_ok=False)
    sys.path.insert(0, str(project / "tools"))
    from test_stage3_production import record_raster_desktop_context

    record_raster_desktop_context(output, "ui-v21-preflight")
    diagnostic = output / "desktop-context.jsonl"
    snapshot = json.loads(diagnostic.read_text(encoding="utf-8").splitlines()[-1])
    with exe.open("rb") as stream:
        exe_digest = hashlib.file_digest(stream, "sha256").hexdigest()
    report = dict(status="NOT_RUN", exe=str(exe), exe_sha256=exe_digest,
                  desktop=snapshot, blockers=desktop_blockers(snapshot),
                  suites={"numeric_scrub_hwnd": "NOT_RUN", "annotation": "NOT_RUN", "input_compare": "NOT_RUN"})
    report_path = output / "acceptance.json"

    def save():
        report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    if report["blockers"]:
        report["status"] = "BLOCKED_NO_INTERACTIVE_DESKTOP"
        save()
        print("UI_V21_RASTER_GUI=BLOCKED_NO_INTERACTIVE_DESKTOP: " + "; ".join(report["blockers"]), flush=True)
        return 2
    report["status"] = "RUNNING"
    save()
    # Full Fast excludes gui-interactive; this required desktop gate owns the
    # dedicated HWND test. A missing test, failure or blocked desktop is not PASS.
    lifecycle = subprocess.run([
        "ctest", "--test-dir", str(exe.parent), "-C", "Release",
        "-R", "^QiewerNumericScrubHwndLifecycleTests$", "--output-on-failure",
        "--no-tests=error", "--output-log", str(output / "numeric-scrub-hwnd.log"),
    ], cwd=project, check=False)
    report["suites"]["numeric_scrub_hwnd"] = {
        "status": "PASS" if lifecycle.returncode == 0 else "FAIL",
        "exit_code": lifecycle.returncode,
    }
    save()
    for name, script in (("annotation", "test_stage3_production.py"),
                         ("input_compare", "test_input_routing.py")):
        result = subprocess.run([sys.executable, str(project / "tools" / script),
                                 str(exe), str(output / name)], cwd=project, check=False)
        report["suites"][name] = {"status": "PASS" if result.returncode == 0 else "FAIL",
                                    "exit_code": result.returncode}
        save()
    passed = all(value["status"] == "PASS" for value in report["suites"].values())
    report["status"] = "PASS" if passed else "FAIL"
    save()
    print("UI_V21_RASTER_GUI=" + report["status"], flush=True)
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
