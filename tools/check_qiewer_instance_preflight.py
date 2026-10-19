from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import os
import sys


if sys.platform != "win32":
    raise SystemExit("Windows only")

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
TH32CS_SNAPPROCESS = 0x00000002
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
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


def same_executable(path: str, target: str) -> bool:
    # The preflight never terminates user processes; it only reports ownership conflicts.
    if path == "<unavailable>":
        # No guessed process ownership: an uninspectable Qiewer may own target.
        return True
    left = os.path.normcase(os.path.realpath(os.path.abspath(path)))
    right = os.path.normcase(os.path.realpath(os.path.abspath(target)))
    if left == right:
        return True
    try:
        return os.path.samefile(left, right)
    except OSError:
        return False


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Only report Qiewer instances that may conflict with a specific artifact."
    )
    parser.add_argument("--target", help="Executable artifact that will be built, deployed, or launched")
    args = parser.parse_args()
    found = find_qiewer_processes()
    if not args.target:
        if not found:
            print("[OK] Qiewer instance preflight: no running Qiewer.exe")
            return 0
        print("[ERROR] TEST ENVIRONMENT CONTAMINATED")
        print("Close the listed instances yourself and retry; preflight never terminates user processes.")
        for pid, path in found:
            print(f"PID={pid} PATH={path}")
        return 23

    conflicts = [(pid, path) for pid, path in found
                 if same_executable(path, args.target)]
    ignored = [(pid, path) for pid, path in found
               if path != "<unavailable>" and not same_executable(path, args.target)]
    for pid, path in ignored:
        print(f"[INFO] Unrelated Qiewer.exe PID={pid} PATH={path}")
    if not conflicts:
        print(f"[OK] No Qiewer instance conflicts with artifact {args.target!r}")
        return 0

    print(f"[BLOCKED] Cannot operate on {args.target!r}: potentially conflicting instances exist.")
    for pid, path in conflicts:
        print(f"[BLOCKED] Qiewer.exe PID={pid} PATH={path}")
    print("[BLOCKED] No process was terminated; close the affected instance yourself.")
    return 23


if __name__ == "__main__":
    raise SystemExit(main())
