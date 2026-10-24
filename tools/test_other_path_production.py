"""Bounded production-entry repair checks; artifacts/settings stay in the project."""
from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import shutil
import sys
import time
import threading

import test_gui_stress as gui
from test_progressive_draft_delivery import viewer, wait_for


CONTROLLED_TEST_MESSAGE = 0x8000 + 77
STRUCTURED_CASES = {18: "psd", 19: "ai", 21: "psd", 25: "psd", 37: "psd"}
STRUCTURED_EXTENSIONS = {
    "psd": {".psd", ".psb"},
    "ai": {".ai"},
}
STRUCTURED_OBSERVE_SECONDS = 15.0
STRUCTURED_CLOSE_OBSERVE_SECONDS = 5.0
ENTRY_TIMEOUT_MS = 30_000


@contextmanager
def expected_restore_save_dialog(process, owner):
    """Dismiss only the exact failure prompt owned by this test-created Viewer."""
    stop = threading.Event()
    dismissed = set()
    errors = []

    def monitor():
        desktop = gui.user32.OpenInputDesktop(0, False, 0x01FF)
        if desktop:
            gui.user32.SetThreadDesktop(desktop)
        user = ctypes.WinDLL("user32", use_last_error=True)
        callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        user.EnumWindows.argtypes = [callback, wintypes.LPARAM]
        user.EnumChildWindows.argtypes = [wintypes.HWND, callback, wintypes.LPARAM]
        user.GetWindow.argtypes = [wintypes.HWND, wintypes.UINT]
        user.GetWindow.restype = wintypes.HWND
        user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        user.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        user.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        user.CloseDesktop.argtypes = [wintypes.HANDLE]

        @callback
        def inspect(window, _):
            pid = wintypes.DWORD()
            user.GetWindowThreadProcessId(window, ctypes.byref(pid))
            if pid.value != process.pid or user.GetWindow(window, 4) != owner:
                return True
            kind = ctypes.create_unicode_buffer(32)
            user.GetClassNameW(window, kind, len(kind))
            if kind.value != "#32770" or window in dismissed:
                return True
            matches = []
            buttons = []

            @callback
            def inspect_child(child, _):
                message = ctypes.create_unicode_buffer(4096)
                user.GetWindowTextW(child, message, len(message))
                if "自动优化未成功完成" in message.value:
                    matches.append(True)
                kind = ctypes.create_unicode_buffer(32)
                user.GetClassNameW(child, kind, len(kind))
                if kind.value == "Button":
                    buttons.append(child)
                return True

            user.EnumChildWindows(window, inspect_child, 0)
            # The actual MessageBox control ID is platform-dependent. Click
            # its sole button rather than assuming an IDOK command value.
            if matches and len(buttons) == 1 and user.PostMessageW(buttons[0], 0x00F5, 0, 0):
                dismissed.add(window)
            return True

        try:
            deadline = time.monotonic() + 60
            while not stop.wait(0.025) and process.poll() is None and time.monotonic() < deadline:
                user.EnumWindows(inspect, 0)
        except Exception as error:
            errors.append(error)
        finally:
            if desktop:
                user.CloseDesktop(desktop)

    thread = threading.Thread(target=monitor, name="expected-restore-save-dialog")
    thread.start()
    try:
        yield dismissed
    finally:
        stop.set()
        thread.join(timeout=2)
        if thread.is_alive() or errors:
            raise AssertionError(f"expected dialog monitor did not finish: {errors}")


def _private_bytes(pid: int) -> int | None:
    """Read the private-byte counter without changing the test process state."""
    access = gui.PROCESS_QUERY_LIMITED_INFORMATION | gui.PROCESS_VM_READ
    handle = gui.kernel32.OpenProcess(access, False, pid)
    if not handle:
        return None
    try:
        counters = gui.PROCESS_MEMORY_COUNTERS_EX()
        counters.cb = ctypes.sizeof(counters)
        if not gui.psapi.GetProcessMemoryInfo(
                handle, ctypes.byref(counters), counters.cb):
            return None
        return int(counters.PrivateUsage)
    finally:
        gui.kernel32.CloseHandle(handle)


def _read_log(log: Path) -> str:
    try:
        return log.read_text(encoding="utf-8", errors="replace")
    except FileNotFoundError:
        return ""


def _phase_records(text: str) -> list[dict[str, object]]:
    """Keep every completed phase line and its request/session identity fields."""
    records = []
    for line in text.splitlines():
        if "STRUCTURED_EDIT_PHASE" not in line:
            continue
        fields = dict(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)=([^\s]+)", line))
        if fields.get("event") != "end" or "stage" not in fields:
            continue
        duration = None
        if fields.get("ms") is not None:
            try:
                duration = float(fields["ms"])
            except ValueError:
                pass
        records.append({
            "stage": fields["stage"],
            "phase": fields.get("phase"),
            "event": fields.get("event"),
            "ms": duration,
            "fields": fields,
            "identity": {
                key: fields[key] for key in (
                    "session", "request", "page", "layer", "revision",
                    "qpc", "pid", "tid",
                ) if key in fields
            },
            "line": line,
        })
    return records


def _percentile(values: list[float], percentile: float) -> float | None:
    if not values:
        return None
    ordered = sorted(values)
    position = (len(ordered) - 1) * percentile / 100.0
    lower = int(position)
    upper = min(lower + 1, len(ordered) - 1)
    fraction = position - lower
    return round(ordered[lower] + (ordered[upper] - ordered[lower]) * fraction, 3)


