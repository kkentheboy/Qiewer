from __future__ import annotations

import ctypes
from ctypes import wintypes
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time


if __name__ == "__main__" and __import__("sys").platform != "win32":
    raise SystemExit("Windows only")

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

WM_COMMAND = 0x0111
WM_CLOSE = 0x0010
WM_NULL = 0x0000
BM_CLICK = 0x00F5
SMTO_ABORTIFHUNG = 0x0002
kOperationInvert = 1120
kButtonSave = 1012

EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
EnumChildProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user32.EnumWindows.argtypes = [EnumWindowsProc, wintypes.LPARAM]
user32.EnumWindows.restype = wintypes.BOOL
user32.EnumChildWindows.argtypes = [wintypes.HWND, EnumChildProc, wintypes.LPARAM]
user32.EnumChildWindows.restype = wintypes.BOOL
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.GetWindowThreadProcessId.restype = wintypes.DWORD
user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetClassNameW.restype = ctypes.c_int
user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int
user32.IsWindow.argtypes = [wintypes.HWND]
user32.IsWindow.restype = wintypes.BOOL
user32.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.SendMessageW.restype = ctypes.c_ssize_t
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.PostMessageW.restype = wintypes.BOOL
user32.SendMessageTimeoutW.argtypes = [
    wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
    wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t),
]
user32.SendMessageTimeoutW.restype = wintypes.LPARAM
kernel32.WritePrivateProfileStringW.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.LPCWSTR]
kernel32.WritePrivateProfileStringW.restype = wintypes.BOOL


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def settings_path() -> Path:
    root = os.environ.get("LOCALAPPDATA")
    if not root:
        raise AssertionError("LOCALAPPDATA is unavailable")
    return Path(root) / "Qiewer" / "settings.ini"


class SettingsSnapshot:
    def __init__(self) -> None:
        self.path = settings_path()
        self.existed = self.path.is_file()
        self.data = self.path.read_bytes() if self.existed else b""

    def set_overwrite(self, enabled: bool) -> None:
        self.path.parent.mkdir(parents=True, exist_ok=True)
        if not kernel32.WritePrivateProfileStringW(
            "Editing", "OverwriteOriginal", "1" if enabled else "0", str(self.path)
        ):
            raise OSError(ctypes.get_last_error(), "WritePrivateProfileStringW failed")
        # Flush Win32's profile cache so the next Qiewer process sees the test setting.
        if not kernel32.WritePrivateProfileStringW(None, None, None, str(self.path)):
            raise OSError(ctypes.get_last_error(), "settings profile flush failed")

    def restore(self) -> None:
        if self.existed:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            self.path.write_bytes(self.data)
        else:
            try:
                self.path.unlink()
            except FileNotFoundError:
                pass


def window_text(hwnd: int) -> str:
    buffer = ctypes.create_unicode_buffer(512)
    user32.GetWindowTextW(hwnd, buffer, len(buffer))
    return buffer.value


def class_name(hwnd: int) -> str:
    buffer = ctypes.create_unicode_buffer(128)
    user32.GetClassNameW(hwnd, buffer, len(buffer))
    return buffer.value


def windows_for_pid(pid: int) -> list[int]:
    result: list[int] = []

    @EnumWindowsProc
    def callback(hwnd: int, _: int) -> bool:
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindow(hwnd):
            result.append(hwnd)
        return True

    user32.EnumWindows(callback, 0)
    return result


def child_windows(hwnd: int) -> list[int]:
    result: list[int] = []

    @EnumChildProc
    def callback(child: int, _: int) -> bool:
        result.append(child)
        return True

    user32.EnumChildWindows(hwnd, callback, 0)
    return result


def find_main_window(pid: int, timeout: float = 10.0) -> int:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for hwnd in windows_for_pid(pid):
            if class_name(hwnd) == "QiewerWindow":
                return hwnd
        time.sleep(0.05)
    raise AssertionError(f"QiewerWindow not found for pid={pid}")


def click_button_for_pid(pid: int, caption: str) -> bool:
    for top in windows_for_pid(pid):
        for hwnd in [top, *child_windows(top)]:
            if window_text(hwnd).strip() == caption:
                user32.SendMessageW(hwnd, BM_CLICK, 0, 0)
                return True
    return False


