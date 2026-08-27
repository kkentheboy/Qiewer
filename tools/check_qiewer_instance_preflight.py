from __future__ import annotations

import ctypes
from ctypes import wintypes
import sys
import time


if sys.platform != "win32":
    raise SystemExit("Windows only")

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
TH32CS_SNAPPROCESS = 0x00000002
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PROCESS_TERMINATE = 0x0001
SYNCHRONIZE = 0x00100000
WAIT_OBJECT_0 = 0x00000000
WAIT_TIMEOUT = 0x00000102
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wintypes.DWORD),
        ("cntUsage", wintypes.DWORD),
        ("th32ProcessID", wintypes.DWORD),
        ("th32DefaultHeapID", ctypes.c_size_t),
        ("th32ModuleID", wintypes.DWORD),
        ("cntThreads", wintypes.DWORD),
        ("th32ParentProcessID", wintypes.DWORD),
        ("pcPriClassBase", wintypes.LONG),
        ("dwFlags", wintypes.DWORD),
        ("szExeFile", wintypes.WCHAR * 260),
    ]


kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
kernel32.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
kernel32.Process32FirstW.restype = wintypes.BOOL
kernel32.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
kernel32.Process32NextW.restype = wintypes.BOOL
kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
kernel32.OpenProcess.restype = wintypes.HANDLE
kernel32.QueryFullProcessImageNameW.argtypes = [
    wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)
]
kernel32.QueryFullProcessImageNameW.restype = wintypes.BOOL
kernel32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
kernel32.TerminateProcess.restype = wintypes.BOOL
kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
kernel32.WaitForSingleObject.restype = wintypes.DWORD
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.CloseHandle.restype = wintypes.BOOL


def process_path(pid: int) -> str:
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not handle:
        return "<unavailable>"
    try:
        size = wintypes.DWORD(32768)
        buffer = ctypes.create_unicode_buffer(size.value)
        if not kernel32.QueryFullProcessImageNameW(handle, 0, buffer, ctypes.byref(size)):
            return "<unavailable>"
        return buffer.value
    finally:
        kernel32.CloseHandle(handle)


def find_qiewer_processes() -> list[tuple[int, str]]:
    snapshot = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if snapshot == INVALID_HANDLE_VALUE:
        raise OSError(ctypes.get_last_error(), "CreateToolhelp32Snapshot failed")
    found: list[tuple[int, str]] = []
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(entry)
        more = bool(kernel32.Process32FirstW(snapshot, ctypes.byref(entry)))
        while more:
            if entry.szExeFile.casefold() == "qiewer.exe":
                pid = int(entry.th32ProcessID)
                found.append((pid, process_path(pid)))
            more = bool(kernel32.Process32NextW(snapshot, ctypes.byref(entry)))
    finally:
        kernel32.CloseHandle(snapshot)
    return found


def terminate_qiewer(pid: int) -> tuple[bool, str]:
    handle = kernel32.OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, False, pid)
    if not handle:
        error = ctypes.get_last_error()
        return False, f"OpenProcess failed: WinError {error}"
    try:
        if not kernel32.TerminateProcess(handle, 0):
            error = ctypes.get_last_error()
            return False, f"TerminateProcess failed: WinError {error}"
        wait = kernel32.WaitForSingleObject(handle, 3000)
        if wait == WAIT_OBJECT_0:
            return True, "terminated"
        if wait == WAIT_TIMEOUT:
            return False, "process did not exit within 3000 ms"
        return False, f"WaitForSingleObject returned 0x{wait:08X}"
    finally:
        kernel32.CloseHandle(handle)


def main() -> int:
    found = find_qiewer_processes()
    if not found:
        print("[OK] Qiewer instance preflight: no running Qiewer.exe")
        return 0

    print("[INFO] Qiewer instance preflight: force-closing running Qiewer.exe before Release/GUI validation")
    failed: list[tuple[int, str, str]] = []
    for pid, path in found:
        ok, detail = terminate_qiewer(pid)
        if ok:
            print(f"[OK] Force-closed Qiewer.exe PID={pid} PATH={path}")
        else:
            failed.append((pid, path, detail))
            print(f"[ERROR] Failed to close Qiewer.exe PID={pid} PATH={path}: {detail}")

    # Give Windows a brief chance to retire process objects and release mapped files,
    # then verify by process name rather than assuming TerminateProcess was enough.
    time.sleep(0.15)
    remaining = find_qiewer_processes()
    if failed or remaining:
        print("[ERROR] TEST ENVIRONMENT CONTAMINATED")
        print("Release/GUI validation cannot continue because one or more Qiewer.exe processes could not be terminated.")
        seen = {pid for pid, _, _ in failed}
        for pid, path, detail in failed:
            print(f"PID={pid} PATH={path} ERROR={detail}")
        for pid, path in remaining:
            if pid not in seen:
                print(f"PID={pid} PATH={path} ERROR=still running after forced close")
        return 23

    print("[OK] Qiewer instance preflight: all running Qiewer.exe processes were force-closed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
