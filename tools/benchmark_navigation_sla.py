#!/usr/bin/env python3
"""Measure Qiewer navigation first-frame behavior on a real Windows corpus.

The original wait-for-ACK mode is kept for the existing interactive runner.
Passing ``--interval-ms`` selects a producer-style schedule: key presses are
posted at fixed monotonic-clock deadlines without waiting for image readiness.
The fixed mode is measurement evidence only and does not replace manual visual
acceptance.
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import re
import subprocess
import time
from typing import Any, Iterable

from benchmark_direct_ab import (
    graceful_shutdown,
    has_target_source_decode,
    has_viewport_ready,
    lines_for_pid,
    log_size,
    parse_perf_summary,
    read_log_delta,
)


PROJECT_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_WAIT_STEPS = 12
DEFAULT_FIXED_DIRECTIONS = ("forward", "reverse", "forward-repeat")
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
VK_LEFT = 0x25
VK_RIGHT = 0x27
WM_APP = 0x8000
STARTUP_SERIAL_QUERY_MESSAGE = WM_APP + 77
STARTUP_SERIAL_QUERY_WPARAM = 17
STARTUP_SERIAL_QUERY_TIMEOUT_MS = 2000
STARTUP_SERIAL_QUERY_REJECTED_VALUE = (1 << 64) - 1
SMTO_BLOCK = 0x0001
SMTO_ABORTIFHUNG = 0x0002
MPO_STATUS = "excluded-from-folder-browse"

TARGET_STAGES = (
    "navigation_visual_ack",
    "navigation_first_target",
    "navigation_viewport_ready",
    "navigation_display_latency",
)
ELAPSED_RE = re.compile(r"elapsedMs=(\d+(?:\.\d+)?)", re.IGNORECASE)
TAG_RE = re.compile(r"\[(?P<tag>[A-Za-z0-9_]+)\]")
# Values are terminated by the next key=value field.  This also preserves
# unquoted Windows paths containing spaces, which the diagnostic logger emits.
FIELD_RE = re.compile(
    r"(?P<key>[A-Za-z_][A-Za-z0-9_]*)=(?P<value>\"(?:[^\"\\]|\\.)*\"|.*?)"
    r"(?=\s+[A-Za-z_][A-Za-z0-9_]*=|$)"
)
NAVIGATION_TAGS = {
    "NAV_INPUT",
    "NAV_INPUT_ACK",
    "NAV_REQUEST",
    "NAV_UI_CALL",
    "NAV_TARGET_ACCEPTED",
    "NAV_COMMIT",
    "NAV_VISUAL_ACK",
    "NAV_TARGET_VISUAL_ACK",
    "NAV_FIRST_PRESENT",
    "NAV_PRESENT",
    "NAV_PAINT",
    "VIEWPORT_READY",
    "NAV_CACHE",
    "TASK_LIFECYCLE",
    "FOREGROUND_DECODE_RESULT",
    "SOURCE_DECODE",
    "SOURCE_DECODE_DONE",
    "DECODE_ROUTE",
    "RAW_FG",
    "UPGRADE",
    "NATIVE_BEGIN",
    "NATIVE_COMMIT",
}
DECODE_TAGS = {"SOURCE_DECODE", "SOURCE_DECODE_DONE", "DECODE_ROUTE", "RAW_FG"}
DECODE_TAGS.add("FOREGROUND_DECODE_RESULT")
COMMIT_TAGS = {"UPGRADE", "NATIVE_COMMIT"}
WNDPROC_STAGE = "wndproc"
GENERATION_PATH_BINDING_TAGS = {"TASK_LIFECYCLE", "FOREGROUND_DECODE_RESULT"}


if os.name == "nt":
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    UINT_PTR64 = ctypes.c_uint64
    LONG_PTR64 = ctypes.c_int64
    ULONG_PTR64 = ctypes.c_uint64
    LRESULT64 = ctypes.c_int64
    EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = (EnumWindowsProc, wintypes.LPARAM)
    user32.EnumWindows.restype = wintypes.BOOL
    user32.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    user32.GetWindowThreadProcessId.restype = wintypes.DWORD
    user32.IsWindowVisible.argtypes = (wintypes.HWND,)
    user32.IsWindowVisible.restype = wintypes.BOOL
    user32.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    user32.PostMessageW.restype = wintypes.BOOL
    user32.SendMessageTimeoutW.argtypes = (
        wintypes.HWND,
        wintypes.UINT,
        UINT_PTR64,
        LONG_PTR64,
        wintypes.UINT,
        wintypes.UINT,
        ctypes.POINTER(ULONG_PTR64),
    )
    user32.SendMessageTimeoutW.restype = LRESULT64
    kernel32.QueryPerformanceCounter.argtypes = (ctypes.POINTER(ctypes.c_longlong),)
    kernel32.QueryPerformanceCounter.restype = wintypes.BOOL
    kernel32.QueryPerformanceFrequency.argtypes = (ctypes.POINTER(ctypes.c_longlong),)
    kernel32.QueryPerformanceFrequency.restype = wintypes.BOOL
else:  # pragma: no cover - exercised only by the Windows measurement runner.
    user32 = None
    kernel32 = None
    EnumWindowsProc = None
    UINT_PTR64 = ctypes.c_uint64
    LONG_PTR64 = ctypes.c_int64
    ULONG_PTR64 = ctypes.c_uint64
    LRESULT64 = ctypes.c_int64


def _qpc_frequency() -> int:
    if os.name == "nt":
        value = ctypes.c_longlong()
        if not kernel32.QueryPerformanceFrequency(ctypes.byref(value)):
            raise OSError(ctypes.get_last_error(), "QueryPerformanceFrequency failed")
        return int(value.value)
    return 1_000_000_000


QPC_FREQUENCY = _qpc_frequency()


def qpc_now() -> int:
    """Return raw QPC ticks; Python's fallback uses nanoseconds for offline tests."""
    if os.name == "nt":
        value = ctypes.c_longlong()
        if not kernel32.QueryPerformanceCounter(ctypes.byref(value)):
            raise OSError(ctypes.get_last_error(), "QueryPerformanceCounter failed")
        return int(value.value)
    return time.perf_counter_ns()


def qpc_ms(value: int | None) -> float | None:
    if value is None:
        return None
    return round(float(value) * 1000.0 / QPC_FREQUENCY, 6)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, help="Qiewer.exe to benchmark")
    parser.add_argument("--start-image", type=Path,
                        help="Initial image opened by Qiewer")
    parser.add_argument("--steps", type=int, default=None)
    parser.add_argument(
        "--interval-ms", type=float, default=None,
        help="Fixed monotonic producer interval. Omit to keep the legacy wait mode.")
    parser.add_argument(
        "--directions", default=None,
        help="Comma-separated fixed schedule: forward, reverse, forward-repeat, turnaround")
    parser.add_argument(
        "--manifest", type=Path,
        help="JSON report/list or newline path list used for the complete denominator")
    parser.add_argument(
        "--corpus-root", type=Path,
        help="Root used to resolve relative names from a JSON report or path list")
    parser.add_argument(
        "--controlled-root", "--root", dest="controlled_root", type=Path,
        help="Project-local root for fixed-mode settings, logs, TEMP/TMP and report")
    parser.add_argument("--ready-timeout", type=float, default=30.0)
    parser.add_argument("--step-timeout", type=float, default=4.0)
    parser.add_argument(
        "--drain-seconds", type=float, default=4.0,
        help="Fixed-mode observation time after the last independent input")
    parser.add_argument("--close-timeout", type=float, default=12.0)
    parser.add_argument("--settle-seconds", type=float, default=3.0)
    parser.add_argument("--log", type=Path,
                        help="Legacy log path; fixed mode defaults to controlled-root/run/Logs")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--self-test", action="store_true", help=argparse.SUPPRESS)
    return parser.parse_args()


def find_window(pid: int) -> int | None:
    if os.name != "nt":
        return None
    result: int | None = None

    @EnumWindowsProc
    def callback(hwnd: int, _lparam: int) -> bool:
        nonlocal result
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            result = int(hwnd)
            return False
        return True

    user32.EnumWindows(callback, 0)
    return result


def wait_for_window(pid: int, deadline: float) -> int | None:
    while time.perf_counter() < deadline:
        hwnd = find_window(pid)
        if hwnd:
            return hwnd
        time.sleep(0.05)
    return None


def query_startup_serial(
    hwnd: int,
    pid: int,
    *,
    sender: Any | None = None,
    qpc_reader: Any | None = None,
) -> dict[str, Any]:
    """Read the controlled test host's navigation serial exactly once.

    The controlled GUI test handles ``WM_APP + 77`` with ``wParam=17`` as a
    read-only observation.  The explicit 64-bit ctypes signature is kept
    independent from the key-posting path so a failed query cannot be
    mistaken for a successful serial read.
    """
    if qpc_reader is None:
        qpc_reader = qpc_now
    observation: dict[str, Any] = {
        "value": None,
        "qpc_before": None,
        "qpc_after": None,
        "query_succeeded": False,
        "transport": "SendMessageTimeoutW",
        "pid": int(pid),
        "hwnd": int(hwnd),
        "message": STARTUP_SERIAL_QUERY_MESSAGE,
        "wparam": STARTUP_SERIAL_QUERY_WPARAM,
        "lparam": 0,
        "timeout_ms": STARTUP_SERIAL_QUERY_TIMEOUT_MS,
        "flags": SMTO_BLOCK | SMTO_ABORTIFHUNG,
        "last_error": None,
        "reason": None,
    }
    if sender is None:
        if os.name != "nt" or user32 is None:
            observation["reason"] = "win32-unavailable"
            return observation
        sender = user32.SendMessageTimeoutW

    result = ULONG_PTR64(0)
    try:
        observation["qpc_before"] = int(qpc_reader())
        return_value = sender(
            wintypes.HWND(hwnd),
            wintypes.UINT(STARTUP_SERIAL_QUERY_MESSAGE),
            UINT_PTR64(STARTUP_SERIAL_QUERY_WPARAM),
            LONG_PTR64(0),
            wintypes.UINT(SMTO_BLOCK | SMTO_ABORTIFHUNG),
            wintypes.UINT(STARTUP_SERIAL_QUERY_TIMEOUT_MS),
            ctypes.byref(result),
        )
        observation["qpc_after"] = int(qpc_reader())
        if os.name == "nt":
            observation["last_error"] = ctypes.get_last_error()
        return_value_int = int(getattr(return_value, "value", return_value))
        if return_value_int == 0:
            observation["reason"] = "timeout-or-failed"
            return observation
        value = int(result.value)
        if value == STARTUP_SERIAL_QUERY_REJECTED_VALUE:
            observation["reason"] = "controlled-getter-rejected"
            return observation
        observation["value"] = value
        observation["query_succeeded"] = True
        observation["reason"] = None
        return observation
    except (OSError, TypeError, ValueError) as exc:
        observation["qpc_after"] = int(qpc_reader())
        if os.name == "nt":
            observation["last_error"] = ctypes.get_last_error()
        observation["reason"] = f"exception:{type(exc).__name__}"
        return observation


def _post_key(hwnd: int, key: int, message: int) -> dict[str, Any]:
    start = qpc_now()
    error: int | None = None
    posted = False
    try:
        posted = bool(user32.PostMessageW(hwnd, message, key, 0))
        if not posted:
            error = ctypes.get_last_error()
    except OSError as exc:
        error = int(getattr(exc, "errno", 1) or 1)
    end = qpc_now()
    return {
        "message": message,
        "key": key,
        "posted": posted,
        "error": error,
        "qpc_start": start,
        "qpc_end": end,
    }


