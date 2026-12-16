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
# WM_APP+77 / wParam=16 is the existing read-only Viewer observation.
# Wait for the real foreground commit diagnostic first, then make one bounded
# observation. Repeated synchronous probes can flood NAV_UI_CALL diagnostics
# and obscure the startup/load evidence needed when this test fails.
def _wait_for_current_raster_ready(process, hwnd: int, log: Path, timeout: float = 30.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AssertionError(
                f"Viewer exited {process.returncode} before its current raster was committed; "
                f"log={_read_log(log)[-12000:]}")
        text = _read_log(log)
        if "[NAV_COMMIT]" in text:
            result = gui.ULONG_PTR()
            sent = gui.user32.SendMessageTimeoutW(
                hwnd, CONTROLLED_TEST_MESSAGE, 16, 0,
                gui.SMTO_ABORTIFHUNG, 1000, ctypes.byref(result))
            probe = int(result.value) if sent else "not-delivered"
            if probe == 0:
                return
            raise AssertionError(
                f"Viewer committed a foreground bitmap but source-matched observation "
                f"returned {probe!r}; log={text[-12000:]}")
        time.sleep(0.1)
    raise AssertionError(
        f"timeout waiting for foreground image commit diagnostic; "
        f"log={_read_log(log)[-12000:]}")


STRUCTURED_CASES = {18: "psd", 19: "ai", 21: "psd", 25: "psd", 37: "psd"}
STRUCTURED_EXTENSIONS = {
    "psd": {".psd", ".psb"},
    "ai": {".ai"},
}
STRUCTURED_OBSERVE_SECONDS = 15.0
STRUCTURED_CLOSE_OBSERVE_SECONDS = 5.0
ENTRY_TIMEOUT_MS = 30_000
HEAVY_ADMISSION_PHASE0_LANES = {
    "RecipePreview", "RecipeSave", "CompareDetail",
    "Compression", "OcrRegional",
}
HEAVY_ADMISSION_PHASE1_LANES = {"WebpPrepare"}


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


def _wait_for_log_line(process, log: Path, description: str, predicate, timeout: float) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AssertionError(
                f"unexpected exit {process.returncode} waiting for {description}; "
                f"log={_read_log(log)[-5000:]}")
        text = _read_log(log)
        if any(predicate(line) for line in text.splitlines()):
            return text
        time.sleep(0.05)
    raise AssertionError(f"timeout waiting for {description}; log={_read_log(log)[-5000:]}")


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


class _GpuDedicatedBytes:
    """Read the same Windows Dedicated Usage metric used by the 3D soak."""
    def __init__(self, pid: int):
        self.pid_prefix = f"pid_{pid}_"
        self.api = ctypes.WinDLL("pdh")
        self.query = wintypes.HANDLE()
        self.counter = wintypes.HANDLE()
        self.api.PdhOpenQueryW.argtypes = [wintypes.LPCWSTR, ctypes.c_size_t,
                                         ctypes.POINTER(wintypes.HANDLE)]
        self.api.PdhAddEnglishCounterW.argtypes = [wintypes.HANDLE, wintypes.LPCWSTR,
            ctypes.c_size_t, ctypes.POINTER(wintypes.HANDLE)]
        self.api.PdhCollectQueryData.argtypes = [wintypes.HANDLE]
        self.api.PdhGetFormattedCounterArrayW.argtypes = [wintypes.HANDLE, wintypes.DWORD,
            ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
        self.api.PdhCloseQuery.argtypes = [wintypes.HANDLE]
        if self.api.PdhOpenQueryW(None, 0, ctypes.byref(self.query)) != 0:
            raise OSError("cannot open GPU memory query")
        if self.api.PdhAddEnglishCounterW(self.query,
                r"\GPU Process Memory(*)\Dedicated Usage", 0,
                ctypes.byref(self.counter)) != 0:
            self.close()
            raise OSError("GPU Dedicated Usage counter unavailable")

    def close(self):
        if self.query:
            self.api.PdhCloseQuery(self.query)
            self.query = wintypes.HANDLE()

    def sample(self) -> int | None:
        class ValueUnion(ctypes.Union):
            _fields_ = [("large", ctypes.c_longlong), ("double", ctypes.c_double),
                        ("long", wintypes.LONG), ("text", wintypes.LPWSTR)]
        class Value(ctypes.Structure):
            _fields_ = [("status", wintypes.DWORD), ("value", ValueUnion)]
        class Item(ctypes.Structure):
            _fields_ = [("name", wintypes.LPWSTR), ("formatted", Value)]
        if self.api.PdhCollectQueryData(self.query) != 0:
            return None
        size, count = wintypes.DWORD(), wintypes.DWORD()
        self.api.PdhGetFormattedCounterArrayW(self.counter, 0x400,
            ctypes.byref(size), ctypes.byref(count), None)
        if not size.value:
            return None
        storage = ctypes.create_string_buffer(size.value)
        if self.api.PdhGetFormattedCounterArrayW(self.counter, 0x400,
                ctypes.byref(size), ctypes.byref(count), storage) != 0:
            return None
        items = ctypes.cast(storage, ctypes.POINTER(Item))
        values = [items[i].formatted.value.large for i in range(count.value)
                  if items[i].name and items[i].name.startswith(self.pid_prefix)
                  and items[i].formatted.status in (0, 1)]
        return sum(max(0, value) for value in values) if values else None


@contextmanager
def _raster_private_bytes_sampler(process, interval_seconds: float = 0.05):
    """Sample only the private bytes of the Viewer process owned by case39."""
    stop = threading.Event()
    state: dict[str, object] = {
        "started": time.monotonic(),
        "interval_ms": round(interval_seconds * 1000.0, 3),
        "samples": [],
        "errors": [],
        "gpu_errors": [],
    }

    def sample_loop():
        gpu = None
        try:
            gpu = _GpuDedicatedBytes(process.pid)
        except Exception as error:
            state["gpu_errors"].append(str(error))
        while not stop.is_set():
            if process.poll() is not None:
                break
            try:
                private_value = _private_bytes(process.pid)
                state["samples"].append({
                    "elapsed_ms": round(
                        (time.monotonic() - state["started"]) * 1000.0, 3),
                    "private_bytes": private_value,
                    "gpu_dedicated_bytes": gpu.sample() if gpu else None,
                })
            except Exception as error:  # pragma: no cover - defensive Win32 teardown
                state["errors"].append(str(error))
            if stop.wait(interval_seconds):
                break
        if gpu:
            gpu.close()

    thread = threading.Thread(target=sample_loop, name="raster-private-bytes")
    thread.start()
    try:
        yield state
    finally:
        stop.set()
        thread.join(timeout=5)
        if thread.is_alive():
            state["errors"].append("private-byte sampler did not stop within 5 seconds")
            # OpenProcess/GetProcessMemoryInfo are bounded Win32 calls. Finish
            # the join before the summary reads the final peak.
            thread.join()


def _query_qpc_frequency() -> int | None:
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.QueryPerformanceFrequency.argtypes = [ctypes.POINTER(ctypes.c_longlong)]
    kernel32.QueryPerformanceFrequency.restype = wintypes.BOOL
    frequency = ctypes.c_longlong()
    if not kernel32.QueryPerformanceFrequency(ctypes.byref(frequency)) or frequency.value <= 0:
        return None
    return int(frequency.value)


def _profile_fields(line: str) -> dict[str, str]:
    return dict(re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)=([^\s]+)", line))


def _field_int(fields: dict[str, str], name: str) -> int | None:
    value = fields.get(name)
    if value is None:
        return None
    try:
        return int(value, 0)
    except ValueError:
        return None


def _field_float(fields: dict[str, str], name: str) -> float | None:
    value = fields.get(name)
    if value is None:
        return None
    try:
        return float(value)
    except ValueError:
        return None


def _heavy_admission_measure_rows(text: str) -> list[dict[str, object]]:
    rows = []
    for line in text.splitlines():
        if "HEAVY_ADMISSION_MEASURE" not in line:
            continue
        fields = _profile_fields(line)
        if fields.get("event", "").casefold() not in ("begin", "end", "settled"):
            continue
        rows.append({"line": line, "fields": fields})
    return rows


def _raster_profile_events(text: str) -> list[dict[str, object]]:
    events: list[dict[str, object]] = []
    profile_stages = {
        "parameter-input", "parameter-settled", "preview-queue", "restore-ready", "preview-present",
    }
    for line_number, line in enumerate(text.splitlines()):
        if "AUTO_OPT_PROFILE" in line:
            fields = _profile_fields(line)
            stage = fields.get("stage")
            if stage in profile_stages:
                events.append({
                    "line": line_number,
                    "kind": "profile",
                    "stage": stage,
                    "fields": fields,
                })
        elif "EDIT_PREVIEW_PAINT" in line:
            events.append({
                "line": line_number,
                "kind": "paint",
                "stage": "paint",
                "fields": _profile_fields(line),
            })
    return events


def _latency_statistics(values: list[float]) -> dict[str, object]:
    return {
        "n": len(values),
        "p50_ms": _percentile(values, 50),
        "p95_ms": _percentile(values, 95),
        "min_ms": round(min(values), 3) if values else None,
        "max_ms": round(max(values), 3) if values else None,
    }


def _gesture_diagnostic_records(text: str) -> tuple[list[dict[str, int]], list[dict[str, int]]]:
    begins: list[dict[str, int]] = []
    after_up: list[dict[str, int]] = []
    for line in text.splitlines():
        if "RASTER_PREVIEW_TEST" not in line:
            continue
        fields = _profile_fields(line)
        gesture_id = _field_int(fields, "id")
        qpc = _field_int(fields, "qpc")
        if gesture_id is None or qpc is None:
            continue
        record = {"id": gesture_id, "qpc": qpc}
        if "GESTURE_BEGIN" in line:
            begins.append(record)
        elif "GESTURE_AFTER_UP" in line:
            after_up.append(record)
    return begins, after_up


def _raster_performance_summary(
        text: str, sampler_state: dict[str, object]) -> dict[str, object]:
    """Build case39 timing evidence from production diagnostics only."""
    events = _raster_profile_events(text)
    parameter_inputs = [event for event in events
                        if event["stage"] in ("parameter-input", "parameter-settled")]
    queued = [event for event in events if event["stage"] == "preview-queue"]
    ready = [event for event in events if event["stage"] == "restore-ready"]
    presents = [event for event in events if event["stage"] == "preview-present"]
    paints = [event for event in events if event["kind"] == "paint"]
    frequency = _query_qpc_frequency()
    required_parameter_input_fields = {"state", "document", "context", "qpc", "handlerMs"}
    required_preview_present_fields = {
        "request", "state", "document", "context", "interactive", "queuedQpc", "image", "width", "height",
        "inputWidth", "inputHeight", "renderMs", "iccMs", "presentMs", "totalMs", "presented",
    }
    parameter_input_complete_count = sum(
        required_parameter_input_fields.issubset(event["fields"])
        for event in parameter_inputs)
    preview_present_complete_count = sum(
        required_preview_present_fields.issubset(event["fields"])
        for event in presents)

    successful_presents = []
    for event in presents:
        fields = event["fields"]
        if _field_int(fields, "presented") == 1 and _field_int(fields, "image"):
            successful_presents.append(event)

    used_paints: set[int] = set()
    paired_frames: list[dict[str, object]] = []
    unmatched_successful_presents = 0
    for present_index, present in enumerate(successful_presents):
        present_fields = present["fields"]
        present_image = _field_int(present_fields, "image")
        next_successful_present_line = (
            successful_presents[present_index + 1]["line"]
            if present_index + 1 < len(successful_presents) else None)
        paint_index = None
        paint_event = None
        for index, candidate in enumerate(paints):
            if index in used_paints or candidate["line"] <= present["line"]:
                continue
            if (next_successful_present_line is not None and
                    candidate["line"] >= next_successful_present_line):
                break
            if _field_int(candidate["fields"], "image") == present_image:
                paint_index = index
                paint_event = candidate
                break
        if paint_event is None:
            unmatched_successful_presents += 1
            continue
        used_paints.add(paint_index)
        paint_fields = paint_event["fields"]
        paint_qpc = _field_int(paint_fields, "qpc")
        queued_qpc = _field_int(present_fields, "queuedQpc")
        state_version = _field_int(present_fields, "state")
        document_id = _field_int(present_fields, "document")
        context_epoch = _field_int(present_fields, "context")
        input_event = None
        if state_version is not None and document_id is not None and context_epoch is not None:
            for candidate in parameter_inputs:
                expected_stage = ("parameter-input" if
                    _field_int(present_fields, "interactive") == 1 else "parameter-settled")
                if candidate["stage"] != expected_stage:
                    continue
                candidate_qpc = _field_int(candidate["fields"], "qpc")
                if (
                        _field_int(candidate["fields"], "state") == state_version and
                        _field_int(candidate["fields"], "document") == document_id and
                        _field_int(candidate["fields"], "context") == context_epoch and
                        (queued_qpc is None or
                         (candidate_qpc is not None and candidate_qpc <= queued_qpc))):
                    input_event = candidate
        input_qpc = _field_int(input_event["fields"], "qpc") if input_event else None

        def qpc_delta_ms(start: int | None, end: int | None) -> float | None:
            if frequency is None or start is None or end is None or end < start:
                return None
            return round((end - start) * 1000.0 / frequency, 3)

        paired_frames.append({
            "request": _field_int(present_fields, "request"),
            "state": state_version,
            "document": document_id,
            "context": context_epoch,
            "interactive": _field_int(present_fields, "interactive"),
            "presented": _field_int(present_fields, "presented"),
            "image": present_image,
            "width": _field_int(present_fields, "width"),
            "height": _field_int(present_fields, "height"),
            "inputWidth": _field_int(present_fields, "inputWidth"),
            "inputHeight": _field_int(present_fields, "inputHeight"),
            "queuedQpc": queued_qpc,
            "inputQpc": input_qpc,
            "inputKind": input_event["stage"] if input_event else None,
            "paintQpc": paint_qpc,
            "handlerMs": _field_float(input_event["fields"], "handlerMs")
                if input_event else None,
            "renderMs": _field_float(present_fields, "renderMs"),
            "iccMs": _field_float(present_fields, "iccMs"),
            "presentMs": _field_float(present_fields, "presentMs"),
            "uploadMs": _field_float(present_fields, "presentMs"),
            "totalMs": _field_float(present_fields, "totalMs"),
            "inputToPaintMs": qpc_delta_ms(input_qpc, paint_qpc),
            "queueToPaintMs": qpc_delta_ms(queued_qpc, paint_qpc),
            "diagnosticComplete": (
                required_preview_present_fields.issubset(present_fields) and
                input_event is not None and
                required_parameter_input_fields.issubset(input_event["fields"])),
        })

    gesture_begin_records, gesture_after_up_records = _gesture_diagnostic_records(text)
    after_up_by_id: dict[int, list[int]] = {}
    for record in gesture_after_up_records:
        after_up_by_id.setdefault(record["id"], []).append(record["qpc"])
    for frame in paired_frames:
        frame["gestureId"] = None
        input_qpc = frame.get("inputQpc")
        if input_qpc is None:
            continue
        matching_gestures = []
        for begin in gesture_begin_records:
            after_values = [value for value in after_up_by_id.get(begin["id"], [])
                            if value >= begin["qpc"]]
            if after_values and begin["qpc"] <= input_qpc <= after_values[0]:
                matching_gestures.append(begin["id"])
        if matching_gestures:
            frame["gestureId"] = matching_gestures[-1]

    measurable_frames = [frame for frame in paired_frames
                         if frame.get("inputToPaintMs") is not None and
                         frame.get("queueToPaintMs") is not None and
                         frame.get("diagnosticComplete") and
                         frame.get("interactive") is not None and
                         frame.get("handlerMs") is not None and
                         frame.get("renderMs") is not None and
                         frame.get("iccMs") is not None and
                         frame.get("presentMs") is not None and
                         frame.get("totalMs") is not None]
    interactive_frames = [frame for frame in measurable_frames
                          if frame.get("interactive") == 1]
    settled_frames = [frame for frame in measurable_frames
                      if frame.get("interactive") != 1]

    def frame_values(frames: list[dict[str, object]], name: str) -> list[float]:
        return [float(frame[name]) for frame in frames if frame.get(name) is not None]

    def frame_latency_statistics(frames: list[dict[str, object]]) -> dict[str, object]:
        return {
            "input_to_paint": _latency_statistics(frame_values(frames, "inputToPaintMs")),
            "queue_to_paint": _latency_statistics(frame_values(frames, "queueToPaintMs")),
            "handler": _latency_statistics(frame_values(frames, "handlerMs")),
            "render": _latency_statistics(frame_values(frames, "renderMs")),
            "icc": _latency_statistics(frame_values(frames, "iccMs")),
            "upload_present": _latency_statistics(frame_values(frames, "uploadMs")),
            "total": _latency_statistics(frame_values(frames, "totalMs")),
        }

    queue_requests = []
    for event in queued:
        fields = event["fields"]
        queue_requests.append({
            "request": _field_int(fields, "request"),
            "state": _field_int(fields, "state"),
            "document": _field_int(fields, "document"),
            "context": _field_int(fields, "context"),
            "interactive": _field_int(fields, "interactive"),
        })
    ready_requests = []
    for event in ready:
        fields = event["fields"]
        ready_requests.append({
            "request": _field_int(fields, "request"),
            "state": _field_int(fields, "state"),
            "document": _field_int(fields, "document"),
            "context": _field_int(fields, "context"),
            "current": _field_int(fields, "current"),
            "status": _field_int(fields, "status"),
        })
    queued_ids = {item["request"] for item in queue_requests if item["request"] is not None}
    ready_ids = {item["request"] for item in ready_requests if item["request"] is not None}
    unobserved_ready_ids = sorted(queued_ids - ready_ids)
    expired_results = [event for event in ready
                       if _field_int(event["fields"], "current") == 0]
    failed_ready_results = [event for event in ready
                            if _field_int(event["fields"], "current") == 1 and
                            (_field_int(event["fields"], "status") not in (None, 0) or
                             _field_int(event["fields"], "imageBytes") == 0)]
    unpresented_results = [event for event in presents
                           if _field_int(event["fields"], "presented") != 1]

    expected_gestures = {1, 2, *range(101, 131)}
    raw_begin_ids = {record["id"] for record in gesture_begin_records}
    raw_after_up_ids = {record["id"] for record in gesture_after_up_records}
    matched_frame_gesture_ids = {
        frame["gestureId"] for frame in paired_frames if frame.get("gestureId") is not None}
    actual_begins = matched_frame_gesture_ids & expected_gestures & raw_begin_ids
    actual_after_up = matched_frame_gesture_ids & expected_gestures & raw_after_up_ids
    matched_frame_counts: dict[int, int] = {}
    for frame in paired_frames:
        gesture_id = frame.get("gestureId")
        if gesture_id is not None:
            matched_frame_counts[gesture_id] = matched_frame_counts.get(gesture_id, 0) + 1

    samples = sampler_state.get("samples", [])
    private_values = [sample["private_bytes"] for sample in samples
                      if sample.get("private_bytes") is not None]
    gpu_values = [sample["gpu_dedicated_bytes"] for sample in samples
                  if sample.get("gpu_dedicated_bytes") is not None]
    sampler_errors = list(sampler_state.get("errors", []))
    measurement_status = "PASS" if measurable_frames and frequency is not None else "NOT_MEASURED"
    return {
        "measurement_status": measurement_status,
        "measurement_pass": measurement_status == "PASS",
        "qpc_frequency": frequency,
        "paint_contract": (
            "only a successful preview-present image followed by the first matching "
            "EDIT_PREVIEW_PAINT after successful EndDraw/full viewport is a valid frame"
        ),
        "input_clock_contract": "Interactive starts at the matching move handler; Settled starts at the matching release handler before checkpoint. QPC must precede queue admission; document/context/state must match.",
        "latency_ms": {
            "all": frame_latency_statistics(measurable_frames),
            "interactive": frame_latency_statistics(interactive_frames),
            "settled": frame_latency_statistics(settled_frames),
        },
        "frames": paired_frames,
        "result_counts": {
            "parameter_input_count": len(parameter_inputs),
            "parameter_input_complete_count": parameter_input_complete_count,
            "preview_queue_count": len(queued),
            "restore_ready_count": len(ready),
            "preview_present_count": len(presents),
            "preview_present_complete_count": preview_present_complete_count,
            "successful_preview_present_count": len(successful_presents),
            "valid_paint_count": len(paired_frames),
            "measurable_frame_count": len(measurable_frames),
            "unmatched_successful_present_count": unmatched_successful_presents,
            "expired_result_count": len(expired_results),
            "failed_restore_result_count": len(failed_ready_results),
            "unpresented_result_count": len(unpresented_results),
            "failed_or_unpresented_result_count": (
                len(failed_ready_results) + len(unpresented_results)),
            "queue_without_observed_ready_count": len(unobserved_ready_ids),
            "queue_without_observed_ready_requests": unobserved_ready_ids,
            "queue_without_observed_ready_note": (
                "This is a coalesced-or-unobserved count from queue/ready logs, "
                "not an exact cancellation count."),
        },
        "queue_requests": queue_requests,
        "restore_ready_requests": ready_requests,
        "gesture_statistics": {
            "expected_edit_gesture_count": len(expected_gestures),
            "edit_gesture_begin_count": len(actual_begins),
            "edit_gesture_after_up_count": len(actual_after_up),
            "edit_gesture_begin_ids": sorted(actual_begins),
            "edit_gesture_after_up_ids": sorted(actual_after_up),
            "missing_begin_ids": sorted(expected_gestures - actual_begins),
            "missing_after_up_ids": sorted(expected_gestures - actual_after_up),
            "matched_frame_count_by_gesture": {
                str(gesture_id): count for gesture_id, count in sorted(matched_frame_counts.items())
            },
            "save_setup_begin_count": 1 if 500 in matched_frame_gesture_ids else 0,
            "save_setup_after_up_count": (
                1 if 500 in matched_frame_gesture_ids and 500 in raw_after_up_ids else 0),
            "raw_log_begin_count": len(gesture_begin_records),
            "raw_log_after_up_count": len(gesture_after_up_records),
            "raw_log_begin_ids": sorted(raw_begin_ids),
            "raw_log_after_up_ids": sorted(raw_after_up_ids),
            "count_basis": "only gestures with at least one successfully matched EndDraw/full-viewport frame count toward edit/save gesture totals",
        },
        "ram_private_bytes": {
            "sample_interval_ms": sampler_state.get("interval_ms"),
            "sample_count": len(samples),
            "private_bytes_samples": len(private_values),
            "private_bytes_peak": max(private_values) if private_values else None,
            "private_bytes_first": private_values[0] if private_values else None,
            "private_bytes_last": private_values[-1] if private_values else None,
            "sampler_errors": sampler_errors,
            "scope": "test-owned Viewer process private bytes only",
        },
        "vram": {
            "status": "MEASURED" if gpu_values else "NOT_MEASURED",
            "dedicated_bytes_samples": len(gpu_values),
            "dedicated_bytes_peak": max(gpu_values) if gpu_values else None,
            "dedicated_bytes_first": gpu_values[0] if gpu_values else None,
            "dedicated_bytes_last": gpu_values[-1] if gpu_values else None,
            "errors": sampler_state.get("gpu_errors", []),
            "scope": "Windows GPU Process Memory Dedicated Usage, summed over the test-owned Viewer PID instances; not GPU cache bytes or total system VRAM",
        },
    }


def _write_raster_performance_summary(
        run: Path, log: Path, sampler_state: dict[str, object]) -> tuple[Path, dict[str, object]]:
    summary = _raster_performance_summary(_read_log(log), sampler_state)
    path = run / "performance-summary.json"
    path.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return path, summary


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


class _HeavyAdmissionPdhSampler:
    """Tail case40 worker begin/end rows and sample only their child PID/TIDs."""

    def __init__(self, process, log: Path, interval_seconds: float = 0.05):
        self.process = process
        self.log = log
        self.interval_seconds = interval_seconds
        self.pid = int(process.pid)
        self.stop_event = threading.Event()
        self.ready_event = threading.Event()
        self.samples: list[dict[str, object]] = []
        self.lanes: list[dict[str, object]] = []
        self.events: list[dict[str, object]] = []
        self.errors: list[str] = []
        self.source = None
        self.started_ns = time.perf_counter_ns()
        self.log_offset = 0
        self.pending_text = ""
        self.active: dict[tuple[str, int], list[dict[str, object]]] = {}
        self.thread = threading.Thread(
            target=self._sample_loop, name="heavy-admission-pdh", daemon=True)

    def _load_probe_type(self):
        from thread_context_switch_pdh import SOURCE, ThreadContextSwitchPdh
        self.source = SOURCE
        return ThreadContextSwitchPdh

    def _read_log_lines(self) -> list[str]:
        try:
            with self.log.open("r", encoding="utf-8", errors="replace") as handle:
                handle.seek(self.log_offset)
                chunk = handle.read()
                self.log_offset = handle.tell()
        except FileNotFoundError:
            return []
        text = self.pending_text + chunk
        parts = text.splitlines(keepends=True)
        complete = []
        self.pending_text = ""
        for part in parts:
            if part.endswith(("\n", "\r")):
                complete.append(part.rstrip("\r\n"))
            else:
                self.pending_text = part
        return complete

    def _read_counter(self, probe, tid: int, lane: str, boundary: str) -> dict[str, object]:
        sampled_ns = time.perf_counter_ns()
        try:
            record = probe.read(self.pid, tid)
        except Exception as error:  # pragma: no cover - defensive PDH failure
            record = {
                "pid": self.pid, "tid": tid, "counter": None,
                "available": False, "error": str(error),
                "source": self.source,
            }
        record.update({
            "lane": lane,
            "boundary": boundary,
            "monotonic_ns": sampled_ns,
            "elapsed_ms": round((sampled_ns - self.started_ns) / 1_000_000.0, 3),
        })
        self.samples.append(record)
        return record

    def _handle_line(self, probe, line: str) -> None:
        if "HEAVY_ADMISSION_MEASURE" not in line:
            return
        fields = _profile_fields(line)
        event = fields.get("event", "").casefold()
        if event not in ("begin", "end", "settled"):
            return
        lane = fields.get("lane")
        tid = _field_int(fields, "tid")
        logged_pid = _field_int(fields, "pid")
        if not lane or tid is None or tid <= 0:
            self.errors.append(f"ignored incomplete worker boundary row: {line}")
            return
        if logged_pid is not None and logged_pid != self.pid:
            self.errors.append(
                f"ignored worker row with non-child pid={logged_pid}: lane={lane} tid={tid}")
            return

        key = (lane, tid)
        if event == "begin":
            record: dict[str, object] = {
                "lane": lane,
                "pid": self.pid,
                "tid": tid,
                "pid_evidence": "logged" if logged_pid is not None else "owned-viewer-log",
                "begin_line": line,
                "begin_monotonic_ns": time.perf_counter_ns(),
                "end_line": None,
                "begin_sample": None,
                "end_sample": None,
                "samples": [],
            }
            # Drain boundary logs first. PDH collection can take a second on
            # this host; querying already-ended short tasks would delay every
            # still-live waiter and lose its useful sampling window.
            record["begin_sample"] = {"available": False, "counter": None,
                                      "error": "no live sample yet"}
            self.lanes.append(record)
            self.active.setdefault(key, []).append(record)
            return

        active_rows = self.active.get(key)
        if not active_rows:
            if event == "settled":
                return
            self.errors.append(f"worker end row had no observed begin: {line}")
            return
        record = active_rows.pop()
        if not active_rows:
            self.active.pop(key, None)
        record["end_line"] = line
        record["end_monotonic_ns"] = time.perf_counter_ns()
        record["end_fields"] = fields
        record["end_sample"] = record["samples"][-1] if record["samples"] else {
            "available": False, "counter": None, "error": "thread ended before a live sample"}
        record["counter_window"] = "samples taken while the worker was observed active; not exact admission endpoints"

    def _sample_loop(self) -> None:
        probe = None
        try:
            probe_type = self._load_probe_type()
            probe = probe_type()
        except Exception as error:
            self.errors.append(f"PDH unavailable: {error}")
            self.ready_event.set()
            return

        self.ready_event.set()
        try:
            while not self.stop_event.wait(self.interval_seconds):
                for line in self._read_log_lines():
                    self._handle_line(probe, line)
                for (lane, tid), records in tuple(self.active.items()):
                    sample = self._read_counter(probe, tid, lane, "active")
                    for record in records:
                        if not record["samples"]:
                            record["begin_sample"] = sample
                        record["samples"].append(sample)
            # Drain complete end rows that were flushed just before Viewer exit.
            for line in self._read_log_lines():
                self._handle_line(probe, line)
        finally:
            probe.close()

    def start(self) -> None:
        self.thread.start()
        if not self.ready_event.wait(5.0):
            self.errors.append("PDH sampler did not initialize within 5 seconds")

    def stop(self) -> None:
        if not self.thread.is_alive():
            return
        self.stop_event.set()
        self.thread.join(timeout=10.0)
        if self.thread.is_alive():
            self.errors.append("PDH sampler did not stop within 10 seconds")
            self.thread.join()

    def mark_event(self, label: str) -> dict[str, object]:
        monotonic_ns = time.perf_counter_ns()
        previous = next((sample for sample in reversed(self.samples)
                         if sample.get("available")), None)
        event = {
            "label": label,
            "monotonic_ns": monotonic_ns,
            "elapsed_ms": round((monotonic_ns - self.started_ns) / 1_000_000.0, 3),
            "last_valid_sample": previous,
            "last_valid_sample_age_ms": (
                round((monotonic_ns - int(previous["monotonic_ns"])) / 1_000_000.0, 3)
                if previous else None),
        }
        self.events.append(event)
        return event

    def summary(self) -> dict[str, object]:
        boundary_pairs = [lane for lane in self.lanes
                          if lane.get("begin_sample") and lane.get("end_sample")]
        measured_pairs = [lane for lane in boundary_pairs
                          if lane["begin_sample"].get("available") and
                          lane["end_sample"].get("available")]
        usable = sum(1 for sample in self.samples if sample.get("available"))
        if boundary_pairs and len(measured_pairs) == len(boundary_pairs):
            status = "MEASURED"
        elif usable:
            status = "PARTIAL"
        else:
            status = "UNAVAILABLE"
        for lane in self.lanes:
            valid = [sample for sample in lane["samples"] if sample.get("available")]
            begin = valid[0] if len(valid) >= 2 else None
            end = valid[-1] if len(valid) >= 2 else None
            lane["covered_sample_count"] = len(valid)
            lane["covered_window_ms"] = (
                (int(end["monotonic_ns"]) - int(begin["monotonic_ns"])) / 1_000_000.0
                if begin and end else None)
            lane["context_switch_proxy_delta"] = (
                int(end["counter"]) - int(begin["counter"])
                if begin and end and begin.get("available") and end.get("available")
                else None)
        return {
            "measurement_status": status,
            "pid": self.pid,
            "counter_source": self.source,
            "counter_path": r"\Thread(*)\Context Switches/sec",
            "first_value_field": "PDH_RAW_COUNTER.FirstValue",
            "interval_ms": round(self.interval_seconds * 1000.0, 3),
            "lanes": self.lanes,
            "samples": self.samples,
            "events": self.events,
            "errors": self.errors,
            "interpretation": (
                "Context switches are a scheduling proxy, not an exact mutex wakeup count. "
                "Each sample is filtered to the worker TID recorded in this Viewer process log. "
                "Counter deltas cover only live samples, not exact admission endpoints. "
                "Collection cost is recorded; short-lived lanes can be unavailable."
            ),
        }


def _write_heavy_admission_pdh_evidence(
        run: Path, sampler: _HeavyAdmissionPdhSampler) -> tuple[Path, dict[str, object]]:
    summary = sampler.summary()
    path = run / "heavy_admission_pdh.json"
    path.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    log_path = run / "heavy_admission_pdh.log"
    lines = [
        "# Read-only PDH Context Switches/sec raw FirstValue; thread scheduling proxy, not exact wake count.",
        f"# child_pid={summary['pid']} status={summary['measurement_status']}",
    ]
    for event in summary["events"]:
        last = event.get("last_valid_sample") or {}
        lines.append(
            f"event=boundary label={event['label']} monotonic_ns={event['monotonic_ns']} "
            f"elapsed_ms={event['elapsed_ms']} "
            f"last_valid_sample_monotonic_ns={last.get('monotonic_ns')} "
            f"last_valid_sample_counter={last.get('counter') if last.get('available') else 'unavailable'} "
            f"last_valid_sample_age_ms={event['last_valid_sample_age_ms']}"
        )
    for sample in summary["samples"]:
        counter = sample.get("counter") if sample.get("available") else "unavailable"
        boundary = sample.get("boundary", "interval")
        error = sample.get("error") or "none"
        lines.append(
            f"event=sample lane={sample.get('lane')} pid={sample.get('pid')} "
            f"tid={sample.get('tid')} boundary={boundary} "
            f"monotonic_ns={sample.get('monotonic_ns')} "
            f"elapsed_ms={sample.get('elapsed_ms')} counter={counter} "
            f"available={int(bool(sample.get('available')))} error={error}"
        )
    for lane in summary["lanes"]:
        lines.append(
            f"event=worker_begin lane={lane['lane']} pid={lane['pid']} tid={lane['tid']} "
            f"monotonic_ns={lane['begin_monotonic_ns']} "
            f"counter={lane['begin_sample'].get('counter') if lane['begin_sample'].get('available') else 'unavailable'}"
        )
        if lane.get("end_monotonic_ns") is not None:
            end_fields = lane.get("end_fields", {})
            lines.append(
                f"event=worker_end lane={lane['lane']} pid={lane['pid']} tid={lane['tid']} "
                f"monotonic_ns={lane['end_monotonic_ns']} "
                f"counter={lane['end_sample'].get('counter') if lane['end_sample'].get('available') else 'unavailable'} "
                f"context_switch_proxy_delta={lane.get('context_switch_proxy_delta')} "
                f"wait_ns={end_fields.get('wait_ns')} wait_available={end_fields.get('wait_available')} "
                f"checks={end_fields.get('checks')} acquired={end_fields.get('acquired')} "
                f"business={end_fields.get('business')}"
            )
        else:
            lines.append(
                f"event=worker_end lane={lane['lane']} pid={lane['pid']} tid={lane['tid']} "
                "monotonic_ns=unavailable counter=unavailable"
            )
    for error in summary["errors"]:
        lines.append(f"event=unavailable reason={error}")
    log_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path, summary


def _run_heavy_admission_case40(exe: Path, run: Path, source: Path, samples: Path,
                               log: Path) -> None:
    """Run case40 through the existing owned Viewer startup and WM_CLOSE cleanup."""
    pdh = None
    process = None
    pdh_evidence = None
    pdh_status = "UNAVAILABLE"
    initial_images = {
        path.resolve() for path in run.rglob("*")
        if path.is_file() and path.suffix.casefold() in (".jpg", ".jpeg", ".webp")
    }
    try:
        with viewer(exe, source, forbid_modal=True) as (process, hwnd):
            wait_for(process, log, "[VIEWPORT_READY]", timeout=30)
            webp = run / "admission.webp"
            compare_source = run / "compare-source.jpg"
            if not webp.is_file() or not compare_source.is_file():
                raise AssertionError("generated WebP or real Compare pane input is missing")
            original_bytes = (samples / "fruits.jpg").read_bytes()
            if source.read_bytes() != original_bytes:
                raise AssertionError("case40 source is not the byte-identical default fruits.jpg copy")

            pdh = _HeavyAdmissionPdhSampler(process, log)
            pdh.start()
            result = gui.ULONG_PTR()
            phase0_started = time.monotonic()
            sent = gui.user32.SendMessageTimeoutW(
                hwnd, CONTROLLED_TEST_MESSAGE, 40, 0,
                gui.SMTO_ABORTIFHUNG, 180000, ctypes.byref(result))
            phase0_text = _wait_for_log_line(
                process, log, "HEAVY_ADMISSION_TEST phase=0 PASS",
                lambda line: "[HEAVY_ADMISSION_TEST]" in line and
                "phase=0" in line and "PASS" in line, timeout=5)
            phase0_pass = [line for line in phase0_text.splitlines()
                           if "[HEAVY_ADMISSION_TEST]" in line and
                           "PASS" in line and "phase=0" in line]
            if not sent or result.value != 0 or not phase0_pass:
                raise AssertionError(
                    f"case40 phase0 production admission test failed result={result.value}: "
                    + _read_log(log)[-6000:])
            phase0_rows = _heavy_admission_measure_rows(phase0_text)
            phase0_begins = {
                str(row["fields"].get("lane")) for row in phase0_rows
                if row["fields"].get("event", "").casefold() == "begin"
            }
            phase0_ends = {
                str(row["fields"].get("lane")) for row in phase0_rows
                if row["fields"].get("event", "").casefold() in ("end", "settled")
            }
            if phase0_begins != HEAVY_ADMISSION_PHASE0_LANES or \
                    phase0_ends != HEAVY_ADMISSION_PHASE0_LANES:
                raise AssertionError(
                    "case40 phase0 must complete all six cancellable production callers; "
                    f"begin={sorted(phase0_begins)} end={sorted(phase0_ends)}\n"
                    + "\n".join(row["line"] for row in phase0_rows[-24:]))
            phase0_end_fields = [row["fields"] for row in phase0_rows
                                 if row["fields"].get("event", "").casefold() in ("end", "settled")]
            for lane_name in HEAVY_ADMISSION_PHASE0_LANES:
                lane_rows = [fields for fields in phase0_end_fields
                             if fields.get("lane") == lane_name]
                if not any(fields.get("wait_available") == "1" for fields in lane_rows):
                    raise AssertionError(
                        f"case40 phase0 lane {lane_name} has no wait measurement evidence")
            for contended_lane in ("RecipePreview", "RecipeSave"):
                if not any(
                        fields.get("wait_available") == "1" and
                        (_field_int(fields, "wait_ns") or 0) >= 300_000_000
                        for fields in phase0_end_fields
                        if fields.get("lane") == contended_lane):
                    raise AssertionError(
                        f"case40 phase0 {contended_lane} did not sustain the expected 300ms admission wait")
            print(
                f"PASS case=40 phase=0 six production callers; "
                f"lanes={','.join(sorted(phase0_ends))} "
                f"elapsed={time.monotonic()-phase0_started:.3f}s")

            phase1_result = gui.ULONG_PTR()
            if not gui.user32.SendMessageTimeoutW(
                    hwnd, CONTROLLED_TEST_MESSAGE, 40, 1,
                    gui.SMTO_ABORTIFHUNG, 30000, ctypes.byref(phase1_result)):
                raise AssertionError("case40 phase1 WebP cancellation arm timed out")
            if phase1_result.value != 0:
                raise AssertionError(f"case40 phase1 arm failed result={phase1_result.value}")
            armed_text = _wait_for_log_line(
                process, log, "WebP phase=1 armed=1",
                lambda line: "[HEAVY_ADMISSION_TEST]" in line and
                "phase=1 armed=1" in line, timeout=15)
            print("PASS case=40 phase=1 armed WebP admission wait; allowing normal Viewer WM_CLOSE")
    finally:
        # viewer.__exit__ performs the ordinary WM_CLOSE and waits for this
        # process. This boundary is captured only after that owned cleanup.
        if pdh is not None:
            pdh.mark_event("phase1_wm_close_end")
            pdh.stop()
            pdh_evidence, pdh_summary = _write_heavy_admission_pdh_evidence(run, pdh)
            pdh_status = str(pdh_summary["measurement_status"])
            print(
                f"INFO case=40 pdh={pdh_status} "
                f"evidence={pdh_evidence}")

    if process is None:
        raise AssertionError("case40 controlled Viewer was not created")
    text = _read_log(log)
    if process.returncode != 0:
        raise AssertionError(f"case40 Viewer normal close returned {process.returncode}: {text[-6000:]}")
    final_lines = [line for line in text.splitlines()
                   if "[HEAVY_ADMISSION_TEST]" in line and
                   "phase=1" in line and
                   ("cancelled=1" in line or "canceled=1" in line)]
    if not final_lines or "output_created=0" not in final_lines[-1]:
        raise AssertionError(
            "case40 phase1 did not report final cancellation with no output: "
            + "\n".join(line for line in text.splitlines()
                       if "HEAVY_ADMISSION_TEST" in line)[-20:])
    webp = run / "admission.webp"
    if (not webp.is_file() or source.read_bytes() != (samples / "fruits.jpg").read_bytes() or
            (run / "compare-source.jpg").read_bytes() !=
            (samples / "aloeL.jpg").read_bytes()):
        raise AssertionError("case40 close changed an input or removed the generated WebP")
    final_images = {
        path.resolve() for path in run.rglob("*")
        if path.is_file() and path.suffix.casefold() in (".jpg", ".jpeg", ".webp")
    }
    new_jpeg_outputs = {
        path for path in final_images - initial_images
        if path.suffix.casefold() in (".jpg", ".jpeg")
    }
    if new_jpeg_outputs:
        raise AssertionError(
            "case40 produced JPEG output despite cancellation/no-output assertion: "
            + ", ".join(str(path.relative_to(run.resolve())) for path in sorted(new_jpeg_outputs)))
    rows = _heavy_admission_measure_rows(text)
    phase1_begins = {
        str(row["fields"].get("lane")) for row in rows
        if row["fields"].get("event", "").casefold() == "begin"
    }
    phase1_ends = {
        str(row["fields"].get("lane")) for row in rows
        if row["fields"].get("event", "").casefold() in ("end", "settled")
    }
    if not HEAVY_ADMISSION_PHASE1_LANES.issubset(phase1_begins) or \
            not HEAVY_ADMISSION_PHASE1_LANES.issubset(phase1_ends):
        raise AssertionError(
            "case40 phase1 did not record WebpPrepare begin/end worker evidence: "
            f"begin={sorted(phase1_begins)} end={sorted(phase1_ends)}")
    webp_end_rows = [row["fields"] for row in rows
                     if row["fields"].get("lane") == "WebpPrepare" and
                     row["fields"].get("event", "").casefold() == "end"]
    if not webp_end_rows or not any(
            fields.get("wait_available") == "1" and
            fields.get("acquired") == "0" and
            fields.get("business") == "0"
            for fields in webp_end_rows):
        raise AssertionError(
            "case40 WebpPrepare did not end from an observed wait before acquisition/business: "
            + "\n".join(row["line"] for row in rows
                       if row["fields"].get("lane") == "WebpPrepare"))
    if pdh_evidence is None:
        raise AssertionError("case40 PDH evidence was not written")
    print(
        f"PASS case=40 phase=1 normal WM_CLOSE cancelled WebP admission; exit=0 "
        f"output_created=0 lanes={','.join(sorted(phase1_ends))} "
        f"pdh={pdh_status} evidence={pdh_evidence}")
    print(f"PASS test-created Viewer exited; artifacts={run}")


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
        39: "RASTER_PREVIEW_TEST",
        40: "HEAVY_ADMISSION_TEST",
        41: "SESSION_ROTATION_TEST",
        44: "RETAINED_COMPLETION_TEST",
        45: "ADVANCED_COMPLETION_TEST",
        49: "COMPARE_NATIVE_UPLOAD_TEST",
        50: "WATCHDOG_SHUTDOWN_TEST",
    }
    structured_case = case in (18, 19, 20, 21, 25, 37)
    if case not in tags and not structured_case:
        print(f"NOT RUN case={case} reason=supported cases are 8-14, 18-35, 37-41, 44-45, 49-50")
        return 2
    if args.sample is not None and case not in (13, 14, 18, 19, 20, 21, 25, 26, 27, 28, 30, 31, 32, 37, 39, 41, 49):
        print(f"NOT RUN case={case} reason=an explicit sample is unsupported for this case")
        return 2
    sample_path = Path(args.sample).expanduser().resolve() if args.sample is not None else None
    if case == 49 and sample_path is None:
        print("NOT RUN case=49 reason=a real RGB JPEG of at least 12 megapixels is required")
        return 3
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
    elif case == 44:
        fixture_sources = {"fruits.jpg": "fruits.jpg", "paired.jpg": "aloeL.jpg"}
        fixtures = ("fruits.jpg",)
    elif case == 49:
        fixture_sources = {"fruits.jpg": "fruits.jpg", "paired.jpg": str(sample_path)}
        fixtures = ("fruits.jpg",)
    elif case == 45:
        fixture_sources = {"model.fbx": str(project / "tools/test_assets/model_stream_fixture.fbx")}
        fixtures = ("model.fbx",)
    elif case == 40:
        fixture_sources = {
            "fruits.jpg": "fruits.jpg",
            "compare-source.jpg": "aloeL.jpg",
        }
        fixtures = ("fruits.jpg",)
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

    if case == 41 and sample_path is not None:
        fixtures = (f"rotation{sample_path.suffix.lower()}",)
        fixture_sources = {fixtures[0]: str(sample_path)}
    elif case in (30, 31) or (case == 39 and sample_path is not None):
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
            if case == 40:
                from PIL import Image

                admission = run / "admission.webp"
                with Image.open(source) as image:
                    image.load()
                    image.save(admission, format="WEBP", quality=90, method=4)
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
            if case == 40:
                provenance_lines.append(f"admission.webp <- generated from {source}")
            if raw_source:
                provenance_lines.append(f"alias.ARW <- {raw_source}")
            if handoff_sample:
                provenance_lines.append(f"fruits.jpg, foldback.jpg <- {handoff_sample}")
        (run / "provenance.txt").write_text("\n".join(provenance_lines) + "\n", encoding="utf-8")
        (run / "settings.ini").write_text(
            "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n" +
            ("ToolbarAutoHideEnabled=0\nToolbarShowOnStartup=1\n" if case == 22 else "") +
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
        if case == 45:
            os.environ["QIEWER_TEST_FAIL_ADVANCED_ADMISSION"] = "1"
        if case in (40, 44, 45):
            temp_root = run / "temp"
            temp_root.mkdir()
            os.environ["TEMP"] = str(temp_root)
            os.environ["TMP"] = str(temp_root)
        else:
            os.environ["TEMP"] = str(run)
            os.environ["TMP"] = str(run)
        log = run / "Logs/Qiewer.log"
        if case == 40:
            _run_heavy_admission_case40(exe, run, source, samples, log)
            continue
        if case == 50:
            with viewer(exe, source) as (process, hwnd):
                time.sleep(2)
                result = _send_controlled_message(hwnd, case, timeout_ms=15_000)
                if not result["sent"] or result["return_code"] != 0:
                    raise AssertionError(f"case 50 arm result={result}: " + _read_log(log)[-5000:])
                wait_for(process, log, "[WATCHDOG_SHUTDOWN_TEST]", timeout=5)
            text = _read_log(log)
            if "watchdog waiting up to 45s for an atomic file commit to reach a safe boundary" not in text:
                raise AssertionError("case 50 did not observe watchdog commit wait:\n" + text[-5000:])
            match = re.search(
                r"atomic file commit exceeded the 45s shutdown safety budget; snapshotHandles=(\d+)",
                text,
            )
            if not match or int(match.group(1)) < 5:
                raise AssertionError("case 50 did not observe snapshot handle cancel (>=5):\n" + text[-5000:])
            print(f"PASS case=50 watchdog snapshot cancel interleaved with destructor join/clear; snapshotHandles={match.group(1)}")
            continue
        commit_event = None
        if case == 24:
            gui.kernel32.CreateEventW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR]
            gui.kernel32.CreateEventW.restype = wintypes.HANDLE
            name = f"Local\\QiewerPr67SlowCommit-{os.getpid()}-{time.monotonic_ns()}"
            commit_event = gui.kernel32.CreateEventW(None, True, False, name)
            if not commit_event: raise ctypes.WinError()
            os.environ["QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_EVENT"] = name
            os.environ["QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_DELAY_MS"] = "65000"
        # These automatic regression cases own their prompt choices via
        # controlled callbacks; an actual native modal is a test failure.
        # Other cases may deliberately exercise native dialogs (e.g. case 11).
        with viewer(exe, source, forbid_modal=case in (10, 34, 41, 44, 45)) as (process, hwnd):
            if case == 10:
                # This test reads currentImage_ and exercises its thumbnail/cache
                # owner. Wait for the source-matched raster and presentation bitmap
                # via the existing read-only Viewer observation, not startup metrics.
                _wait_for_current_raster_ready(process, hwnd, log, timeout=30.0)
            else:
                time.sleep(2)
            if case in (44, 45):
                result = _send_controlled_message(hwnd, case, timeout_ms=40_000)
                if not result["sent"] or result["return_code"] != 0:
                    raise AssertionError(f"case {case} result={result}: " + _read_log(log)[-5000:])
                text = wait_for(process, log, f"[{tags[case]}]", timeout=5)
                print(next(line for line in text.splitlines() if f"[{tags[case]}]" in line and " PASS " in line))
                continue
            if case == 22:
                import test_pr66_settings_gui as ui
                foreground, _ = ui.request_owned_foreground(hwnd, process.pid)
                if not foreground:
                    raise AssertionError("Split paint fixture could not verify its owned foreground window")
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
            message_timeout_ms = 60000 if case in (11, 12, 13, 14, 22, 23, 26, 30, 41) else 30000
            if case == 39:
                message_timeout_ms = 180000

            def execute():
                if not gui.user32.SendMessageTimeoutW(
                        hwnd, CONTROLLED_TEST_MESSAGE, case, 0,
                        gui.SMTO_ABORTIFHUNG, message_timeout_ms, ctypes.byref(result)):
                    raise AssertionError(
                        f"production case {case} exceeded {message_timeout_ms} milliseconds")

            tag = tags[case]
            raster_summary_path = None
            raster_summary = None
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
            elif case == 39:
                # Case39 is the only production path that owns a bounded,
                # low-frequency private-byte sample. Stop/join it before writing the peak so
                # the JSON cannot race its final sample.
                sampler_state = None
                try:
                    with _raster_private_bytes_sampler(process) as sampled:
                        sampler_state = sampled
                        execute()
                        text = wait_for(process, log, "COMPLETE failures=", timeout=5)
                finally:
                    if sampler_state is not None:
                        raster_summary_path, raster_summary = _write_raster_performance_summary(
                            run, log, sampler_state)
            else:
                execute()
            if case != 39:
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
            if case == 39:
                measurement_status = raster_summary["measurement_status"] if raster_summary else "NOT_MEASURED"
                print(
                    f"PASS case=39 real_sample={tested_sample} "
                    f"performance_summary={raster_summary_path} "
                    f"measurement={measurement_status} "
                    f"elapsed={time.monotonic() - started:.3f}s")
            else:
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
