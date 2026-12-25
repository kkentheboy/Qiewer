#!/usr/bin/env python3
"""Check that release/build cleanup never guesses process ownership."""

from __future__ import annotations

import os
from dataclasses import dataclass
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
PREFLIGHT = ROOT / "tools" / "check_qiewer_instance_preflight.py"
RELEASE_CORE = ROOT / "build_release_core.bat"
QIEWER_BUILD = ROOT / "tools" / "vscode_build.bat"
PREVIEW_BUILD = ROOT / "external" / "QiewerAdvancedPreview" / "tools" / "vscode_build.bat"


def _read(path: Path) -> str:
    with path.open("r", encoding="utf-8-sig", newline="") as stream:
        return stream.read()


def validate_release_temp_environment() -> None:
    """Run the release entry through its first child without building/installing."""
    if sys.platform != "win32":
        print("[SKIP] Release TEMP inheritance requires Windows")
        return

    output_root = ROOT / "out"
    output_root.mkdir(parents=True, exist_ok=True)
    source = _read(ROOT / "build_release.bat")
    preflight = (
        "powershell.exe -NoProfile -ExecutionPolicy Bypass "
        "-File tools\\run_validation.ps1 -Mode Preflight"
    )
    if source.count(preflight) != 1:
        raise AssertionError("Release entry must have one initial Preflight invocation")
    # Replace the first child with a real native TEMP probe, then stop before
    # any bootstrap, compiler, cleanup, GUI, or installer operation can run.
    harness = source.replace(
        preflight,
        '"%QIEWER_TEST_PYTHON%" "%QIEWER_TEST_TEMP_PROBE%"\r\nexit /b %ERRORLEVEL%',
        1,
    )
    with tempfile.TemporaryDirectory(prefix="release temp ", dir=output_root) as raw_root:
        root = Path(raw_root)
        (root / "build_release.bat").write_text(harness, encoding="utf-8")
        probe = root / "probe.py"
        probe.write_text(
            "import ctypes, json, os, tempfile\n"
            "from pathlib import Path\n"
            "buf = ctypes.create_unicode_buffer(32768)\n"
            "assert ctypes.windll.kernel32.GetTempPathW(len(buf), buf)\n"
            "expected = Path.cwd() / 'tmp' / 'release'\n"
            "assert Path(buf.value) == expected\n"
            "if hasattr(ctypes.windll.kernel32, 'GetTempPath2W'):\n"
            "    assert ctypes.windll.kernel32.GetTempPath2W(len(buf), buf)\n"
            "    assert Path(buf.value) == expected\n"
            "assert Path(os.environ['TEMP']) == expected\n"
            "assert Path(os.environ['TMP']) == expected\n"
            "with tempfile.TemporaryDirectory() as scratch:\n"
            "    assert Path(scratch).parent == expected\n"
            "    (Path(scratch) / 'native-child.txt').write_text('writable')\n"
            "(Path.cwd() / 'probe-ran.json').write_text(json.dumps(str(expected)))\n"
            "raise SystemExit(int(os.environ['QIEWER_TEST_PROBE_EXIT']))\n",
            encoding="utf-8",
        )
        caller = root / "caller.bat"
        caller.write_text(
            '@echo off\ncall "%~dp0build_release.bat"\n'
            'set "QIEWER_TEST_RESULT=%ERRORLEVEL%"\n'
            'if not "%TEMP%"=="%QIEWER_TEST_OLD_TEMP%" exit /b 98\n'
            'if not "%TMP%"=="%QIEWER_TEST_OLD_TMP%" exit /b 99\n'
            'exit /b %QIEWER_TEST_RESULT%\n',
            encoding="utf-8",
        )
        env = os.environ.copy()
        env.update(
            TEMP=str(root / "unavailable caller temp"),
            TMP=str(root / "unavailable caller tmp"),
            QIEWER_TEST_OLD_TEMP=str(root / "unavailable caller temp"),
            QIEWER_TEST_OLD_TMP=str(root / "unavailable caller tmp"),
            QIEWER_TEST_PYTHON=sys.executable,
            QIEWER_TEST_TEMP_PROBE=str(probe),
        )
        for exit_code in (0, 7):
            env["QIEWER_TEST_PROBE_EXIT"] = str(exit_code)
            result = subprocess.run(
                [os.environ.get("COMSPEC", "cmd.exe"), "/d", "/c", str(caller)],
                cwd=root, env=env, capture_output=True, text=True, timeout=15,
            )
            _assert_result_code(result, exit_code, "Release TEMP child/environment restoration")
            recorded = json.loads((root / "probe-ran.json").read_text(encoding="utf-8"))
            if Path(recorded) != root / "tmp" / "release":
                raise AssertionError("Release child did not use project-local TEMP")
        print("[PASS] Release native TEMP writes, child failures, and caller environment restoration")