def _phase_statistics(records: list[dict[str, object]]) -> dict[str, object]:
    grouped: dict[str, dict[str, object]] = {}
    for record in records:
        stage = str(record["stage"])
        phase = record.get("phase")
        group_key = f"{stage}::{phase or ''}"
        group = grouped.setdefault(group_key, {
            "stage": stage,
            "phase": phase,
            "record_count": 0,
            "durations_ms": [],
        })
        group["record_count"] += 1
        if record.get("ms") is not None:
            group["durations_ms"].append(float(record["ms"]))
    result = {}
    for key, group in grouped.items():
        durations = group.pop("durations_ms")
        result[key] = {
            "stage": group["stage"],
            "phase": group["phase"],
            "n": group["record_count"],
            "p50_ms": _percentile(durations, 50),
            "p95_ms": _percentile(durations, 95),
            "p99_ms": _percentile(durations, 99),
            "max_ms": round(max(durations), 3) if durations else None,
        }
    return result


def _structured_evidence(text: str, kind: str) -> dict[str, object]:
    """Extract only explicit structured-edit diagnostics from the production log."""
    phase = f"{kind}_open"
    entry_line = None
    closed_line = None
    phase_records = _phase_records(text)
    matching_phase_records = [record for record in phase_records if record["stage"] == phase]
    if kind == "psd":
        matching_phase_records = [record for record in matching_phase_records if record["phase"] == "job"]
    for line in text.splitlines():
        if (entry_line is None and "STRUCTURED_EDIT_TEST" in line and
                re.search(rf"\bentered=1\s+kind={re.escape(kind)}\b", line)):
            entry_line = line
        if (closed_line is None and "STRUCTURED_EDIT_TEST" in line and
                re.search(r"\bclosed=1\b", line)):
            closed_line = line
    first_phase = matching_phase_records[0] if matching_phase_records else None
    return {
        "entry_observed": entry_line is not None,
        "entry_line": entry_line,
        "phase": phase,
        "phase_end_observed": bool(matching_phase_records),
        "phase_line": first_phase["line"] if first_phase else None,
        "phase_duration_ms": first_phase["ms"] if first_phase else None,
        "phase_records": phase_records,
        "phase_statistics": _phase_statistics(phase_records),
        "closed_observed": closed_line is not None,
        "closed_line": closed_line,
    }


@contextmanager
def _structured_metrics_sampler(process, hwnd: int, kind: str):
    """Sample the owned Viewer and its matching structured-edit child window."""
    workspace_class = {
        "psd": "QiewerPsdQuickEditWorkspace",
        "ai": "QiewerAiElementEditWorkspace",
    }[kind]
    # Keep these declarations local.  test_gui_stress owns the shared user32
    # bindings used by the existing parent sample; changing those global
    # ctypes signatures here would alter the other production cases.
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumChildWindows.argtypes = [wintypes.HWND, callback, wintypes.LPARAM]
    user32.EnumChildWindows.restype = wintypes.BOOL
    user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetClassNameW.restype = ctypes.c_int
    user32.GetWindowThreadProcessId.argtypes = [
        wintypes.HWND, ctypes.POINTER(wintypes.DWORD),
    ]
    user32.GetWindowThreadProcessId.restype = wintypes.DWORD
    user32.IsWindow.argtypes = [wintypes.HWND]
    user32.IsWindow.restype = wintypes.BOOL
    user32.SendMessageTimeoutW.argtypes = [
        wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
        wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t),
    ]
    user32.SendMessageTimeoutW.restype = wintypes.LPARAM

    def hwnd_value(value) -> int:
        raw = value.value if hasattr(value, "value") else value
        return int(raw or 0)

    def find_workspace() -> tuple[int, int, int] | None:
        found: list[tuple[int, int, int]] = []

        @callback
        def inspect(child, _):
            child_hwnd = hwnd_value(child)
            if not child_hwnd or not user32.IsWindow(child_hwnd):
                return True
            class_name = ctypes.create_unicode_buffer(128)
            if user32.GetClassNameW(child_hwnd, class_name, len(class_name)) <= 0:
                return True
            if class_name.value != workspace_class:
                return True
            child_pid = wintypes.DWORD()
            child_tid = user32.GetWindowThreadProcessId(
                child_hwnd, ctypes.byref(child_pid))
            # Ignore same-named windows owned by another process.  A child
            # window that has not appeared yet is represented by None below,
            # and is deliberately not counted as a responsiveness failure.
            if child_pid.value != process.pid:
                return True
            found.append((child_hwnd, int(child_pid.value), int(child_tid)))
            return False

        user32.EnumChildWindows(hwnd, inspect, 0)
        return found[0] if found else None

    def child_responsive(child_hwnd: int) -> bool:
        result = ctypes.c_size_t()
        return bool(user32.SendMessageTimeoutW(
            child_hwnd, gui.WM_NULL, 0, 0, gui.SMTO_ABORTIFHUNG,
            500, ctypes.byref(result)))

    stop = threading.Event()
    state: dict[str, object] = {
        "started": time.monotonic(),
        "samples": [],
        "errors": [],
    }

    def sample_loop():
        while not stop.is_set() and process.poll() is None:
            try:
                responsive = gui.responsive(hwnd, timeout_ms=500)
                workspace = find_workspace()
                child_hwnd = child_pid = child_tid = child_ok = None
                if workspace is not None:
                    child_hwnd, child_pid, child_tid = workspace
                    child_ok = child_responsive(child_hwnd)
                private_value = _private_bytes(process.pid)
                state["samples"].append({
                    "elapsed_ms": round((time.monotonic() - state["started"]) * 1000.0, 3),
                    "responsive": bool(responsive),
                    "child_responsive": child_ok,
                    "child_pid": child_pid,
                    "child_tid": child_tid,
                    "child_hwnd": child_hwnd,
                    "private_bytes": private_value,
                })
            except Exception as error:  # pragma: no cover - defensive around Win32 teardown
                state["errors"].append(str(error))
            if stop.wait(0.1):
                break

    thread = threading.Thread(target=sample_loop, name="structured-edit-metrics")
    thread.start()
    try:
        yield state
    finally:
        stop.set()
        thread.join(timeout=2)
        if thread.is_alive():
            raise AssertionError("owned structured-edit sampler did not stop")