def post_tap(hwnd: int, key: int, keyup_delay: float = 0.055) -> dict[str, Any]:
    """Post one independent down/up pair and preserve both raw QPC intervals.

    The legacy wait mode keeps its historical 55ms key-up spacing.  Fixed mode
    passes zero, so the producer never waits for image readiness or a timer
    settle callback between the two messages.
    """
    down = _post_key(hwnd, key, WM_KEYDOWN)
    if keyup_delay > 0.0:
        time.sleep(keyup_delay)
    up = _post_key(hwnd, key, WM_KEYUP)
    return {
        "keydown": down,
        "keyup": up,
        "qpc_start": down["qpc_start"],
        "qpc_end": up["qpc_end"],
        "posted": bool(down["posted"] and up["posted"]),
    }


def tagged_count(lines: list[str], tag: str) -> int:
    needle = f"[{tag}]"
    return sum(needle in line for line in lines)


def target_present_count(lines: list[str]) -> int:
    # This is retained only for the legacy summary.  Fixed mode uses identity-
    # matched events and never treats this pooled count as a target ACK.
    return tagged_count(lines, "NAV_FIRST_PRESENT") + tagged_count(lines, "NAV_PRESENT")


def elapsed_values(lines: list[str], tag: str) -> list[float]:
    out: list[float] = []
    needle = f"[{tag}]"
    for line in lines:
        if needle not in line:
            continue
        match = ELAPSED_RE.search(line)
        if match:
            out.append(float(match.group(1)))
    return out


def _path_key(value: str | Path | None) -> str:
    if value is None:
        return ""
    return os.path.normcase(str(value).replace("/", "\\")).casefold()


def _is_mpo_entry(label: str, status: str | None) -> bool:
    return (status or "").casefold() == MPO_STATUS or Path(label).suffix.casefold() == ".mpo"


def _manifest_items(data: Any) -> list[Any]:
    if isinstance(data, dict):
        items = data.get("files")
        if isinstance(items, dict):
            return [{"file": key, **(value if isinstance(value, dict) else {"status": value})}
                    for key, value in items.items()]
        if isinstance(items, list):
            return items
        if isinstance(data.get("manifest"), list):
            return data["manifest"]
        return []
    if isinstance(data, list):
        return data
    return []


def _resolve_manifest_path(
    raw_path: str,
    base_dir: Path,
    corpus_root: Path | None,
) -> Path:
    candidate = Path(raw_path).expanduser()
    if candidate.is_absolute():
        return candidate.resolve()
    roots = []
    if corpus_root is not None:
        roots.append(corpus_root)
    roots.extend((base_dir, Path.cwd()))
    for root in roots:
        resolved = (root / candidate).resolve()
        if resolved.is_file():
            return resolved
    # Preserve a deterministic expected path even when the sample is absent;
    # the denominator will report manifest_missing instead of dropping it.
    return (roots[0] / candidate if roots else candidate).resolve()


def parse_manifest_data(
    data: Any,
    base_dir: Path,
    corpus_root: Path | None = None,
) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    """Normalize report.json ``files`` or a simple path list without launching Qiewer."""
    entries: list[dict[str, Any]] = []
    excluded: list[dict[str, Any]] = []
    for ordinal, raw in enumerate(_manifest_items(data), start=1):
        if isinstance(raw, str):
            label = raw.strip()
            status = None
        elif isinstance(raw, dict):
            label = str(raw.get("path") or raw.get("file") or raw.get("name") or "").strip()
            status = str(raw.get("status") or "").strip() or None
        else:
            continue
        if not label:
            continue
        resolved = _resolve_manifest_path(label, base_dir, corpus_root)
        record = {
            "manifest_index": ordinal,
            "label": label,
            "path": str(resolved),
            "status": status or "listed",
            "exists": resolved.is_file(),
        }
        if _is_mpo_entry(label, status):
            record["status"] = status or MPO_STATUS
            excluded.append(record)
        else:
            entries.append(record)
    return entries, excluded


def load_manifest(
    manifest_path: Path,
    corpus_root: Path | None = None,
) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    path = manifest_path.expanduser().resolve()
    if not path.is_file():
        raise SystemExit(f"Manifest not found: {path}")
    if path.suffix.casefold() == ".json":
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            raise SystemExit(f"Unable to read manifest JSON {path}: {exc}") from exc
        if corpus_root is None and isinstance(data, dict) and data.get("corpus"):
            corpus_root = Path(str(data["corpus"])).expanduser().resolve()
    else:
        data = [line.strip() for line in path.read_text(encoding="utf-8").splitlines()
                if line.strip() and not line.lstrip().startswith("#")]
    return parse_manifest_data(data, path.parent, corpus_root)


def _canonical_direction(value: str) -> str:
    token = value.strip().casefold().replace("_", "-")
    aliases = {
        "forward": "forward",
        "right": "forward",
        "reverse": "reverse",
        "backward": "reverse",
        "left": "reverse",
        "forward-repeat": "forward-repeat",
        "repeat": "forward-repeat",
        "turnaround": "turnaround",
        "turn-around": "turnaround",
        "foldback": "turnaround",
        "fold-back": "turnaround",
    }
    if token not in aliases:
        raise SystemExit(f"Unknown navigation direction: {value}")
    return aliases[token]


def parse_directions(value: str | None, fixed: bool) -> list[str]:
    if not value:
        return list(DEFAULT_FIXED_DIRECTIONS if fixed else ("legacy",))
    parts = [_canonical_direction(item) for item in value.split(",") if item.strip()]
    if not parts:
        raise SystemExit("--directions must contain at least one direction")
    return parts


def _direction_key(direction: str) -> tuple[int, int]:
    if direction in ("reverse", "turnaround-reverse"):
        return -1, VK_LEFT
    return 1, VK_RIGHT


def build_fixed_schedule(
    entries: list[dict[str, Any]],
    start_image: Path | None,
    steps: int,
    direction_specs: Iterable[str],
) -> list[list[dict[str, Any]]]:
    """Build complete per-direction occurrences, including turnaround's two legs."""
    if steps <= 0:
        raise SystemExit("--steps must be positive")
    start_index = 0
    if entries and start_image is not None:
        wanted = _path_key(start_image)
        found = False
        for index, entry in enumerate(entries):
            if _path_key(entry["path"]) == wanted:
                start_index = index
                found = True
                break
        if not found:
            raise SystemExit("--start-image must be present in --manifest for identity matching")
    groups: list[list[dict[str, Any]]] = []
    current = start_index
    global_index = 0
    for requested in direction_specs:
        legs = (("turnaround-forward", 1), ("turnaround-reverse", -1)) \
            if requested == "turnaround" else ((requested, _direction_key(requested)[0]),)
        for label, sign in legs:
            group: list[dict[str, Any]] = []
            for step in range(1, steps + 1):
                if entries:
                    current = (current + sign) % len(entries)
                    expected = entries[current]
                    expected_path = expected["path"]
                    expected_label = expected["label"]
                else:
                    expected_path = None
                    expected_label = None
                global_index += 1
                group.append({
                    "schedule_index": global_index,
                    "direction": label,
                    "direction_spec": requested,
                    "step": step,
                    "key": VK_RIGHT if sign > 0 else VK_LEFT,
                    "expected_path": expected_path,
                    "expected_label": expected_label,
                })
            groups.append(group)
    return groups


def _field_value(fields: dict[str, str], name: str) -> str | None:
    return fields.get(name.casefold())


def _number(value: str | None) -> int | float | None:
    if value is None:
        return None
    try:
        if value.casefold().startswith("0x"):
            return int(value, 16)
        if re.fullmatch(r"-?\d+", value):
            return int(value)
        return float(value)
    except ValueError:
        return None


def _int_field(event: dict[str, Any], name: str) -> int | None:
    value = _number(_field_value(event["fields"], name))
    return int(value) if isinstance(value, (int, float)) else None


def _float_field(event: dict[str, Any], name: str) -> float | None:
    value = _number(_field_value(event["fields"], name))
    return float(value) if isinstance(value, (int, float)) else None


def _event_path(event: dict[str, Any]) -> str | None:
    return _field_value(event["fields"], "path")


def _event_qpc(event: dict[str, Any]) -> int | None:
    value = _number(_field_value(event["fields"], "qpc"))
    return int(value) if isinstance(value, (int, float)) else None


def parse_navigation_events(lines: Iterable[str]) -> list[dict[str, Any]]:
    """Parse navigation/decode events, retaining fields for strict identity joins."""
    events: list[dict[str, Any]] = []
    for order, line in enumerate(lines):
        tag_match = TAG_RE.search(line)
        if not tag_match:
            continue
        tag = tag_match.group("tag").upper()
        if tag not in NAVIGATION_TAGS:
            continue
        fields: dict[str, str] = {}
        payload = line[tag_match.end():]
        # The logger adds ``[pid=...][tid=...]`` between the event tag and
        # key/value fields.  Remove those bracketed metadata blocks first so
        # pid/tid cannot swallow the first real field.
        while payload.lstrip().startswith("["):
            payload = payload.lstrip()
            closing = payload.find("]")
            if closing < 0:
                break
            payload = payload[closing + 1:]
        for match in FIELD_RE.finditer(payload):
            value = match.group("value").strip()
            if len(value) >= 2 and value[0] == value[-1] == '"':
                value = value[1:-1]
            fields[match.group("key").casefold()] = value
        events.append({"order": order, "tag": tag, "fields": fields, "line": line})
    return events


def _event_source(event: dict[str, Any]) -> str:
    return (_field_value(event["fields"], "source") or "").casefold()


def _event_matches_path(event: dict[str, Any], expected: str | None) -> bool:
    actual = _event_path(event)
    return not actual or not expected or _path_key(actual) == _path_key(expected)


def _build_request_generation_map(
    events: Iterable[dict[str, Any]],
) -> dict[int, dict[str, dict[str, Any]]]:
    """Index every real NAV_REQUEST generation by serial and requested path.

    A single navigation serial can emit more than one request when a fallback
    or handoff advances the generation.  Keeping the complete set here is
    what lets later evidence accept a legitimate replacement generation while
    rejecting a stale event from the same path.
    """
    result: dict[int, dict[str, dict[str, Any]]] = {}
    for event in events:
        if event["tag"] != "NAV_REQUEST":
            continue
        serial = _int_field(event, "serial")
        generation = _int_field(event, "generation")
        path = _event_path(event)
        if serial is None or generation is None or not path:
            continue
        path_key = _path_key(path)
        identity = result.setdefault(serial, {}).setdefault(
            path_key,
            {"path": path, "generations": set()},
        )
        identity["generations"].add(generation)
    return result


def _bind_generation_path_to_serial(
    event: dict[str, Any],
    request_generations: dict[int, dict[str, dict[str, Any]]],
) -> tuple[int | None, str | None]:
    """Bind an allowed no-serial event through the unique request identity.

    ``ImageLoadRuntime`` owns generation globally.  Therefore a no-serial
    worker event is safe to bind only when the generation has one requested
    path and that generation/path pair belongs to one serial.  Repeated
    requests for the same serial are harmless; a second serial or a second
    path makes the binding ambiguous and is rejected.
    """
    generation = _int_field(event, "generation")
    if generation is None:
        return None, "generation_missing"
    path = _event_path(event)
    if not path:
        return None, "path_missing"
    path_key = _path_key(path)
    generation_paths: set[str] = set()
    matching_serials: set[int] = set()
    for serial, paths in request_generations.items():
        for requested_path, identity in paths.items():
            if generation not in identity["generations"]:
                continue
            generation_paths.add(requested_path)
            if requested_path == path_key:
                matching_serials.add(serial)
    if len(generation_paths) != 1:
        return None, "generation_path_ambiguous"
    if not matching_serials:
        return None, "path_not_in_nav_request"
    if len(matching_serials) != 1:
        return None, "generation_path_ambiguous"
    return next(iter(matching_serials)), None