def close_process(process: subprocess.Popen[bytes], pid: int) -> None:
    for _ in range(50):
        for caption in ("取消", "确定", "否", "不保存"):
            click_button_for_pid(pid, caption)
        main = next((hwnd for hwnd in windows_for_pid(pid) if class_name(hwnd) == "QiewerWindow"), 0)
        if main:
            user32.PostMessageW(main, WM_CLOSE, 0, 0)
        if process.poll() is not None:
            return
        time.sleep(0.1)
    process.kill()
    process.wait(timeout=5)


def launch_edit(exe: Path, work: Path) -> tuple[subprocess.Popen[bytes], int]:
    process = subprocess.Popen([str(exe), str(work)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    hwnd = find_main_window(process.pid)
    time.sleep(1.5)
    response = ctypes.c_size_t()
    if not user32.SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 3000, ctypes.byref(response)):
        close_process(process, process.pid)
        raise AssertionError("Qiewer window is not responsive")
    if not user32.PostMessageW(hwnd, WM_COMMAND, kOperationInvert, 0):
        close_process(process, process.pid)
        raise AssertionError("invert command failed")
    time.sleep(0.5)
    if not user32.PostMessageW(hwnd, WM_COMMAND, kButtonSave, 0):
        close_process(process, process.pid)
        raise AssertionError("save command failed")
    return process, hwnd


def wait_for_new_png(folder: Path, source: Path, before: set[Path], pid: int, process: subprocess.Popen[bytes]) -> Path:
    deadline = time.monotonic() + 20.0
    while time.monotonic() < deadline:
        click_button_for_pid(pid, "保存为副本")
        for candidate in folder.glob("*.png"):
            if candidate != source and candidate not in before and candidate.stat().st_size > 8:
                if candidate.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n":
                    return candidate
        if process.poll() is not None:
            raise AssertionError(f"Qiewer exited during copy save: {process.returncode}")
        time.sleep(0.1)
    raise AssertionError("timed out waiting for PNG copy save")


def run_copy_case(exe: Path, source: Path, root: Path) -> None:
    work = root / "copy_case.png"
    shutil.copy2(source, work)
    original_hash = sha256(work)
    before = set(root.glob("*.png"))
    process, _ = launch_edit(exe, work)
    try:
        output = wait_for_new_png(root, work, before, process.pid, process)
        if sha256(work) != original_hash:
            raise AssertionError("default copy-save modified the source PNG")
        if output.read_bytes()[:8] != b"\x89PNG\r\n\x1a\n":
            raise AssertionError("copy-save did not produce a valid PNG signature")
        print(f"[OK] default PNG copy-save passed: {output.name}")
    finally:
        close_process(process, process.pid)


def run_overwrite_case(exe: Path, source: Path, root: Path) -> None:
    work = root / "overwrite_case.png"
    shutil.copy2(source, work)
    before_hash = sha256(work)
    before_mtime = work.stat().st_mtime_ns
    process, _ = launch_edit(exe, work)
    try:
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            if work.is_file() and work.stat().st_size > 8:
                current_hash = sha256(work)
                if current_hash != before_hash or work.stat().st_mtime_ns != before_mtime:
                    break
            if process.poll() is not None:
                raise AssertionError(f"Qiewer exited during overwrite save: {process.returncode}")
            time.sleep(0.1)
        else:
            raise AssertionError("timed out waiting for explicit PNG overwrite")
        if work.read_bytes()[:8] != b"\x89PNG\r\n\x1a\n":
            raise AssertionError("PNG overwrite did not produce a valid PNG signature")
        print(f"[OK] explicit PNG overwrite passed: {work.name}")
    finally:
        close_process(process, process.pid)


def main() -> int:
    argv = __import__("sys").argv
    if len(argv) < 3:
        print("usage: test_png_edit_save.py <Qiewer.exe> <source.png>")
        return 2
    exe = Path(argv[1]).resolve()
    source = Path(argv[2]).resolve()
    if not exe.is_file() or not source.is_file():
        print(f"[ERROR] missing exe/source: {exe} / {source}")
        return 2

    snapshot = SettingsSnapshot()
    try:
        with tempfile.TemporaryDirectory(prefix="qiewer_png_edit_save_") as temp_dir:
            root = Path(temp_dir)
            snapshot.set_overwrite(False)
            run_copy_case(exe, source, root)
            snapshot.set_overwrite(True)
            run_overwrite_case(exe, source, root)
        return 0
    finally:
        snapshot.restore()


if __name__ == "__main__":
    raise SystemExit(main())