def _metrics_summary(state: dict[str, object], start_index: int) -> dict[str, object]:
    samples = state["samples"][start_index:]
    responsive_failures = sum(1 for sample in samples if not sample["responsive"])
    child_samples = [sample for sample in samples
                     if sample["child_responsive"] is not None]
    child_failures = sum(1 for sample in child_samples
                         if not sample["child_responsive"])
    private_values = [sample["private_bytes"] for sample in samples
                      if sample["private_bytes"] is not None]
    return {
        "wm_null_samples": len(samples),
        "wm_null_failures": responsive_failures,
        "all_samples_responsive": bool(samples) and responsive_failures == 0,
        "child_samples": len(child_samples),
        "child_failures": child_failures,
        "all_child_samples_responsive": bool(child_samples) and child_failures == 0,
        "private_bytes_samples": len(private_values),
        "private_bytes_peak": max(private_values) if private_values else None,
        "samples": samples,
        "sampling_window": (
            "owned Viewer process from SendMessageTimeout entry through bounded "
            "phase observation; parent and matching PSD/AI child WM_NULL samples; "
            "child absent before creation is excluded from child failures"
        ),
        "private_bytes_scope": (
            "entire owned Viewer process, including workers; this is not a "
            "workspace-specific private-bytes peak"
        ),
    }


def _observe_structured(
        process,
        log: Path,
        kind: str,
        timeout_seconds: float,
        metrics_state: dict[str, object],
        metrics_start_index: int,
        wait_for_close: bool = False,
) -> dict[str, object]:
    """Bound the log wait; metrics sampling continues across the whole window."""
    started = time.monotonic()
    deadline = started + timeout_seconds
    evidence: dict[str, object] = {}
    while True:
        evidence = _structured_evidence(_read_log(log), kind)
        if time.monotonic() >= deadline:
            break
        time.sleep(0.1)
    evidence = _structured_evidence(_read_log(log), kind)
    return {
        "evidence": evidence,
        "elapsed_ms": round((time.monotonic() - started) * 1000.0, 3),
        "timeout_seconds": timeout_seconds,
        "timing_basis": "bounded log observation; phase timing is phase return, not screen visibility",
        "metrics": _metrics_summary(metrics_state, metrics_start_index),
    }


def _send_controlled_message(hwnd: int, case: int, timeout_ms: int = ENTRY_TIMEOUT_MS) -> dict[str, object]:
    result = gui.ULONG_PTR()
    started = time.monotonic()
    sent = bool(gui.user32.SendMessageTimeoutW(
        hwnd, CONTROLLED_TEST_MESSAGE, case, 0,
        gui.SMTO_ABORTIFHUNG, timeout_ms, ctypes.byref(result)))
    return {
        "case": case,
        "sent": sent,
        "return_code": ctypes.c_ssize_t(int(result.value)).value,
        "elapsed_ms": round((time.monotonic() - started) * 1000.0, 3),
        "timeout_ms": timeout_ms,
        "timing_basis": "SendMessageTimeout return; child creation is startup evidence only",
    }