def _request_generation_reason(
    event: dict[str, Any],
    record: dict[str, Any],
    request_generations: dict[int, dict[str, dict[str, Any]]],
) -> str | None:
    """Return an identity failure reason, or None for a strict match.

    Identity is deliberately anchored to the app's serial + real
    ``NAV_REQUEST`` records.  There is no path-only, unique-path, or QPC
    window fallback because those can attach a late result to the wrong
    occurrence when the UI is backlogged.
    """
    serial = _int_field(event, "serial")
    if serial is None:
        return "generation_missing_serial"
    paths = request_generations.get(serial)
    if not paths:
        return "serial_without_nav_request"
    generation = _int_field(event, "generation")
    if generation is None:
        return "generation_missing"
    expected_path = record.get("expected_path")
    event_path = _event_path(event)
    if event_path and expected_path and _path_key(event_path) != _path_key(expected_path):
        return "wrong_target_path"
    path_key = _path_key(event_path or expected_path)
    if not path_key:
        return "request_path_missing"
    identity = paths.get(path_key)
    if identity is None:
        return "path_not_in_nav_request"
    if generation not in identity["generations"]:
        return "generation_mismatch"
    return None


def _event_record_match(
    event: dict[str, Any],
    serial_map: dict[int, dict[str, Any]],
    request_generations: dict[int, dict[str, dict[str, Any]]],
) -> tuple[dict[str, Any] | None, str | None]:
    """Find an event's serial record and separately report identity failure."""
    serial = _int_field(event, "serial")
    if serial is None:
        if event["tag"] in GENERATION_PATH_BINDING_TAGS:
            bound_serial, reason = _bind_generation_path_to_serial(
                event,
                request_generations,
            )
            if reason is not None:
                return None, reason
            record = serial_map.get(bound_serial) if bound_serial is not None else None
            if record is None:
                return None, "unknown_serial"
            event_path = _event_path(event)
            expected_path = record.get("expected_path")
            if (event_path and expected_path and
                    _path_key(event_path) != _path_key(expected_path)):
                return record, "wrong_target_path"
            return record, None
        return None, "generation_missing_serial"
    record = serial_map.get(serial)
    if record is None:
        return None, "unknown_serial"
    reason = _request_generation_reason(event, record, request_generations)
    return record, reason


def _record_for_event(
    records: list[dict[str, Any]],
    event: dict[str, Any],
    serial_map: dict[int, dict[str, Any]],
    request_generations: dict[int, dict[str, dict[str, Any]]] | None = None,
) -> dict[str, Any] | None:
    del records  # Kept in the signature for the existing offline callers.
    if request_generations is None:
        request_generations = {}
    record, reason = _event_record_match(event, serial_map, request_generations)
    return record if reason is None else None


def _new_measurement_record(plan: dict[str, Any], interval_ms: float) -> dict[str, Any]:
    return {
        **plan,
        "interval_ms": interval_ms,
        "expected_exists": bool(plan.get("expected_path") and Path(plan["expected_path"]).is_file()),
        "due_qpc": None,
        "keydown_qpc_start": None,
        "keydown_qpc_end": None,
        "keyup_qpc_start": None,
        "keyup_qpc_end": None,
        "send_error": None,
        "ui_call_keydown_qpc": None,
        "ui_call_keydown_end_qpc": None,
        "ui_call_keydown_duration_ms": None,
        "ui_call_keyup_qpc": None,
        "ui_call_keyup_end_qpc": None,
        "ui_call_keyup_duration_ms": None,
        "ui_call_keydown_order": None,
        "ui_call_keydown_end_order": None,
        "ui_call_keyup_order": None,
        "ui_call_keyup_end_order": None,
        "ui_call_serial_before": None,
        "ui_call_generation_before": None,
        "ui_call_missing": False,
        "accepted": False,
        "accepted_qpc": None,
        "accepted_elapsed_ms": None,
        "serial": None,
        "accepted_path": None,
        "accepted_generation": None,
        "request_generations": [],
        "ack_association_basis": None,
        "ticket": None,
        "visual_ack_observed": False,
        "target_ack_observed": False,
        "target_enddraw_ack_observed": False,
        "first_present_observed": False,
        "previewcore_completion_observed": False,
        "fit_ready_observed": False,
        "native_commit_observed": False,
        "visual_ack_qpc": None,
        "target_ack_qpc": None,
        "target_elapsed_ms": None,
        "first_present_qpc": None,
        "previewcore_completion_qpc": None,
        "fit_ready_qpc": None,
        "native_commit_qpc": None,
        "visual_ack_source": None,
        "target_ack_source": None,
        "cache_hit": None,
        "decode_events": [],
        "failure_classes": [],
        "failure_class": None,
        "wrong_target_observed": False,
        "wrong_target_path": None,
        "identity_issue_classes": [],
        "identity_issues": [],
        "identity_bindings": [],
        "path_decode_diagnostic_observed": False,
        "status": "input_not_accepted",
        "target_enddraw_ack_within_interval": False,
    }


def _reset_correlation_fields(record: dict[str, Any]) -> None:
    """Clear derived join/evidence fields before an offline re-correlation.

    Sender JSON can already contain the result of an earlier correlation.  A
    later log must not inherit an old ACK, decode result, or status when the
    strict join rejects that occurrence.  Producer timing and plan fields are
    deliberately left untouched.
    """
    defaults: dict[str, Any] = {
        "ui_call_keydown_qpc": None,
        "ui_call_keydown_end_qpc": None,
        "ui_call_keydown_duration_ms": None,
        "ui_call_keyup_qpc": None,
        "ui_call_keyup_end_qpc": None,
        "ui_call_keyup_duration_ms": None,
        "ui_call_keydown_order": None,
        "ui_call_keydown_end_order": None,
        "ui_call_keyup_order": None,
        "ui_call_keyup_end_order": None,
        "ui_call_serial_before": None,
        "ui_call_generation_before": None,
        "ui_call_missing": False,
        "accepted": False,
        "accepted_qpc": None,
        "accepted_elapsed_ms": None,
        "serial": None,
        "accepted_path": None,
        "accepted_generation": None,
        "accepted_direction": None,
        "request_generations": [],
        "ack_association_basis": None,
        "input_path": None,
        "ticket": None,
        "visual_ack_observed": False,
        "target_ack_observed": False,
        "target_enddraw_ack_observed": False,
        "first_present_observed": False,
        "previewcore_completion_observed": False,
        "fit_ready_observed": False,
        "native_commit_observed": False,
        "visual_ack_qpc": None,
        "target_ack_qpc": None,
        "target_elapsed_ms": None,
        "first_present_qpc": None,
        "previewcore_completion_qpc": None,
        "fit_ready_qpc": None,
        "native_commit_qpc": None,
        "visual_ack_source": None,
        "target_ack_source": None,
        "cache_hit": None,
        "decode_events": [],
        "failure_classes": [],
        "failure_class": None,
        "wrong_target_observed": False,
        "wrong_target_path": None,
        "identity_issue_classes": [],
        "identity_issues": [],
        "identity_bindings": [],
        "path_decode_diagnostic_observed": False,
        "status": "input_not_accepted",
        "target_latency_ms": None,
        "target_enddraw_ack_within_interval": False,
        "send_to_accept_ms": None,
    }
    record.update(defaults)


def _direction_event_matches(event: dict[str, Any], key: int) -> bool:
    value = (_field_value(event["fields"], "direction") or "").casefold()
    if value in {"right", "forward", "1", "+1"}:
        return key == VK_RIGHT
    if value in {"left", "reverse", "-1"}:
        return key == VK_LEFT
    return True


def _decode_failure(event: dict[str, Any]) -> str | None:
    hr_value = _number(_field_value(event["fields"], "hr"))
    hr = int(hr_value) if isinstance(hr_value, (int, float)) else None
    cancelled = (_field_value(event["fields"], "cancelled") or "").casefold() in {"1", "true"}
    timeout = (_field_value(event["fields"], "timeout") or "").casefold() in {"1", "true"}
    if timeout:
        return "decode_timeout"
    if cancelled or hr == -2147023673 or (isinstance(hr, int) and (hr & 0xFFFFFFFF) == 0x800704C7):
        return "decode_cancelled"
    if isinstance(hr, int) and (hr & 0xFFFFFFFF) == 0xC00D5212:
        return "codec_unavailable"
    if hr == -2003292320 or (isinstance(hr, int) and (hr & 0xFFFFFFFF) == 0x88982F60):
        return "decode_bad_image"
    if hr not in (None, 0):
        return "decode_failed"
    return None


def _append_identity_issue(
    record: dict[str, Any],
    reason: str,
    event: dict[str, Any] | None = None,
) -> None:
    if reason not in record["identity_issue_classes"]:
        record["identity_issue_classes"].append(reason)
    if event is not None:
        record["identity_issues"].append({
            "reason": reason,
            "tag": event["tag"],
            "serial": _int_field(event, "serial"),
            "generation": _int_field(event, "generation"),
            "path": _event_path(event),
            "order": event["order"],
            "line": event["line"],
        })


def _identity_diagnostic(event: dict[str, Any], reason: str) -> dict[str, Any]:
    return {
        "reason": reason,
        "tag": event["tag"],
        "serial": _int_field(event, "serial"),
        "generation": _int_field(event, "generation"),
        "path": _event_path(event),
        "order": event["order"],
        "line": event["line"],
    }