def validate_static_cleanup_contract() -> None:
    sources = {
        RELEASE_CORE: _read(RELEASE_CORE),
        QIEWER_BUILD: _read(QIEWER_BUILD),
        PREVIEW_BUILD: _read(PREVIEW_BUILD),
    }
    failures: list[str] = []

    for path, source in sources.items():
        for token in ("Stop-Process", "taskkill", "TerminateProcess"):
            if token.casefold() in source.casefold():
                failures.append(f"{path.relative_to(ROOT)} contains forbidden process termination: {token}")

    release = sources[RELEASE_CORE]
    if "check_qiewer_instance_preflight.py --target" not in release:
        failures.append("build_release_core.bat does not run read-only artifact conflict preflight")
    if "exit /b %QIEWER_CONFLICT_ERROR%" not in release:
        failures.append("build_release_core.bat does not propagate conflict diagnostics")
    if (
        "$env:QIEWER_PROJECT_ROOT" not in release
        or "Refusing cleanup outside the current Qiewer project root." not in release
        or "ReparsePoint" not in release
    ):
        failures.append("build_release_core.bat does not validate the resolved cleanup path")

    qiewer = sources[QIEWER_BUILD]
    if ":check_qiewer_artifact_conflict" not in qiewer:
        failures.append("tools/vscode_build.bat has no read-only Qiewer artifact conflict helper")
    if ":force_close_all_qiewer" in qiewer:
        failures.append("tools/vscode_build.bat retains the old force-close helper")
    if "exit /b %QIEWER_CONFLICT_ERROR%" not in qiewer:
        failures.append("tools/vscode_build.bat does not propagate conflict diagnostics")
    if "A running installer is left untouched" not in qiewer:
        failures.append("installer cleanup does not document the no-force-close behavior")
    if (
        "$env:QIEWER_PROJECT_ROOT" not in qiewer
        or "Refusing cleanup outside the current Qiewer project root." not in qiewer
        or "ReparsePoint" not in qiewer
        or "exit /b %QIEWER_REMOVE_ERROR%" not in qiewer
    ):
        failures.append("tools/vscode_build.bat does not validate the resolved cleanup path")

    package = _extract_subroutine(qiewer, ":do_package")
    stage_marker = 'set "PACKAGE_STAGE=installer\\_package_stage"'
    if stage_marker not in package:
        failures.append("tools/vscode_build.bat has no private installer package stage")
    else:
        before_stage, after_stage = package.split(stage_marker, 1)
        if ":check_qiewer_artifact_conflict" in before_stage:
            failures.append(
                "tools/vscode_build.bat blocks private installer staging on an unrelated dist copy"
            )
        if ":check_qiewer_artifact_conflict" not in after_stage:
            failures.append(
                "tools/vscode_build.bat no longer checks dist immediately before raw artifact overwrite"
            )
        if "goto :package_cleanup" not in after_stage:
            failures.append(
                "tools/vscode_build.bat does not preserve installer success when raw dist is in use"
            )

    dist_build = _extract_subroutine(qiewer, ":do_build_dist")
    if (
        ":check_qiewer_artifact_conflict" not in dist_build
        or "exit /b %QIEWER_CONFLICT_ERROR%" not in dist_build
    ):
        failures.append(
            "tools/vscode_build.bat does not check the dist artifact before direct overwrite"
        )

    preview = sources[PREVIEW_BUILD]
    if (
        "Potential ModelPeekHarness conflict" not in preview
        or "exit 23" not in preview
        or "exit /b %PREVIEW_CLEAN_ERROR%" not in preview
        or "$env:PREVIEW_PROJECT_ROOT" not in preview
        or "Refusing cleanup outside the AdvancedPreview project root." not in preview
        or "ReparsePoint" not in preview
    ):
        failures.append("AdvancedPreview cleanup no longer reports a potential harness conflict")
    if "Remove-Item -LiteralPath $dir -Recurse -Force" not in preview:
        failures.append("AdvancedPreview cleanup no longer returns the real directory-removal result")

    if failures:
        raise AssertionError("\n".join(failures))