def _wait_raw_group_scan_idle(process, hwnd: int, timeout: float = 30.0, case: int = 28) -> None:
    """Wait through the production FolderBrowseRuntime scan owner only."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AssertionError(f"unexpected exit {process.returncode} waiting for RAW/JPEG scan")
        pending = gui.ULONG_PTR()
        sent = gui.user32.SendMessageTimeoutW(
            hwnd, CONTROLLED_TEST_MESSAGE, case, 100,
            gui.SMTO_ABORTIFHUNG, 2000, ctypes.byref(pending))
        if sent and pending.value == 0:
            return
        time.sleep(0.05)
    raise AssertionError("RAW/JPEG FolderBrowseRuntime scan did not become idle")


def _write_structured_summary(run: Path, summary: dict[str, object]) -> Path:
    path = run / "structured_edit_summary.json"
    path.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return path


def _structured_kind(case: int, sample: Path) -> str | None:
    if case in STRUCTURED_CASES:
        kind = STRUCTURED_CASES[case]
        return kind if sample.suffix.lower() in STRUCTURED_EXTENSIONS[kind] else None
    suffix = sample.suffix.lower()
    for kind, extensions in STRUCTURED_EXTENSIONS.items():
        if suffix in extensions:
            return kind
    return None


def _argument_parser() -> argparse.ArgumentParser:
    return argparse.ArgumentParser(
        description="Run bounded production-entry checks against a test-created Qiewer.",
        usage="%(prog)s <Qiewer.exe> <artifact-dir> [case-number] [real-sample]",
    )


def main() -> int:
    parser = _argument_parser()
    parser.add_argument("exe", help="Qiewer executable")
    parser.add_argument("artifact_dir", help="new artifact directory inside the project")
    parser.add_argument("case_number", nargs="?", type=int, default=8)
    parser.add_argument("sample", nargs="?", help="explicit real sample for RAW/AI/PSD cases")
    args = parser.parse_args()

    exe = Path(args.exe).resolve()
    root = Path(args.artifact_dir).resolve()
    project = Path(__file__).resolve().parents[1]
    case = args.case_number
    tags = {
        8: "PUBLICATION_TEST",
        9: "EDITOR_DETECTION_TEST",
        10: "ASYNC_TERMINAL_TEST",
        11: "RESTORE_PRODUCTION_TEST",
        12: "SEQUENCE_QUALITY_TEST",
        13: "PREFETCH_ALIAS_TEST",
        14: "PREFETCH_HANDOFF_TEST",
        22: "SPLIT_PRODUCTION_TEST",
        23: "FILE_SAFETY_TEST",
        24: "FILE_SAFETY_SHUTDOWN",
        26: "RAW_PAIR_SAFETY_TEST",
        27: "RAW_EXTRACTION_TEST",
        28: "RAW_GROUP_TEST",
        29: "RECOVERY_NOTICE_TEST",
        30: "JPEG_CROP_ENCODING_TEST",
        31: "JPEG_CROP_ENCODING_TEST",
        32: "THUMBNAIL_TRANSITION_BADGE_TEST",
        33: "POST_ACTION_IDENTITY_TEST",
        34: "DROP_COLLECTION_TEST",
        35: "DELETE_RECOVERY_TEST",
        38: "SPLIT_CLOSE_TEST",
    }
    structured_case = case in (18, 19, 20, 21, 25, 37)
    if case not in tags and not structured_case:
        print(f"NOT RUN case={case} reason=supported cases are 8-14, 18-35, 37-38")
        return 2
    if args.sample is not None and case not in (13, 14, 18, 19, 20, 21, 25, 26, 27, 28, 30, 31, 32, 37):
        print(f"NOT RUN case={case} reason=an explicit sample is unsupported for this case")
        return 2
    sample_path = Path(args.sample).expanduser().resolve() if args.sample is not None else None
    if case in (13, 18, 19, 20, 21, 25, 26, 27, 28, 30, 31, 32, 37) and sample_path is None:
        print(f"NOT RUN case={case} reason=an explicit real sample is required")
        return 3
    if sample_path is not None and not sample_path.is_file():
        print(f"NOT RUN case={case} reason=real sample is unavailable: {sample_path}")
        return 3
    structured_kind = _structured_kind(case, sample_path) if structured_case and sample_path else None
    if structured_case and structured_kind is None:
        print(f"NOT RUN case={case} reason=sample extension is not PSD/PSB or AI")
        return 3
    if not root.is_relative_to(project):
        raise ValueError("artifacts must stay inside the project")
    root.mkdir(parents=True, exist_ok=False)

    handoff_sample = sample_path if case == 14 else None
    samples = project / "_deps/opencv-4.13.0/opencv/sources/samples/data"
    # Existing OpenCV photographic corpus, copied without changing source files.
    # Alpha edge cases are covered separately by the image/transaction tests.
    if structured_case:
        fixture_sources = {}
        fixtures = ("structured_input",)
    elif case == 8:
        fixture_sources = {"fruits.jpg": "fruits.jpg", "basketball1.png": "basketball1.png"}
        fixtures = tuple(fixture_sources)
    elif case in (13, 26, 27, 28, 32):
        fixture_sources = {"fruits.jpg": "fruits.jpg", "alias.jpg": "aloeL.jpg", "replacement.jpg": "aloeR.jpg"}
        if case in (27, 28, 32):
            jpeg_source = sample_path.with_suffix(".JPG")
            if not jpeg_source.is_file():
                raise ValueError("Sony production case requires its real same-stem .JPG sample")
            fixture_sources["alias.jpg"] = str(jpeg_source)
        if case == 28:
            fixture_sources.update({
                "sequence001.jpg": "fruits.jpg",
                "sequence002.jpg": "fruits.jpg",
                "sequence003.jpg": "fruits.jpg",
            })
            # Keep OFF->Normal and ON->Normal as independent Viewer runs.  The
            # first run exercises the legacy companion projection restored by
            # disabling grouping in Sequence; the second starts OFF and
            # enables grouping in Sequence.
            fixtures = ("fruits.jpg", "sequence001.jpg", "sequence001.jpg")
        elif case == 32:
            # Run the same real ARW grid twice so clean provenance preserves the
            # existing frozen transition lifecycle and simulated Shell provenance
            # proves the production handoff refuses to freeze the tile.
            fixtures = ("fruits.jpg", "fruits.jpg")
        else:
            fixtures = ("fruits.jpg",)
    elif case == 12:
        # Keep the numbered sequence in one format so the real production
        # detector can own it. aloeL is 1282x1110 (large enough to expose a
        # 512 -> viewport-edge quality upgrade); fruits is a real small native
        # source used to prove the terminal-quality path.
        fixture_sources = {
            "sequence001.jpg": "aloeL.jpg",
            "sequence002.jpg": "aloeL.jpg",
            "sequence003.jpg": "aloeL.jpg",
            "native001.jpg": "fruits.jpg",
            "native002.jpg": "fruits.jpg",
        }
        fixtures = ("sequence001.jpg",)
    else:
        fixture_sources = {"fruits.jpg": "fruits.jpg"}
        fixtures = ("fruits.jpg",)

    if case in (30, 31):
        fixture_sources = {"fruits.jpg": str(sample_path)}
    if case == 38:
        fixtures = ("fruits.jpg",) * 4

    structured_status = 0
    for index, name in enumerate(fixtures):
        run = root / str(index)
        run.mkdir()
        if structured_case:
            target_name = f"structured_input{sample_path.suffix.lower()}"
            source = run / target_name
            shutil.copyfile(sample_path, source)
            provenance_lines = [f"{source.name} <- {sample_path}"]
        else:
            sequence_fixture_names = {"sequence001.jpg", "sequence002.jpg", "sequence003.jpg"}
            for output_name, sample_name in fixture_sources.items():
                if case == 28 and index == 0 and output_name in sequence_fixture_names:
                    continue
                shutil.copyfile(samples / sample_name, run / output_name)
            if case == 31:
                # shutil.copyfile intentionally copies only the default stream.
                # Carry the actual user download provenance into this owned
                # fixture; all product mutations remain inside the test root.
                zone = Path(str(sample_path) + ":Zone.Identifier").read_bytes()
                Path(str(run / name) + ":Zone.Identifier").write_bytes(zone)
            if handoff_sample:
                # Both paths refer to the same real photographic bytes. The second
                # path makes a real A→B→A interruption available to the UI test.
                shutil.copyfile(handoff_sample, run / "fruits.jpg")
                shutil.copyfile(handoff_sample, run / "foldback.jpg")
            raw_source = sample_path if case in (13, 26, 27, 28, 32) else None
            if raw_source:
                shutil.copyfile(raw_source, run / "alias.ARW")
            source = run / name
            if case == 29:
                # Real large-folder failure: unrelated entries used to consume
                # the recovery limit on both ordinary and thumbnail entry.
                for entry in range(1100):
                    (run / f"ordinary-file-{entry:04d}.bin").write_bytes(b"ordinary fixture")
            provenance_lines = [
                f"{output_name} <- {samples / sample_name}"
                for output_name, sample_name in fixture_sources.items()
                if not (case == 28 and index == 0 and output_name in sequence_fixture_names)
            ]
            if raw_source:
                provenance_lines.append(f"alias.ARW <- {raw_source}")
            if handoff_sample:
                provenance_lines.append(f"fruits.jpg, foldback.jpg <- {handoff_sample}")
        (run / "provenance.txt").write_text("\n".join(provenance_lines) + "\n", encoding="utf-8")
        (run / "settings.ini").write_text(
            "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n" +
            "[Session]\nOpenLastOnStartup=0\n" +
            ("[General]\nDefaultsRevision=540\nRawJpegGroupBrowse=" + ("1" if index != 2 else "0") + "\n"
             if case == 28 else ("[General]\nPreferRasterCompanion=0\n" if case == 32 else "")), encoding="utf-8")
        if case in (13, 26, 27, 32):
            # These cases exercise the retained companion/physical-file paths.
            # Pin their explicit opt-out after the new default migration.
            with (run / "settings.ini").open("a", encoding="utf-8") as settings_file:
                settings_file.write("[General]\nDefaultsRevision=540\nRawJpegGroupBrowse=0\n")
        os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
        os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
        os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(run)
        if case == 38:
            os.environ["QIEWER_TEST_SPLIT_CLOSE_MODE"] = str(index)
        if case == 28:
            os.environ["QIEWER_TEST_RAW_JPEG_SESSION"] = (
                f"case28-{os.getpid()}-{time.monotonic_ns()}")
        if case == 32:
            os.environ["QIEWER_CONTROLLED_THUMBNAIL_TRANSITION_BADGE_MODE"] = (
                "clean" if index == 0 else "badged")
        if handoff_sample:
            # Fit proxies intentionally use a single upload. This existing
            # benchmark mode requests Native so the real multi-chunk path runs.
            os.environ["QIEWER_BENCHMARK_DIRECT_NATIVE"] = "1"
        if case in (12, 13):
            os.environ["QIEWER_TEST_SKIP_STARTUP_PREDECODE"] = "1"
        os.environ["TEMP"] = str(run)
        os.environ["TMP"] = str(run)
        log = run / "Logs/Qiewer.log"
        commit_event = None
        if case == 24:
            gui.kernel32.CreateEventW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR]
            gui.kernel32.CreateEventW.restype = wintypes.HANDLE
            name = f"Local\\QiewerPr67SlowCommit-{os.getpid()}-{time.monotonic_ns()}"
            commit_event = gui.kernel32.CreateEventW(None, True, False, name)
            if not commit_event: raise ctypes.WinError()
            os.environ["QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_EVENT"] = name
            os.environ["QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_DELAY_MS"] = "65000"
        with viewer(exe, source) as (process, hwnd):
            time.sleep(2)
            if case == 29:
                _wait_raw_group_scan_idle(process, hwnd, case=29)
                for phase in (0, 1, 2, 3, 4, 5, 6, 7):
                    result = gui.ULONG_PTR()
                    if not gui.user32.SendMessageTimeoutW(hwnd, CONTROLLED_TEST_MESSAGE, 29, phase,
                            gui.SMTO_ABORTIFHUNG, 10000, ctypes.byref(result)) or result.value:
                        raise AssertionError(f"recovery notice phase {phase} failed: " + _read_log(log)[-5000:])
                    wait_for(process, log, f"PHASE {phase} PASS", timeout=5)
                    _wait_raw_group_scan_idle(process, hwnd, case=29)
                print("PASS case=29 old backups and diagnostics stay quiet; only verified interrupted transactions with missing originals notify; repeat/occupied records stay quiet and all recovery evidence remains preserved")
                continue
            if case == 32:
                wait_for(process, log, "[VIEWPORT_READY]", timeout=15)
                for phase in (0, 1):
                    before = len(_read_log(log))
                    result = gui.ULONG_PTR()
                    if not gui.user32.SendMessageTimeoutW(
                            hwnd, CONTROLLED_TEST_MESSAGE, 32, phase,
                            gui.SMTO_ABORTIFHUNG, 30000, ctypes.byref(result)) or result.value:
                        raise AssertionError(
                            f"thumbnail transition badge phase {phase} failed result={result.value}: "
                            + _read_log(log)[-4000:])
                    text = wait_for(process, log, f"PHASE {phase} PASS", timeout=10)
                    phase_lines = [line for line in text[before:].splitlines()
                                   if "[THUMBNAIL_TRANSITION_BADGE_TEST]" in line and
                                   f"PHASE {phase} PASS" in line]
                    if not phase_lines:
                        raise AssertionError(
                            f"thumbnail transition badge phase {phase} has no PASS evidence")
                    if phase == 0:
                        _wait_raw_group_scan_idle(process, hwnd, timeout=30, case=32)
                phase200_passed = False
                deadline = time.monotonic() + 30.0
                while time.monotonic() < deadline:
                    if process.poll() is not None:
                        raise AssertionError(
                            "thumbnail transition badge process exited before RAW commit: " +
                            _read_log(log)[-4000:])
                    result = gui.ULONG_PTR()
                    sent = gui.user32.SendMessageTimeoutW(
                        hwnd, CONTROLLED_TEST_MESSAGE, 32, 200,
                        gui.SMTO_ABORTIFHUNG, 2000, ctypes.byref(result))
                    if sent and result.value == 0:
                        phase200_passed = True
                        break
                    time.sleep(0.10)
                if not phase200_passed:
                    diagnostic_result = gui.ULONG_PTR()
                    diagnostic_sent = gui.user32.SendMessageTimeoutW(
                        hwnd, CONTROLLED_TEST_MESSAGE, 32, 2,
                        gui.SMTO_ABORTIFHUNG, 30000, ctypes.byref(diagnostic_result))
                    raise AssertionError(
                        "thumbnail transition badge RAW target did not commit and close within 30 seconds: " +
                        f"phase2_sent={bool(diagnostic_sent)} phase2_result={diagnostic_result.value} " +
                        _read_log(log)[-5000:])
                before = len(_read_log(log))
                result = gui.ULONG_PTR()
                if not gui.user32.SendMessageTimeoutW(
                        hwnd, CONTROLLED_TEST_MESSAGE, 32, 2,
                        gui.SMTO_ABORTIFHUNG, 30000, ctypes.byref(result)) or result.value:
                    raise AssertionError(
                        f"thumbnail transition badge phase 2 failed result={result.value}: " +
                        _read_log(log)[-4000:])
                text = wait_for(process, log, "PHASE 2 PASS", timeout=10)
                phase_lines = [line for line in text[before:].splitlines()
                               if "[THUMBNAIL_TRANSITION_BADGE_TEST]" in line and
                               "PHASE 2 PASS" in line]
                if not phase_lines:
                    raise AssertionError("thumbnail transition badge phase 2 has no PASS evidence")
                complete = wait_for(process, log, "COMPLETE failures=", timeout=10)
                if not any("[THUMBNAIL_TRANSITION_BADGE_TEST]" in line and
                           "COMPLETE failures=0" in line for line in complete.splitlines()):
                    raise AssertionError("thumbnail transition badge case did not complete cleanly")
                mode = "clean" if index == 0 else "badged"
                print(f"PASS case=32 mode={mode} real_sample=alias.ARW+alias.jpg")
                continue
            if case == 28:
                _wait_raw_group_scan_idle(process, hwnd)
                wait_for(process, log, "[VIEWPORT_READY]", timeout=15)
                if index == 0:
                    phases = range(12)
                    scan_phases = {5, 8}
                    no_draw_phases = {5, 7, 8, 9}
                elif index == 1:
                    phases = range(20, 23)
                    scan_phases = {21}
                    no_draw_phases = {20, 21}
                else:
                    phases = range(30, 33)
                    scan_phases = {31}
                    no_draw_phases = {30, 31}
                def raw_group_state() -> int:
                    state_result = gui.ULONG_PTR()
                    if not gui.user32.SendMessageTimeoutW(
                            hwnd, CONTROLLED_TEST_MESSAGE, 28, 101,
                            gui.SMTO_ABORTIFHUNG, 2000, ctypes.byref(state_result)):
                        raise AssertionError("RAW/JPEG phase101 state probe timed out")
                    return state_result.value
                # Phase 11's bounded order is installed by the controlled
                # Viewer entry using its own HWND; it never enumerates Shell or
                # borrows a real Explorer window.
                for phase in phases:
                    if index == 0 and phase == 9:
                        deadline = time.monotonic() + 15.0
                        while time.monotonic() < deadline and process.poll() is None:
                            state = raw_group_state()
                            if (state & 7) == 6:
                                break
                            time.sleep(0.05)
                        else:
                            raise AssertionError(
                                "phase 9 did not observe the presented preferred RAW target: "
                                f"state={raw_group_state()}")
                    before = len(_read_log(log))
                    result = gui.ULONG_PTR()
                    if not gui.user32.SendMessageTimeoutW(hwnd, CONTROLLED_TEST_MESSAGE, 28, phase,
                            gui.SMTO_ABORTIFHUNG, 10000, ctypes.byref(result)) or result.value:
                        raise AssertionError(f"RAW/JPEG group phase {phase} failed result={result.value}: " + _read_log(log)[-3500:])
                    text = wait_for(process, log, f"PHASE {phase} PASS", timeout=5)
                    phase_lines = [line for line in text[before:].splitlines()
                                   if "[RAW_GROUP_TEST]" in line and f"PHASE {phase} PASS" in line]
                    if not phase_lines or "request=" not in phase_lines[-1]:
                        raise AssertionError(f"group phase {phase} has no target identity")
                    target = phase_lines[-1].split("request=", 1)[1].strip().casefold()
                    if phase in scan_phases:
                        _wait_raw_group_scan_idle(process, hwnd)
                        continue
                    deadline = time.monotonic() + 15
                    while time.monotonic() < deadline and process.poll() is None:
                        if phase in no_draw_phases:
                            break
                        observed = _read_log(log)[before:]
                        if any("[NAV_TARGET_VISUAL_ACK]" in line and
                               line.casefold().endswith("path=" + target) for line in observed.splitlines()):
                            break
                        time.sleep(0.025)
                    else:
                        raise AssertionError(f"group phase {phase} never reached the matching EndDraw target: {target}")
                if index == 0:
                    print("PASS case=28 real group navigation/member switch/Home/End, path-bound re-enable scan, bounded OrderWindow replay and T05 refusal; matching target EndDraw; no source mutations")
                elif index == 1:
                    print("PASS case=28 Sequence OFF->Normal restores the legacy companion projection, preserves SequenceSession catalog, and reaches post-exit EndDraw")
                else:
                    print("PASS case=28 Sequence ON->Normal commits the path-bound RAW/JPEG projection, preserves SequenceSession catalog, and reaches post-exit EndDraw")
                continue
            if case == 24:
                result = gui.ULONG_PTR()
                if not gui.user32.SendMessageTimeoutW(hwnd, CONTROLLED_TEST_MESSAGE, case, 0,
                        gui.SMTO_ABORTIFHUNG, 10000, ctypes.byref(result)) or result.value:
                    raise AssertionError("long production commit could not start")
                if gui.kernel32.WaitForSingleObject(commit_event, 15000) != 0:
                    raise AssertionError("actual original-moved journal event was not signalled")
                close_started = time.monotonic()
                if not gui.user32.PostMessageW(hwnd, gui.WM_CLOSE, 0, 0): raise ctypes.WinError()
                # Observe beyond the previous 62 second termination window. The
                # original process handle remains owned by this bounded test.
                time.sleep(63)
                if process.poll() is not None:
                    raise AssertionError(f"Viewer exited during dangerous commit after {time.monotonic()-close_started:.2f}s")
                process.wait(timeout=30)
                text = log.read_text(encoding="utf-8", errors="replace")
                if process.returncode != 0 or "COMPLETE committed=1" not in text or "active=0" not in text:
                    raise AssertionError("long commit/close did not finish safely: " + text[-6000:])
                if not (run / "slow-original.png").is_file() or (run / "slow-stage.png").exists():
                    raise AssertionError("production commit did not publish complete source")
                from PIL import Image
                with Image.open(run / "slow-original.png") as image: image.load()
                gui.kernel32.CloseHandle(commit_event)
                os.environ.pop("QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_EVENT", None)
                os.environ.pop("QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_DELAY_MS", None)
                print(f"PASS case=24 actual source displacement + WM_CLOSE + 63s alive; normal exit {time.monotonic()-close_started:.2f}s")
                continue
            if structured_case:
                with _structured_metrics_sampler(process, hwnd, structured_kind) as metrics_state:
                    entry_case = 18 if structured_kind == "psd" else 19
                    entry_start_index = len(metrics_state["samples"])
                    entry_request = _send_controlled_message(hwnd, entry_case)
                    entry_observation = _observe_structured(
                        process, log, structured_kind, STRUCTURED_OBSERVE_SECONDS,
                        metrics_state, entry_start_index)
                    if case == 37:
                        result = gui.ULONG_PTR()
                        if not entry_request["sent"] or entry_request["return_code"] != 0:
                            raise AssertionError("PSD production entry failed before export feedback check")
                        ok = gui.user32.SendMessageTimeoutW(hwnd, CONTROLLED_TEST_MESSAGE, 37, 0,
                            gui.SMTO_ABORTIFHUNG, 120000, ctypes.byref(result))
                        evidence = [line for line in _read_log(log).splitlines()
                                    if "controlled_export_feedback_complete" in line]
                        required = ("failures=0", "transform_dirty_preserved=1", "render_reopened=1", "copy_reopened=1",
                                    "source_identity_preserved=1", "source_path_preserved=1")
                        if not ok or result.value or not any(all(token in line for token in required) for line in evidence):
                            raise AssertionError(f"PSD native export/copy failed result={result.value}: " + "\n".join(evidence))
                        print(f"PASS case=37 native render export, save-copy, reopen, source retention; sample={source}")
                        continue
                    if case == 25:
                        result = gui.ULONG_PTR()
                        if not entry_request["sent"] or entry_request["return_code"] != 0:
                            raise AssertionError("PSD production entry failed before save sequence")
                        ok = gui.user32.SendMessageTimeoutW(hwnd, CONTROLLED_TEST_MESSAGE, 25, 0,
                            gui.SMTO_ABORTIFHUNG, 120000, ctypes.byref(result))
                        text = _read_log(log)
                        evidence = [line for line in text.splitlines() if "controlled_save_sequence_complete" in line]
                        if not ok or result.value or not any("failures=0" in line and "exit_saved_closed=1" in line for line in evidence):
                            raise AssertionError(f"PSD actual save sequence failed result={result.value}: " + "\n".join(evidence))
                        print(f"PASS case=25 actual Ctrl+S twice, save-copy/source/alias refusal, external conflict, reopen and exit-save; copy={source}")
                        continue
                    sequence_request = sequence_observation = None
                    if case == 21:
                        sequence_start_index = len(metrics_state["samples"])
                        sequence_request = _send_controlled_message(hwnd, 21)
                        sequence_observation = _observe_structured(
                            process, log, structured_kind, STRUCTURED_OBSERVE_SECONDS,
                            metrics_state, sequence_start_index)
                    close_start_index = len(metrics_state["samples"])
                    close_request = _send_controlled_message(hwnd, 20)
                    close_observation = _observe_structured(
                        process, log, structured_kind, STRUCTURED_CLOSE_OBSERVE_SECONDS,
                        metrics_state, close_start_index, wait_for_close=True)
                entry_evidence = entry_observation["evidence"]
                entry_observed = bool(entry_request["sent"]) and entry_request["return_code"] == 0 and (
                    bool(entry_evidence["entry_observed"]) and
                    bool(entry_evidence["phase_end_observed"]))
                close_evidence = close_observation["evidence"]
                close_observed = bool(close_request["sent"]) and close_request["return_code"] == 0 and bool(
                    close_evidence["closed_observed"])
                observed = entry_observed and close_observed
                observed = observed and not metrics_state["errors"] and entry_observation["metrics"]["child_samples"] > 0
                if sequence_request is not None:
                    observed = observed and bool(sequence_request["sent"]) and sequence_request["return_code"] == 0
                status = "OBSERVED" if observed else "NOT RUN"
                if sequence_request is not None and sequence_request["sent"] and sequence_request["return_code"] > 0:
                    status = "FAILED"
                summary = {
                    "status": status,
                    "case": case,
                    "kind": structured_kind,
                    "sample_copy": str(source),
                    "entry_request": entry_request,
                    "entry_observation": entry_observation,
                    "sequence_request": sequence_request,
                    "sequence_observation": sequence_observation,
                    "close_request": close_request,
                    "close_observation": close_observation,
                    "phase_records": close_evidence["phase_records"],
                    "phase_statistics": close_evidence["phase_statistics"],
                    "metric_sampler_errors": metrics_state["errors"],
                    "evidence_limits": {
                        "entry": "STRUCTURED_EDIT_TEST entered=1 is child-created startup evidence only; it does not assert screen visibility",
                        "phase": "STRUCTURED_EDIT_PHASE event=end is phase-return timing; it does not assert screen visibility",
                        "responsiveness": "WM_NULL samples the test-created Viewer and matching PSD/AI workspace child; they share one UI thread",
                        "sequence": "case21 checks model text restoration through existing PSD handlers; it does not assert an edited frame was visible",
                    },
                }
                summary_path = _write_structured_summary(run, summary)
                if observed:
                    print(
                        f"OBSERVED case={case} kind={structured_kind} "
                        f"summary={summary_path} phase_return_ms={entry_evidence['phase_duration_ms']}"
                    )
                else:
                    print(
                        f"{status} case={case} kind={structured_kind} "
                        f"summary={summary_path} reason=required entry/sequence/phase/close evidence was not satisfied"
                    )
                    structured_status = 1 if status == "FAILED" else 3
                continue

            result = gui.ULONG_PTR()
            started = time.monotonic()
            message_timeout_ms = 60000 if case in (11, 12, 13, 14, 22, 23, 26, 30) else 30000

            def execute():
                if not gui.user32.SendMessageTimeoutW(
                        hwnd, CONTROLLED_TEST_MESSAGE, case, 0,
                        gui.SMTO_ABORTIFHUNG, message_timeout_ms, ctypes.byref(result)):
                    raise AssertionError(
                        f"production case {case} exceeded {message_timeout_ms} milliseconds")

            if case == 11:
                with expected_restore_save_dialog(process, hwnd) as dismissed:
                    # A sent test message encloses the real modal error prompt.
                    # Post it so the test host can enforce its own wall-clock
                    # deadline while the Viewer's normal modal loop runs.
                    if not gui.user32.PostMessageW(hwnd, CONTROLLED_TEST_MESSAGE, case, 0):
                        raise AssertionError("could not post Restore production test")
                    wait_for(process, log, "[RESTORE_PRODUCTION_TEST]", timeout=5)
                    wait_for(process, log, "COMPLETE failures=", timeout=60)
                if len(dismissed) != 1:
                    raise AssertionError(f"expected exactly one owned Restore save failure prompt, got {len(dismissed)}")
            else:
                execute()
            tag = tags[case]
            text = wait_for(process, log, "COMPLETE failures=", timeout=5)
            failures = [line for line in text.splitlines() if tag and f"[{tag}]" in line and "FAIL " in line]
            if result.value or failures or not any(
                    f"[{tag}]" in line and "COMPLETE failures=0" in line for line in text.splitlines()):
                raise AssertionError(f"case {case}: result={result.value}\n" + "\n".join(failures))
            if handoff_sample:
                for assertion in (
                    "tap settle retains real cooperative upload without a new ticket",
                    "immediate foldback retires obsolete upload and owns the returned target",
                    "real cooperative upload completes within bounded test",
                ):
                    if not any(f"[{tag}]" in line and "PASS " in line and
                               assertion in line for line in text.splitlines()):
                        raise AssertionError(f"real Native fixture did not exercise: {assertion}")
            tested_sample = "alias.ARW+alias.jpg" if case in (13, 26, 27, 28) else name
            if case == 38:
                undo_dir = run / ".qiewer_undo"
                checkpoints = list(undo_dir.glob("*.bak"))
                if len(checkpoints) != 1 or source.exists():
                    raise AssertionError("expected one live split-removal checkpoint and absent source")
                checkpoint = checkpoints[0]
                published_slices = sorted(run.glob("fruits_*.jpg"))
                if len(published_slices) != 4 or checkpoint.read_bytes() != (samples / "fruits.jpg").read_bytes():
                    raise AssertionError("split outputs/checkpoint unavailable before normal close")
                if index == 2:
                    published_slices[-1].write_bytes(b"external replacement must preserve the original checkpoint")
                elif index == 3:
                    (undo_dir / "unrelated.txt").write_bytes(b"keep unrelated user data")
            print(f"PASS case={case} real_sample={tested_sample} elapsed={time.monotonic() - started:.3f}s")
        if case == 22:
            if source.read_bytes() != (samples / fixture_sources[name]).read_bytes():
                raise AssertionError("split removal Undo did not restore the original bytes")
            print("PASS split removal Undo restored byte-identical source after Viewer exit")
        if case == 38:
            if source.exists() or not all(path.is_file() for path in published_slices):
                raise AssertionError("normal-close cleanup altered the chosen source/output disposition")
            if index in (0, 1):
                if undo_dir.exists():
                    raise AssertionError("normal close retained successful session-only split Undo artifacts")
            elif index == 2:
                if not Path(str(checkpoint) + ".map").is_file() or checkpoint.read_bytes() != (samples / "fruits.jpg").read_bytes():
                    raise AssertionError("changed output lost its original recovery checkpoint")
            elif index == 3:
                if sorted(path.name for path in undo_dir.iterdir()) != ["unrelated.txt"] or (undo_dir / "unrelated.txt").read_bytes() != b"keep unrelated user data":
                    raise AssertionError("cleanup deleted unrelated data or recreated false recovery artifacts")
            print(f"PASS split normal-close variant={index}: cleanup/eviction/changed-output/foreign-data obligations")
        print(f"PASS test-created Viewer exited; artifacts={run}")
    return structured_status


if __name__ == "__main__":
    raise SystemExit(main())
