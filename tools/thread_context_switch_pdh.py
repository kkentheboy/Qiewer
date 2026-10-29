"""Read one thread's raw Context Switches counter through PDH.

The module deliberately returns only the requested PID/TID. PDH's wildcard
arrays contain all thread instances internally; rows for every other thread
are discarded immediately and are never returned or persisted.

This value is a thread scheduling/context-switch proxy, not an exact count of
mutex wakeups. It uses the PERF_COUNTER_COUNTER raw numerator (FirstValue),
whose delta is useful across samples. No services, ETW sessions, privileges,
or performance settings are changed.
"""
from __future__ import annotations

import ctypes
from ctypes import wintypes
import os
import time
from typing import Any


ERROR_SUCCESS = 0
PDH_MORE_DATA = 0x800007D2
PDH_CSTATUS_VALID_DATA = 0x00000000
PDH_CSTATUS_NEW_DATA = 0x00000001

COUNTER_PATHS = {
    "pid": r"\Thread(*)\ID Process",
    "tid": r"\Thread(*)\ID Thread",
    "switches": r"\Thread(*)\Context Switches/sec",
}
SOURCE = r"PDH \Thread(*)\Context Switches/sec raw FirstValue (PERF_COUNTER_COUNTER numerator)"


class FILETIME(ctypes.Structure):
    _fields_ = [("dwLowDateTime", wintypes.DWORD), ("dwHighDateTime", wintypes.DWORD)]


class PDH_RAW_COUNTER(ctypes.Structure):
    _fields_ = [
        ("CStatus", wintypes.DWORD),
        ("TimeStamp", FILETIME),
        ("FirstValue", ctypes.c_longlong),
        ("SecondValue", ctypes.c_longlong),
        ("MultiCount", wintypes.DWORD),
    ]


class PDH_RAW_COUNTER_ITEM_W(ctypes.Structure):
    _fields_ = [("szName", wintypes.LPWSTR), ("RawValue", PDH_RAW_COUNTER)]


def _status_text(status: int) -> str:
    return f"0x{status & 0xFFFFFFFF:08X}"


