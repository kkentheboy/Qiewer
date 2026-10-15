"""Protect Qiewer's real temporary-group export cancellation contract.

Static inspection ensures the production copy uses CopyFileExW with an
exclusive destination and never removes an unowned destination by path.
On Windows, the native API behaviors used by production are exercised with
isolated test-owned files (not user data).
"""
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / "src" / "main.cpp"
source = MAIN.read_text(encoding="utf-8")
start = source.index("bool CopyTemporaryGroupFileCancelable(")
end = source.index("static std::wstring UniqueTemporaryGroupExportPath(", start)
copy_body = source[start:end]
progress_start = source.index("static DWORD CALLBACK TemporaryGroupCopyProgress(")
progress_end = source.index("bool CopyTemporaryGroupFileCancelable(", progress_start)
callback_body = source[progress_start:progress_end]

checks = {
    "copy uses no-overwrite": "COPY_FILE_FAIL_IF_EXISTS" in copy_body,
    "copy uses cancellation callback": "CopyFileExW(" in copy_body and
        "TemporaryGroupCopyProgress" in copy_body,
    "callback requests Windows deletion of its own partial output":
        "PROGRESS_CANCEL" in callback_body,
    "no unowned destination deletion on cancel": "DeleteFileW(target.c_str())" not in copy_body,
}
for title, ok in checks.items():
    if not ok:
        raise AssertionError(title)

if sys.platform == "win32":
    import ctypes
    from ctypes import wintypes

    PROGRESS_CONTINUE = 0
    PROGRESS_CANCEL = 1
    COPY_FILE_FAIL_IF_EXISTS = 0x00000001
    PROGRESS_CB = ctypes.WINFUNCTYPE(
        wintypes.DWORD,
        ctypes.c_int64, ctypes.c_int64, ctypes.c_int64, ctypes.c_int64,
        wintypes.DWORD, wintypes.DWORD,
        wintypes.HANDLE, wintypes.HANDLE, ctypes.c_void_p,
    )
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    copy = kernel32.CopyFileExW
    copy.argtypes = (
        wintypes.LPCWSTR, wintypes.LPCWSTR, PROGRESS_CB,
        ctypes.c_void_p, ctypes.POINTER(wintypes.BOOL), wintypes.DWORD,
    )
    copy.restype = wintypes.BOOL

    @PROGRESS_CB
    def proceed(*_args):
        return PROGRESS_CONTINUE

    @PROGRESS_CB
    def cancel(*_args):
        return PROGRESS_CANCEL

    with tempfile.TemporaryDirectory(prefix="qiewer-export-cancel-") as temp:
        root = Path(temp)
        src = root / "source.bin"
        target = root / "output.bin"
        src.write_bytes(b"\x42" * (4 * 1024 * 1024))
        sentinel = b"foreign file: must never be removed or overwritten"
        target.write_bytes(sentinel)

        # The exact flag used in production rejects an occupied destination;
        # the app must not turn that rejection into a path-based deletion.
        assert not copy(str(src), str(target), proceed, None, None,
                        COPY_FILE_FAIL_IF_EXISTS), "copy unexpectedly overwrote foreign target"
        assert target.read_bytes() == sentinel, "foreign target was changed"

        target.unlink()  # the test owns this exact sentinel
        assert not copy(str(src), str(target), cancel, None, None,
                        COPY_FILE_FAIL_IF_EXISTS), "cancel callback unexpectedly succeeded"
        assert not target.exists(), "PROGRESS_CANCEL did not remove partial copy"

print("Qiewer temporary-group export cancel contract: OK")