def _run_preflight(target: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(PREFLIGHT), "--target", str(target)],
        cwd=ROOT,
        check=False,
        capture_output=True,
        text=True,
        timeout=15,
    )


def validate_preflight_process_behavior() -> None:
    """Exercise same-path and unrelated-path instances without touching a user process."""

    if sys.platform != "win32":
        print("[SKIP] Qiewer process preflight behavior requires Windows")
        return

    output_root = ROOT / "out"
    output_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="release-cleanup-", dir=output_root) as raw_root:
        root = Path(raw_root)
        qiewer_path = root / "Qiewer.exe"
        # The copied interpreter is a test-owned process whose original Popen
        # handle is retained until cleanup. It is never confused with a user app.
        shutil.copy2(sys.executable, qiewer_path)
        child_env = os.environ.copy()
        child_env["PATH"] = str(Path(sys.executable).parent) + os.pathsep + child_env.get("PATH", "")
        process = subprocess.Popen(
            [str(qiewer_path), "-c", "import time; time.sleep(120)"],
            cwd=root,
            env=child_env,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        try:
            if process.poll() is not None:
                raise AssertionError("test-owned Qiewer.exe process exited before preflight")

            same = _run_preflight(qiewer_path)
            same_output = same.stdout + same.stderr
            if same.returncode != 23 or "[BLOCKED]" not in same_output:
                raise AssertionError(
                    "same-path Qiewer instance was not reported as a conflict:\n" + same_output
                )
            if process.poll() is not None:
                raise AssertionError("same-path preflight terminated the test-owned process")

            unrelated = root / "unrelated" / "Qiewer.exe"
            unrelated.parent.mkdir()
            different = _run_preflight(unrelated)
            different_output = different.stdout + different.stderr
            if different.returncode != 0:
                # An inaccessible Qiewer instance from the surrounding desktop
                # is conservatively reported by the production preflight. That
                # external state is a diagnostic skip, not permission to kill it.
                if f"PID={process.pid}" in different_output:
                    raise AssertionError(
                        "unrelated target was incorrectly blocked by the test-owned process:\n"
                        + different_output
                    )
                print("[SKIP] unrelated-path preflight had an external Qiewer conflict")
            if process.poll() is not None:
                raise AssertionError("unrelated-path preflight terminated the test-owned process")
        finally:
            # Only this test-created process is cleaned up, through its retained
            # Popen handle. No process discovery or name-based termination occurs.
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


@dataclass(frozen=True)
class _CleanupSpec:
    name: str
    source: Path
    project_root: Path
    entry_label: str
    labels: tuple[str, ...]
    variable_name: str | None
    process_name: str


def _extract_subroutine(source: str, label: str) -> str:
    lines = source.splitlines()
    wanted = label.casefold()
    start = next(
        (index for index, line in enumerate(lines) if line.strip().casefold() == wanted),
        None,
    )
    if start is None:
        raise AssertionError(f"missing {label} in extracted BAT source")
    end = next(
        (
            index
            for index in range(start + 1, len(lines))
            if lines[index].strip().startswith(":")
        ),
        len(lines),
    )
    return "\r\n".join(lines[start:end]) + "\r\n"


def _windows_relative(path: Path, root: Path) -> str:
    return str(path.relative_to(root)).replace("/", "\\")


def _write_subroutine_harness(
    harness: Path,
    spec: _CleanupSpec,
    target: Path | str,
) -> str:
    source = _read(spec.source)
    body = "".join(_extract_subroutine(source, label) for label in spec.labels)
    if isinstance(target, Path):
        target_arg = _windows_relative(target, spec.project_root)
    else:
        target_arg = target

    lines = [
        "@echo off",
        "setlocal EnableExtensions EnableDelayedExpansion",
        f'cd /d "{spec.project_root}"',
    ]
    if spec.variable_name is None:
        lines.append(f'set "PYTHON_EXE={sys.executable}"')
    else:
        lines.append(f'set "{spec.variable_name}={target_arg}"')
    lines.extend(
        [
            "goto :cleanup_entry",
            body.rstrip("\r\n"),
            ":cleanup_entry",
        ]
    )
    if spec.variable_name is None:
        lines.append(f'call :{spec.entry_label} "{target_arg}"')
    else:
        lines.append(f"call :{spec.entry_label}")
    lines.extend(
        [
            "set \"HARNESS_RESULT=%ERRORLEVEL%\"",
            "exit /b %HARNESS_RESULT%",
            "",
        ]
    )
    harness.write_text("\r\n".join(lines), encoding="utf-8", newline="")
    return target_arg


def _run_subroutine(
    spec: _CleanupSpec,
    harness_root: Path,
    target: Path | str,
) -> subprocess.CompletedProcess[str]:
    harness = harness_root / f"{spec.name}.bat"
    _write_subroutine_harness(harness, spec, target)
    return subprocess.run(
        ["cmd.exe", "/d", "/c", "call", str(harness)],
        cwd=spec.project_root,
        check=False,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=45,
    )


def _result_output(result: subprocess.CompletedProcess[str]) -> str:
    return (result.stdout or "") + (result.stderr or "")


def _assert_result_code(
    result: subprocess.CompletedProcess[str],
    expected: int,
    description: str,
) -> None:
    if result.returncode != expected:
        raise AssertionError(
            f"{description}: expected exit {expected}, got {result.returncode}\n"
            + _result_output(result)
        )


def _assert_nonzero(
    result: subprocess.CompletedProcess[str],
    description: str,
) -> None:
    if result.returncode == 0:
        raise AssertionError(f"{description}: cleanup unexpectedly succeeded\n" + _result_output(result))


def _start_owned_process(executable: Path) -> subprocess.Popen[bytes]:
    shutil.copy2(sys.executable, executable)
    child_env = os.environ.copy()
    child_env["PATH"] = str(Path(sys.executable).parent) + os.pathsep + child_env.get("PATH", "")
    process = subprocess.Popen(
        [str(executable), "-c", "import time; time.sleep(120)"],
        cwd=executable.parent,
        env=child_env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    for _ in range(20):
        if process.poll() is not None:
            raise AssertionError(f"test-owned {executable.name} process exited at startup")
        time.sleep(0.05)
    return process


def _stop_owned_process(process: subprocess.Popen[bytes]) -> None:
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)


def _open_exclusive_handle(path: Path) -> int:
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateFileW.argtypes = [
        ctypes.c_wchar_p,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.LPVOID,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.HANDLE,
    ]
    kernel32.CreateFileW.restype = wintypes.HANDLE
    handle = kernel32.CreateFileW(
        str(path),
        0xC0000000,
        0,
        None,
        3,
        0x80,
        None,
    )
    value = handle if isinstance(handle, int) else handle.value
    if not value or value == ctypes.c_void_p(-1).value:
        raise OSError(ctypes.get_last_error(), f"CreateFileW failed for {path}")
    return int(value)


def _close_exclusive_handle(handle: int) -> None:
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL
    if not kernel32.CloseHandle(wintypes.HANDLE(handle)):
        raise OSError(ctypes.get_last_error(), "CloseHandle failed")


def validate_real_cleanup_subroutines() -> None:
    """Run the real BAT cleanup labels against owned files and processes."""

    if sys.platform != "win32":
        print("[SKIP] real BAT cleanup behavior requires Windows")
        return

    preview_root = ROOT / "external" / "QiewerAdvancedPreview"
    specs = (
        _CleanupSpec(
            "release-core",
            RELEASE_CORE,
            ROOT,
            "remove_dir_strict",
            (":remove_dir_strict",),
            None,
            "Qiewer.exe",
        ),
        _CleanupSpec(
            "qiewer-vscode",
            QIEWER_BUILD,
            ROOT,
            "remove_vscode_build_dir",
            (":check_qiewer_artifact_conflict", ":remove_vscode_build_dir"),
            "BUILD_DIR",
            "Qiewer.exe",
        ),
        _CleanupSpec(
            "preview-vscode",
            PREVIEW_BUILD,
            preview_root,
            "remove_vscode_build_dir",
            (":remove_vscode_build_dir",),
            "BUILD_DIR",
            "ModelPeekHarness.exe",
        ),
    )

    for spec in specs:
        output_root = spec.project_root / "out"
        output_root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="release-cleanup-real-", dir=output_root) as raw_root:
            case_root = Path(raw_root)

            same_target = case_root / "same-path"
            same_target.mkdir()
            same_process = _start_owned_process(same_target / spec.process_name)
            try:
                same_result = _run_subroutine(spec, case_root, same_target)
                _assert_result_code(same_result, 23, f"{spec.name} same-path cleanup")
                if same_process.poll() is not None:
                    raise AssertionError(f"{spec.name} same-path test process was terminated")
                if not same_target.exists():
                    raise AssertionError(f"{spec.name} same-path target was removed")
            finally:
                _stop_owned_process(same_process)

            different_target = case_root / "different-target"
            different_target.mkdir()
            (different_target / "marker.bin").write_bytes(b"owned cleanup target")
            different_process_dir = case_root / "different-process"
            different_process_dir.mkdir()
            different_process = _start_owned_process(
                different_process_dir / spec.process_name
            )
            try:
                different_result = _run_subroutine(spec, case_root, different_target)
                _assert_result_code(different_result, 0, f"{spec.name} unrelated-path cleanup")
                if different_process.poll() is not None:
                    raise AssertionError(f"{spec.name} unrelated test process was terminated")
                if different_target.exists():
                    raise AssertionError(f"{spec.name} unrelated cleanup target remains")
            finally:
                _stop_owned_process(different_process)

            locked_target = case_root / "locked-target"
            locked_target.mkdir()
            locked_file = locked_target / "locked.bin"
            locked_file.write_bytes(b"locked cleanup target")
            locked_handle = _open_exclusive_handle(locked_file)
            try:
                locked_result = _run_subroutine(spec, case_root, locked_target)
                _assert_nonzero(locked_result, f"{spec.name} locked-file cleanup")
                if not locked_target.exists() or not locked_file.exists():
                    raise AssertionError(f"{spec.name} locked target was removed while held")
            finally:
                _close_exclusive_handle(locked_handle)
            unlocked_result = _run_subroutine(spec, case_root, locked_target)
            _assert_result_code(unlocked_result, 0, f"{spec.name} unlocked cleanup")
            if locked_target.exists():
                raise AssertionError(f"{spec.name} unlocked target remains")

            root_result = _run_subroutine(spec, case_root, spec.project_root)
            _assert_nonzero(root_result, f"{spec.name} project-root boundary")
            outside_result = _run_subroutine(spec, case_root, "..")
            _assert_nonzero(outside_result, f"{spec.name} parent-path boundary")

        print(f"[PASS] real BAT cleanup behavior: {spec.name}")


def main() -> int:
    validate_static_cleanup_contract()
    validate_release_temp_environment()
    validate_preflight_process_behavior()
    validate_real_cleanup_subroutines()
    print("RELEASE CLEANUP SAFETY CONTRACT PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