class ThreadContextSwitchPdh:
    """A reusable PDH query with `read(pid, tid)` and no non-target output."""

    def __init__(self) -> None:
        if os.name != "nt":
            raise OSError("PDH thread counters are available only on Windows")

        self._pdh = ctypes.WinDLL("pdh", use_last_error=True)
        self._pdh.PdhOpenQueryW.argtypes = [wintypes.LPCWSTR, ctypes.c_size_t,
                                            ctypes.POINTER(wintypes.HANDLE)]
        self._pdh.PdhOpenQueryW.restype = wintypes.DWORD
        self._pdh.PdhAddEnglishCounterW.argtypes = [wintypes.HANDLE, wintypes.LPCWSTR,
                                                   ctypes.c_size_t,
                                                   ctypes.POINTER(wintypes.HANDLE)]
        self._pdh.PdhAddEnglishCounterW.restype = wintypes.DWORD
        self._pdh.PdhCollectQueryData.argtypes = [wintypes.HANDLE]
        self._pdh.PdhCollectQueryData.restype = wintypes.DWORD
        self._pdh.PdhGetRawCounterArrayW.argtypes = [
            wintypes.HANDLE,
            ctypes.POINTER(wintypes.DWORD),
            ctypes.POINTER(wintypes.DWORD),
            ctypes.POINTER(PDH_RAW_COUNTER_ITEM_W),
        ]
        self._pdh.PdhGetRawCounterArrayW.restype = wintypes.DWORD
        self._pdh.PdhCloseQuery.argtypes = [wintypes.HANDLE]
        self._pdh.PdhCloseQuery.restype = wintypes.DWORD

        self._query = wintypes.HANDLE()
        status = self._pdh.PdhOpenQueryW(None, 0, ctypes.byref(self._query))
        if status != ERROR_SUCCESS:
            raise OSError(f"PdhOpenQueryW failed: {_status_text(status)}")

        self._counters: dict[str, wintypes.HANDLE] = {}
        try:
            for name, path in COUNTER_PATHS.items():
                counter = wintypes.HANDLE()
                status = self._pdh.PdhAddEnglishCounterW(
                    self._query, path, 0, ctypes.byref(counter))
                if status != ERROR_SUCCESS:
                    raise OSError(
                        f"PdhAddEnglishCounterW({name}) failed: {_status_text(status)}")
                self._counters[name] = counter
        except Exception:
            self.close()
            raise

    def close(self) -> None:
        query = getattr(self, "_query", None)
        if query and query.value:
            self._pdh.PdhCloseQuery(query)
            self._query = wintypes.HANDLE()

    def __enter__(self) -> "ThreadContextSwitchPdh":
        return self

    def __exit__(self, _exc_type: Any, _exc: Any, _tb: Any) -> None:
        self.close()

    def _raw_rows(self, counter: wintypes.HANDLE):
        # The API documents a size query followed by a data call. Retry a few
        # times if the thread-instance set grows between those calls.
        for _attempt in range(4):
            byte_count = wintypes.DWORD(0)
            item_count = wintypes.DWORD(0)
            status = self._pdh.PdhGetRawCounterArrayW(
                counter, ctypes.byref(byte_count), ctypes.byref(item_count), None)
            if status != PDH_MORE_DATA or byte_count.value == 0:
                raise OSError(
                    f"PdhGetRawCounterArrayW(size) failed: {_status_text(status)}")

            storage = ctypes.create_string_buffer(byte_count.value)
            items = ctypes.cast(storage, ctypes.POINTER(PDH_RAW_COUNTER_ITEM_W))
            actual_bytes = wintypes.DWORD(byte_count.value)
            item_count = wintypes.DWORD(0)
            status = self._pdh.PdhGetRawCounterArrayW(
                counter, ctypes.byref(actual_bytes), ctypes.byref(item_count), items)
            if status == PDH_MORE_DATA:
                continue
            if status != ERROR_SUCCESS:
                raise OSError(
                    f"PdhGetRawCounterArrayW(data) failed: {_status_text(status)}")

            # Yield rows one at a time. The PDH buffer necessarily contains its
            # wildcard result set while the API call is being processed, but
            # Python retains no row collection after each item is yielded.
            for index in range(item_count.value):
                item = items[index]
                if not item.szName:
                    continue
                instance_name = ctypes.wstring_at(item.szName)
                yield instance_name, (
                    int(item.RawValue.CStatus), int(item.RawValue.FirstValue))
            return
        raise OSError("PDH raw array changed size repeatedly while reading")

    def read(self, pid: int, tid: int) -> dict[str, Any]:
        """Return one matching thread's raw switch count, source, and read cost."""
        started_ns = time.perf_counter_ns()
        result: dict[str, Any] = {
            "pid": int(pid),
            "tid": int(tid),
            "counter": None,
            "available": False,
            "cost_ns": 0,
            "source": SOURCE,
            "error": None,
        }
        try:
            status = self._pdh.PdhCollectQueryData(self._query)
            if status != ERROR_SUCCESS:
                result["error"] = f"PdhCollectQueryData failed: {_status_text(status)}"
                return result

            target_pid_instances: dict[str, int] = {}
            for instance_name, (counter_status, instance_pid) in self._raw_rows(
                    self._counters["pid"]):
                if instance_pid == pid:
                    target_pid_instances[instance_name] = counter_status

            target_instance = None
            for instance_name, (counter_status, instance_tid) in self._raw_rows(
                    self._counters["tid"]):
                if instance_name not in target_pid_instances or instance_tid != tid:
                    continue
                if counter_status not in (
                        PDH_CSTATUS_VALID_DATA, PDH_CSTATUS_NEW_DATA):
                    result["error"] = (
                        "matching PDH TID instance has invalid raw counter status")
                    return result
                pid_status = target_pid_instances[instance_name]
                if pid_status not in (
                        PDH_CSTATUS_VALID_DATA, PDH_CSTATUS_NEW_DATA):
                    result["error"] = (
                        "matching PDH PID instance has invalid raw counter status")
                    return result
                target_instance = instance_name
                break

            if target_instance is not None:
                for instance_name, (counter_status, switch_count) in self._raw_rows(
                        self._counters["switches"]):
                    if instance_name != target_instance:
                        continue
                    if counter_status not in (
                            PDH_CSTATUS_VALID_DATA, PDH_CSTATUS_NEW_DATA):
                        result["error"] = (
                            "matching PDH switch instance has invalid raw counter status")
                        return result
                    if switch_count < 0:
                        result["error"] = "matching PDH raw switch count was negative"
                        return result
                    result["counter"] = switch_count
                    result["available"] = True
                    return result

            result["error"] = "requested PID/TID instance was not present in the PDH arrays"
            return result
        except OSError as error:
            result["error"] = str(error)
            return result
        finally:
            result["cost_ns"] = time.perf_counter_ns() - started_ns


def _current_thread_id() -> int:
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.GetCurrentThreadId.argtypes = []
    kernel32.GetCurrentThreadId.restype = wintypes.DWORD
    return int(kernel32.GetCurrentThreadId())


def self_probe() -> dict[str, Any]:
    """Read this process/thread, sleep to allow scheduler switches, read again."""
    pid = os.getpid()
    tid = _current_thread_id()
    with ThreadContextSwitchPdh() as probe:
        before = probe.read(pid, tid)
        after = before
        for _ in range(5):
            time.sleep(0.03)
            after = probe.read(pid, tid)
            if before["available"] and after["available"] and \
                    int(after["counter"]) > int(before["counter"]):
                break
    return {
        "pid": pid,
        "tid": tid,
        "before": before,
        "after": after,
        "delta": (
            int(after["counter"]) - int(before["counter"])
            if before["available"] and after["available"] else None
        ),
        "interpretation": "thread context-switch scheduling proxy, not exact mutex wakeups",
    }


if __name__ == "__main__":
    import json

    probe_result = self_probe()
    print(json.dumps(probe_result, ensure_ascii=False, indent=2))