def _prove_complete_ack_sequence(
    records: list[dict[str, Any]],
    events: list[dict[str, Any]],
    request_generations: dict[int, dict[str, dict[str, Any]]],
    startup_serial_observation: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Prove an ordinal sender-to-ACK bijection without using UI timing.

    This proof is intentionally all-or-nothing.  It uses a successful
    controlled startup serial observation when one was supplied; otherwise it
    needs a real startup ``NAV_REQUEST`` before the first ``NAV_INPUT`` to
    establish the serial base.  A supplied failed observation keeps the base
    unknown instead of silently falling back to a guessed or stale value.
    """
    sent_records = sorted(
        (record for record in records if record.get("posted")),
        key=lambda record: record["schedule_index"],
    )
    ack_events = [event for event in events if event["tag"] == "NAV_INPUT_ACK"]
    first_input = next((event for event in events if event["tag"] == "NAV_INPUT"), None)
    startup_requests = [
        event for event in events
        if event["tag"] == "NAV_REQUEST"
        and first_input is not None
        and event["order"] < first_input["order"]
        and _int_field(event, "serial") is not None
    ]
    startup_request = max(startup_requests, key=lambda event: event["order"], default=None)
    observation_succeeded = bool(
        startup_serial_observation
        and startup_serial_observation.get("query_succeeded") is True
        and isinstance(startup_serial_observation.get("value"), int)
        and not isinstance(startup_serial_observation.get("value"), bool)
    )
    if startup_serial_observation is not None:
        base_serial = (
            int(startup_serial_observation["value"])
            if observation_succeeded else None
        )
        base_source = "controlled-startup-serial-observation" if observation_succeeded else None
    else:
        base_serial = _int_field(startup_request, "serial") if startup_request else None
        base_source = "startup-nav-request" if base_serial is not None else None
    expected_serials = (
        list(range(base_serial + 1, base_serial + 1 + len(sent_records)))
        if base_serial is not None else []
    )
    ack_serials = [_int_field(event, "serial") for event in ack_events]
    checks: dict[str, bool] = {
        "startup_base_proven": (
            first_input is not None and base_serial is not None),
        "startup_base_nav_request_proven": (
            startup_serial_observation is None
            and first_input is not None
            and startup_request is not None
            and base_serial is not None),
        "startup_serial_observation_proven": (
            startup_serial_observation is None
            or (observation_succeeded and base_serial is not None)),
        "ack_count_equals_successful_send_count": len(ack_events) == len(sent_records),
        "ack_serials_present": all(serial is not None for serial in ack_serials),
        "serial_contiguous_without_duplicates": (
            bool(expected_serials) and ack_serials == expected_serials and
            len(set(serial for serial in ack_serials if serial is not None)) == len(ack_serials)
        ),
        "direction_matches_sender_plan": True,
        "path_matches_sender_plan": True,
        "generation_matches_nav_request": True,
        "ack_qpc_at_or_after_send": True,
        "ack_qpc_monotonic": True,
    }
    pair_count = min(len(sent_records), len(ack_events))
    paired = list(zip(sent_records[:pair_count], ack_events[:pair_count]))
    for record, ack_event in paired:
        expected_direction = 1 if int(record["key"]) == VK_RIGHT else -1
        if _int_field(ack_event, "direction") != expected_direction:
            checks["direction_matches_sender_plan"] = False
        expected_path = record.get("expected_path")
        actual_path = _event_path(ack_event)
        if not expected_path or not actual_path or _path_key(expected_path) != _path_key(actual_path):
            checks["path_matches_sender_plan"] = False
        if _request_generation_reason(ack_event, record, request_generations) is not None:
            checks["generation_matches_nav_request"] = False
        send_qpc = record.get("keydown_qpc_start")
        ack_qpc = _event_qpc(ack_event)
        if send_qpc is None or ack_qpc is None or ack_qpc < send_qpc:
            checks["ack_qpc_at_or_after_send"] = False
    ack_qpcs = [_event_qpc(event) for event in ack_events]
    if any(qpc is None for qpc in ack_qpcs):
        checks["ack_qpc_monotonic"] = False
    else:
        checks["ack_qpc_monotonic"] = all(
            ack_qpcs[index] >= ack_qpcs[index - 1]
            for index in range(1, len(ack_qpcs))
        )
    required_checks = (
        ("startup_base_nav_request_proven",)
        if startup_serial_observation is None
        else ("startup_serial_observation_proven",)
    ) + (
        "startup_base_proven",
        "ack_count_equals_successful_send_count",
        "ack_serials_present",
        "serial_contiguous_without_duplicates",
        "direction_matches_sender_plan",
        "path_matches_sender_plan",
        "generation_matches_nav_request",
        "ack_qpc_at_or_after_send",
        "ack_qpc_monotonic",
    )
    reason = next((name for name in required_checks if not checks[name]), None)
    return {
        "valid": reason is None,
        "correlation_basis": "complete-ack-serial-sequence" if reason is None else None,
        "reason": reason,
        "startup_base_source": base_source,
        "startup_serial_observation": startup_serial_observation,
        "startup_base_serial": base_serial,
        "startup_base_request_order": startup_request["order"] if startup_request else None,
        "first_nav_input_order": first_input["order"] if first_input else None,
        "successful_send_count": len(sent_records),
        "ack_count": len(ack_events),
        "expected_serials": expected_serials,
        "ack_serials": ack_serials,
        "checks": checks,
        "association": "ordinal",
    }


def _apply_ack_association(
    record: dict[str, Any],
    ack_event: dict[str, Any],
    request_generations: dict[int, dict[str, dict[str, Any]]],
    basis: str,
) -> int | None:
    """Populate one record from a previously validated input ACK."""
    serial = _int_field(ack_event, "serial")
    if serial is None:
        return None
    record["serial"] = serial
    record["accepted"] = True
    record["accepted_qpc"] = _event_qpc(ack_event)
    record["accepted_elapsed_ms"] = _float_field(ack_event, "elapsedMs")
    record["accepted_path"] = _event_path(ack_event)
    record["accepted_generation"] = _int_field(ack_event, "generation")
    record["accepted_direction"] = _field_value(ack_event["fields"], "direction")
    request_identity = request_generations.get(serial, {}).get(
        _path_key(record.get("expected_path") or record.get("accepted_path")),
        {},
    )
    record["request_generations"] = sorted(request_identity.get("generations", set()))
    record["ack_association_basis"] = basis
    return serial


def correlate_navigation_records(
    records: list[dict[str, Any]],
    lines: Iterable[str],
    interval_ms: float,
    startup_serial_observation: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Join sender records to app events without fabricating missing identity."""
    for record in records:
        _reset_correlation_fields(record)
    events = parse_navigation_events(lines)
    request_generations = _build_request_generation_map(events)
    serial_map: dict[int, dict[str, Any]] = {}
    unmatched = 0
    used_input_orders: set[int] = set()
    used_ack_orders: set[int] = set()
    path_decode_diagnostics: dict[str, list[dict[str, Any]]] = {}
    path_event_diagnostics: dict[str, list[dict[str, Any]]] = {}
    identity_diagnostics: list[dict[str, Any]] = []
    ui_call_events = [
        {
            "event": _field_value(event["fields"], "event"),
            "stage": _field_value(event["fields"], "stage"),
            "message": _int_field(event, "message"),
            "parameter": _int_field(event, "parameter"),
            "serial": _int_field(event, "serial"),
            "generation": _int_field(event, "generation"),
            "qpc": _event_qpc(event),
            "duration_ms": _float_field(event, "durationMs"),
            "line": event["line"],
        }
        for event in events if event["tag"] == "NAV_UI_CALL"
    ]

    # Match WndProc begin/end events to successful sender records by FIFO key
    # order. A nearest-time match can attach a queued callback to the wrong tap.
    ui_state = {
        WM_KEYDOWN: {
            "records": [record for record in records
                        if record.get("posted") and record.get("keydown_qpc_start") is not None],
            "next": 0,
            "stack": [],
            "start": "ui_call_keydown_qpc",
            "end": "ui_call_keydown_end_qpc",
            "duration": "ui_call_keydown_duration_ms",
            "order": "ui_call_keydown_order",
            "end_order": "ui_call_keydown_end_order",
            "send": "keydown_qpc_start",
        },
        WM_KEYUP: {
            "records": [record for record in records
                        if record.get("posted") and record.get("keyup_qpc_start") is not None],
            "next": 0,
            "stack": [],
            "start": "ui_call_keyup_qpc",
            "end": "ui_call_keyup_end_qpc",
            "duration": "ui_call_keyup_duration_ms",
            "order": "ui_call_keyup_order",
            "end_order": "ui_call_keyup_end_order",
            "send": "keyup_qpc_start",
        },
    }
    for event in events:
        if event["tag"] != "NAV_UI_CALL":
            continue
        message = _int_field(event, "message")
        parameter = _int_field(event, "parameter")
        qpc = _event_qpc(event)
        stage = (_field_value(event["fields"], "stage") or "").casefold()
        if (stage != WNDPROC_STAGE or message not in ui_state or
                parameter not in (VK_LEFT, VK_RIGHT) or qpc is None):
            continue
        state = ui_state[message]
        event_kind = (_field_value(event["fields"], "event") or "").casefold()
        if event_kind == "end":
            if not state["stack"]:
                unmatched += 1
                continue
            record = state["stack"].pop()
            if int(record["key"]) != parameter:
                state["stack"].append(record)
                unmatched += 1
                continue
            if qpc < int(record[state["start"]]):
                unmatched += 1
                continue
            record[state["end"]] = qpc
            record[state["end_order"]] = event["order"]
            record[state["duration"]] = _float_field(event, "durationMs")
            continue
        if event_kind != "begin":
            unmatched += 1
            continue
        while state["next"] < len(state["records"]) and \
                state["records"][state["next"]].get(state["start"]) is not None:
            state["next"] += 1
        if state["next"] >= len(state["records"]):
            unmatched += 1
            continue
        record = state["records"][state["next"]]
        if int(record[state["send"]]) > qpc or int(record["key"]) != parameter:
            unmatched += 1
            continue
        record[state["start"]] = qpc
        record[state["order"]] = event["order"]
        record["ui_call_serial_before"] = _int_field(event, "serial")
        record["ui_call_generation_before"] = _int_field(event, "generation")
        state["next"] += 1
        state["stack"].append(record)

    for record in records:
        if record.get("posted") and (
                record.get("ui_call_keydown_qpc") is None or
                record.get("ui_call_keydown_end_qpc") is None):
            record["ui_call_missing"] = True
            _append_identity_issue(record, "ui_call_missing")

    # NAV_INPUT must be inside the matched keydown WndProc call. Its following
    # ACK is consumed in event order with path/direction/serial checks. There is
    # deliberately no path-nearest or ACK-nearest fallback.
    for record in sorted(records, key=lambda item: item["schedule_index"]):
        begin_order = record.get("ui_call_keydown_order")
        end_order = record.get("ui_call_keydown_end_order")
        if begin_order is None or end_order is None:
            continue
        input_candidates = [
            event for event in events
            if event["tag"] == "NAV_INPUT"
            and event["order"] not in used_input_orders
            and begin_order < event["order"] < end_order
            and _direction_event_matches(event, int(record["key"]))
            and _event_matches_path(event, record.get("expected_path"))
        ]
        if not input_candidates:
            wrong_candidates = [
                event for event in events
                if event["tag"] == "NAV_INPUT"
                and event["order"] not in used_input_orders
                and begin_order < event["order"] < end_order
                and _direction_event_matches(event, int(record["key"]))
            ]
            if wrong_candidates and record.get("expected_path"):
                record["wrong_target_observed"] = True
                record["wrong_target_path"] = _event_path(wrong_candidates[0])
            unmatched += 1
            continue
        input_event = input_candidates[0]
        input_serial = _int_field(input_event, "serial")
        ack_candidates = [
            event for event in events
            if event["tag"] == "NAV_INPUT_ACK"
            and event["order"] not in used_ack_orders
            and event["order"] > input_event["order"]
            and _direction_event_matches(event, int(record["key"]))
            and _event_matches_path(event, record.get("expected_path"))
            and (
                _event_qpc(event) is None
                or _event_qpc(event) >= int(record["keydown_qpc_start"])
            )
            and (
                not _event_path(input_event)
                or not _event_path(event)
                or _path_key(_event_path(input_event)) == _path_key(_event_path(event))
            )
        ]
        if input_serial is not None:
            ack_candidates = [
                event for event in ack_candidates
                if _int_field(event, "serial") == input_serial
            ]
        else:
            # Without the input serial, the next path/direction ACK would be
            # an order-based guess.  Keep the occurrence in the denominator
            # and report the missing identity instead.
            _append_identity_issue(record, "input_serial_missing", input_event)
            used_input_orders.add(input_event["order"])
            unmatched += 1
            continue
        ack_event: dict[str, Any] | None = None
        for candidate in ack_candidates:
            candidate_record, identity_reason = _event_record_match(
                candidate,
                {input_serial: record},
                request_generations,
            )
            if identity_reason is None and candidate_record is record:
                ack_event = candidate
                break
            if identity_reason:
                _append_identity_issue(record, identity_reason, candidate)
                identity_diagnostics.append(_identity_diagnostic(candidate, identity_reason))
                used_ack_orders.add(candidate["order"])
        if ack_event is None:
            wrong_ack_candidates = [
                event for event in events
                if event["tag"] == "NAV_INPUT_ACK"
                and event["order"] not in used_ack_orders
                and event["order"] > input_event["order"]
                and _direction_event_matches(event, int(record["key"]))
            ]
            if wrong_ack_candidates and record.get("expected_path"):
                record["wrong_target_observed"] = True
                record["wrong_target_path"] = _event_path(wrong_ack_candidates[0])
            used_input_orders.add(input_event["order"])
            unmatched += 1
            continue
        used_input_orders.add(input_event["order"])
        used_ack_orders.add(ack_event["order"])
        record["input_path"] = _event_path(input_event)
        serial = _apply_ack_association(
            record,
            ack_event,
            request_generations,
            "strict-wndproc-fifo",
        )
        if serial is not None:
            serial_map[serial] = record

    complete_ack_proof = _prove_complete_ack_sequence(
        records,
        events,
        request_generations,
        startup_serial_observation,
    )
    complete_ack_proof["strict_wndproc_unmatched_event_count"] = unmatched
    correlation_basis = (
        "complete-ack-serial-sequence"
        if complete_ack_proof["valid"] else "strict-wndproc-fifo"
    )
    if complete_ack_proof["valid"]:
        # Replace any partial FIFO association with the proven ordinal
        # bijection.  This is all-or-nothing; no individual ACK is guessed.
        serial_map = {}
        sent_records = sorted(
            (record for record in records if record.get("posted")),
            key=lambda record: record["schedule_index"],
        )
        ack_events = [event for event in events if event["tag"] == "NAV_INPUT_ACK"]
        for record, ack_event in zip(sent_records, ack_events):
            record["input_path"] = _event_path(ack_event)
            serial = _apply_ack_association(
                record,
                ack_event,
                request_generations,
                "complete-ack-serial-sequence",
            )
            if serial is not None:
                serial_map[serial] = record

    for event in events:
        tag = event["tag"]
        # This diagnostic precedes LoadCurrent and carries preLoadGeneration,
        # not the new request identity. NAV_INPUT_ACK + NAV_REQUEST establish
        # acceptance; never treat the pre-load projection as a target result.
        if tag in {"NAV_INPUT", "NAV_INPUT_ACK", "NAV_REQUEST", "NAV_UI_CALL", "NAV_TARGET_ACCEPTED"}:
            continue
        if tag in DECODE_TAGS:
            path = _event_path(event) or ""
            failure = _decode_failure(event)
            path_decode_diagnostics.setdefault(path, []).append({
                "tag": tag,
                "path": path or None,
                "route": _field_value(event["fields"], "route") or
                _field_value(event["fields"], "decoder"),
                "hr": _field_value(event["fields"], "hr"),
                "failure": failure,
                "generation": _int_field(event, "generation"),
                "ticket": _int_field(event, "ticket"),
                "line": event["line"],
            })
        record, identity_reason = _event_record_match(
            event,
            serial_map,
            request_generations,
        )
        if record is not None and identity_reason is not None:
            _append_identity_issue(record, identity_reason, event)
            identity_diagnostics.append(_identity_diagnostic(event, identity_reason))
            path = _event_path(event) or ""
            path_event_diagnostics.setdefault(path, []).append(
                _identity_diagnostic(event, identity_reason)
            )
            unmatched += 1
            continue
        if record is None:
            identity_reason = identity_reason or "identity_missing"
            diagnostic = _identity_diagnostic(event, identity_reason)
            identity_diagnostics.append(diagnostic)
            path = _event_path(event) or ""
            path_event_diagnostics.setdefault(path, []).append(diagnostic)
            if tag not in DECODE_TAGS:
                unmatched += 1
            continue
        if _int_field(event, "serial") is None and tag in GENERATION_PATH_BINDING_TAGS:
            record["identity_bindings"].append({
                "method": "nav_request_generation_path",
                "tag": tag,
                "generation": _int_field(event, "generation"),
                "ticket": _int_field(event, "ticket"),
                "path": _event_path(event),
                "order": event["order"],
            })
        qpc = _event_qpc(event)
        if tag == "NAV_VISUAL_ACK":
            record["visual_ack_observed"] = True
            record["visual_ack_qpc"] = qpc
            record["visual_ack_source"] = _event_source(event) or "enddraw"
        elif tag == "NAV_TARGET_VISUAL_ACK":
            source = _event_source(event) or "unknown"
            if source in {"previewcore2d", "previewcore", "preview-core"}:
                record["previewcore_completion_observed"] = True
                record["previewcore_completion_qpc"] = qpc
            else:
                record["target_ack_observed"] = True
                record["target_enddraw_ack_observed"] = True
                record["target_ack_qpc"] = qpc
                record["target_elapsed_ms"] = _float_field(event, "elapsedMs")
                record["target_ack_source"] = source
        elif tag in {"NAV_FIRST_PRESENT", "NAV_PRESENT", "NAV_PAINT"}:
            source = _event_source(event) or tag.casefold()
            if source in {"previewcore2d", "previewcore", "preview-core"}:
                record["previewcore_completion_observed"] = True
                record["previewcore_completion_qpc"] = qpc
            else:
                record["first_present_observed"] = True
                record["first_present_qpc"] = qpc
                if (_field_value(event["fields"], "viewportReady") or "").casefold() in {"1", "true"}:
                    record["fit_ready_observed"] = True
                    record["fit_ready_qpc"] = qpc
        elif tag == "VIEWPORT_READY":
            record["fit_ready_observed"] = True
            record["fit_ready_qpc"] = qpc
        elif tag == "NAV_CACHE":
            hit = (_field_value(event["fields"], "hit") or "").casefold()
            record["cache_hit"] = hit in {"1", "true", "yes"}
        elif tag in DECODE_TAGS:
            record["decode_events"].append({
                "tag": tag,
                "line": event["line"],
                "hr": _field_value(event["fields"], "hr"),
                "cancelled": _field_value(event["fields"], "cancelled"),
                "timeout": _field_value(event["fields"], "timeout"),
                "generation": _int_field(event, "generation"),
                "ticket": _int_field(event, "ticket"),
                "route": _field_value(event["fields"], "route") or
                _field_value(event["fields"], "decoder"),
                "qpc": qpc,
            })
            failure = _decode_failure(event)
            if failure and failure not in record["failure_classes"]:
                record["failure_classes"].append(failure)
                priority = (
                    "codec_unavailable", "decode_bad_image", "decode_timeout",
                    "decode_cancelled", "decode_failed",
                )
                record["failure_class"] = min(
                    record["failure_classes"],
                    key=lambda item: priority.index(item) if item in priority else len(priority),
                )
        elif tag == "TASK_LIFECYCLE":
            ticket = _int_field(event, "ticket")
            if ticket is not None:
                record["ticket"] = ticket
        elif tag in COMMIT_TAGS:
            detail = event["line"].casefold()
            if tag == "NATIVE_COMMIT" or "committed" in detail or "full=1" in detail:
                record["native_commit_observed"] = True
                record["native_commit_qpc"] = qpc

    for record in records:
        diagnostic_for_path = next(
            (items for path, items in path_decode_diagnostics.items()
             if path and _path_key(path) == _path_key(record.get("expected_path"))),
            None,
        )
        if diagnostic_for_path and not record["decode_events"]:
            record["path_decode_diagnostic_observed"] = True
        if not record["accepted"]:
            if record.get("send_error"):
                record["status"] = "send_failed"
            elif "wrong_target_path" in record["identity_issue_classes"]:
                record["status"] = "wrong_target"
            elif "generation_mismatch" in record["identity_issue_classes"]:
                record["status"] = "generation_mismatch"
            elif any(item.startswith("generation_missing") or item == "generation_missing"
                     for item in record["identity_issue_classes"]):
                record["status"] = "generation_missing"
            elif record.get("ui_call_missing"):
                record["status"] = "ui_call_missing"
            else:
                record["status"] = "input_not_accepted"
            continue
        if record["expected_path"] and not record["expected_exists"]:
            record["status"] = "manifest_missing"
        elif record["target_enddraw_ack_observed"] and (
                correlation_basis == "complete-ack-serial-sequence" or
                not record["wrong_target_observed"]):
            record["status"] = "target_enddraw_ack_observed"
        elif record["wrong_target_observed"]:
            record["status"] = "wrong_target"
        elif "generation_mismatch" in record["identity_issue_classes"]:
            record["status"] = "generation_mismatch"
        elif any(item.startswith("generation_missing") or item == "generation_missing"
                 for item in record["identity_issue_classes"]):
            record["status"] = "generation_missing"
        elif record["first_present_observed"]:
            record["status"] = "first_present_only"
        elif record["previewcore_completion_observed"]:
            record["status"] = "previewcore_only"
        elif record["failure_class"]:
            record["status"] = record["failure_class"]
        elif record["path_decode_diagnostic_observed"]:
            record["status"] = "decode_identity_missing"
        elif not record["decode_events"] and not record["cache_hit"]:
            record["status"] = "no_decode_started"
        else:
            record["status"] = "accepted_no_target_ack"

        target_qpc = record["target_ack_qpc"]
        if target_qpc is not None and record.get("keydown_qpc_start") is not None:
            latency = (target_qpc - record["keydown_qpc_start"]) * 1000.0 / QPC_FREQUENCY
            record["target_latency_ms"] = round(latency, 6)
            record["target_enddraw_ack_within_interval"] = 0.0 <= latency <= interval_ms
        else:
            record["target_latency_ms"] = None
        if record.get("accepted_qpc") is not None and record.get("keydown_qpc_start") is not None:
            record["send_to_accept_ms"] = round(
                (record["accepted_qpc"] - record["keydown_qpc_start"]) * 1000.0 / QPC_FREQUENCY, 6)
        else:
            record["send_to_accept_ms"] = None
    return {
        "events": events,
        "correlation_basis": correlation_basis,
        "startup_serial_observation": startup_serial_observation,
        "complete_ack_sequence": complete_ack_proof,
        "ui_call_events": ui_call_events,
        "unmatched_event_count": unmatched,
        "path_decode_diagnostics": path_decode_diagnostics,
        "path_event_diagnostics": path_event_diagnostics,
        "identity_diagnostics": identity_diagnostics,
        "request_generations": [
            {
                "serial": serial,
                "path": identity["path"],
                "generations": sorted(identity["generations"]),
            }
            for serial, paths in sorted(request_generations.items())
            for identity in paths.values()
        ],
        "event_counts": {tag.lower(): sum(event["tag"] == tag for event in events)
                         for tag in sorted({event["tag"] for event in events})},
    }

def _summarize_records(records: list[dict[str, Any]], interval_ms: float) -> dict[str, Any]:
    statuses: dict[str, int] = {}
    for record in records:
        statuses[record["status"]] = statuses.get(record["status"], 0) + 1
    return {
        "planned": len(records),
        "sent": sum(1 for record in records if record.get("posted")),
        "accepted": sum(1 for record in records if record.get("accepted")),
        "target_enddraw_ack_observed": sum(
            1 for record in records if record.get("target_enddraw_ack_observed")),
        "target_ack": sum(1 for record in records if record.get("target_ack_observed")),
        "first_present_observed": sum(
            1 for record in records if record.get("first_present_observed")),
        "previewcore_completion_observed": sum(
            1 for record in records if record.get("previewcore_completion_observed")),
        "previewcore_only": sum(1 for record in records if record["status"] == "previewcore_only"),
        "fit_ready": sum(1 for record in records if record.get("fit_ready_observed")),
        "native_commit": sum(1 for record in records if record.get("native_commit_observed")),
        "target_enddraw_ack_within_interval": sum(
            1 for record in records if record.get("target_enddraw_ack_within_interval")),
        "interval_ms": interval_ms,
        "status_counts": statuses,
        "evidence_note": (
            "target_enddraw_ack_observed is an identity-matched EndDraw ACK, "
            "not proof of pixels visible on the physical screen; first-present "
            "and PreviewCore completion are reported separately."
        ),
    }


def _project_path(path: Path, label: str) -> Path:
    resolved = path.expanduser().resolve()
    try:
        resolved.relative_to(PROJECT_ROOT)
    except ValueError as exc:
        raise SystemExit(f"{label} must stay inside the project: {resolved}") from exc
    return resolved


def _prepare_fixed_runtime(args: argparse.Namespace) -> dict[str, Any]:
    stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S-%f")
    root = (args.controlled_root.expanduser().resolve()
            if args.controlled_root else PROJECT_ROOT / "test_artifacts" / f"navigation-sla-{stamp}")
    root = _project_path(root, "--controlled-root")
    if root.exists() and any(root.iterdir()):
        raise SystemExit(f"Controlled root is not empty: {root}")
    root.mkdir(parents=True, exist_ok=True)
    run_root = root / "run"
    (run_root / "Logs").mkdir(parents=True, exist_ok=True)
    log_path = (args.log.expanduser().resolve() if args.log
                else run_root / "Logs" / "Qiewer.log")
    try:
        log_path.relative_to(root)
    except ValueError as exc:
        raise SystemExit(f"Fixed-mode --log must stay inside controlled root: {log_path}") from exc
    output = (_project_path(args.output, "--output") if args.output
              else root / "navigation-sla.json")
    env = os.environ.copy()
    env.update(
        QIEWER_CONTROLLED_GUI_TEST="1",
        QIEWER_VERBOSE_DIAGNOSTICS="1",
        QIEWER_CONTROLLED_GUI_TEST_ROOT=str(run_root),
        TEMP=str(root),
        TMP=str(root),
        TMPDIR=str(root),
    )
    return {
        "root": root,
        "run_root": run_root,
        "settings_path": run_root / "settings.ini",
        "log": log_path,
        "output": output,
        "env": env,
    }


def _write_report(path: Path, report: dict[str, Any]) -> None:
    output = _project_path(path, "--output")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"Saved JSON report: {output}")


def _run_legacy(args: argparse.Namespace) -> int:
    if os.name != "nt":
        raise SystemExit("benchmark_navigation_sla.py requires Windows")
    if args.exe is None or args.start_image is None:
        raise SystemExit("legacy mode requires --exe and --start-image")
    exe = args.exe.expanduser().resolve()
    image = args.start_image.expanduser().resolve()
    steps = args.steps if args.steps is not None else DEFAULT_WAIT_STEPS
    if not exe.is_file():
        raise SystemExit(f"Qiewer executable not found: {exe}")
    if not image.is_file():
        raise SystemExit(f"Start image not found: {image}")
    if steps < 8:
        raise SystemExit("--steps must be at least 8")
    local = os.environ.get("LOCALAPPDATA", "")
    default_log = Path(local) / "Qiewer" / "Logs" / "Qiewer.log" if local else Path("Qiewer.log")
    log_path = args.log.expanduser().resolve() if args.log else default_log

    baseline = log_size(log_path)
    env = os.environ.copy()
    env["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    process = subprocess.Popen([str(exe), str(image)], env=env)
    started = time.perf_counter()
    deadline = started + args.ready_timeout

    hwnd = wait_for_window(process.pid, deadline)
    if not hwnd:
        process.kill()
        process.wait(timeout=3)
        raise SystemExit("Qiewer window did not appear")

    ready = False
    ready_signal = ""
    while process.poll() is None and time.perf_counter() < deadline:
        lines = lines_for_pid(read_log_delta(log_path, baseline), process.pid)
        if has_viewport_ready(lines, image):
            ready = True
            ready_signal = "viewport-ready"
            break
        if has_target_source_decode(lines, image):
            ready = True
            ready_signal = "target-source-decode"
            break
        time.sleep(0.05)
    if not ready:
        graceful_shutdown(process, args.close_timeout)
        raise SystemExit("initial target decode/ViewportReady timeout")

    time.sleep(max(0.0, args.settle_seconds))
    records: list[dict[str, Any]] = []
    right_count = steps * 2 // 3
    directions = [VK_RIGHT] * right_count + [VK_LEFT] * (steps - right_count)

    for index, key in enumerate(directions, start=1):
        before = lines_for_pid(read_log_delta(log_path, baseline), process.pid)
        before_present = target_present_count(before)
        before_ack = tagged_count(before, "NAV_VISUAL_ACK")
        before_input_ack = tagged_count(before, "NAV_INPUT_ACK")
        before_target_ack = tagged_count(before, "NAV_TARGET_VISUAL_ACK")
        post_tap(hwnd, key, keyup_delay=0.055)
        step_started = time.perf_counter()
        first_present_seen = False
        target_visual_seen = False
        while process.poll() is None and time.perf_counter() - step_started < args.step_timeout:
            lines = lines_for_pid(read_log_delta(log_path, baseline), process.pid)
            first_present_seen = first_present_seen or target_present_count(lines) > before_present
            if tagged_count(lines, "NAV_TARGET_VISUAL_ACK") > before_target_ack:
                target_visual_seen = True
                break
            time.sleep(0.025)
        after = lines_for_pid(read_log_delta(log_path, baseline), process.pid)
        records.append({
            "index": index,
            "direction": "right" if key == VK_RIGHT else "left",
            "first_present_seen": first_present_seen,
            "target_visual_seen": target_visual_seen,
            "visual_ack_count_delta": tagged_count(after, "NAV_VISUAL_ACK") - before_ack,
            "input_ack_count_delta": tagged_count(after, "NAV_INPUT_ACK") - before_input_ack,
            "target_visual_ack_count_delta": tagged_count(after, "NAV_TARGET_VISUAL_ACK") - before_target_ack,
            "wait_seconds": round(time.perf_counter() - step_started, 4),
        })
        time.sleep(0.12)

    time.sleep(1.0)
    graceful, shutdown_method = graceful_shutdown(process, args.close_timeout)
    time.sleep(0.05)
    lines = lines_for_pid(read_log_delta(log_path, baseline), process.pid)
    stages = parse_perf_summary(lines)
    selected = {stage: stages[stage] for stage in TARGET_STAGES if stage in stages}

    minimum = min(8, steps)
    completed = sum(1 for item in records if item["target_visual_seen"])
    ack_n = int(selected.get("navigation_visual_ack", {}).get("n", 0))
    input_ack_n = tagged_count(lines, "NAV_INPUT_ACK")
    target_ack_n = tagged_count(lines, "NAV_TARGET_VISUAL_ACK")
    first_n = int(selected.get("navigation_first_target", {}).get("n", 0))
    viewport_n = int(selected.get("navigation_viewport_ready", {}).get("n", 0))

    validity = "ok"
    if not graceful:
        validity = "invalid:forced-shutdown"
    elif completed < minimum:
        validity = f"invalid:target-visual-steps-{completed}"
    elif input_ack_n < minimum:
        validity = f"invalid:input-ack-samples-{input_ack_n}"
    elif ack_n < minimum:
        validity = f"invalid:visual-ack-samples-{ack_n}"
    elif target_ack_n < minimum:
        validity = f"invalid:target-visual-ack-samples-{target_ack_n}"
    elif first_n < minimum:
        validity = f"invalid:first-target-samples-{first_n}"
    elif viewport_n < minimum:
        validity = f"invalid:viewport-ready-samples-{viewport_n}"

    report = {
        "schema": 1,
        "mode": "legacy-wait",
        "executable": str(exe),
        "start_image": str(image),
        "pid": process.pid,
        "steps": steps,
        "validity": validity,
        "shutdown": shutdown_method,
        "initial_ready_signal": ready_signal,
        "stages": selected,
        "events": {
            "nav_input_ack_ms": elapsed_values(lines, "NAV_INPUT_ACK"),
            "nav_visual_ack_ms": elapsed_values(lines, "NAV_VISUAL_ACK"),
            "nav_target_visual_ack_ms": elapsed_values(lines, "NAV_TARGET_VISUAL_ACK"),
            "nav_first_present_ms": elapsed_values(lines, "NAV_FIRST_PRESENT"),
            "nav_present_ms": elapsed_values(lines, "NAV_PRESENT"),
        },
        "step_records": records,
        "note": "Measurement-only real-machine evidence; does not replace manual visual acceptance.",
    }

    print(f"PR59 navigation SLA: validity={validity} target-visible-steps={completed}/{steps}")
    for stage, fields in selected.items():
        print(
            f"  {stage}: n={int(fields.get('n', 0))} "
            f"p50={fields.get('p50')}ms p95={fields.get('p95')}ms p99={fields.get('p99')}ms"
        )
    if args.output:
        _write_report(args.output, report)
    return 0 if validity == "ok" else 2


def _run_fixed(args: argparse.Namespace) -> int:
    if os.name != "nt":
        raise SystemExit("fixed navigation SLA requires Windows")
    if args.exe is None:
        raise SystemExit("fixed mode requires --exe")
    if args.interval_ms is None or args.interval_ms <= 0:
        raise SystemExit("--interval-ms must be positive")
    if args.ready_timeout <= 0 or args.step_timeout <= 0 or args.close_timeout <= 0 or args.drain_seconds < 0:
        raise SystemExit("timeouts must be positive and drain time cannot be negative")
    exe = args.exe.expanduser().resolve()
    if not exe.is_file():
        raise SystemExit(f"Qiewer executable not found: {exe}")

    entries: list[dict[str, Any]] = []
    excluded: list[dict[str, Any]] = []
    if args.manifest:
        entries, excluded = load_manifest(args.manifest, args.corpus_root.expanduser().resolve()
                                          if args.corpus_root else None)
    start_image = args.start_image.expanduser().resolve() if args.start_image else None
    if start_image is None:
        start_image = next((Path(entry["path"]) for entry in entries if entry["exists"]), None)
    if start_image is None or not start_image.is_file():
        raise SystemExit("fixed mode requires an existing --start-image or manifest sample")
    steps = args.steps if args.steps is not None else (len(entries) if entries else DEFAULT_WAIT_STEPS)
    if steps <= 0:
        raise SystemExit("--steps must be positive")
    direction_specs = parse_directions(args.directions, fixed=True)
    groups = build_fixed_schedule(entries, start_image, steps, direction_specs)
    runtime = _prepare_fixed_runtime(args)
    log_path: Path = runtime["log"]
    baseline = log_size(log_path)
    process: subprocess.Popen[Any] | None = None
    hwnd: int | None = None
    ready = False
    ready_signal = ""
    planned_group_records = [
        [_new_measurement_record(plan, args.interval_ms) for plan in group]
        for group in groups
    ]
    flat_records: list[dict[str, Any]] = [
        record for group in planned_group_records for record in group
    ]
    group_records: list[list[dict[str, Any]]] = []
    direction_reports: list[dict[str, Any]] = []
    graceful = False
    shutdown_method = "not-started"
    startup_error: str | None = None
    startup_serial_observation: dict[str, Any] | None = None
    try:
        process = subprocess.Popen([str(exe), str(start_image)], env=runtime["env"], cwd=str(PROJECT_ROOT))
        deadline = time.perf_counter() + args.ready_timeout
        hwnd = wait_for_window(process.pid, deadline)
        if not hwnd:
            startup_error = "window-timeout"
        else:
            while process.poll() is None and time.perf_counter() < deadline:
                lines = lines_for_pid(read_log_delta(log_path, baseline), process.pid)
                if has_viewport_ready(lines, start_image):
                    ready = True
                    ready_signal = "viewport-ready"
                    break
                if has_target_source_decode(lines, start_image):
                    ready = True
                    ready_signal = "target-source-decode"
                    break
                time.sleep(0.05)
            if not ready:
                startup_error = "initial-target-timeout"
        if ready:
            time.sleep(max(0.0, args.settle_seconds))
            startup_serial_observation = query_startup_serial(hwnd, process.pid)
            schedule_start_qpc = qpc_now()
            for current_records in planned_group_records:
                group_records.append(current_records)
                for record in current_records:
                    due = schedule_start_qpc + int(
                        (record["schedule_index"] - 1) * args.interval_ms * QPC_FREQUENCY / 1000.0)
                    record["due_qpc"] = due
                    while qpc_now() < due:
                        remaining = (due - qpc_now()) / QPC_FREQUENCY
                        if remaining > 0.002:
                            time.sleep(min(remaining / 2.0, 0.02))
                    if process.poll() is not None:
                        record["send_error"] = "process-exited"
                        continue
                    timing = post_tap(hwnd, int(record["key"]), keyup_delay=0.0)
                    record.update({
                        "posted": timing["posted"],
                        "keydown_qpc_start": timing["keydown"]["qpc_start"],
                        "keydown_qpc_end": timing["keydown"]["qpc_end"],
                        "keyup_qpc_start": timing["keyup"]["qpc_start"],
                        "keyup_qpc_end": timing["keyup"]["qpc_end"],
                        "keydown_post_error": timing["keydown"]["error"],
                        "keyup_post_error": timing["keyup"]["error"],
                        "send_error": None if timing["posted"] else "post-message-failed",
                        "send_lateness_ms": round(
                            (timing["keydown"]["qpc_start"] - due) * 1000.0 / QPC_FREQUENCY, 6),
                    })
            if args.drain_seconds:
                time.sleep(args.drain_seconds)
    finally:
        if process is not None and process.poll() is None:
            graceful, shutdown_method = graceful_shutdown(process, args.close_timeout)
        elif process is not None:
            graceful = True
            shutdown_method = "already-exited"

    all_lines = []
    if process is not None:
        all_lines = lines_for_pid(read_log_delta(log_path, baseline), process.pid)
    if len(group_records) < len(planned_group_records):
        # Startup failure or an interrupted producer still retains every
        # planned occurrence in the denominator; an unstarted group simply
        # has no per-group log segment to correlate.
        covered = {id(records) for records in group_records}
        group_records.extend(
            group for group in planned_group_records if id(group) not in covered
        )
    correlation = correlate_navigation_records(
        flat_records,
        all_lines,
        args.interval_ms,
        startup_serial_observation,
    )
    if startup_error:
        for record in flat_records:
            record["status"] = startup_error
    for records in group_records:
        summary = _summarize_records(records, args.interval_ms)
        direction_reports.append({
            "direction": records[0]["direction"] if records else "",
            "direction_spec": records[0]["direction_spec"] if records else "",
            "summary": summary,
            "correlation_scope": "whole-schedule",
            "correlation_basis": correlation["correlation_basis"],
            "complete_ack_sequence": correlation["complete_ack_sequence"],
            "event_counts": correlation["event_counts"],
            "identity_diagnostics": correlation["identity_diagnostics"],
            "records": records,
        })

    overall = _summarize_records(flat_records, args.interval_ms)
    validity = "ok" if graceful and not startup_error and len(flat_records) == sum(len(g) for g in groups) else "invalid"
    report = {
        "schema": 2,
        "mode": "fixed-producer",
        "executable": str(exe),
        "start_image": str(start_image),
        "pid": process.pid if process is not None else None,
        "interval_ms": args.interval_ms,
        "qpc_frequency": QPC_FREQUENCY,
        "qpc_source": "QueryPerformanceCounter" if os.name == "nt" else "perf_counter_ns-offline",
        "input_transport": "PostMessageW",
        "validity": validity,
        "startup_error": startup_error,
        "shutdown": shutdown_method,
        "initial_ready_signal": ready_signal,
        "startup_serial_observation": startup_serial_observation,
        "controlled_root": str(runtime["root"]),
        "settings_path": str(runtime["settings_path"]),
        "log": str(log_path),
        "manifest": {
            "path": str(args.manifest.expanduser().resolve()) if args.manifest else None,
            "entries": entries,
            "excluded": excluded,
            "included_count": len(entries),
            "excluded_count": len(excluded),
        },
        "directions": direction_specs,
        "overall": overall,
        "correlation": {
            "scope": "whole-schedule",
            "basis": correlation["correlation_basis"],
            "complete_ack_sequence": correlation["complete_ack_sequence"],
            "startup_serial_observation": startup_serial_observation,
            "unmatched_event_count": correlation["unmatched_event_count"],
            "event_counts": correlation["event_counts"],
            "ui_call_events": correlation["ui_call_events"],
            "path_decode_diagnostics": correlation["path_decode_diagnostics"],
            "path_event_diagnostics": correlation["path_event_diagnostics"],
            "identity_diagnostics": correlation["identity_diagnostics"],
            "request_generations": correlation["request_generations"],
        },
        "runs": direction_reports,
        "events": {
            "nav_input_ack_ms": elapsed_values(all_lines, "NAV_INPUT_ACK"),
            "nav_visual_ack_ms": elapsed_values(all_lines, "NAV_VISUAL_ACK"),
            "nav_target_visual_ack_ms": elapsed_values(all_lines, "NAV_TARGET_VISUAL_ACK"),
            "nav_first_present_ms": elapsed_values(all_lines, "NAV_FIRST_PRESENT"),
            "previewcore_is_not_actual_screen": True,
        },
        "note": (
            "Fixed mode posts independent keydown/keyup messages without readiness waits. "
            "PostMessageW is a synthetic window-message transport, not hardware SendInput. "
            "PreviewCore completion is reported separately from parent-window screen evidence; "
            "manual visual acceptance remains required."
        ),
    }
    _write_report(runtime["output"], report)
    print(
        f"Fixed navigation SLA: validity={validity} "
        f"target-enddraw-within-interval={overall['target_enddraw_ack_within_interval']}/"
        f"{overall['planned']} "
        f"denominator={overall['planned']} excluded-mpo={len(excluded)}"
    )
    return 0 if validity == "ok" else 2


def run_parser_self_tests() -> None:
    sender_calls: list[tuple[int, int, int, int, int, int]] = []

    def fake_success_sender(hwnd: Any, message: Any, wparam: Any, lparam: Any,
                            flags: Any, timeout_ms: Any, result: Any) -> int:
        sender_calls.append((
            int(getattr(hwnd, "value", hwnd) or 0),
            int(getattr(message, "value", message)),
            int(getattr(wparam, "value", wparam)),
            int(getattr(lparam, "value", lparam)),
            int(getattr(flags, "value", flags)),
            int(getattr(timeout_ms, "value", timeout_ms))))
        result._obj.value = 40
        return 1

    successful_observation = query_startup_serial(
        0x1234,
        4321,
        sender=fake_success_sender,
        qpc_reader=iter((100, 105)).__next__,
    )
    assert successful_observation["query_succeeded"]
    assert successful_observation["value"] == 40
    assert successful_observation["qpc_before"] == 100
    assert successful_observation["qpc_after"] == 105
    assert successful_observation["pid"] == 4321
    assert successful_observation["hwnd"] == 0x1234
    assert sender_calls == [(
        0x1234, STARTUP_SERIAL_QUERY_MESSAGE, STARTUP_SERIAL_QUERY_WPARAM, 0,
        SMTO_BLOCK | SMTO_ABORTIFHUNG, STARTUP_SERIAL_QUERY_TIMEOUT_MS)]

    def fake_failed_sender(*_args: Any) -> int:
        return 0

    failed_observation = query_startup_serial(
        0x1234,
        4321,
        sender=fake_failed_sender,
        qpc_reader=iter((200, 205)).__next__,
    )
    assert not failed_observation["query_succeeded"]
    assert failed_observation["value"] is None
    assert failed_observation["qpc_before"] == 200
    assert failed_observation["qpc_after"] == 205

    def fake_rejected_sender(*args: Any) -> int:
        args[-1]._obj.value = STARTUP_SERIAL_QUERY_REJECTED_VALUE
        return 1

    rejected_observation = query_startup_serial(
        0x1234,
        4321,
        sender=fake_rejected_sender,
        qpc_reader=iter((300, 305)).__next__,
    )
    assert not rejected_observation["query_succeeded"]
    assert rejected_observation["value"] is None
    assert rejected_observation["reason"] == "controlled-getter-rejected"

    sample_lines = [
        '[NAV_REQUEST] serial=6 generation=7 path="C:\\samples\\32 TIFF\\start.tif"',
        '[NAV_UI_CALL] event=begin stage=Navigate qpc=90 message=256 parameter=39 serial=7 generation=8',
        '[NAV_UI_CALL] event=end stage=Navigate qpc=95 durationMs=5 message=256 parameter=39 serial=7 generation=8',
        '[NAV_UI_CALL] event=begin stage=WndProc qpc=100 message=256 parameter=39 serial=7 generation=8',
        '[NAV_INPUT] serial=7 direction=1 path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_INPUT_ACK] serial=7 generation=8 direction=1 qpc=120 elapsedMs=0 path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_UI_CALL] event=end stage=WndProc qpc=130 durationMs=30 message=256 parameter=39 serial=7 generation=8',
        '[NAV_REQUEST] serial=7 generation=8 path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_REQUEST] serial=7 generation=9 path="C:\\samples\\32 TIFF\\x.tif"',
        '[TASK_LIFECYCLE] kind=foreground event=start generation=8 ticket=41 path="C:\\samples\\32 TIFF\\x.tif"',
        '[FOREGROUND_DECODE_RESULT] generation=8 ticket=41 hr=0 route=wic path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_FIRST_PRESENT] serial=7 generation=8 qpc=140 source=raster path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_TARGET_VISUAL_ACK] serial=7 generation=8 qpc=150 source=raster path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_TARGET_VISUAL_ACK] serial=7 generation=9 qpc=151 source=raster path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_TARGET_VISUAL_ACK] serial=7 generation=99 qpc=152 source=raster path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_TARGET_VISUAL_ACK] serial=7 generation=8 qpc=153 source=previewcore2d path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_TARGET_VISUAL_ACK] generation=8 qpc=154 source=raster path="C:\\samples\\32 TIFF\\x.tif"',
    ]
    events = parse_navigation_events(sample_lines)
    assert len(events) == 17
    assert events[0]["tag"] == "NAV_REQUEST"
    input_event = next(event for event in events if event["tag"] == "NAV_INPUT")
    assert input_event["fields"]["path"] == r"C:\samples\32 TIFF\x.tif"
    ui_end = next(
        event for event in events
        if event["tag"] == "NAV_UI_CALL" and event["fields"].get("event") == "end"
        and event["fields"].get("stage") == "WndProc"
    )
    assert _event_qpc(ui_end) == 130
    data = [{"file": "a.jpg"}, {"file": "b.mpo", "status": "excluded-from-folder-browse"}]
    entries, excluded = parse_manifest_data(data, Path("."), None)
    assert len(entries) == 1 and len(excluded) == 1
    assert excluded[0]["status"] == MPO_STATUS
    entries = [
        {"label": "a.jpg", "path": r"C:\a.jpg", "exists": True},
        {"label": "x.tif", "path": r"C:\samples\32 TIFF\x.tif", "exists": True},
        {"label": "c.jpg", "path": r"C:\c.jpg", "exists": True},
    ]
    groups = build_fixed_schedule(entries, Path(r"C:\a.jpg"), 3,
                                   ["forward", "reverse", "turnaround"])
    assert [len(group) for group in groups] == [3, 3, 3, 3]
    records = [_new_measurement_record(plan, 150.0) for plan in [
        build_fixed_schedule(entries, Path(r"C:\a.jpg"), 1, ["forward"])[0][0]]]
    records[0].update({
        "posted": True,
        "keydown_qpc_start": 100,
        "keyup_qpc_start": 101,
        "keyup_qpc_end": 110,
    })
    correlation = correlate_navigation_records(records, sample_lines, 150.0)
    assert correlation["correlation_basis"] == "complete-ack-serial-sequence"
    assert correlation["complete_ack_sequence"]["valid"]
    assert records[0]["accepted"] and records[0]["target_ack_qpc"] == 151
    assert records[0]["request_generations"] == [8, 9]
    assert records[0]["ticket"] == 41
    assert any(item["method"] == "nav_request_generation_path"
               and item["tag"] == "TASK_LIFECYCLE"
               for item in records[0]["identity_bindings"])
    assert any(item["tag"] == "FOREGROUND_DECODE_RESULT"
               for item in records[0]["identity_bindings"])
    assert any(item["tag"] == "FOREGROUND_DECODE_RESULT"
               for item in records[0]["decode_events"])
    assert records[0]["previewcore_completion_qpc"] == 153
    assert records[0]["first_present_observed"]
    assert records[0]["target_enddraw_ack_observed"]
    assert records[0]["target_enddraw_ack_within_interval"]
    assert "generation_mismatch" in records[0]["identity_issue_classes"]
    request_map = _build_request_generation_map(events)
    assert _record_for_event(records, events[13], {7: records[0]}, request_map) is records[0]
    assert _record_for_event(records, events[14], {7: records[0]}, request_map) is None
    assert any(item["reason"] == "generation_missing_serial"
               for item in correlation["identity_diagnostics"])
    assert records[0]["ui_call_keydown_end_qpc"] == 130
    assert records[0]["ui_call_keydown_duration_ms"] == 30.0

    def sequence_case(
        ack_specs: list[tuple[int, int, int, str, int]],
        startup_observation: dict[str, Any] | None = None,
    ) -> tuple[
            list[dict[str, Any]], dict[str, Any]]:
        sequence_entries = [
            {"label": "a.jpg", "path": r"C:\seq\a.jpg", "exists": True},
            {"label": "b.jpg", "path": r"C:\seq\b.jpg", "exists": True},
        ]
        sequence_plans = [
            {"schedule_index": 1, "direction": "forward", "direction_spec": "forward",
             "step": 1, "key": VK_RIGHT, "expected_path": r"C:\seq\a.jpg",
             "expected_label": "a.jpg"},
            {"schedule_index": 2, "direction": "reverse", "direction_spec": "reverse",
             "step": 2, "key": VK_LEFT, "expected_path": r"C:\seq\b.jpg",
             "expected_label": "b.jpg"},
        ]
        sequence_records = [_new_measurement_record(plan, 150.0) for plan in sequence_plans]
        for record, send_qpc in zip(sequence_records, (100, 200)):
            record.update({
                "posted": True,
                "expected_exists": True,
                "keydown_qpc_start": send_qpc,
                "keyup_qpc_start": send_qpc + 1,
            })
        sequence_lines = [
            '[NAV_REQUEST] serial=40 generation=1 path="C:\\seq\\startup.jpg"',
            '[NAV_INPUT] serial=41 direction=1 path="C:\\seq\\a.jpg"',
            '[NAV_REQUEST] serial=41 generation=2 path="C:\\seq\\a.jpg"',
            '[NAV_REQUEST] serial=42 generation=3 path="C:\\seq\\b.jpg"',
            '[NAV_REQUEST] serial=43 generation=4 path="C:\\seq\\a.jpg"',
        ]
        for serial, generation, direction, path, qpc in ack_specs:
            sequence_lines.append(
                f'[NAV_INPUT_ACK] serial={serial} generation={generation} '
                f'direction={direction} qpc={qpc} path="{path}"'
            )
        result = correlate_navigation_records(
            sequence_records,
            sequence_lines,
            150.0,
            startup_observation,
        )
        return sequence_records, result

    valid_sequence_records, valid_sequence = sequence_case([
        (41, 2, 1, r"C:\seq\a.jpg", 150),
        (42, 3, -1, r"C:\seq\b.jpg", 250),
    ])
    assert valid_sequence["correlation_basis"] == "complete-ack-serial-sequence"
    assert valid_sequence["complete_ack_sequence"]["valid"]
    assert all(record["accepted"] and record["ui_call_missing"]
               for record in valid_sequence_records)

    observed_sequence_records, observed_sequence = sequence_case(
        [(41, 2, 1, r"C:\seq\a.jpg", 150),
         (42, 3, -1, r"C:\seq\b.jpg", 250)],
        successful_observation,
    )
    assert observed_sequence["correlation_basis"] == "complete-ack-serial-sequence"
    assert observed_sequence["complete_ack_sequence"]["startup_base_source"] == (
        "controlled-startup-serial-observation")
    assert observed_sequence["complete_ack_sequence"]["startup_base_serial"] == 40
    assert all(record["accepted"] for record in observed_sequence_records)

    failed_observation_records, failed_observation_result = sequence_case(
        [(41, 2, 1, r"C:\seq\a.jpg", 150),
         (42, 3, -1, r"C:\seq\b.jpg", 250)],
        failed_observation,
    )
    assert failed_observation_result["correlation_basis"] == "strict-wndproc-fifo"
    assert failed_observation_result["complete_ack_sequence"]["reason"] == (
        "startup_serial_observation_proven")
    assert not any(record["accepted"] for record in failed_observation_records)

    rejected_sequence_cases = [
        # Fewer ACKs than successful sends.
        [(41, 2, 1, r"C:\seq\a.jpg", 150)],
        # An extra ACK makes the sequence count non-bijective.
        [(41, 2, 1, r"C:\seq\a.jpg", 150),
         (42, 3, -1, r"C:\seq\b.jpg", 250),
         (43, 4, 1, r"C:\seq\a.jpg", 350)],
        # The ordinal path does not match the sender plan/request identity.
        [(41, 2, 1, r"C:\seq\a.jpg", 150),
         (42, 3, -1, r"C:\seq\a.jpg", 250)],
        # The ordinal direction does not match the sender plan.
        [(41, 2, 1, r"C:\seq\a.jpg", 150),
         (42, 3, 1, r"C:\seq\b.jpg", 250)],
        # The serial sequence has a gap and is not inferred from the path.
        [(41, 2, 1, r"C:\seq\a.jpg", 150),
         (43, 4, -1, r"C:\seq\b.jpg", 250)],
    ]
    for rejected_specs in rejected_sequence_cases:
        rejected_records, rejected = sequence_case(rejected_specs)
        assert rejected["correlation_basis"] == "strict-wndproc-fifo"
        assert not rejected["complete_ack_sequence"]["valid"]
        assert not any(record["accepted"] for record in rejected_records)

    stale_record = _new_measurement_record({
        "schedule_index": 1,
        "direction": "forward",
        "direction_spec": "forward",
        "step": 1,
        "key": VK_RIGHT,
        "expected_path": r"C:\seq\a.jpg",
        "expected_label": "a.jpg",
    }, 150.0)
    stale_record.update({
        "posted": True,
        "keydown_qpc_start": 100,
        "accepted": True,
        "serial": 41,
        "target_ack_observed": True,
        "target_enddraw_ack_observed": True,
        "status": "target_enddraw_ack_observed",
    })
    correlate_navigation_records([stale_record], [], 150.0)
    assert not stale_record["accepted"] and stale_record["serial"] is None
    assert not stale_record["target_enddraw_ack_observed"]

    assert _decode_failure(parse_navigation_events(["[SOURCE_DECODE_DONE] hr=0x800704C7"])[0]) == "decode_cancelled"
    assert _decode_failure(parse_navigation_events(["[SOURCE_DECODE_DONE] timeout=1 hr=0"])[0]) == "decode_timeout"
    assert _decode_failure(parse_navigation_events(["[SOURCE_DECODE_DONE] hr=0xC00D5212"])[0]) == "codec_unavailable"
    ambiguous_same_generation_paths = parse_navigation_events([
        '[NAV_REQUEST] serial=10 generation=20 path="C:\\samples\\a.jpg"',
        '[NAV_REQUEST] serial=11 generation=20 path="C:\\samples\\b.jpg"',
        '[FOREGROUND_DECODE_RESULT] generation=20 ticket=1 hr=0 path="C:\\samples\\a.jpg"',
    ])
    ambiguous_record = _new_measurement_record(
        {"schedule_index": 1, "direction": "forward", "direction_spec": "forward",
         "step": 1, "key": VK_RIGHT, "expected_path": r"C:\samples\a.jpg",
         "expected_label": "a.jpg"},
        150.0)
    ambiguous_match, ambiguous_reason = _event_record_match(
        ambiguous_same_generation_paths[2],
        {10: ambiguous_record},
        _build_request_generation_map(ambiguous_same_generation_paths),
    )
    assert ambiguous_match is None and ambiguous_reason == "generation_path_ambiguous"
    ambiguous_same_request = parse_navigation_events([
        '[NAV_REQUEST] serial=12 generation=21 path="C:\\samples\\a.jpg"',
        '[NAV_REQUEST] serial=13 generation=21 path="C:\\samples\\a.jpg"',
        '[TASK_LIFECYCLE] kind=foreground event=start generation=21 ticket=2 path="C:\\samples\\a.jpg"',
    ])
    ambiguous_match, ambiguous_reason = _event_record_match(
        ambiguous_same_request[2],
        {12: ambiguous_record},
        _build_request_generation_map(ambiguous_same_request),
    )
    assert ambiguous_match is None and ambiguous_reason == "generation_path_ambiguous"
    missing_generation_event = parse_navigation_events([
        '[TASK_LIFECYCLE] kind=foreground event=start ticket=3 path="C:\\samples\\a.jpg"',
    ])[0]
    _, missing_generation_reason = _event_record_match(
        missing_generation_event, {10: ambiguous_record},
        _build_request_generation_map(ambiguous_same_generation_paths),
    )
    assert missing_generation_reason == "generation_missing"
    missing_path_event = parse_navigation_events([
        '[FOREGROUND_DECODE_RESULT] generation=20 ticket=4 hr=0',
    ])[0]
    _, missing_path_reason = _event_record_match(
        missing_path_event, {10: ambiguous_record},
        _build_request_generation_map(ambiguous_same_generation_paths),
    )
    assert missing_path_reason == "path_missing"
    first_only = _new_measurement_record(
        build_fixed_schedule(entries, Path(r"C:\a.jpg"), 1, ["forward"])[0][0], 150.0)
    first_only.update({
        "posted": True,
        "expected_exists": True,
        "keydown_qpc_start": 300,
        "keyup_qpc_start": 301,
    })
    first_only_lines = [
        '[NAV_REQUEST] serial=8 generation=10 path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_UI_CALL] event=begin stage=WndProc qpc=300 message=256 parameter=39 serial=8 generation=10',
        '[NAV_INPUT] serial=8 direction=1 path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_INPUT_ACK] serial=8 generation=10 qpc=320 path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_UI_CALL] event=end stage=WndProc qpc=330 durationMs=30 message=256 parameter=39 serial=8 generation=10',
        '[NAV_FIRST_PRESENT] serial=8 generation=10 qpc=340 source=raster path="C:\\samples\\32 TIFF\\x.tif"',
    ]
    first_correlation = correlate_navigation_records([first_only], first_only_lines, 150.0)
    assert first_only["accepted"] and first_only["first_present_observed"]
    assert not first_only["target_enddraw_ack_observed"]
    assert first_only["status"] == "first_present_only"
    assert first_correlation["unmatched_event_count"] == 0
    missing_ui = _new_measurement_record(
        build_fixed_schedule(entries, Path(r"C:\a.jpg"), 1, ["forward"])[0][0], 150.0)
    missing_ui.update({"posted": True, "keydown_qpc_start": 400, "keyup_qpc_start": 401})
    missing_ui_lines = [
        '[NAV_REQUEST] serial=9 generation=11 path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_UI_CALL] event=begin stage=Navigate qpc=400 message=256 parameter=39 serial=9 generation=11',
        '[NAV_UI_CALL] event=end stage=Navigate qpc=410 durationMs=10 message=256 parameter=39 serial=9 generation=11',
        '[NAV_INPUT_ACK] serial=9 generation=11 qpc=420 path="C:\\samples\\32 TIFF\\x.tif"',
        '[NAV_TARGET_VISUAL_ACK] serial=9 generation=11 qpc=430 source=raster path="C:\\samples\\32 TIFF\\x.tif"',
    ]
    missing_correlation = correlate_navigation_records([missing_ui], missing_ui_lines, 150.0)
    assert missing_ui["ui_call_missing"] and not missing_ui["accepted"]
    assert not missing_ui["target_enddraw_ack_observed"]
    assert missing_ui["status"] == "ui_call_missing"
    assert missing_correlation["event_counts"]["nav_request"] == 1
    strict_record = _new_measurement_record(
        build_fixed_schedule(entries, Path(r"C:\a.jpg"), 1, ["forward"])[0][0], 150.0)
    strict_record.update({"posted": True, "keydown_qpc_start": 200, "keyup_qpc_start": 201})
    strict = correlate_navigation_records(
        [strict_record],
        ["[NAV_UI_CALL] event=begin stage=WndProc qpc=100 message=256 parameter=39"],
        150.0,
    )
    assert strict["unmatched_event_count"] >= 1
    assert strict_record["ui_call_missing"] and not strict_record["accepted"]
    print("benchmark_navigation_sla parser self-tests: PASS")


def main() -> int:
    args = parse_args()
    if args.self_test:
        run_parser_self_tests()
        return 0
    if args.interval_ms is None:
        return _run_legacy(args)
    return _run_fixed(args)


if __name__ == "__main__":
    raise SystemExit(main())
